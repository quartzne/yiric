#pragma once

#include "yiri/runtime_vk.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace yiri::vk::detail {
inline void enable_offered(const VkPhysicalDeviceFeatures& has_core,
                           const VkPhysicalDeviceVulkan11Features& has11,
                           const VkPhysicalDeviceVulkan12Features& has12,
                           VkPhysicalDeviceFeatures& core, VkPhysicalDeviceVulkan11Features& f11,
                           VkPhysicalDeviceVulkan12Features& f12) {
  f12.shaderFloat16 = has12.shaderFloat16;
  f11.storageBuffer16BitAccess = has11.storageBuffer16BitAccess;
  f11.uniformAndStorageBuffer16BitAccess = has11.uniformAndStorageBuffer16BitAccess;
  core.shaderStorageImageReadWithoutFormat = has_core.shaderStorageImageReadWithoutFormat;
  core.shaderStorageImageWriteWithoutFormat = has_core.shaderStorageImageWriteWithoutFormat;
  core.shaderStorageImageExtendedFormats = has_core.shaderStorageImageExtendedFormats;
}

inline ShaderSupport shader_support(uint32_t api_version, const VkPhysicalDeviceFeatures& core,
                                    const VkPhysicalDeviceVulkan11Features& f11,
                                    const VkPhysicalDeviceVulkan12Features& f12,
                                    const VkPhysicalDeviceSubgroupProperties& subgroup) {
  ShaderSupport s;
  if (api_version < VK_API_VERSION_1_1) s.spirv_version = 0x00010000;
  else if (api_version < VK_API_VERSION_1_2) s.spirv_version = 0x00010400;
  else if (api_version < VK_API_VERSION_1_3) s.spirv_version = 0x00010500;
  s.float16 = f12.shaderFloat16 != VK_FALSE;
  s.storage_buffer_16bit = f11.storageBuffer16BitAccess != VK_FALSE;
  s.uniform_buffer_16bit = f11.uniformAndStorageBuffer16BitAccess != VK_FALSE;
  s.storage_image_formats = core.shaderStorageImageExtendedFormats != VK_FALSE;
  s.formatless_read = core.shaderStorageImageReadWithoutFormat != VK_FALSE;
  s.formatless_write = core.shaderStorageImageWriteWithoutFormat != VK_FALSE;
  const bool compute = (subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0;
  s.subgroup_arithmetic =
      compute && (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT) != 0;
  s.subgroup_ballot =
      compute && (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) != 0;
  return s;
}

template <class F>
void each_capability(std::span<const uint32_t> spirv, F&& see) {
  constexpr uint32_t kOpCapability = (2u << 16) | 17u;
  for (size_t i = 5; i + 1 < spirv.size() && spirv[i] == kOpCapability; i += 2) see(spirv[i + 1]);
}

struct FormatlessAccess {
  bool read = false;
  bool write = false;
};
inline FormatlessAccess formatless_access(std::span<const uint32_t> spirv) {
  FormatlessAccess a;
  each_capability(spirv, [&a](uint32_t cap) {
    if (cap == 55) a.read = true;
    if (cap == 56) a.write = true;
  });
  return a;
}

inline std::string missing_support(std::span<const uint32_t> spirv, const ShaderSupport& has,
                                   const std::string& device) {
  constexpr uint32_t kMagic = 0x07230203u;
  if (spirv.size() < 5 || spirv[0] != kMagic) return "the shader is not a SPIR-V module";
  const auto minor = [](uint32_t version) { return std::to_string((version >> 8) & 0xffu); };
  if (spirv[1] > has.spirv_version) {
    return "the shader is SPIR-V 1." + minor(spirv[1]) + ", but " + device + " takes only SPIR-V 1." +
           minor(has.spirv_version) + "; it needs a driver with a newer Vulkan (1.3 for SPIR-V 1.6)";
  }
  std::string missing;
  each_capability(spirv, [&](uint32_t cap) {
    const auto need = [&](bool have, const char* feature, const char* use, const char* instead) {
      if (have || !missing.empty()) return;
      missing = std::string("the shader needs ") + feature + " for " + use + ", and " + device +
                " does not have it; " + instead;
    };
    switch (cap) {
      case 9:
        need(has.float16, "the device feature shaderFloat16", "`half`", "use `float` instead");
        break;
      case 4433:
        need(has.storage_buffer_16bit, "the device feature storageBuffer16BitAccess",
             "`half` in a `buffer<T>`", "store `float` instead");
        break;
      case 4434:
        need(has.uniform_buffer_16bit, "the device feature uniformAndStorageBuffer16BitAccess",
             "`half` in a `constant<T>`", "store `float` instead");
        break;
      case 49:
        need(has.storage_image_formats, "the device feature shaderStorageImageExtendedFormats",
             "the storage format of a texture",
             "use r32_float, r32_uint, rgba32_float, rgba16_float, rgba8_unorm or rgba8_snorm");
        break;
      case 63:
        need(has.subgroup_arithmetic, "subgroup arithmetic", "`wave_active_sum`",
             "sum over a buffer instead");
        break;
      case 64:
        need(has.subgroup_ballot, "subgroup ballots", "the queue of a sorted wavefront kernel",
             "compile the kernel with --wave-queue parity");
        break;
      default:
        break;
    }
  });
  return missing;
}

inline std::string group_problem(std::span<const uint32_t> spirv, const VkPhysicalDeviceLimits& limits,
                                 const std::string& device) {
  size_t i = 5;
  while (i < spirv.size()) {
    const size_t words = spirv[i] >> 16;
    const uint32_t op = spirv[i] & 0xffffu;
    if (words == 0 || i + words > spirv.size() || (op >= 19 && op <= 54)) break;
    if (op == 16 && words == 6 && spirv[i + 2] == 17) {
      const uint32_t n[3] = {spirv[i + 3], spirv[i + 4], spirv[i + 5]};
      const uint32_t* most = limits.maxComputeWorkGroupSize;
      const uint32_t all = limits.maxComputeWorkGroupInvocations;
      const auto size = [](const uint32_t* v) {
        return std::to_string(v[0]) + " x " + std::to_string(v[1]) + " x " + std::to_string(v[2]);
      };
      const bool axes = n[0] <= most[0] && n[1] <= most[1] && n[2] <= most[2];
      if (!axes || (n[0] != 0 && n[1] != 0 && uint64_t{n[0]} * n[1] > all / (n[2] ? n[2] : 1)))
        return "the shader has thread groups of " + size(n) + ", and " + device + " takes at most " + size(most) +
               " and " + std::to_string(all) + " threads in one group; use a smaller @numthreads";
    }
    i += words;
  }
  return {};
}

inline std::string format_name(VkFormat format) {
#define YIRI_IMAGE_FORMAT(name, vk, dx) if (format == VK_FORMAT_##vk) return "`" #name "`";
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
  return "VkFormat " + std::to_string(static_cast<int>(format));
}

}
