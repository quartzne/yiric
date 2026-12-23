#include "renderer.hpp"

#include "take.hpp"

#include <algorithm>
#include <span>
#include <stdexcept>

namespace {

using yiri::vk::Buffer;
using yiri::vk::Gpu;

template <class T>
Buffer upload(const Gpu& gpu, const std::vector<T>& data, VkBufferUsageFlags more = 0) {
  return take(gpu.upload_staged<T>(data, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | more));
}

double median(std::vector<double> values) {
  const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
  std::nth_element(values.begin(), middle, values.end());
  return *middle;
}

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags after, VkAccessFlags written, VkPipelineStageFlags before, VkAccessFlags used) {
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = written;
  b.dstAccessMask = used;
  vkCmdPipelineBarrier(cmd, after, before, 0, 1, &b, 0, nullptr, 0, nullptr);
}

double run_sample(const Gpu& gpu, VkQueryPool queries, const std::vector<yiri::vk::Step>& steps) {
  const yiri::vk::Status done = gpu.submit_sync("one sample per pixel", [&](VkCommandBuffer cmd) {
    vkCmdResetQueryPool(cmd, queries, 0, 2);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, 0);
    yiri::vk::record_sequence(gpu, cmd, steps);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 1);
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  });
  if (!done.ok()) throw std::runtime_error(done.error);
  std::array<uint64_t, 2> ticks{};
  if (vkGetQueryPoolResults(gpu.device, queries, 0, 2, sizeof(ticks), ticks.data(), sizeof(uint64_t),
                            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS) {
    throw std::runtime_error("cannot read the GPU timestamps");
  }
  return static_cast<double>(ticks[1] - ticks[0]) * gpu.timestamp_period / 1e6;
}

VkQueryPool create_timestamps(const Gpu& gpu) {
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 2;
  VkQueryPool pool = VK_NULL_HANDLE;
  if (vkCreateQueryPool(gpu.device, &info, nullptr, &pool) != VK_SUCCESS) throw std::runtime_error("cannot create a query pool");
  return pool;
}

}

Renderer::Renderer(const Gpu& gpu, const Scene& scene) : gpu_(gpu) {
  constexpr VkBufferUsageFlags kForAccel = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
  const Mesh& mesh = scene.mesh;
  pixels_ = scene.view.width * scene.view.height;
  vertices_ = upload(gpu, mesh.vertices, kForAccel);
  indices_ = upload(gpu, mesh.indices, kForAccel);
  triangle_material_ = upload(gpu, mesh.triangle_material);
  materials_ = upload(gpu, scene.materials);
  view_ = take(gpu.upload<View>(std::span(&scene.view, 1), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT));
  if (!scene.coating.empty()) {
    coating_ = upload(gpu, scene.coating);
    sky_ = take(gpu.upload<Sky>(std::span(&scene.sky, 1), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT));
    jupiter_map_ = upload(gpu, scene.jupiter_map);
  }
  accel_ = build_accel(gpu, vertices_, static_cast<uint32_t>(mesh.vertices.size()), sizeof(Vertex), indices_,
                       static_cast<uint32_t>(mesh.triangle_material.size()));
}

Renderer::~Renderer() {
  accel_.destroy(gpu_);
  for (const Buffer& b : {vertices_, indices_, triangle_material_, materials_, view_, coating_, sky_, jupiter_map_}) gpu_.destroy_buffer(b);
}

Rendering Renderer::render(const std::string& kernels, const std::string& schedule, uint32_t samples) const {
  Rendering out;
  out.samples = samples;
  out.sum.resize(pixels_);
  const Buffer accumulated = upload(gpu_, out.sum, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);

  yiri::vk::HostResources host;
  host.tlas = accel_.tlas;
  host.ray_count = pixels_;
  host.named = {{"vertices", &vertices_}, {"indices", &indices_}, {"triangle_material", &triangle_material_},
                {"materials", &materials_}, {"view", &view_}, {"accumulated", &accumulated},
                {"coating", &coating_}, {"sky", &sky_}, {"jupiter_map", &jupiter_map_}};
  const auto kernel = take(yiri::vk::StagedKernel::build(gpu_, kernels + "/" + schedule + ".yiri.json", kernels, schedule, host));

  const VkQueryPool timestamps = create_timestamps(gpu_);
  std::vector<double> milliseconds;
  for (uint32_t i = 0; i < samples; ++i) {
    const Pass pass{i};
    const auto steps = take(kernel.frame_sequence(0, std::as_bytes(std::span(&pass, 1))));
    milliseconds.push_back(run_sample(gpu_, timestamps, steps));
  }
  out.median_ms = median(std::move(milliseconds));
  out.sum = take(gpu_.read_back_staged<std::array<float, 4>>(accumulated, pixels_));
  gpu_.destroy_buffer(accumulated);
  vkDestroyQueryPool(gpu_.device, timestamps, nullptr);
  return out;
}
