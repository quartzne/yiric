#include "yiri/runtime_vk.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <stdlib.h>
#endif

namespace {

int g_failed = 0;

#define CHECK(expr)                                                 \
  do {                                                              \
    if (!(expr)) {                                                  \
      std::printf("fail: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
      ++g_failed;                                                   \
    }                                                               \
  } while (0)

using yiri::vk::Breadcrumbs;
using yiri::vk::Gpu;

void set_env(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value);
#else
  setenv(name, value, 1);
#endif
}

bool contains(const std::string& haystack, const char* needle) {
  return haystack.find(needle) != std::string::npos;
}

void results_have_names() {
  CHECK(yiri::vk::vk_result_name(VK_ERROR_DEVICE_LOST) == "VK_ERROR_DEVICE_LOST");
  CHECK(yiri::vk::vk_result_name(VK_TIMEOUT) == "VK_TIMEOUT");
  CHECK(yiri::vk::vk_result_name(VK_SUCCESS) == "VK_SUCCESS");
  const std::string unknown = yiri::vk::vk_result_name(static_cast<VkResult>(-987654));
  CHECK(contains(unknown, "-987654"));
}

void off_by_default_and_says_so() {
  set_env("YIRI_GPU_TRACE", "0");
  CHECK(!Breadcrumbs::wanted());
  Breadcrumbs crumbs;
  CHECK(!crumbs.active());
  CHECK(contains(crumbs.trail(), "YIRI_GPU_TRACE"));

  Gpu none;
  CHECK(crumbs.begin(none, 8).ok());
  CHECK(!crumbs.active());
  CHECK(contains(crumbs.trail(), "is not 1"));
}

void marks_only_count_when_the_gpu_runs_them(const Gpu& gpu) {
  set_env("YIRI_GPU_TRACE", "1");
  CHECK(Breadcrumbs::wanted());

  Breadcrumbs submitted;
  auto st = submitted.begin(gpu, 8);
  CHECK(st.ok());
  if (!submitted.active()) {
    std::printf("gpu_trace: no VK_AMD_buffer_marker; trail says: %s\n",
                submitted.trail().c_str());
    CHECK(contains(submitted.trail(), "buffer_marker"));
    return;
  }

  auto ran = gpu.submit_sync("gpu_trace: submitted", [&](VkCommandBuffer cmd) {
    submitted.started(cmd, "alpha");
    submitted.finished(cmd, "alpha");
  });
  CHECK(ran.ok());
  const std::string good = submitted.trail();
  std::printf("submitted:\n%s", good.c_str());
  CHECK(contains(good, "passed  -> alpha"));
  CHECK(contains(good, "passed  ok alpha"));
  CHECK(!contains(good, "MISSING"));

  Breadcrumbs dropped;
  CHECK(dropped.begin(gpu, 8).ok());
  CHECK(dropped.active());

  VkCommandBufferAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  ai.commandPool = gpu.cmd_pool;
  ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ai.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  const VkResult allocated = vkAllocateCommandBuffers(gpu.device, &ai, &cmd);
  CHECK(allocated == VK_SUCCESS);
  if (allocated != VK_SUCCESS) return;

  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  const VkResult began = vkBeginCommandBuffer(cmd, &bi);
  CHECK(began == VK_SUCCESS);
  if (began != VK_SUCCESS) {
    vkFreeCommandBuffers(gpu.device, gpu.cmd_pool, 1, &cmd);
    return;
  }
  dropped.started(cmd, "beta");
  dropped.finished(cmd, "beta");
  CHECK(vkEndCommandBuffer(cmd) == VK_SUCCESS);
  vkFreeCommandBuffers(gpu.device, gpu.cmd_pool, 1, &cmd);

  const std::string bad = dropped.trail();
  std::printf("recorded but never submitted:\n%s", bad.c_str());
  CHECK(contains(bad, "MISSING -> beta"));
  CHECK(contains(bad, "MISSING ok beta"));
  CHECK(!contains(bad, "passed"));
  CHECK(contains(bad, "reached 0 of 2"));
}

void sequence_steps_are_named(const Gpu& gpu) {
  set_env("YIRI_GPU_TRACE", "1");
  Breadcrumbs crumbs;
  CHECK(crumbs.begin(gpu, 8).ok());
  if (!crumbs.active()) return;

  auto ran = gpu.submit_sync("gpu_trace: named", [&](VkCommandBuffer cmd) {
    crumbs.started(cmd, "trace");
    crumbs.finished(cmd, "trace");
    crumbs.started(cmd, "shade");
    crumbs.finished(cmd, "shade");
  });
  CHECK(ran.ok());
  const std::string trail = crumbs.trail();
  CHECK(contains(trail, "trace"));
  CHECK(contains(trail, "shade"));
  CHECK(contains(trail, "reached 4 of 4"));
}

void moving_a_gpu_keeps_what_it_knows() {
  auto made = Gpu::create();
  if (!made.ok()) {
    std::printf("fail: moving_a_gpu_keeps_what_it_knows: the second Gpu::create failed (%s)\n",
                made.error.c_str());
    ++g_failed;
    return;
  }
  const bool marker = made.value.buffer_marker_enabled;
  const bool fault = made.value.device_fault_enabled;
  const bool coherent = made.value.device_coherent_enabled;
  made.value.device_address_enabled = false;

  Gpu moved = std::move(made.value);
  CHECK(moved.buffer_marker_enabled == marker);
  CHECK(moved.device_fault_enabled == fault);
  CHECK(moved.device_coherent_enabled == coherent);
  CHECK(!moved.device_address_enabled);
}

}

