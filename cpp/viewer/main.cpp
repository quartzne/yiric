#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include "window.hpp"

#include "yiri/bench.hpp"

#include "vk_present.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace yiri::viewer {
namespace {

constexpr std::uint32_t WIDTH = 1280;
constexpr std::uint32_t HEIGHT = 800;
constexpr VkFormat RADIANCE_FORMAT = VK_FORMAT_R32G32B32A32_SFLOAT;

using yiri::bench::unwrap;

int run(const char* prefix_arg, const char* obj_arg) {
#ifndef _WIN32
  (void)prefix_arg;
  (void)obj_arg;
  std::cerr << "yiri_view: the window opens only on Windows for now\n";
  return 1;
#else
  if (!prefix_arg) {
    std::cerr << "yiri_view: yiri_view <output prefix> <scene.obj>\n";
    return 1;
  }
  const std::filesystem::path prefix(prefix_arg);
  const auto out_dir = prefix.parent_path();
  const auto build_name = prefix.filename().string();

  auto gpu = yiri::bench::open_gpu_present();
  std::cout << "device: " << gpu.device_name << "\n";

  if (!obj_arg) {
    std::cerr << "yiri_view: a scene is needed: yiri_view <output prefix> <scene.obj>\n";
    return 1;
  }
  const auto mesh = yiri::bench::load_obj(obj_arg);
  const auto tri_count = mesh.indices.size() / 3;
  std::cout << "scene: " << mesh.vertices.size() << " vertices, " << tri_count << " triangles\n";

  auto accel = yiri::bench::Accel::build(gpu, mesh.vertices, mesh.indices);

  const auto framing = frame_scene(mesh.vertices);
  Camera cam{};
  cam.eye = framing.centre;
  const float speed = framing.diagonal * 0.18f;
  const float aspect = static_cast<float>(WIDTH) / static_cast<float>(HEIGHT);
  const auto harness = harness_from_env();
  if (harness.aim_deg) cam.yaw = *harness.aim_deg * 3.14159265f / 180.0f;

  const auto manifest = std::filesystem::path(prefix.string() + ".yiri.json");
  if (!std::filesystem::exists(manifest)) {
    std::cerr << "yiri_view: there is no manifest " << manifest.string()
              << "\n  compile the kernel first: yiric --target spirv --spirv-entry-main -o <prefix>\n";
    return 1;
  }
  std::cout << "kernel: " << manifest.string() << "\n";

  auto radiance = unwrap(gpu.create_storage_image(WIDTH, HEIGHT, RADIANCE_FORMAT), "radiance");
  const auto cam0 = camera_bytes(cam, 0.6f, aspect, WIDTH, HEIGHT);
  auto camera_buf = unwrap(gpu.upload(std::span<const std::array<float, 4>>(cam0),
                                      VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
                           "camera upload");
  const auto mat_ids = yiri::bench::material_ids(tri_count, 8);
  auto material_buf =
      yiri::bench::must_upload(gpu, mat_ids, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

  yiri::vk::HostResources host{};
  host.tlas = accel.tlas;
  host.named["camera"] = &camera_buf;
  host.named["material_ids"] = &material_buf;
  host.images["radiance"] = &radiance;
  host.ray_count = WIDTH * HEIGHT;
  host.extent = std::pair<std::uint32_t, std::uint32_t>{WIDTH, HEIGHT};

  auto staged = unwrap(yiri::vk::StagedKernel::build(gpu, manifest.string(), out_dir.string(),
                                                     build_name, host),
                       "StagedKernel::build");
  const auto steps = unwrap(staged.frame_sequence(), "frame_sequence");

  HWND hwnd = make_window(L"yiri — Vulkan", WIDTH, HEIGHT);
  VkWin32SurfaceCreateInfoKHR sci{};
  sci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
  sci.hinstance = GetModuleHandleW(nullptr);
  sci.hwnd = hwnd;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  vk_check(vkCreateWin32SurfaceKHR(gpu.instance, &sci, nullptr, &surface), "vkCreateWin32Surface");

  VkBool32 supported = VK_FALSE;
  vkGetPhysicalDeviceSurfaceSupportKHR(gpu.physical, gpu.queue_family, surface, &supported);
  if (!supported) {
    std::cerr << "yiri_view: the chosen queue family cannot present to this surface\n";
    return 1;
  }
  Swapchain sc = make_swapchain(gpu, surface, WIDTH, HEIGHT);
  std::cout << "swapchain: " << sc.extent.width << "x" << sc.extent.height << ", "
            << sc.images.size() << " images\n";

  VkSemaphoreCreateInfo sem_ci{};
  sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  VkSemaphore acquired = VK_NULL_HANDLE;
  VkSemaphore rendered = VK_NULL_HANDLE;
  vk_check(vkCreateSemaphore(gpu.device, &sem_ci, nullptr, &acquired), "vkCreateSemaphore");
  vk_check(vkCreateSemaphore(gpu.device, &sem_ci, nullptr, &rendered), "vkCreateSemaphore");
  VkFenceCreateInfo fence_ci{};
  fence_ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  VkFence fence = VK_NULL_HANDLE;
  vk_check(vkCreateFence(gpu.device, &fence_ci, nullptr, &fence), "vkCreateFence");

  std::uint64_t frames = 0;
  double accum_ms = 0.0;
  while (pump()) {
    if (!harness.armed()) drive(cam, speed, yiri::viewer::frame_dt());

    const auto cbytes = camera_bytes(cam, 0.6f, aspect, WIDTH, HEIGHT);
    void* mapped = nullptr;
    const VkDeviceSize cam_size = cbytes.size() * sizeof(cbytes[0]);
    vk_check(vkMapMemory(gpu.device, camera_buf.memory, 0, cam_size, 0, &mapped), "vkMapMemory");
    std::memcpy(mapped, cbytes.data(), static_cast<std::size_t>(cam_size));
    vkUnmapMemory(gpu.device, camera_buf.memory);

    accum_ms += unwrap(yiri::vk::run_sequence(gpu, steps), "run_sequence");

    if (harness.armed() && frames == *harness.shot_frame) {
      const auto px = unwrap(gpu.read_image_float4(radiance, WIDTH, HEIGHT), "read_image");
      write_bmp(harness.out, WIDTH, HEIGHT, to_rgba8(px));
      std::cout << "wrote " << harness.out.string() << " (frame " << frames << ")\n";
      input().quit = true;
    }
    present_frame(gpu, sc, radiance, acquired, rendered, fence);

    if (++frames % 120 == 0) {
      std::cout << "frame " << frames << ": " << (accum_ms / 120.0) << " ms/trace\n";
      accum_ms = 0.0;
    }
  }

  vkDeviceWaitIdle(gpu.device);
  vkDestroyFence(gpu.device, fence, nullptr);
  vkDestroySemaphore(gpu.device, rendered, nullptr);
  vkDestroySemaphore(gpu.device, acquired, nullptr);
  vkDestroySwapchainKHR(gpu.device, sc.handle, nullptr);
  vkDestroySurfaceKHR(gpu.instance, surface, nullptr);
  staged.destroy(gpu);
  gpu.destroy_image(radiance);
  gpu.destroy_buffer(material_buf);
  gpu.destroy_buffer(camera_buf);
  accel.destroy(gpu);
  return 0;
#endif
}

}
}

int main(int argc, char** argv) {
  try {
    const char* prefix = argc > 1 ? argv[1] : nullptr;
    const char* obj = argc > 2 ? argv[2] : nullptr;
    return yiri::viewer::run(prefix, obj);
  } catch (const std::exception& e) {
    std::cerr << "yiri_view: " << e.what() << "\n";
    return 1;
  }
}
