#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yiri {

inline constexpr uint32_t SCHEMA_VERSION = 1;

enum class DispatchDomain { Rays, Queue, Single, Extent };

inline const char* as_str(DispatchDomain d) {
  switch (d) {
    case DispatchDomain::Rays:
      return "rays";
    case DispatchDomain::Queue:
      return "queue";
    case DispatchDomain::Single:
      return "single";
    case DispatchDomain::Extent:
      return "extent";
  }
  return "rays";
}

bool parse_dispatch(std::string_view s, DispatchDomain& out, std::string& err);

struct StageInfo {
  std::string entry;
  DispatchDomain dispatch = DispatchDomain::Rays;
  bool per_bounce = false;
  std::optional<uint32_t> rounds;
  bool operator==(const StageInfo&) const = default;
};

struct BindingInfo {
  uint32_t slot = 0;
  std::string name;
  std::string kind;
  bool generated = false;
  std::optional<uint32_t> stride;
  std::optional<std::string> domain;
  std::optional<std::string> format;
  bool operator==(const BindingInfo&) const = default;
};

struct KernelManifest {
  std::string name;
  std::string schedule = "megakernel";
  std::optional<std::string> queue;
  std::optional<std::string> sort;
  bool fused = false;
  std::optional<uint32_t> bounces;
  std::optional<uint64_t> capacity;
  std::optional<uint32_t> sort_buckets;
  std::array<uint32_t, 3> numthreads{64, 1, 1};
  std::vector<StageInfo> stages;
  std::vector<BindingInfo> bindings;

  bool validate(std::string& err) const;
  std::vector<std::string> frame_order(uint32_t bounce_count) const;
  bool operator==(const KernelManifest&) const = default;
};

struct Manifest {
  uint32_t schema = SCHEMA_VERSION;
  std::vector<KernelManifest> kernels;

  std::string to_json() const;
  static bool from_json(const std::string& text, Manifest& out, std::string& err);
  bool operator==(const Manifest&) const = default;
};

uint64_t generated_count(std::string_view domain, uint64_t ray_count, uint64_t capacity);

inline uint32_t queue_header_stride(uint32_t buckets) { return 8u + buckets * 8u; }

struct HostRequest {
  uint64_t ray_count = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t bounces = 0;
  uint64_t part_rays = 0;
};

struct PlannedBuffer {
  std::string name;
  uint32_t slot = 0;
  bool generated = false;
  std::string kind;
  std::optional<std::string> domain;
  std::optional<uint32_t> stride;
  uint64_t count = 0;
  uint64_t bytes = 0;
};

struct PlannedDispatch {
  std::string entry;
  DispatchDomain dispatch = DispatchDomain::Rays;
  bool per_bounce = false;
  bool indirect = false;
  uint32_t groups_x = 1;
  uint32_t groups_y = 1;
  uint32_t groups_z = 1;
  uint32_t base_x = 0;
};

struct HostPlan {
  std::string kernel;
  std::string schedule;
  std::array<uint32_t, 3> numthreads{64, 1, 1};
  std::vector<std::string> required;
  std::vector<PlannedBuffer> buffers;
  std::vector<PlannedDispatch> sequence;
};

bool plan_kernel(const KernelManifest& k, const HostRequest& req, HostPlan& out, std::string& err);

uint64_t part_rays_for_cache(const KernelManifest& k, uint64_t ray_count, uint64_t cache_bytes);

inline uint32_t image_kind_dims(std::string_view kind) {
  if (kind == "texture2d" || kind == "rwtexture2d") return 2;
  if (kind == "texture3d" || kind == "rwtexture3d") return 3;
  return 0;
}

inline bool image_kind_storage(std::string_view kind) {
  return kind == "rwtexture2d" || kind == "rwtexture3d";
}

inline constexpr uint32_t MAX_PUSH_BYTES = 128;

const BindingInfo* find_push(const KernelManifest& k);

}
