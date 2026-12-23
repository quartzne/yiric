#pragma once
#ifdef _WIN32

#include "yiri/runtime_dx12.hpp"

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>

namespace yiri::dx12::detail {
struct ShaderNeeds {
  uint32_t shader_model = 0;
  uint64_t flags = 0;
};

inline constexpr uint64_t kNeedsTypedUavLoad = 0x00000800;
inline constexpr uint64_t kNeedsWaveOps = 0x00004000;
inline constexpr uint64_t kNeedsNative16Bit = 0x00040000;
inline constexpr uint64_t kNeedsRaytracing11 = 0x00100000;

inline std::optional<ShaderNeeds> read_needs(std::span<const std::byte> dxil) {
  const auto word = [&dxil](size_t at) -> std::optional<uint32_t> {
    if (at > dxil.size() || dxil.size() - at < 4) return std::nullopt;
    uint32_t v = 0;
    std::memcpy(&v, dxil.data() + at, 4);
    return v;
  };
  const auto fourcc = [](const char (&s)[5]) {
    uint32_t v = 0;
    std::memcpy(&v, s, 4);
    return v;
  };
  if (word(0) != fourcc("DXBC")) return std::nullopt;
  const auto total = word(24);
  const auto parts = word(28);
  if (!total || *total > dxil.size() || !parts) return std::nullopt;
  ShaderNeeds needs;
  bool program = false;
  for (uint32_t i = 0; i < *parts; ++i) {
    const auto at = word(32 + size_t(i) * 4);
    if (!at) return std::nullopt;
    const auto name = word(*at);
    const auto size = word(size_t(*at) + 4);
    if (!name || !size || *size > dxil.size() - *at - 8) return std::nullopt;
    if (*name == fourcc("SFI0") && *size >= 8) {
      needs.flags = uint64_t(*word(size_t(*at) + 8)) | uint64_t(*word(size_t(*at) + 12)) << 32;
    } else if (*name == fourcc("DXIL") && *size >= 4) {
      needs.shader_model = *word(size_t(*at) + 8) & 0xffu;
      program = true;
    }
  }
  if (!program) return std::nullopt;
  return needs;
}

inline std::string missing_support(std::span<const std::byte> dxil, const ShaderSupport& has,
                                   const std::string& device) {
  const auto needs = read_needs(dxil);
  if (!needs) return "the shader is not a DXIL container";
  const auto model = [](uint32_t v) { return std::to_string(v >> 4) + "." + std::to_string(v & 0xfu); };
  if (needs->shader_model > has.shader_model) {
    return "the shader needs shader model " + model(needs->shader_model) + ", and " + device + " has only " +
           model(has.shader_model) + "; it needs a newer driver or a newer Windows";
  }
  const auto need = [&](const char* feature, const char* use, const char* instead) {
    return std::string("the shader needs the D3D12 feature ") + feature + " for " + use + ", and " + device +
           " does not have it; " + instead;
  };
  if ((needs->flags & kNeedsNative16Bit) && !has.native_16bit)
    return need("Native16BitShaderOpsSupported", "`half`", "use `float` instead");
  if ((needs->flags & kNeedsWaveOps) && !has.wave_ops)
    return need("WaveOps", "`wave_*` or the queue of a sorted wavefront kernel",
                "a sorted kernel compiles without them with --wave-queue parity");
  if ((needs->flags & kNeedsTypedUavLoad) && !has.typed_uav_load)
    return need("TypedUAVLoadAdditionalFormats", "reading an `rwtexture`",
                "read a `texture`, or an `rwtexture` of one 32-bit component");
  if ((needs->flags & kNeedsRaytracing11) && !has.raytracing_1_1)
    return need("RaytracingTier 1.1", "ray queries", "the kernel cannot run here");
  return {};
}

inline std::string format_name(DXGI_FORMAT format) {
#define YIRI_IMAGE_FORMAT(name, vk, dx) if (format == DXGI_FORMAT_##dx) return "`" #name "`";
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
  return "DXGI_FORMAT " + std::to_string(static_cast<int>(format));
}

inline bool format_binds(ID3D12Device5* device, DXGI_FORMAT format, bool uav) {
  D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{format, D3D12_FORMAT_SUPPORT1_NONE, D3D12_FORMAT_SUPPORT2_NONE};
  if (format == DXGI_FORMAT_UNKNOWN) return true;
  if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs)))) return false;
  const auto need = uav ? D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW
                        : (D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE);
  return (fs.Support1 & need) != 0;
}

inline bool format_loads(ID3D12Device5* device, DXGI_FORMAT format) {
  D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{format, D3D12_FORMAT_SUPPORT1_NONE, D3D12_FORMAT_SUPPORT2_NONE};
  if (format == DXGI_FORMAT_UNKNOWN) return true;
  return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs))) &&
         (fs.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
}

}

#endif
