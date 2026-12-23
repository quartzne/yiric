#pragma once

#include <vulkan/vulkan.h>

#include "yiri/manifest.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yiri::vk {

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

enum class Ownership { Owned, External };

struct ExternalDevice {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queue_family = 0;

  bool buffer_device_address = false;

  bool buffer_marker = false;
  bool device_fault = false;
  bool storage_image_extended_formats = false;
  bool null_descriptor = false;
};

struct Buffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  uint64_t size = 0;
  uint64_t address = 0;
};

struct Image {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  uint32_t width = 0;
  uint32_t height = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  uint32_t depth = 1;
  VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
};

struct Sampler {
  VkSampler sampler = VK_NULL_HANDLE;
};

struct AccelDevice {
  PFN_vkCreateAccelerationStructureKHR create_acceleration_structure = nullptr;
  PFN_vkDestroyAccelerationStructureKHR destroy_acceleration_structure = nullptr;
  PFN_vkGetAccelerationStructureBuildSizesKHR get_acceleration_structure_build_sizes = nullptr;
  PFN_vkCmdBuildAccelerationStructuresKHR cmd_build_acceleration_structures = nullptr;
  PFN_vkGetAccelerationStructureDeviceAddressKHR get_acceleration_structure_device_address =
      nullptr;
};

struct ShaderSupport {
  uint32_t spirv_version = 0x00010600;
  bool float16 = true;
  bool storage_buffer_16bit = true;
  bool uniform_buffer_16bit = true;
  bool storage_image_formats = true;
  bool formatless_read = true;
  bool formatless_write = true;
  bool subgroup_arithmetic = true;
  bool subgroup_ballot = true;
};

class Gpu {
 public:
  VkInstance instance = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queue_family = 0;
  VkCommandPool cmd_pool = VK_NULL_HANDLE;
  AccelDevice as_device;
  VkPhysicalDeviceMemoryProperties mem_props{};
  VkPhysicalDeviceLimits limits{};
  float timestamp_period = 1.0f;
  std::string device_name;
  uint32_t subgroup_size = 0;
  PFN_vkGetBufferDeviceAddress get_buffer_device_address = nullptr;
  bool device_address_enabled = true;

  bool buffer_marker_enabled = false;
  bool device_fault_enabled = false;
  bool device_coherent_enabled = false;
  bool storage_image_extended_formats_enabled = false;
  bool null_descriptor_enabled = false;
  ShaderSupport shader_support;

  Gpu() = default;
  Gpu(const Gpu&) = delete;
  Gpu& operator=(const Gpu&) = delete;
  Gpu(Gpu&& o) noexcept;
  Gpu& operator=(Gpu&& o) noexcept;
  ~Gpu();

  static Result<Gpu> create(const char* prefer = nullptr, bool present = false);
  static Result<Gpu> from_external(const ExternalDevice& ext);
  bool owns_device() const { return ownership_ == Ownership::Owned; }
  VkPipelineCache pipeline_cache() const { return pipeline_cache_; }

  Result<Buffer> create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible) const;
  Result<Buffer> upload_bytes(const void* data, size_t bytes, VkBufferUsageFlags usage) const;
  Result<Buffer> upload_staged_bytes(const void* data, size_t bytes,
                                     VkBufferUsageFlags usage) const;
  Result<std::vector<std::byte>> read_back_bytes(const Buffer& buf, size_t bytes) const;
  Result<std::vector<std::byte>> read_back_staged_bytes(const Buffer& buf, size_t bytes) const;

  template <typename T>
  Result<Buffer> upload(std::span<const T> data, VkBufferUsageFlags usage) const {
    return upload_bytes(data.data(), data.size_bytes(), usage);
  }

  template <typename T>
  Result<Buffer> upload_staged(std::span<const T> data, VkBufferUsageFlags usage) const {
    return upload_staged_bytes(data.data(), data.size_bytes(), usage);
  }

  template <typename T>
  Result<std::vector<T>> read_back(const Buffer& buf, size_t count) const {
    auto raw = read_back_bytes(buf, count * sizeof(T));
    if (!raw.ok()) return Result<std::vector<T>>::err(std::move(raw.error));
    std::vector<T> out(count);
    if (count) std::memcpy(out.data(), raw.value.data(), count * sizeof(T));
    return Result<std::vector<T>>::ok(std::move(out));
  }

  template <typename T>
  Result<std::vector<T>> read_back_staged(const Buffer& buf, size_t count) const {
    auto raw = read_back_staged_bytes(buf, count * sizeof(T));
    if (!raw.ok()) return Result<std::vector<T>>::err(std::move(raw.error));
    std::vector<T> out(count);
    if (count) std::memcpy(out.data(), raw.value.data(), count * sizeof(T));
    return Result<std::vector<T>>::ok(std::move(out));
  }

  Status write_u32(const Buffer& buf, size_t index, uint32_t value) const;
  void destroy_buffer(const Buffer& buf) const;
  Status submit_sync(const char* label,
                     const std::function<void(VkCommandBuffer)>& record) const;
  Status submit_sync(const std::function<void(VkCommandBuffer)>& record) const;

  Result<Image> create_storage_image(uint32_t width, uint32_t height, VkFormat format) const;
  Result<Image> create_sampled_image(uint32_t width, uint32_t height, VkFormat format) const;
  Result<Image> create_rw_image(uint32_t width, uint32_t height, VkFormat format) const;
  Result<Sampler> create_sampler() const;
  Result<Sampler> create_sampler(VkFilter filter) const;
  Result<std::vector<std::array<float, 4>>> read_buffer_float4(const Buffer& src,
                                                               size_t count) const;
  Result<std::vector<std::array<float, 4>>> read_image_float4(const Image& image, uint32_t width,
                                                             uint32_t height) const;
  void destroy_image(const Image& img) const;
  void destroy_sampler(const Sampler& s) const;

  Result<Image> create_storage_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                        VkFormat format) const;
  Result<Image> create_sampled_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                        VkFormat format) const;
  Result<Image> create_rw_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                   VkFormat format) const;

 private:
  Result<Image> create_image_3d(uint32_t width, uint32_t height, uint32_t depth, VkFormat format,
                                VkImageUsageFlags usage, VkImageLayout final_layout) const;
  Ownership ownership_ = Ownership::External;
  VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
  void shutdown();
  uint32_t find_memory_type(uint32_t bits, VkMemoryPropertyFlags flags, std::string& err) const;
  Result<Image> create_image(uint32_t width, uint32_t height, VkFormat format,
                             VkImageUsageFlags usage, VkImageLayout final_layout) const;
  static Result<Gpu> wrap(VkInstance instance, VkDevice device, VkPhysicalDevice physical,
                          VkQueue queue, uint32_t queue_family, Ownership ownership);

  friend class Breadcrumbs;
};

