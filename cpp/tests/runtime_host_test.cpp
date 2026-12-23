#include "yiri/runtime_vk.hpp"

#include "../runtime/dispatch.hpp"
#include "../runtime/vk/features.hpp"
#include "../runtime/vk/submit.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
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

void group_counts_do_not_wrap() {
  using yiri::detail::div_ceil;
  CHECK(div_ceil(0, 64) == 0);
  CHECK(div_ceil(1, 64) == 1);
  CHECK(div_ceil(64, 64) == 1);
  CHECK(div_ceil(65, 64) == 2);
  CHECK(div_ceil(1000, 1) == 1000);
  CHECK(div_ceil(5, 0) == 0);
  CHECK(div_ceil(UINT32_MAX, 64) == 0x4000000u);
  CHECK(div_ceil(UINT32_MAX - 62, 64) == 0x4000000u);
  CHECK(div_ceil(UINT32_MAX - 63, 64) == 0x3FFFFFFu);
  CHECK(div_ceil(UINT32_MAX, UINT32_MAX) == 1);
  CHECK(div_ceil(UINT32_MAX, 1) == UINT32_MAX);
}

void kernels_get_the_features_the_device_offers() {
  for (VkBool32 offered : {VK_FALSE, VK_TRUE}) {
    VkPhysicalDeviceFeatures has{};
    VkPhysicalDeviceVulkan11Features has11{};
    VkPhysicalDeviceVulkan12Features has12{};
    has.shaderStorageImageReadWithoutFormat = offered;
    has.shaderStorageImageWriteWithoutFormat = offered;
    has.shaderStorageImageExtendedFormats = offered;
    has.shaderInt64 = VK_TRUE;
    has11.storageBuffer16BitAccess = offered;
    has11.uniformAndStorageBuffer16BitAccess = offered;
    has11.storageInputOutput16 = VK_TRUE;
    has12.shaderFloat16 = offered;
    has12.shaderInt8 = VK_TRUE;

    VkPhysicalDeviceFeatures core{};
    VkPhysicalDeviceVulkan11Features f11{};
    VkPhysicalDeviceVulkan12Features f12{};
    f12.bufferDeviceAddress = VK_TRUE;
    yiri::vk::detail::enable_offered(has, has11, has12, core, f11, f12);
    CHECK(core.shaderStorageImageReadWithoutFormat == offered);
    CHECK(core.shaderStorageImageWriteWithoutFormat == offered);
    CHECK(core.shaderStorageImageExtendedFormats == offered);
    CHECK(f11.storageBuffer16BitAccess == offered);
    CHECK(f11.uniformAndStorageBuffer16BitAccess == offered);
    CHECK(f12.shaderFloat16 == offered);
    CHECK(core.shaderInt64 == VK_FALSE);
    CHECK(f11.storageInputOutput16 == VK_FALSE);
    CHECK(f12.shaderInt8 == VK_FALSE);
    CHECK(f12.bufferDeviceAddress == VK_TRUE);
  }
}

std::vector<uint32_t> module_with(std::vector<uint32_t> caps, uint32_t version = 0x00010600) {
  std::vector<uint32_t> w = {0x07230203u, version, 0, 1, 0};
  for (uint32_t c : caps) {
    w.push_back((2u << 16) | 17u);
    w.push_back(c);
  }
  w.insert(w.end(), {(3u << 16) | 14u, 0, 1});
  return w;
}

