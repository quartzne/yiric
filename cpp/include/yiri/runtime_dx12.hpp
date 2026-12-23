#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include "yiri/manifest.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yiri::dx12 {

using Microsoft::WRL::ComPtr;

template <typename T>
struct [[nodiscard]] Result {
  T value{};
  std::string error;
  bool ok() const { return error.empty(); }
  explicit operator bool() const { return ok(); }
  static Result ok(T v) {
    Result r;
    r.value = std::move(v);
    return r;
  }
  static Result err(std::string e) {
    Result r;
    r.error = std::move(e);
    return r;
  }
};

struct Status {
  std::string error;
  bool ok() const { return error.empty(); }
  explicit operator bool() const { return ok(); }
  static Status success() { return {}; }
  static Status fail(std::string e) { return {std::move(e)}; }
};

struct Buffer {
  ComPtr<ID3D12Resource> resource;
  uint64_t size = 0;
  uint64_t gpu_va = 0;
  uint32_t stride = 4;
};

struct Image {
  ComPtr<ID3D12Resource> resource;
  uint32_t width = 0;
  uint32_t height = 0;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  bool uav = false;
  uint32_t depth = 1;
  D3D12_RESOURCE_DIMENSION dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
};

struct Sampler {
  D3D12_SAMPLER_DESC desc{};
};

struct Step;

struct ShaderSupport {
  uint32_t shader_model = 0x65;
  bool native_16bit = true;
  bool wave_ops = true;
  bool typed_uav_load = true;
  bool raytracing_1_1 = true;
};

class Device {
 public:
  ComPtr<ID3D12Device5> inner;
  std::string adapter_name;
  std::string raytracing_tier;
  ShaderSupport shader_support;

  Device() = default;
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;
  Device(Device&& o) noexcept { *this = std::move(o); }
  Device& operator=(Device&& o) noexcept {
    if (this != &o) {
      pipeline_cache_.reset();
      inner = std::move(o.inner);
      adapter_name = std::move(o.adapter_name);
      raytracing_tier = std::move(o.raytracing_tier);
      shader_support = o.shader_support;
      owns_ = std::exchange(o.owns_, false);
      pipeline_cache_ = std::move(o.pipeline_cache_);
    }
    return *this;
  }
  ~Device() = default;

  static Result<Device> create();
  static Result<Device> from_external(ID3D12Device5* inner);
  bool owns_device() const { return owns_; }

  Result<Buffer> create_buffer(uint64_t size, uint32_t stride) const;
  Result<Buffer> create_constant_buffer(uint64_t size) const;
  Result<Image> create_texture_2d(uint32_t width, uint32_t height, DXGI_FORMAT format,
                                  bool uav) const;
  Sampler create_sampler() const;
  Result<Image> create_dummy_texture(bool uav) const;
  Result<Image> create_texture_3d(uint32_t width, uint32_t height, uint32_t depth,
                                  DXGI_FORMAT format, bool uav) const;

  Status record_dry_run(const std::vector<struct Step>& steps) const;

 private:
  bool owns_ = false;
  struct PipelineCache;
  mutable std::shared_ptr<PipelineCache> pipeline_cache_;
  friend class Pipeline;
  static Result<Device> wrap(ComPtr<ID3D12Device5> inner, bool owns);
};

struct Binding {
  enum class Kind { Accel, Storage, Uniform, StorageImage, SampledImage, Sampler } kind =
      Kind::Storage;
  uint64_t accel = 0;
  const Buffer* buffer = nullptr;
  const Image* image = nullptr;
  const Sampler* sampler = nullptr;
  uint32_t slot = ~0u;

  static Binding accel_as(uint64_t va) {
    Binding b;
    b.kind = Kind::Accel;
    b.accel = va;
    return b;
  }
  static Binding storage(const Buffer& buf) {
    Binding b;
    b.kind = Kind::Storage;
    b.buffer = &buf;
    return b;
  }
  static Binding uniform(const Buffer& buf) {
    Binding b;
    b.kind = Kind::Uniform;
    b.buffer = &buf;
    return b;
  }
  static Binding storage_image(const Image& img) {
    Binding b;
    b.kind = Kind::StorageImage;
    b.image = &img;
    return b;
  }
  static Binding sampled_image(const Image& img) {
    Binding b;
    b.kind = Kind::SampledImage;
    b.image = &img;
    return b;
  }
  static Binding sampler_binding(const Sampler& s) {
    Binding b;
    b.kind = Kind::Sampler;
    b.sampler = &s;
    return b;
  }
};

