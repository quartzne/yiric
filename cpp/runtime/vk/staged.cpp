#include "yiri/manifest.hpp"
#include "yiri/runtime_vk.hpp"

#include "../dispatch.hpp"
#include "features.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace yiri::vk {
namespace {

enum class BindingSpecKind { Accel, Generated, Named, Uniform, Sampled, StorageImage, Sampler };

struct BindingSpec {
  BindingSpecKind kind = BindingSpecKind::Named;
  size_t generated = 0;
  std::string name;
};

using yiri::detail::div_ceil;

std::string read_text(const std::string& path, std::string& err) {
  std::ifstream f(path);
  if (!f) {
    err = "cannot read " + path;
    return {};
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

const Stage* frame_entry(const std::unordered_map<std::string, const Stage*>& by_entry,
                         const std::string& name, std::string& err) {
  auto it = by_entry.find(name);
  if (it == by_entry.end()) {
    err = "frame_order names unknown entry `" + name + "`";
    return nullptr;
  }
  return it->second;
}

VkFormat format_at(const KernelManifest& kernel, uint32_t slot) {
  for (const auto& b : kernel.bindings) {
    if (b.slot != slot || !b.format) continue;
#define YIRI_IMAGE_FORMAT(name, vk, dx) if (*b.format == #name) return VK_FORMAT_##vk;
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
  }
  return VK_FORMAT_UNDEFINED;
}

std::string format_problem(const Gpu& gpu, const std::string& name, bool storage, const Image& image) {
  if (image.format == VK_FORMAT_UNDEFINED) return {};
  VkFormatProperties p{};
  vkGetPhysicalDeviceFormatProperties(gpu.physical, image.format, &p);
  const VkFormatFeatureFlags need = storage ? VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT : VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
  if (((p.optimalTilingFeatures | p.linearTilingFeatures) & need) != 0) return {};
  return "image `" + name + "` has the format " + detail::format_name(image.format) + ", which " + gpu.device_name +
         " cannot bind as " + (storage ? "`rwtexture`" : "`texture`") + "; use another format";
}

std::string not_given(const char* what, const std::string& name, uint32_t slot, const char* table) {
  return std::string("the host gives no ") + what + " for `" + name + "` (slot " + std::to_string(slot) +
         "); put it into HostResources::" + table;
}

uint32_t dims_at(const KernelManifest& kernel, uint32_t slot) {
  for (const auto& b : kernel.bindings) {
    if (b.slot == slot) return image_kind_dims(b.kind);
  }
  return 0;
}

}

StagedKernel::StagedKernel(StagedKernel&& o) noexcept { *this = std::move(o); }

StagedKernel& StagedKernel::operator=(StagedKernel&& o) noexcept {
  if (this == &o) return *this;
  destroy();
  schedule = std::move(o.schedule);
  sort = std::move(o.sort);
  fused = o.fused;
  bounces = o.bounces;
  stages = std::move(o.stages);
  device_ = o.device_;
  generated_ = std::move(o.generated_);
  generated_names_ = std::move(o.generated_names_);
  indirect_ = o.indirect_;
  order_ = std::move(o.order_);
  spans_ = std::move(o.spans_);
  push_bytes_ = o.push_bytes_;
  push_name_ = std::move(o.push_name_);
  sets_ = o.sets_;
  bindings_ = std::move(o.bindings_);
  set_slots_ = std::move(o.set_slots_);
  reads_formatless_ = o.reads_formatless_;
  writes_formatless_ = o.writes_formatless_;
  o.push_bytes_ = 0;
  o.sets_ = 1;
  o.device_ = VK_NULL_HANDLE;
  o.indirect_.reset();
  o.fused = false;
  o.bounces = 1;
  return *this;
}

StagedKernel::~StagedKernel() { destroy(); }

void StagedKernel::destroy() {
  stages.clear();
  if (device_) {
    for (auto& b : generated_) {
      if (b.buffer) vkDestroyBuffer(device_, b.buffer, nullptr);
      if (b.memory) vkFreeMemory(device_, b.memory, nullptr);
      b = {};
    }
  }
  generated_.clear();
  generated_names_.clear();
  bindings_.clear();
  set_slots_.clear();
  sets_ = 1;
  indirect_.reset();
  order_.clear();
  spans_.clear();
  push_bytes_ = 0;
  push_name_.clear();
  device_ = VK_NULL_HANDLE;
}

Result<StagedKernel> StagedKernel::build(const Gpu& gpu, const std::string& manifest_path,
                                         const std::string& spirv_dir,
                                         const std::string& spirv_prefix,
                                         const HostResources& host) {
  std::string io_err;
  const std::string text = read_text(manifest_path, io_err);
  if (!io_err.empty()) return Result<StagedKernel>::err(io_err);

  Manifest manifest;
  std::string parse_err;
  if (!Manifest::from_json(text, manifest, parse_err)) {
    return Result<StagedKernel>::err(manifest_path + ": " + parse_err);
  }
  if (manifest.kernels.empty()) {
    return Result<StagedKernel>::err(manifest_path + " has no kernels");
  }
  const KernelManifest& kernel = manifest.kernels.front();

  const std::string who = "kernel `" + kernel.name + "`: ";
  StagedKernel out;
  out.device_ = gpu.device;
  out.schedule = kernel.schedule;
  out.sort = kernel.sort;
  out.fused = kernel.fused;
  out.bounces = kernel.bounces.value_or(1);
  HostRequest req;
  req.ray_count = host.ray_count;
  if (host.extent) {
    req.width = host.extent->first;
    req.height = host.extent->second;
  }
  req.bounces = kernel.bounces.value_or(1);
  req.part_rays = host.part_rays;
  HostPlan plan;
  std::string plan_err;
  if (!plan_kernel(kernel, req, plan, plan_err)) {
    return Result<StagedKernel>::err(manifest_path + ": " + plan_err);
  }
  const uint32_t group_x = kernel.numthreads[0];
  const uint32_t group_y = kernel.numthreads[1];

  std::unordered_map<uint32_t, size_t> generated_index;
  for (const auto& pb : plan.buffers) {
    if (!pb.generated) continue;
    const std::string domain = pb.domain.value_or("single");
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (domain == "indirect") usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    auto buf = gpu.create_buffer(pb.bytes, usage, false);
    if (!buf.ok()) return Result<StagedKernel>::err(std::move(buf.error));
    if (domain == "indirect") out.indirect_ = out.generated_.size();
    generated_index[pb.slot] = out.generated_.size();
    out.generated_.push_back(std::move(buf.value));
    out.generated_names_.push_back(pb.name);
  }

  std::vector<std::pair<uint32_t, BindingSpec>> slots;
  for (const auto& b : kernel.bindings) {
    if (b.kind == "push") {
      out.push_bytes_ = b.stride.value_or(0);
      out.push_name_ = b.name;
      continue;
    }
    if (b.format) {
      if (image_kind_storage(b.kind) && !gpu.storage_image_extended_formats_enabled &&
          *b.format != "r32_float" && *b.format != "r32_uint" &&
          *b.format != "rgba32_float" && *b.format != "rgba16_float" &&
          *b.format != "rgba8_unorm" && *b.format != "rgba8_snorm")
        return Result<StagedKernel>::err(
            who + "image `" + b.name + "` has the storage format `" + *b.format + "`, which needs the device feature "
            "shaderStorageImageExtendedFormats, and it is not on in " + gpu.device_name +
            (gpu.owns_device() ? "" : " (ExternalDevice::storage_image_extended_formats says whether you turned it on)") +
            "; use r32_float, r32_uint, rgba32_float, rgba16_float, rgba8_unorm or rgba8_snorm");
      auto image = host.images.find(b.name);
      if (image == host.images.end() || !image->second)
        return Result<StagedKernel>::err(who + not_given("image", b.name, b.slot, "images"));
      VkFormat expected = VK_FORMAT_UNDEFINED;
#define YIRI_IMAGE_FORMAT(name, vk, dx) if (*b.format == #name) expected = VK_FORMAT_##vk;
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
      if (image->second->format != expected)
        return Result<StagedKernel>::err(who + "image `" + b.name + "` requires format `" + *b.format + "`");
    }
    if (const uint32_t dims = image_kind_dims(b.kind); dims != 0) {
      auto image = host.images.find(b.name);
      if (image != host.images.end() && image->second) {
        const bool is3d = image->second->view_type == VK_IMAGE_VIEW_TYPE_3D;
        if (is3d != (dims == 3))
          return Result<StagedKernel>::err(who + "image `" + b.name + "` is " + (is3d ? "3D" : "2D") +
                                           " but the kernel binds it as `" + b.kind + "`");
        if (std::string bad = format_problem(gpu, b.name, image_kind_storage(b.kind), *image->second); !bad.empty())
          return Result<StagedKernel>::err(who + bad);
      }
    }
    BindingSpec spec;
    if (b.generated) {
      spec.kind = BindingSpecKind::Generated;
      spec.generated = generated_index[b.slot];
    } else if (b.kind == "accel") {
      spec.kind = BindingSpecKind::Accel;
    } else if (b.kind == "texture2d") {
      spec.kind = BindingSpecKind::Sampled;
      spec.name = b.name;
    } else if (b.kind == "rwtexture2d") {
      spec.kind = BindingSpecKind::StorageImage;
      spec.name = b.name;
    } else if (b.kind == "texture3d") {
      spec.kind = BindingSpecKind::Sampled;
      spec.name = b.name;
    } else if (b.kind == "rwtexture3d") {
      spec.kind = BindingSpecKind::StorageImage;
      spec.name = b.name;
    } else if (b.kind == "sampler") {
      spec.kind = BindingSpecKind::Sampler;
      spec.name = b.name;
    } else if (b.kind == "constant") {
      spec.kind = BindingSpecKind::Uniform;
      spec.name = b.name;
    } else {
      spec.kind = BindingSpecKind::Named;
      spec.name = b.name;
    }
    slots.push_back({b.slot, std::move(spec)});
  }
  std::sort(slots.begin(), slots.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });

  std::vector<Binding> bindings;
  bindings.reserve(slots.size());
  for (const auto& [slot, spec] : slots) {
    switch (spec.kind) {
      case BindingSpecKind::Accel:
        if (host.tlas == VK_NULL_HANDLE && gpu.owns_device() && !gpu.null_descriptor_enabled) {
          return Result<StagedKernel>::err(who + "the host gives no acceleration structure for slot " +
                                           std::to_string(slot) + "; put it into HostResources::tlas");
        }
        bindings.push_back(Binding::accel_as(host.tlas));
        break;
      case BindingSpecKind::Generated:
        bindings.push_back(Binding::storage(out.generated_[spec.generated]));
        break;
      case BindingSpecKind::Named: {
        auto it = host.named.find(spec.name);
        if (it == host.named.end() || !it->second) {
          return Result<StagedKernel>::err(who + not_given("buffer", spec.name, slot, "named"));
        }
        bindings.push_back(Binding::storage(*it->second));
        break;
      }
      case BindingSpecKind::Uniform: {
        auto it = host.named.find(spec.name);
        if (it == host.named.end() || !it->second) {
          return Result<StagedKernel>::err(who + not_given("constant buffer", spec.name, slot, "named"));
        }
        bindings.push_back(Binding::uniform(*it->second));
        break;
      }
      case BindingSpecKind::Sampled: {
        auto it = host.images.find(spec.name);
        if (it == host.images.end() || !it->second) {
          return Result<StagedKernel>::err(who + not_given("image", spec.name, slot, "images"));
        }
        bindings.push_back(Binding::sampled_image(*it->second));
        break;
      }
      case BindingSpecKind::StorageImage: {
        auto it = host.images.find(spec.name);
        if (it == host.images.end() || !it->second) {
          return Result<StagedKernel>::err(who + not_given("image", spec.name, slot, "images"));
        }
        bindings.push_back(Binding::storage_image(*it->second));
        break;
      }
      case BindingSpecKind::Sampler: {
        auto it = host.samplers.find(spec.name);
        if (it == host.samplers.end() || !it->second) {
          return Result<StagedKernel>::err(who + not_given("sampler", spec.name, slot, "samplers"));
        }
        bindings.push_back(Binding::sampler_binding(*it->second));
        break;
      }
    }
    bindings.back().slot = slot;
  }
  out.bindings_ = bindings;
  for (const auto& [slot, spec] : slots) {
    SetSlot ss;
    if (spec.kind != BindingSpecKind::Generated && spec.kind != BindingSpecKind::Accel) {
      ss.name = spec.name;
    }
    ss.format = format_at(kernel, slot);
    ss.dims = dims_at(kernel, slot);
    out.set_slots_.push_back(std::move(ss));
  }

  bool in_parts = false;
  for (const auto& d : plan.sequence) {
    out.order_.push_back(d.entry);
    out.spans_.emplace_back(d.base_x, d.groups_x);
    in_parts = in_parts || d.base_x != 0;
  }

  for (const auto& s : kernel.stages) {
    const auto spv_path =
        (std::filesystem::path(spirv_dir) / (spirv_prefix + "." + s.entry + ".spv")).string();
    auto spirv = load_spirv(spv_path);
    if (!spirv.ok()) return Result<StagedKernel>::err(std::move(spirv.error));
    const auto access = detail::formatless_access(spirv.value);
    out.reads_formatless_ = out.reads_formatless_ || access.read;
    out.writes_formatless_ = out.writes_formatless_ || access.write;
    auto pipeline = Pipeline::create(gpu, spirv.value, s.entry, bindings, out.push_bytes_,
                                     in_parts && s.dispatch == DispatchDomain::Rays);
    if (!pipeline.ok()) {
      return Result<StagedKernel>::err(
          "kernel `" + kernel.name + "`" + (s.entry == kernel.name ? "" : ", stage `" + s.entry + "`") + ": " +
          pipeline.error);
    }

    uint32_t groups = 1;
    uint32_t groups_y = 1;
    if (s.dispatch == DispatchDomain::Single) {
      groups = 1;
      groups_y = 1;
    } else if (s.dispatch == DispatchDomain::Extent) {
      if (!host.extent) {
        return Result<StagedKernel>::err(
            "manifest has `dispatch: extent` but host did not pass extent (width, height)");
      }
      groups = div_ceil(host.extent->first, group_x);
      groups_y = div_ceil(host.extent->second, group_y < 1 ? 1 : group_y);
    } else {
      groups = div_ceil(host.ray_count, group_x);
      groups_y = 1;
    }

    Stage st;
    st.entry = s.entry;
    st.dispatch = as_str(s.dispatch);
    st.per_bounce = s.per_bounce;
    st.pipeline = std::move(pipeline.value);
    st.groups = groups;
    st.groups_y = groups_y;
    out.stages.push_back(std::move(st));
  }

  bool has_queue = false;
  for (const auto& s : out.stages) {
    if (s.dispatch == "queue") has_queue = true;
  }
  if (has_queue && !out.indirect_) {
    return Result<StagedKernel>::err(
        "manifest has `dispatch: queue` stages but no `domain: indirect` buffer — "
        "compile the kernel again with a current yiric");
  }

  if (std::string bad = out.formatless_problem(gpu, bindings); !bad.empty()) {
    return Result<StagedKernel>::err(who + bad);
  }

  return Result<StagedKernel>::ok(std::move(out));
}

std::string StagedKernel::formatless_problem(const Gpu& gpu, const std::vector<Binding>& bindings) const {
  const bool reads = reads_formatless_ && !gpu.shader_support.formatless_read;
  const bool writes = writes_formatless_ && !gpu.shader_support.formatless_write;
  if (!reads && !writes) return {};
  std::string names;
  bool readable = false;
  bool writable = false;
  for (size_t i = 0; i < bindings.size(); ++i) {
    if (bindings[i].kind != Binding::Kind::StorageImage || set_slots_[i].format != VK_FORMAT_UNDEFINED) continue;
    const VkFormat format = bindings[i].image->format;
    if (format == VK_FORMAT_UNDEFINED) return {};
    VkFormatProperties3 p3{};
    p3.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3;
    VkFormatProperties2 p2{};
    p2.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
    p2.pNext = &p3;
    vkGetPhysicalDeviceFormatProperties2(gpu.physical, format, &p2);
    const VkFormatFeatureFlags2 has = p3.optimalTilingFeatures | p3.linearTilingFeatures;
    readable = readable || (has & VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT) != 0;
    writable = writable || (has & VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT) != 0;
    names += (names.empty() ? "`" : ", `") + set_slots_[i].name + "` (" + detail::format_name(format) + ")";
  }
  if (names.empty() || !((reads && !readable) || (writes && !writable))) return {};
  return std::string("it ") + (reads && !readable ? "reads" : "writes") + " " + names + ", and " +
         gpu.device_name + " does that only if the kernel names the storage format; write it in the "
         "source, as in `rwtexture2d<float4, rgba16_float>`, or use another format";
}

const Buffer* StagedKernel::queue_header() const {
  for (size_t i = 0; i < generated_names_.size(); ++i) {
    const auto& n = generated_names_[i];
    if (n.size() >= 7 && n.compare(n.size() - 7, 7, "_header") == 0) return &generated_[i];
  }
  return nullptr;
}

const Buffer* StagedKernel::dispatch_args() const {
  if (!indirect_) return nullptr;
  return &generated_[*indirect_];
}

Result<std::vector<Step>> StagedKernel::frame_sequence() const {
  if (push_bytes_ > 0) {
    return Result<std::vector<Step>>::err(
        "kernel declares push constants `" + push_name_ + "` (" + std::to_string(push_bytes_) +
        " bytes); use frame_sequence(binding_set, push) so every step carries them");
  }
  return frame_steps();
}

Result<std::vector<Step>> StagedKernel::frame_steps() const {
  const Buffer* indirect_buf = indirect_ ? &generated_[*indirect_] : nullptr;
  std::unordered_map<std::string, const Stage*> by_entry;
  for (const auto& s : stages) by_entry[s.entry] = &s;
  std::vector<Step> steps;
  steps.reserve(order_.size());
  for (size_t i = 0; i < order_.size(); ++i) {
    const auto& name = order_[i];
    std::string err;
    const Stage* s = frame_entry(by_entry, name, err);
    if (!s) return Result<std::vector<Step>>::err(err);
    Step step;
    step.pipeline = &s->pipeline;
    step.groups = s->groups;
    step.groups_y = s->groups_y;
    if (s->dispatch == "rays") {
      step.base_x = spans_[i].first;
      step.groups = spans_[i].second;
    }
    step.indirect = s->dispatch == "queue" ? indirect_buf : nullptr;
    step.label = name;
    steps.push_back(step);
  }
  return Result<std::vector<Step>>::ok(std::move(steps));
}

Result<uint32_t> StagedKernel::add_binding_set(const Gpu& gpu, const BindingOverrides& overrides) {
  using R = Result<uint32_t>;
  if (!device_ || stages.empty()) return R::err("add_binding_set on an empty StagedKernel");
  std::vector<Binding> next = bindings_;
  auto slot_of_name = [this](const std::string& name) -> int {
    for (size_t i = 0; i < set_slots_.size(); ++i) {
      if (!set_slots_[i].name.empty() && set_slots_[i].name == name) return static_cast<int>(i);
    }
    return -1;
  };
  for (const auto& [name, buf] : overrides.named) {
    const int i = slot_of_name(name);
    if (i < 0 || (next[i].kind != Binding::Kind::Storage && next[i].kind != Binding::Kind::Uniform)) {
      return R::err("binding set names `" + name + "`, which is not a buffer or constant of this kernel");
    }
    if (!buf) return R::err("binding set gives `" + name + "` no buffer");
    next[i].buffer = buf;
  }
  for (const auto& [name, img] : overrides.images) {
    const int i = slot_of_name(name);
    if (i < 0 || (next[i].kind != Binding::Kind::StorageImage &&
                  next[i].kind != Binding::Kind::SampledImage)) {
      return R::err("binding set names `" + name + "`, which is not a texture of this kernel");
    }
    if (!img) return R::err("binding set gives `" + name + "` no image");
    if (set_slots_[i].format != VK_FORMAT_UNDEFINED && img->format != set_slots_[i].format) {
      return R::err("binding set image `" + name + "` has a different format than the kernel requires");
    }
    if (set_slots_[i].dims != 0 && (img->view_type == VK_IMAGE_VIEW_TYPE_3D) != (set_slots_[i].dims == 3)) {
      return R::err("binding set image `" + name + "` has a different dimension than the kernel binds");
    }
    if (std::string bad = format_problem(gpu, name, next[i].kind == Binding::Kind::StorageImage, *img); !bad.empty()) {
      return R::err("binding set " + bad);
    }
    next[i].image = img;
  }
  if (std::string bad = formatless_problem(gpu, next); !bad.empty()) return R::err("binding set: " + bad);
  for (const auto& [name, smp] : overrides.samplers) {
    const int i = slot_of_name(name);
    if (i < 0 || next[i].kind != Binding::Kind::Sampler) {
      return R::err("binding set names `" + name + "`, which is not a sampler of this kernel");
    }
    if (!smp) return R::err("binding set gives `" + name + "` no sampler");
    next[i].sampler = smp;
  }
  uint32_t index = 0;
  for (size_t s = 0; s < stages.size(); ++s) {
    auto r = stages[s].pipeline.add_binding_set(gpu, next);
    std::string err;
    if (!r.ok()) {
      err = "stage `" + stages[s].entry + "`: " + r.error;
    } else if (s > 0 && r.value != index) {
      stages[s].pipeline.drop_last_binding_set();
      err = "the stages of this kernel hold different numbers of binding sets";
    }
    if (!err.empty()) {
      for (size_t t = 0; t < s; ++t) stages[t].pipeline.drop_last_binding_set();
      return R::err(std::move(err));
    }
    if (s == 0) index = r.value;
  }
  sets_ = index + 1;
  return R::ok(index);
}

Status StagedKernel::bind_step(Step& step, uint32_t binding_set,
                               std::span<const std::byte> push) const {
  if (binding_set >= sets_) {
    return Status::fail("binding set " + std::to_string(binding_set) + " does not exist (this kernel has " +
                        std::to_string(sets_) + ")");
  }
  if (push.size() != push_bytes_) {
    if (push_bytes_ == 0) {
      return Status::fail("kernel has no push constants; got " + std::to_string(push.size()) + " bytes");
    }
    return Status::fail("push `" + push_name_ + "` takes exactly " + std::to_string(push_bytes_) +
                        " bytes (manifest stride); got " + std::to_string(push.size()));
  }
  step.binding_set = binding_set;
  step.push.fill(std::byte{0});
  std::copy(push.begin(), push.end(), step.push.begin());
  step.push_size = push_bytes_;
  return Status::success();
}

Result<std::vector<Step>> StagedKernel::frame_sequence(uint32_t binding_set,
                                                       std::span<const std::byte> push) const {
  auto steps = frame_steps();
  if (!steps.ok()) return steps;
  for (auto& step : steps.value) {
    if (auto st = bind_step(step, binding_set, push); !st.ok()) {
      return Result<std::vector<Step>>::err(std::move(st.error));
    }
  }
  return steps;
}

}