void a_group_that_the_device_cannot_hold_is_refused() {
  VkPhysicalDeviceLimits limits{};
  limits.maxComputeWorkGroupInvocations = 1024;
  limits.maxComputeWorkGroupSize[0] = 1024;
  limits.maxComputeWorkGroupSize[1] = 1024;
  limits.maxComputeWorkGroupSize[2] = 64;
  const auto problem = [&](uint32_t x, uint32_t y, uint32_t z) {
    std::vector<uint32_t> w = module_with({1});
    w.insert(w.end(), {(5u << 16) | 15u, 5, 1, 0x6b, 0});
    w.insert(w.end(), {(6u << 16) | 16u, 1, 17, x, y, z});
    w.insert(w.end(), {(2u << 16) | 19u, 2});
    return yiri::vk::detail::group_problem(w, limits, "GPU X");
  };
  CHECK(problem(64, 1, 1).empty());
  CHECK(problem(1024, 1, 1).empty());
  CHECK(problem(16, 16, 4).empty());
  CHECK(contains(problem(2048, 1, 1), "2048 x 1 x 1") && contains(problem(2048, 1, 1), "GPU X"));
  CHECK(contains(problem(1, 1, 65), "1024 x 1024 x 64"));
  CHECK(contains(problem(64, 32, 1), "1024 threads"));
  CHECK(!problem(1024, 1024, 64).empty());
  CHECK(!problem(0xffffffffu, 0xffffffffu, 0xffffffffu).empty());
  std::vector<uint32_t> cut = module_with({1});
  cut.insert(cut.end(), {(6u << 16) | 16u, 1, 17, 9999});
  CHECK(yiri::vk::detail::group_problem(cut, limits, "GPU X").empty());
}

void a_shader_that_the_device_cannot_run_is_refused() {
  using yiri::vk::ShaderSupport;
  const ShaderSupport all;
  struct Case {
    uint32_t cap;
    bool ShaderSupport::*has;
    const char* feature;
    const char* use;
  };
  const Case cases[] = {
      {9, &ShaderSupport::float16, "shaderFloat16", "`half`"},
      {4433, &ShaderSupport::storage_buffer_16bit, "storageBuffer16BitAccess", "`buffer<T>`"},
      {4434, &ShaderSupport::uniform_buffer_16bit, "uniformAndStorageBuffer16BitAccess", "`constant<T>`"},
      {49, &ShaderSupport::storage_image_formats, "shaderStorageImageExtendedFormats", "rgba8_unorm"},
      {63, &ShaderSupport::subgroup_arithmetic, "subgroup arithmetic", "`wave_active_sum`"},
      {64, &ShaderSupport::subgroup_ballot, "subgroup ballots", "--wave-queue parity"},
  };
  for (const Case& c : cases) {
    const auto module = module_with({1, 4472, c.cap});
    CHECK(yiri::vk::detail::missing_support(module, all, "GPU X").empty());
    ShaderSupport lacks;
    lacks.*c.has = false;
    const std::string why = yiri::vk::detail::missing_support(module, lacks, "GPU X");
    CHECK(contains(why, c.feature) && contains(why, c.use) && contains(why, "GPU X"));
    CHECK(yiri::vk::detail::missing_support(module_with({1, 4472}), lacks, "GPU X").empty());
  }
  CHECK(yiri::vk::detail::missing_support(module_with({1, 11}), all, "GPU X").empty());

  ShaderSupport old;
  old.spirv_version = 0x00010500;
  const std::string why = yiri::vk::detail::missing_support(module_with({1}), old, "GPU X");
  CHECK(contains(why, "SPIR-V 1.6") && contains(why, "SPIR-V 1.5") && contains(why, "GPU X"));
  CHECK(yiri::vk::detail::missing_support(module_with({1}, 0x00010500), old, "GPU X").empty());

  CHECK(contains(yiri::vk::detail::missing_support({}, all, "GPU X"), "not a SPIR-V module"));
  CHECK(contains(yiri::vk::detail::missing_support(std::vector<uint32_t>(8, 7u), all, "GPU X"), "not a SPIR-V module"));
  auto cut = module_with({1, 9});
  cut.resize(8);
  CHECK(yiri::vk::detail::missing_support(cut, all, "GPU X").empty());

  const auto rw = yiri::vk::detail::formatless_access(module_with({1, 55, 56}));
  CHECK(rw.read && rw.write);
  const auto w = yiri::vk::detail::formatless_access(module_with({1, 56}));
  CHECK(!w.read && w.write);
}