struct RootConstants {
  uint32_t slot = 0;
  uint32_t bytes = 0;
};

class Pipeline {
 public:
  ComPtr<ID3D12PipelineState> pso;
  ComPtr<ID3D12RootSignature> root_sig;
  int table_root_index = -1;
  int sampler_root_index = -1;
  int push_root_index = -1;
  uint32_t push_words = 0;

  static Result<Pipeline> create(const Device& device, std::span<const std::byte> dxil,
                                 const std::vector<Binding>& bindings);
  static Result<Pipeline> create(const Device& device, std::span<const std::byte> dxil,
                                 const std::vector<Binding>& bindings, const RootConstants& push);
};

struct Step {
  const Pipeline* pipeline = nullptr;
  uint32_t groups = 1;
  uint32_t groups_y = 1;
  ID3D12DescriptorHeap* heap = nullptr;
  D3D12_GPU_DESCRIPTOR_HANDLE table{};
  ID3D12DescriptorHeap* sampler_heap = nullptr;
  std::optional<D3D12_GPU_DESCRIPTOR_HANDLE> sampler_table;
  const Buffer* indirect = nullptr;
  ID3D12CommandSignature* command_sig = nullptr;
  std::array<std::byte, MAX_PUSH_BYTES> push{};
  uint32_t push_size = 0;
};

void record_sequence(ID3D12GraphicsCommandList* cmd, const std::vector<Step>& stages);

class Queue {
 public:
  Queue() = default;
  Queue(const Queue&) = delete;
  Queue& operator=(const Queue&) = delete;
  Queue(Queue&& o) noexcept
      : queue_(std::move(o.queue_)),
        fence_(std::move(o.fence_)),
        event_(o.event_),
        value_(o.value_) {
    o.event_ = nullptr;
  }
  Queue& operator=(Queue&& o) noexcept {
    if (this != &o) {
      if (event_ != nullptr) CloseHandle(static_cast<HANDLE>(event_));
      queue_ = std::move(o.queue_);
      fence_ = std::move(o.fence_);
      event_ = o.event_;
      value_ = o.value_;
      o.event_ = nullptr;
    }
    return *this;
  }
  ~Queue();

  static Result<Queue> create(const Device& device);

  Status submit(const Device& device, const std::function<void(ID3D12GraphicsCommandList*)>& record);
  Result<double> run_sequence(const Device& device, const std::vector<Step>& steps);
  Result<double> run_sequence_gpu(const Device& device, const std::vector<Step>& steps);
  Result<std::vector<double>> run_sequence_timed(const Device& device,
                                                 const std::vector<Step>& steps);

  ID3D12CommandQueue* raw() const { return queue_.Get(); }

 private:
  ComPtr<ID3D12CommandQueue> queue_;
  ComPtr<ID3D12Fence> fence_;
  void* event_ = nullptr;
  uint64_t value_ = 0;
};

Result<Buffer> upload_buffer(const Device& device, Queue& queue, const void* data, size_t bytes,
                             uint32_t stride);

Result<Buffer> create_host_buffer(const Device& device, uint64_t bytes, uint32_t stride);

Result<std::vector<uint8_t>> read_buffer(const Device& device, Queue& queue, const Buffer& buf,
                                         size_t bytes);

Result<std::vector<uint8_t>> read_texture(const Device& device, Queue& queue, const Image& img);

Status copy_buffer(const Device& device, Queue& queue, const Buffer& src, const Buffer& dst,
                   uint64_t bytes);

Status zero_buffers(const Device& device, Queue& queue, const std::vector<const Buffer*>& bufs);

struct Accel {
  ComPtr<ID3D12Resource> blas;
  ComPtr<ID3D12Resource> tlas;
  Buffer vertices{};
  Buffer indices{};
  uint64_t tlas_va = 0;

  static Result<Accel> build(const Device& device, Queue& queue,
                             const std::vector<std::array<float, 3>>& verts,
                             const std::vector<uint32_t>& idx);
};

Result<D3D12_GPU_DESCRIPTOR_HANDLE> write_descriptors(const Device& device,
                                                      ID3D12DescriptorHeap* heap,
                                                      const std::vector<Binding>& bindings);
D3D12_GPU_DESCRIPTOR_HANDLE write_samplers(const Device& device, ID3D12DescriptorHeap* heap,
                                           const std::vector<Binding>& bindings);