Status guard_image_read(const Image& image, uint32_t width, uint32_t height);
Status guard_buffer_read(const Buffer& buf, uint64_t bytes);
Status guard_buffer_write_u32(const Buffer& buf, uint64_t index);
Status guard_dispatch(const Gpu& gpu, uint32_t groups_x, uint32_t groups_y, uint32_t groups_z);
Status guard_image_create(const Gpu& gpu, uint32_t width, uint32_t height);
Status guard_image_create_3d(const Gpu& gpu, uint32_t width, uint32_t height, uint32_t depth);

std::string vk_result_name(VkResult r);

std::string device_fault_report(const Gpu& gpu, bool device_is_lost);

class Breadcrumbs {
 public:
  Breadcrumbs() = default;
  ~Breadcrumbs();
  Breadcrumbs(const Breadcrumbs&) = delete;
  Breadcrumbs& operator=(const Breadcrumbs&) = delete;

  static bool wanted();

  Status begin(const Gpu& gpu, uint32_t capacity);
  bool active() const { return buffer_ != VK_NULL_HANDLE; }

  void started(VkCommandBuffer cmd, const std::string& label);
  void finished(VkCommandBuffer cmd, const std::string& label);

  std::string trail() const;
  void end();

 private:
  void write(VkCommandBuffer cmd, const std::string& label, VkPipelineStageFlagBits stage);

  const Gpu* gpu_ = nullptr;
  VkBuffer buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory memory_ = VK_NULL_HANDLE;
  volatile uint32_t* host_ = nullptr;
  uint32_t capacity_ = 0;
  bool coherent_ = false;
  std::vector<std::string> labels_;
  std::string why_inactive_;
};

struct Binding {
  enum class Kind { Accel, Storage, Uniform, StorageImage, SampledImage, Sampler } kind =
      Kind::Storage;
  VkAccelerationStructureKHR accel = VK_NULL_HANDLE;
  const Buffer* buffer = nullptr;
  const Image* image = nullptr;
  const Sampler* sampler = nullptr;
  uint32_t slot = ~0u;

