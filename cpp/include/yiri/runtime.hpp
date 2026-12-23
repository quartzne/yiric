#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yiri::rt {
inline constexpr uint32_t kMaxPushBytes = 128;

enum class BindingKind {
  Accel,
  Storage,
  Uniform,
  StorageImage,
  SampledImage,
  Sampler,
};

template <class Buffer, class Image, class Sampler>
struct Binding {
  BindingKind kind = BindingKind::Storage;
  uint64_t accel = 0;
  const Buffer* buffer = nullptr;
  const Image* image = nullptr;
  const Sampler* sampler = nullptr;

  static Binding accel_as(uint64_t handle) {
    Binding b;
    b.kind = BindingKind::Accel;
    b.accel = handle;
    return b;
  }
  static Binding storage(const Buffer* buf) {
    Binding b;
    b.kind = BindingKind::Storage;
    b.buffer = buf;
    return b;
  }
  static Binding uniform(const Buffer* buf) {
    Binding b;
    b.kind = BindingKind::Uniform;
    b.buffer = buf;
    return b;
  }
  static Binding storage_image(const Image* img) {
    Binding b;
    b.kind = BindingKind::StorageImage;
    b.image = img;
    return b;
  }
  static Binding sampled_image(const Image* img) {
    Binding b;
    b.kind = BindingKind::SampledImage;
    b.image = img;
    return b;
  }
  static Binding sampler_as(const Sampler* samp) {
    Binding b;
    b.kind = BindingKind::Sampler;
    b.sampler = samp;
    return b;
  }
};

template <class Pipeline, class Buffer>
struct Step {
  const Pipeline* pipeline = nullptr;
  uint32_t groups = 1;
  uint32_t groups_y = 1;
  const Buffer* indirect = nullptr;
  uint32_t binding_set = 0;
  std::array<std::byte, kMaxPushBytes> push{};
  uint32_t push_size = 0;
};

template <class Buffer, class Image, class Sampler>
struct HostResources {
  uint64_t tlas = 0;
  std::unordered_map<std::string, const Buffer*> named;
  std::unordered_map<std::string, const Image*> images;
  std::unordered_map<std::string, const Sampler*> samplers;
  uint32_t ray_count = 0;
  std::optional<std::pair<uint32_t, uint32_t>> extent;
};

template <class Buffer, class Image, class Sampler>
struct BindingOverrides {
  std::unordered_map<std::string, const Buffer*> named;
  std::unordered_map<std::string, const Image*> images;
  std::unordered_map<std::string, const Sampler*> samplers;
};

template <class Pipeline>
struct Stage {
  std::string entry;
  std::string dispatch;
  bool per_bounce = false;
  Pipeline pipeline{};
  uint32_t groups = 1;
  uint32_t groups_y = 1;
};

template <class StageT, class Buffer>
struct StagedKernel {
  std::string schedule;
  std::optional<std::string> sort;
  bool fused = false;
  uint32_t bounces = 1;
  std::vector<StageT> stages;
  std::vector<Buffer> generated;
  std::vector<std::string> generated_names;
  std::optional<size_t> indirect;
  std::vector<std::string> order;
};

}