Result<ComPtr<ID3D12CommandSignature>> create_dispatch_signature(const Device& device);
Result<ComPtr<ID3D12RootSignature>> create_root_signature(ID3D12Device5* device,
                                                          const std::vector<Binding>& bindings,
                                                          int* table_index = nullptr,
                                                          int* sampler_index = nullptr);
Result<ComPtr<ID3D12RootSignature>> create_root_signature(ID3D12Device5* device,
                                                          const std::vector<Binding>& bindings,
                                                          const RootConstants& push,
                                                          int* table_index, int* sampler_index,
                                                          int* push_index);

struct HostResources {
  uint64_t tlas = 0;
  std::unordered_map<std::string, const Buffer*> named;
  std::unordered_map<std::string, const Image*> images;
  std::unordered_map<std::string, const Sampler*> samplers;
  uint32_t ray_count = 0;
  std::optional<std::pair<uint32_t, uint32_t>> extent;
};

struct BindingOverrides {
  std::unordered_map<std::string, const Buffer*> named;
  std::unordered_map<std::string, const Image*> images;
  std::unordered_map<std::string, const Sampler*> samplers;
};

struct Stage {
  std::string entry;
  std::string dispatch;
  bool per_bounce = false;
  Pipeline pipeline;
  uint32_t groups = 1;
  uint32_t groups_y = 1;
};

class StagedKernel {
 public:
  std::string schedule;
  std::optional<std::string> sort;
  bool fused = false;
  uint32_t bounces = 1;
  std::vector<Stage> stages;

  StagedKernel() = default;
  StagedKernel(const StagedKernel&) = delete;
  StagedKernel& operator=(const StagedKernel&) = delete;
  StagedKernel(StagedKernel&&) noexcept = default;
  StagedKernel& operator=(StagedKernel&&) noexcept = default;

  static Result<StagedKernel> build(const Device& device, const std::string& manifest_path,
                                    const std::string& dxil_dir, const std::string& dxil_prefix,
                                    const HostResources& host);

  Result<std::vector<Step>> frame_sequence() const;
  const std::vector<std::string>& frame_order() const { return order_; }

  uint32_t push_bytes() const { return push_bytes_; }
  const std::string& push_name() const { return push_name_; }
  Result<uint32_t> add_binding_set(const Device& device, const BindingOverrides& overrides);
  uint32_t binding_sets() const { return static_cast<uint32_t>(extra_sets_.size()) + 1; }
  Result<std::vector<Step>> frame_sequence(uint32_t binding_set,
                                           std::span<const std::byte> push) const;
  Status bind_step(Step& step, uint32_t binding_set, std::span<const std::byte> push) const;

 private:
  std::vector<Buffer> generated_;
  ComPtr<ID3D12DescriptorHeap> heap_;
  D3D12_GPU_DESCRIPTOR_HANDLE table_{};
  ComPtr<ID3D12DescriptorHeap> sampler_heap_;
  std::optional<D3D12_GPU_DESCRIPTOR_HANDLE> sampler_table_;
  ComPtr<ID3D12CommandSignature> command_sig_;
  std::optional<size_t> indirect_;
  std::vector<std::string> order_;
  struct SetSlot {
    std::string name;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t dims = 0;
  };
  struct SetTables {
    ComPtr<ID3D12DescriptorHeap> heap;
    D3D12_GPU_DESCRIPTOR_HANDLE table{};
    ComPtr<ID3D12DescriptorHeap> sampler_heap;
    std::optional<D3D12_GPU_DESCRIPTOR_HANDLE> sampler_table;
  };
  uint32_t push_bytes_ = 0;
  std::string push_name_;
  std::vector<Binding> bindings_;
  std::vector<SetSlot> set_slots_;
  std::vector<SetTables> extra_sets_;
  bool loads_textures_ = false;
  std::string load_problem(const Device& device, const std::vector<Binding>& bindings) const;
  Result<std::vector<Step>> frame_steps() const;
};

bool debug_layer_requested();
Status enable_debug_layer();
long long debug_layer_report(const Device& device, const char* tag);

}

#else

#include <cstdint>
#include <string>
#include <vector>

namespace yiri::dx12 {

template <typename T>
struct Result {
  T value{};
  std::string error = "D3D12 runtime is Windows-only";
  bool ok() const { return false; }
};

struct Device {};
struct Buffer {};
struct Image {};
struct Sampler {};
struct Pipeline {};
struct Step {};
struct HostResources {};
struct StagedKernel {};
struct BindingOverrides {};
struct RootConstants {};

}

#endif
