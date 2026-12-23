#include "yiri/runtime_vk.hpp"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_failed = 0;

#define CHECK(expr)                                                 \
  do {                                                              \
    if (!(expr)) {                                                  \
      std::printf("fail: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
      ++g_failed;                                                   \
    }                                                               \
  } while (0)

using yiri::vk::Buffer;
using yiri::vk::Gpu;
using yiri::vk::Image;

bool contains(const std::string& haystack, const char* needle) {
  return haystack.find(needle) != std::string::npos;
}

void the_request_that_reset_the_gpu() {
  Image img{};
  img.image = reinterpret_cast<VkImage>(0x1);
  img.width = 16;
  img.height = 16;

  auto ok = yiri::vk::guard_image_read(img, 16, 16);
  CHECK(ok.ok());

  auto bad = yiri::vk::guard_image_read(img, 64, 64);
  CHECK(!bad.ok());
  CHECK(contains(bad.error, "64x64"));
  CHECK(contains(bad.error, "16x16"));
  std::printf("guard says:\n  %s\n", bad.error.c_str());

  CHECK(!yiri::vk::guard_image_read(img, 17, 16).ok());
  CHECK(!yiri::vk::guard_image_read(img, 16, 17).ok());
  CHECK(yiri::vk::guard_image_read(img, 8, 8).ok());

  Image gone{};
  CHECK(!yiri::vk::guard_image_read(gone, 1, 1).ok());
}

void buffers_are_not_read_past() {
  Buffer buf{};
  buf.buffer = reinterpret_cast<VkBuffer>(0x1);
  buf.size = 256;

  CHECK(yiri::vk::guard_buffer_read(buf, 256).ok());
  CHECK(!yiri::vk::guard_buffer_read(buf, 257).ok());
  CHECK(yiri::vk::guard_buffer_write_u32(buf, 63).ok());
  CHECK(!yiri::vk::guard_buffer_write_u32(buf, 64).ok());
  CHECK(!yiri::vk::guard_buffer_write_u32(buf, (1ull << 62) - 1).ok());
  CHECK(!yiri::vk::guard_buffer_write_u32(buf, 1ull << 62).ok());
  CHECK(!yiri::vk::guard_buffer_write_u32(buf, ~0ull).ok());

  Buffer gone{};
  CHECK(!yiri::vk::guard_buffer_read(gone, 1).ok());
}

void runners_refuse_before_the_device() {
  Gpu none;
  yiri::vk::Pipeline empty;
  std::vector<yiri::vk::Step> steps(1);
  steps[0].label = "orphan";

  auto timed = yiri::vk::run_sequence_timed(none, steps);
  CHECK(!timed.ok() && contains(timed.error, "orphan") && contains(timed.error, "no pipeline"));
  auto plain = yiri::vk::run_sequence(none, steps);
  CHECK(!plain.ok() && contains(plain.error, "orphan") && contains(plain.error, "no pipeline"));

  steps[0].pipeline = &empty;
  steps[0].binding_set = 1;
  auto no_set = yiri::vk::run_sequence(none, steps);
  CHECK(!no_set.ok() && contains(no_set.error, "binding set 1"));
  CHECK(!yiri::vk::run_sequence_timed(none, steps).ok());

  steps[0].binding_set = 0;
  steps[0].groups = 65;
  for (uint32_t& n : none.limits.maxComputeWorkGroupCount) n = 64;
  auto over = yiri::vk::run_sequence(none, steps);
  CHECK(!over.ok() && contains(over.error, "65 groups"));
  CHECK(!yiri::vk::run_sequence_timed(none, steps).ok());
}

void the_real_call_refuses(const Gpu& gpu) {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  auto img = gpu.create_storage_image(W, H, VK_FORMAT_R32G32B32A32_SFLOAT);
  CHECK(img.ok());
  if (!img.ok()) return;

  auto fine = gpu.read_image_float4(img.value, W, H);
  CHECK(fine.ok());
  CHECK(fine.ok() && fine.value.size() == static_cast<size_t>(W) * H);

  auto refused = gpu.read_image_float4(img.value, W * 4, H * 4);
  CHECK(!refused.ok());
  CHECK(!refused.ok() && contains(refused.error, "refusing to read"));

  gpu.destroy_image(img.value);

  auto buf = gpu.create_buffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               true);
  CHECK(buf.ok());
  if (buf.ok()) {
    CHECK(gpu.read_back_bytes(buf.value, 256).ok());
    CHECK(!gpu.read_back_bytes(buf.value, 4096).ok());
    CHECK(gpu.write_u32(buf.value, 0, 7).ok());
    CHECK(!gpu.write_u32(buf.value, 1024, 7).ok());
    gpu.destroy_buffer(buf.value);
  }

  const uint32_t max_x = gpu.limits.maxComputeWorkGroupCount[0];
  CHECK(max_x > 0);
  CHECK(yiri::vk::guard_dispatch(gpu, 1, 1, 1).ok());
  CHECK(!yiri::vk::guard_dispatch(gpu, max_x + 1, 1, 1).ok());
  CHECK(!yiri::vk::guard_dispatch(gpu, 0, 1, 1).ok());

  CHECK(!yiri::vk::guard_image_create(gpu, gpu.limits.maxImageDimension2D + 1, 16).ok());
  CHECK(!gpu.create_storage_image(0, 16, VK_FORMAT_R32G32B32A32_SFLOAT).ok());

  auto packed = gpu.create_storage_image(16, 16, VK_FORMAT_BC1_RGB_UNORM_BLOCK);
  CHECK(!packed.ok() && contains(packed.error, "VkFormat 131") && contains(packed.error, "`rwtexture2d`"));
  if (packed.ok()) gpu.destroy_image(packed.value);
  auto packed3 = gpu.create_rw_image_3d(16, 16, 4, VK_FORMAT_BC1_RGB_UNORM_BLOCK);
  CHECK(!packed3.ok() && contains(packed3.error, "`rwtexture3d` and `texture3d`"));
  if (packed3.ok()) gpu.destroy_image(packed3.value);
}

