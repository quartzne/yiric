#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

#include "yiri/manifest.hpp"

#include "../../runtime/dispatch.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef YIRI_HAS_VULKAN
#define YIRI_HAS_VULKAN 0
#endif
#ifndef YIRI_HAS_DX12
#define YIRI_HAS_DX12 0
#endif

#if YIRI_HAS_VULKAN && !defined(YIRI_BENCH_NO_VK_RUNTIME)
#include "yiri/runtime_vk.hpp"
#endif

namespace yiri::bench {

inline std::optional<std::string> g_adapter;
inline bool g_phase3_only = false;

inline constexpr std::size_t RAY_COUNT = 1u << 20;
inline constexpr std::uint32_t GROUP_SIZE = 64;
inline constexpr std::size_t WARMUP = 20;
inline constexpr std::size_t ITERATIONS = 200;
inline constexpr double GATE_RATIO = 0.90;

inline std::uint32_t div_ceil_u32(std::uint32_t a, std::uint32_t b) {
  return yiri::detail::div_ceil(a, b);
}

struct Scene {
  std::vector<std::array<float, 3>> vertices;
  std::vector<std::uint32_t> indices;
};

Scene checkered_grid(std::uint32_t cells, float spacing);
std::vector<std::array<float, 4>> ray_origins(std::size_t count, float extent);
std::vector<std::uint32_t> material_ids(std::size_t triangle_count, std::uint32_t material_count);
Scene load_obj(const std::filesystem::path& path);

struct Equivalence {
  std::size_t over_tolerance = 0;
  std::size_t not_bit_identical = 0;
  std::size_t count = 0;
  double mean_diff = 0;
  double stderr_of_diff = 0;
  float max_diff = 0;

  double worst_tile_bias = 0;

  bool agrees_in_mean() const {
    return std::abs(mean_diff) <= 4.0 * stderr_of_diff + 1e-6;
  }

  bool agrees_stochastically() const {
    return agrees_in_mean() && worst_tile_bias <= 1.0;
  }
};

inline constexpr std::size_t EQ_TILES = 64;

inline Equivalence compare_outputs(const float* a, const float* b, std::size_t n) {
  Equivalence e;
  e.count = n;
  if (n == 0) return e;
  double sum = 0;
  double sum_sq = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    const bool one_nan = std::isnan(a[i]) != std::isnan(b[i]);
    if (one_nan || std::abs(d) > 1e-3) ++e.over_tolerance;
    if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) ++e.not_bit_identical;
    e.max_diff = std::max(e.max_diff, one_nan ? std::numeric_limits<float>::infinity()
                                              : static_cast<float>(std::abs(d)));
    sum += d;
    sum_sq += d * d;
  }
  const std::size_t tile = (n + EQ_TILES - 1) / EQ_TILES;
  for (std::size_t t = 0; t < n; t += tile) {
    const std::size_t end = std::min(t + tile, n);
    double tsum = 0;
    double tsq = 0;
    for (std::size_t i = t; i < end; ++i) {
      const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
      tsum += d;
      tsq += d * d;
    }
    const double cnt = static_cast<double>(end - t);
    const double tmean = tsum / cnt;
    const double tvar = std::max(tsq / cnt - tmean * tmean, 0.0);
    const double terr = std::sqrt(tvar / cnt);
    const double bound = 4.0 * terr + 1e-6;
    e.worst_tile_bias = std::max(e.worst_tile_bias, std::abs(tmean) / bound);
  }
  e.mean_diff = sum / static_cast<double>(n);
  const double var = std::max(sum_sq / static_cast<double>(n) - e.mean_diff * e.mean_diff, 0.0);
  e.stderr_of_diff = std::sqrt(var / static_cast<double>(n));
  return e;
}

struct Measurement {
  double min = 0;
  double median = 0;
};

Measurement summarize(std::vector<double> samples);

enum class Schedule { Auto, Megakernel };

struct ProcessResult {
  int exit_code = 1;
  std::string out;
  std::string err;
};

std::filesystem::path repo_root();
std::filesystem::path executable_path();
std::filesystem::path yiric_path();
std::string read_text(const std::filesystem::path& path);
void write_text(const std::filesystem::path& path, std::string_view data);

ProcessResult run_process(const std::filesystem::path& exe, const std::vector<std::string>& args,
                          const std::filesystem::path& cwd = {});