int main() {
  results_have_names();
  off_by_default_and_says_so();

  auto gpu = Gpu::create();
  if (!gpu.ok()) {
    std::printf("gpu_trace: no Vulkan device (%s); pure checks only\n", gpu.error.c_str());
    return g_failed ? 1 : 0;
  }
  std::printf("gpu_trace: %s (marker=%d fault=%d coherent=%d)\n", gpu.value.device_name.c_str(),
              static_cast<int>(gpu.value.buffer_marker_enabled),
              static_cast<int>(gpu.value.device_fault_enabled),
              static_cast<int>(gpu.value.device_coherent_enabled));

  {
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(gpu.value.physical, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> have(n);
    vkEnumerateDeviceExtensionProperties(gpu.value.physical, nullptr, &n, have.data());
    struct Want {
      const char* name;
      bool enabled;
    } wants[] = {
        {VK_AMD_BUFFER_MARKER_EXTENSION_NAME, gpu.value.buffer_marker_enabled},
        {VK_EXT_DEVICE_FAULT_EXTENSION_NAME, gpu.value.device_fault_enabled},
        {VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME, gpu.value.device_coherent_enabled},
    };
    for (const Want& w : wants) {
      bool available = false;
      for (const auto& e : have) {
        if (std::string(e.extensionName) == w.name) available = true;
      }
      std::printf("gpu_trace: %-38s available=%d enabled=%d\n", w.name,
                  static_cast<int>(available), static_cast<int>(w.enabled));
      if (available && !w.enabled) {
        std::printf("fail: %s is available on this device but was not enabled\n", w.name);
        ++g_failed;
      }
    }
  }

  moving_a_gpu_keeps_what_it_knows();
  marks_only_count_when_the_gpu_runs_them(gpu.value);
  sequence_steps_are_named(gpu.value);

  const std::string fault = yiri::vk::device_fault_report(gpu.value, false);
  std::printf("device_fault_report on a healthy device: %s\n", fault.c_str());
  CHECK(contains(fault, "not in the lost state"));

  if (g_failed) {
    std::printf("%d check(s) failed\n", g_failed);
    return 1;
  }
  std::printf("gpu_trace: all checks passed\n");
  return 0;
}
