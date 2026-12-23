#include "yiri/runtime_vk.hpp"

#include <cstdio>
#include <cstdlib>

namespace {

int g_failed = 0;

#define CHECK(expr)                                                     \
  do {                                                                  \
    if (!(expr)) {                                                      \
      std::printf("fail: %s (%s:%d)\n", #expr, __FILE__, __LINE__);     \
      ++g_failed;                                                       \
    }                                                                   \
  } while (0)

using yiri::vk::ExternalDevice;
using yiri::vk::Gpu;

void null_handles_are_errors() {
  CHECK(!Gpu::from_external(ExternalDevice{}).ok());

  ExternalDevice e{};
  e.instance = reinterpret_cast<VkInstance>(0x1);
  CHECK(!Gpu::from_external(e).ok());

  e.physical = reinterpret_cast<VkPhysicalDevice>(0x1);
  CHECK(!Gpu::from_external(e).ok());

  e.device = reinterpret_cast<VkDevice>(0x1);
  CHECK(!Gpu::from_external(e).ok());
}

void wrapped_device_allocates_and_reads_twice(const Gpu& owned) {
  ExternalDevice ext{};
  ext.instance = owned.instance;
  ext.physical = owned.physical;
  ext.device = owned.device;
  ext.queue = owned.queue;
  ext.queue_family = owned.queue_family;
  ext.buffer_device_address = true;

  auto wrapped = Gpu::from_external(ext);
  CHECK(wrapped.ok());
  if (!wrapped.ok()) return;
  Gpu& g = wrapped.value;

  auto buf = g.create_buffer(4096, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
  CHECK(buf.ok());
  if (buf.ok()) g.destroy_buffer(buf.value);

  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  auto img = g.create_storage_image(W, H, VK_FORMAT_R32G32B32A32_SFLOAT);
  CHECK(img.ok());
  if (img.ok()) {
    auto first = g.read_image_float4(img.value, W, H);
    CHECK(first.ok());
    CHECK(first.ok() && first.value.size() == static_cast<size_t>(W) * H);
    auto second = g.read_image_float4(img.value, W, H);
    CHECK(second.ok());
    g.destroy_image(img.value);
  }
}

void owner_survives_the_wrapper(const Gpu& owned) {
  auto buf = owned.create_buffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
  CHECK(buf.ok());
  if (buf.ok()) owned.destroy_buffer(buf.value);
}

}

int main() {
  null_handles_are_errors();

  auto owned = Gpu::create();
  if (!owned.ok()) {
    std::printf("external_device: no Vulkan device (%s); handle checks only\n",
                owned.error.c_str());
    return g_failed ? 1 : 0;
  }

  wrapped_device_allocates_and_reads_twice(owned.value);
  owner_survives_the_wrapper(owned.value);

  if (g_failed) {
    std::printf("%d check(s) failed\n", g_failed);
    return 1;
  }
  std::printf("external_device: all checks passed\n");
  return 0;
}