void compile_yiri(const std::filesystem::path& root, const std::filesystem::path& src,
                  const std::filesystem::path& out_prefix, Schedule schedule);
void compile_yiri_dxil(const std::filesystem::path& root, const std::filesystem::path& src,
                       const std::filesystem::path& out_prefix);

enum class ControlTarget { Spirv, Dxil };
std::filesystem::path dxc_path();
void compile_control(const std::filesystem::path& src, const std::string& entry,
                     const std::filesystem::path& out, ControlTarget target);

struct SortBucketEvidence {
  bool valid = false;
  bool array = false;
  bool umod = false;
};

inline SortBucketEvidence scan_sort_buckets(const std::vector<std::uint32_t>& w,
                                            std::uint32_t buckets) {
  SortBucketEvidence e;
  if (w.size() < 5 || w[0] != 0x07230203u) return e;
  e.valid = true;
  constexpr std::uint32_t OpTypeInt = 21, OpTypeArray = 28, OpConstant = 43, OpUMod = 137;
  std::vector<std::uint32_t> int_types;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> consts;
  auto const_is = [&](std::uint32_t id) {
    for (const auto& [cid, v] : consts)
      if (cid == id) return v == buckets;
    return false;
  };
  for (std::size_t i = 5; i < w.size();) {
    const std::uint32_t count = w[i] >> 16;
    const std::uint32_t op = w[i] & 0xffffu;
    if (count == 0 || i + count > w.size()) break;
    const std::uint32_t* a = &w[i + 1];
    if (op == OpTypeInt && count == 4 && a[1] == 32) {
      int_types.push_back(a[0]);
    } else if (op == OpConstant && count == 4 &&
               std::find(int_types.begin(), int_types.end(), a[0]) != int_types.end()) {
      consts.emplace_back(a[1], a[2]);
    } else if (op == OpTypeArray && count == 4 && const_is(a[2])) {
      e.array = true;
    } else if (op == OpUMod && count == 5 && const_is(a[3])) {
      e.umod = true;
    }
    i += count;
  }
  return e;
}

yiri::Manifest load_manifest(const std::filesystem::path& json);

bool run_view(const char* kernel_path, const char* obj_path);
bool validate_dxil(const std::filesystem::path& root, const std::filesystem::path& kernels,
                   const std::filesystem::path& out_dir);

#if YIRI_HAS_VULKAN && !defined(YIRI_BENCH_NO_VK_RUNTIME)
template <typename T>
T unwrap(yiri::vk::Result<T>&& r, std::string_view ctx = {}) {
  if (!r.ok()) {
    throw std::runtime_error(ctx.empty() ? r.error : (std::string(ctx) + ": " + r.error));
  }
  return std::move(r.value);
}

inline void check(const yiri::vk::Status& s, std::string_view ctx = {}) {
  if (!s.ok()) {
    throw std::runtime_error(ctx.empty() ? s.error : (std::string(ctx) + ": " + s.error));
  }
}

inline yiri::vk::Gpu open_gpu() {
  return unwrap(yiri::vk::Gpu::create(g_adapter ? g_adapter->c_str() : nullptr), "Gpu::create");
}

inline yiri::vk::Gpu open_gpu_present() {
  return unwrap(yiri::vk::Gpu::create(g_adapter ? g_adapter->c_str() : nullptr, true),
                "Gpu::create(present)");
}

template <typename T>
yiri::vk::Buffer must_upload(const yiri::vk::Gpu& gpu, const std::vector<T>& data,
                             VkBufferUsageFlags usage) {
  return unwrap(gpu.upload_staged(std::span<const T>(data), usage), "upload_staged");
}

inline yiri::vk::Buffer must_buffer(const yiri::vk::Gpu& gpu, std::uint64_t size,
                                    VkBufferUsageFlags usage, bool host_visible) {
  return unwrap(gpu.create_buffer(size, usage, host_visible), "create_buffer");
}

struct Accel {
  VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
  yiri::vk::Buffer tlas_buffer{};
  VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
  yiri::vk::Buffer blas_buffer{};
  std::vector<yiri::vk::Buffer> owned;

  static Accel build(yiri::vk::Gpu& gpu, const std::vector<std::array<float, 3>>& vertices,
                     const std::vector<std::uint32_t>& indices);
  void destroy(yiri::vk::Gpu& gpu);
};
#endif

}