  static Binding accel_as(VkAccelerationStructureKHR a) {
    Binding b;
    b.kind = Kind::Accel;
    b.accel = a;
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

class Pipeline {
 public:
  Pipeline() = default;
  Pipeline(const Pipeline&) = delete;
  Pipeline& operator=(const Pipeline&) = delete;
  Pipeline(Pipeline&& o) noexcept;
  Pipeline& operator=(Pipeline&& o) noexcept;
  ~Pipeline();

  static Result<Pipeline> create(const Gpu& gpu, std::span<const uint32_t> spirv,
                                 const std::string& entry, const std::vector<Binding>& bindings);

  void record(const Gpu& gpu, VkCommandBuffer cmd, uint32_t groups, uint32_t groups_y,
              const Buffer* indirect) const;
  Result<double> dispatch_timed(const Gpu& gpu, uint32_t groups) const;
  void destroy();
  void destroy(const Gpu&) { destroy(); }

  static Result<Pipeline> create(const Gpu& gpu, std::span<const uint32_t> spirv,
                                 const std::string& entry, const std::vector<Binding>& bindings,
                                 uint32_t push_bytes);
  Result<uint32_t> add_binding_set(const Gpu& gpu, const std::vector<Binding>& bindings);
  uint32_t binding_sets() const { return static_cast<uint32_t>(extra_sets_.size()) + 1; }
  uint32_t push_bytes() const { return push_bytes_; }
  void record(const Gpu& gpu, VkCommandBuffer cmd, uint32_t groups, uint32_t groups_y,
              const Buffer* indirect, uint32_t binding_set, const std::byte* push) const;

  static Result<Pipeline> create(const Gpu& gpu, std::span<const uint32_t> spirv,
                                 const std::string& entry, const std::vector<Binding>& bindings,
                                 uint32_t push_bytes, bool dispatch_base);
  bool dispatch_base() const { return dispatch_base_; }
  void record_from(const Gpu& gpu, VkCommandBuffer cmd, uint32_t base_x, uint32_t groups,
                   uint32_t groups_y, uint32_t binding_set, const std::byte* push) const;

 private:
  VkDevice device_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  VkShaderModule module_ = VK_NULL_HANDLE;
  uint32_t push_bytes_ = 0;
  bool dispatch_base_ = false;
  std::vector<std::pair<VkDescriptorType, uint32_t>> layout_desc_;
  std::vector<VkDescriptorPool> extra_pools_;
  std::vector<VkDescriptorSet> extra_sets_;
  void steal(Pipeline& o);
  bool bind(VkCommandBuffer cmd, uint32_t binding_set, const std::byte* push) const;
  void drop_last_binding_set();
  friend class StagedKernel;
};

struct Step {
  const Pipeline* pipeline = nullptr;
  uint32_t groups = 1;
  uint32_t groups_y = 1;
  const Buffer* indirect = nullptr;
  std::string label;
  uint32_t binding_set = 0;
  std::array<std::byte, MAX_PUSH_BYTES> push{};
  uint32_t push_size = 0;
  uint32_t base_x = 0;
};

Status validate_step(const Step& step);

void record_sequence(const Gpu& gpu, VkCommandBuffer cmd, const std::vector<Step>& stages);
void record_sequence(const Gpu& gpu, VkCommandBuffer cmd, const std::vector<Step>& stages,
                     Breadcrumbs& crumbs);
Result<double> run_sequence(const Gpu& gpu, const std::vector<Step>& stages);
Result<std::vector<double>> run_sequence_timed(const Gpu& gpu, const std::vector<Step>& stages);
Result<std::vector<uint32_t>> load_spirv(const std::string& path);

struct HostResources {
  VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
  std::unordered_map<std::string, const Buffer*> named;
  std::unordered_map<std::string, const Image*> images;
  std::unordered_map<std::string, const Sampler*> samplers;
  uint32_t ray_count = 0;
  std::optional<std::pair<uint32_t, uint32_t>> extent;
  uint32_t part_rays = 0;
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
  StagedKernel(StagedKernel&& o) noexcept;
  StagedKernel& operator=(StagedKernel&& o) noexcept;
  ~StagedKernel();

  static Result<StagedKernel> build(const Gpu& gpu, const std::string& manifest_path,
                                    const std::string& spirv_dir, const std::string& spirv_prefix,
                                    const HostResources& host);

  Result<std::vector<Step>> frame_sequence() const;
  const std::vector<std::string>& frame_order() const { return order_; }
  const Buffer* queue_header() const;
  const Buffer* dispatch_args() const;
  void destroy();
  void destroy(const Gpu&) { destroy(); }

  uint32_t push_bytes() const { return push_bytes_; }
  const std::string& push_name() const { return push_name_; }
  Result<uint32_t> add_binding_set(const Gpu& gpu, const BindingOverrides& overrides);
  uint32_t binding_sets() const { return sets_; }
  Result<std::vector<Step>> frame_sequence(uint32_t binding_set,
                                           std::span<const std::byte> push) const;
  Status bind_step(Step& step, uint32_t binding_set, std::span<const std::byte> push) const;

 private:
  VkDevice device_ = VK_NULL_HANDLE;
  std::vector<Buffer> generated_;
  std::vector<std::string> generated_names_;
  std::optional<size_t> indirect_;
  std::vector<std::string> order_;
  std::vector<std::pair<uint32_t, uint32_t>> spans_;
  struct SetSlot {
    std::string name;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t dims = 0;
  };
  uint32_t push_bytes_ = 0;
  std::string push_name_;
  uint32_t sets_ = 1;
  std::vector<Binding> bindings_;
  std::vector<SetSlot> set_slots_;
  bool reads_formatless_ = false;
  bool writes_formatless_ = false;
  std::string formatless_problem(const Gpu& gpu, const std::vector<Binding>& bindings) const;
  Result<std::vector<Step>> frame_steps() const;
};

}