void the_support_is_what_the_device_says() {
  for (VkBool32 offered : {VK_FALSE, VK_TRUE}) {
    VkPhysicalDeviceFeatures core{};
    VkPhysicalDeviceVulkan11Features f11{};
    VkPhysicalDeviceVulkan12Features f12{};
    VkPhysicalDeviceSubgroupProperties sub{};
    f12.shaderFloat16 = offered;
    f11.storageBuffer16BitAccess = offered;
    f11.uniformAndStorageBuffer16BitAccess = offered;
    core.shaderStorageImageExtendedFormats = offered;
    core.shaderStorageImageReadWithoutFormat = offered;
    core.shaderStorageImageWriteWithoutFormat = offered;
    sub.supportedStages = VK_SHADER_STAGE_COMPUTE_BIT;
    sub.supportedOperations = VK_SUBGROUP_FEATURE_BASIC_BIT;
    if (offered) sub.supportedOperations |= VK_SUBGROUP_FEATURE_BALLOT_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    const auto s = yiri::vk::detail::shader_support(VK_API_VERSION_1_3, core, f11, f12, sub);
    const bool want = offered == VK_TRUE;
    CHECK(s.spirv_version == 0x00010600);
    CHECK(s.float16 == want && s.storage_buffer_16bit == want && s.uniform_buffer_16bit == want);
    CHECK(s.storage_image_formats == want && s.formatless_read == want && s.formatless_write == want);
    CHECK(s.subgroup_arithmetic == want && s.subgroup_ballot == want);
    sub.supportedStages = VK_SHADER_STAGE_FRAGMENT_BIT;
    CHECK(!yiri::vk::detail::shader_support(VK_API_VERSION_1_3, core, f11, f12, sub).subgroup_ballot);
  }
  CHECK(yiri::vk::detail::shader_support(VK_API_VERSION_1_2, {}, {}, {}, {}).spirv_version == 0x00010500);
  CHECK(yiri::vk::detail::shader_support(VK_API_VERSION_1_1, {}, {}, {}, {}).spirv_version == 0x00010400);
}

void a_broken_shader_file_is_an_error() {
  const auto file = std::filesystem::temp_directory_path() / "yiri-runtime-host-test.spv";
  const auto load = [&file](const std::vector<uint32_t>& words, size_t bytes) {
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(bytes));
    return yiri::vk::load_spirv(file.string());
  };
  const auto good = module_with({1, 4472});
  const auto whole = load(good, good.size() * 4);
  CHECK(whole.ok() && whole.value == good);
  for (const auto& r : {load(good, 0), load(good, 8), load(good, good.size() * 4 - 1), load(std::vector<uint32_t>(16, 7u), 64)})
    CHECK(!r.ok() && contains(r.error, "is not a SPIR-V module") && contains(r.error, "yiri-runtime-host-test.spv"));
  std::filesystem::remove(file);
  CHECK(contains(yiri::vk::load_spirv(file.string()).error, "cannot read"));
}

void the_trace_hint_fits_the_situation() {
  yiri::vk::Gpu gpu;
  set_env("YIRI_GPU_TRACE", "0");
  CHECK(contains(yiri::vk::detail::trace_hint(gpu), "set YIRI_GPU_TRACE=1"));

  set_env("YIRI_GPU_TRACE", "1");
  const std::string why = yiri::vk::detail::trace_hint(gpu);
  CHECK(!contains(why, "set YIRI_GPU_TRACE=1"));
  CHECK(contains(why, "YIRI_GPU_TRACE=1 is set"));
  CHECK(contains(why, "VK_AMD_buffer_marker is not enabled"));

  gpu.buffer_marker_enabled = true;
  CHECK(yiri::vk::detail::trace_hint(gpu).empty());
}

}

int main() {
  group_counts_do_not_wrap();
  kernels_get_the_features_the_device_offers();
  a_shader_that_the_device_cannot_run_is_refused();
  a_group_that_the_device_cannot_hold_is_refused();
  the_support_is_what_the_device_says();
  a_broken_shader_file_is_an_error();
  the_trace_hint_fits_the_situation();
  if (g_failed) {
    std::printf("%d check(s) failed\n", g_failed);
    return 1;
  }
  std::printf("runtime_host: ok\n");
  return 0;
}