void formats_of_the_language_are_made(const Gpu& gpu) {
  int made = 0;
#define YIRI_IMAGE_FORMAT(name, vk, dx)                                                             \
  {                                                                                                 \
    VkFormatProperties p{};                                                                         \
    vkGetPhysicalDeviceFormatProperties(gpu.physical, VK_FORMAT_##vk, &p);                          \
    const bool storage = (p.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;      \
    auto img = gpu.create_storage_image(16, 16, VK_FORMAT_##vk);                                    \
    CHECK(img.ok() == storage);                                                                     \
    if (!img.ok()) CHECK(contains(img.error, "`" #name "`"));                                       \
    if (img.ok()) {                                                                                 \
      ++made;                                                                                       \
      gpu.destroy_image(img.value);                                                                 \
    }                                                                                               \
  }
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
  std::printf("%d storage formats of the language are made here\n", made);
}

void moving_a_gpu_keeps_every_field() {
  auto made = Gpu::create();
  if (!made.ok()) {
    std::printf("fail: moving_a_gpu_keeps_every_field: the second Gpu::create failed (%s)\n",
                made.error.c_str());
    ++g_failed;
    return;
  }
  Gpu& g = made.value;

  const VkInstance instance = g.instance;
  const VkDevice device = g.device;
  const VkPhysicalDevice physical = g.physical;
  const VkQueue queue = g.queue;
  const VkCommandPool pool = g.cmd_pool;
  const uint32_t family = g.queue_family;
  const float period = g.timestamp_period;
  const std::string name = g.device_name;
  const uint32_t subgroup = g.subgroup_size;
  const auto get_addr = g.get_buffer_device_address;
  const uint32_t mem_types = g.mem_props.memoryTypeCount;
  const uint32_t max_dim = g.limits.maxImageDimension2D;
  const bool marker = g.buffer_marker_enabled;
  const bool fault = g.device_fault_enabled;
  const bool coherent = g.device_coherent_enabled;
  const bool nulls = g.null_descriptor_enabled;
  const bool formats = g.storage_image_extended_formats_enabled;
  const uint32_t spirv = g.shader_support.spirv_version;
  g.shader_support.float16 = false;
  const bool owns = g.owns_device();
  g.device_address_enabled = false;

  Gpu moved = std::move(g);

  CHECK(moved.instance == instance);
  CHECK(moved.device == device);
  CHECK(moved.physical == physical);
  CHECK(moved.queue == queue);
  CHECK(moved.cmd_pool == pool);
  CHECK(moved.queue_family == family);
  CHECK(moved.timestamp_period == period);
  CHECK(moved.device_name == name);
  CHECK(moved.subgroup_size == subgroup);
  CHECK(moved.get_buffer_device_address == get_addr);
  CHECK(moved.mem_props.memoryTypeCount == mem_types);
  CHECK(moved.limits.maxImageDimension2D == max_dim);
  CHECK(moved.buffer_marker_enabled == marker);
  CHECK(moved.device_fault_enabled == fault);
  CHECK(moved.device_coherent_enabled == coherent);
  CHECK(moved.null_descriptor_enabled == nulls);
  CHECK(moved.storage_image_extended_formats_enabled == formats);
  CHECK(moved.shader_support.spirv_version == spirv && spirv >= 0x00010600);
  CHECK(!moved.shader_support.float16);
  CHECK(moved.owns_device() == owns);
  CHECK(!moved.device_address_enabled);

  CHECK(!made.value.owns_device());
  CHECK(made.value.device == VK_NULL_HANDLE);
}

}

int main() {
  the_request_that_reset_the_gpu();
  buffers_are_not_read_past();
  runners_refuse_before_the_device();

  auto gpu = Gpu::create();
  if (!gpu.ok()) {
    std::printf("gpu_guard: no Vulkan device (%s); checks that need one were skipped\n",
                gpu.error.c_str());
    return g_failed ? 1 : 0;
  }
  the_real_call_refuses(gpu.value);
  formats_of_the_language_are_made(gpu.value);
  moving_a_gpu_keeps_every_field();

  if (g_failed) {
    std::printf("%d check(s) failed\n", g_failed);
    return 1;
  }
  std::printf("gpu_guard: all checks passed\n");
  return 0;
}
