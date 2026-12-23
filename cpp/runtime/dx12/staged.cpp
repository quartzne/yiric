#ifdef _WIN32

#include "yiri/manifest.hpp"
#include "yiri/runtime_dx12.hpp"

#include "../dispatch.hpp"
#include "errors.hpp"
#include "features.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace yiri::dx12 {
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

Result<std::vector<std::byte>> read_bytes(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return Result<std::vector<std::byte>>::err("cannot read " + path);
  f.seekg(0, std::ios::end);
  const auto n = static_cast<size_t>(f.tellg());
  f.seekg(0, std::ios::beg);
  std::vector<std::byte> out(n);
  if (n) f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n));
  if (!f) return Result<std::vector<std::byte>>::err("cannot read " + path);
  return Result<std::vector<std::byte>>::ok(std::move(out));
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

DXGI_FORMAT format_at(const KernelManifest& kernel, uint32_t slot) {
  for (const auto& b : kernel.bindings) {
    if (b.slot != slot || !b.format) continue;
#define YIRI_IMAGE_FORMAT(name, vk, dx) if (*b.format == #name) return DXGI_FORMAT_##dx;
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
  }
  return DXGI_FORMAT_UNKNOWN;
}

uint32_t dims_at(const KernelManifest& kernel, uint32_t slot) {
  for (const auto& b : kernel.bindings) {
    if (b.slot == slot) return image_kind_dims(b.kind);
  }
  return 0;
}

std::string format_problem(const Device& device, const std::string& name, bool storage, const Image& image) {
  if (detail::format_binds(device.inner.Get(), image.format, storage)) return {};
  return "image `" + name + "` has the format " + detail::format_name(image.format) + ", which " +
         device.adapter_name + " cannot bind as " + (storage ? "`rwtexture`" : "`texture`") + "; use another format";
}

std::string hr_hex8(HRESULT hr) { return detail::hr_text(hr); }

std::string not_given(const char* what, const std::string& name, uint32_t slot, const char* table) {
  return std::string("the host gives no ") + what + " for `" + name + "` (slot " + std::to_string(slot) +
         "); put it into HostResources::" + table;
}

}

Result<StagedKernel> StagedKernel::build(const Device& device, const std::string& manifest_path,
                                         const std::string& dxil_dir, const std::string& dxil_prefix,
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

  StagedKernel out;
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
  HostPlan plan;
  std::string plan_err;
  if (!plan_kernel(kernel, req, plan, plan_err)) {
    return Result<StagedKernel>::err(manifest_path + ": " + plan_err);
  }
  const uint32_t group_x = kernel.numthreads[0];
  const uint32_t group_y = kernel.numthreads[1];
  const std::string who = "kernel `" + kernel.name + "`: ";

  std::unordered_map<uint32_t, size_t> generated_index;
  for (const auto& pb : plan.buffers) {
    if (!pb.generated) continue;
    const std::string domain = pb.domain.value_or("single");
    const uint32_t stride = pb.stride.value_or(4);
    auto buf = device.create_buffer(pb.bytes, stride);
    if (!buf.ok()) return Result<StagedKernel>::err(std::move(buf.error));
    if (domain == "indirect") out.indirect_ = out.generated_.size();
    generated_index[pb.slot] = out.generated_.size();
    out.generated_.push_back(std::move(buf.value));
  }

  std::vector<std::pair<uint32_t, BindingSpec>> slots;
  RootConstants push;
  for (const auto& b : kernel.bindings) {
    if (b.kind == "push") {
      push.slot = b.slot;
      push.bytes = b.stride.value_or(0);
      out.push_bytes_ = push.bytes;
      out.push_name_ = b.name;
      continue;
    }
    if (b.format) {
      auto image = host.images.find(b.name);
      if (image == host.images.end() || !image->second)
        return Result<StagedKernel>::err(who + not_given("image", b.name, b.slot, "images"));
      DXGI_FORMAT expected = DXGI_FORMAT_UNKNOWN;
#define YIRI_IMAGE_FORMAT(name, vk, dx) if (*b.format == #name) expected = DXGI_FORMAT_##dx;
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
      if (image->second->format != expected)
        return Result<StagedKernel>::err(who + "image `" + b.name + "` requires format `" + *b.format + "`");
    }
    if (const uint32_t dims = image_kind_dims(b.kind); dims != 0) {
      auto image = host.images.find(b.name);
      if (image != host.images.end() && image->second) {
        const bool is3d = image->second->dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        if (is3d != (dims == 3))
          return Result<StagedKernel>::err(who + "image `" + b.name + "` is " + (is3d ? "3D" : "2D") +
                                           " but the kernel binds it as `" + b.kind + "`");
        if (std::string bad = format_problem(device, b.name, image_kind_storage(b.kind), *image->second); !bad.empty())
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

  uint32_t srv_count = 0, uav_count = 0, cbv_count = 0, samp_count = 0;
  for (const auto& b : bindings) {
    if (b.kind == Binding::Kind::Accel || b.kind == Binding::Kind::SampledImage) ++srv_count;
    if (b.kind == Binding::Kind::Storage || b.kind == Binding::Kind::StorageImage) ++uav_count;
    if (b.kind == Binding::Kind::Uniform) ++cbv_count;
    if (b.kind == Binding::Kind::Sampler) ++samp_count;
  }
  const uint32_t heap_descs = std::max(srv_count + uav_count + cbv_count, 1u);
  D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
  heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  heap_desc.NumDescriptors = heap_descs;
  heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  HRESULT hr = device.inner->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&out.heap_));
  if (FAILED(hr)) return Result<StagedKernel>::err("CreateDescriptorHeap failed: " + hr_hex8(hr));
  auto table = write_descriptors(device, out.heap_.Get(), bindings);
  if (!table.ok()) return Result<StagedKernel>::err(who + table.error);
  out.table_ = table.value;

  if (samp_count > 0) {
    D3D12_DESCRIPTOR_HEAP_DESC sdesc{};
    sdesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    sdesc.NumDescriptors = samp_count;
    sdesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device.inner->CreateDescriptorHeap(&sdesc, IID_PPV_ARGS(&out.sampler_heap_));
    if (FAILED(hr)) return Result<StagedKernel>::err("CreateDescriptorHeap (sampler) failed: " + hr_hex8(hr));
    out.sampler_table_ = write_samplers(device, out.sampler_heap_.Get(), bindings);
  }

  for (const auto& s : kernel.stages) {
    const auto path =
        (std::filesystem::path(dxil_dir) / (dxil_prefix + "." + s.entry + ".dxil")).string();
    auto dxil = read_bytes(path);
    if (!dxil.ok()) return Result<StagedKernel>::err(std::move(dxil.error));
    if (const auto needs = detail::read_needs(dxil.value); needs && (needs->flags & detail::kNeedsTypedUavLoad)) {
      out.loads_textures_ = true;
    }
    auto pipeline = Pipeline::create(device, dxil.value, bindings, push);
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
            "manifest has `dispatch: extent` but host did not pass extent");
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
        "manifest has `dispatch: queue` stages but no `domain: indirect` buffer");
  }
  if (std::string bad = out.load_problem(device, bindings); !bad.empty()) {
    return Result<StagedKernel>::err(who + bad);
  }
  if (out.indirect_) {
    auto sig = create_dispatch_signature(device);
    if (!sig.ok()) return Result<StagedKernel>::err(std::move(sig.error));
    out.command_sig_ = std::move(sig.value);
  }

  out.order_ = kernel.frame_order(out.bounces);
  return Result<StagedKernel>::ok(std::move(out));
}

std::string StagedKernel::load_problem(const Device& device, const std::vector<Binding>& bindings) const {
  if (!loads_textures_) return {};
  std::string names;
  for (size_t i = 0; i < bindings.size(); ++i) {
    if (bindings[i].kind != Binding::Kind::StorageImage) continue;
    const DXGI_FORMAT format = bindings[i].image->format;
    if (detail::format_loads(device.inner.Get(), format)) return {};
    names += (names.empty() ? "`" : ", `") + set_slots_[i].name + "` (" + detail::format_name(format) + ")";
  }
  if (names.empty()) return {};
  return "it reads " + names + " as `rwtexture`, and " + device.adapter_name +
         " can only write that format; read it as `texture`, or use another format";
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
  for (const auto& name : order_) {
    std::string err;
    const Stage* s = frame_entry(by_entry, name, err);
    if (!s) return Result<std::vector<Step>>::err(err);
    Step step;
    step.pipeline = &s->pipeline;
    step.groups = s->groups;
    step.groups_y = s->groups_y;
    step.heap = heap_.Get();
    step.table = table_;
    step.sampler_heap = sampler_heap_.Get();
    step.sampler_table = sampler_table_;
    step.indirect = indirect_buf;
    if (s->dispatch == "queue") step.command_sig = command_sig_.Get();
    steps.push_back(step);
  }
  return Result<std::vector<Step>>::ok(std::move(steps));
}

Result<uint32_t> StagedKernel::add_binding_set(const Device& device,
                                               const BindingOverrides& overrides) {
  using R = Result<uint32_t>;
  if (stages.empty() || !heap_) return R::err("add_binding_set on an empty StagedKernel");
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
    if (set_slots_[i].format != DXGI_FORMAT_UNKNOWN && img->format != set_slots_[i].format) {
      return R::err("binding set image `" + name + "` has a different format than the kernel requires");
    }
    if (set_slots_[i].dims != 0 &&
        (img->dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D) != (set_slots_[i].dims == 3)) {
      return R::err("binding set image `" + name + "` has a different dimension than the kernel binds");
    }
    if (std::string bad = format_problem(device, name, next[i].kind == Binding::Kind::StorageImage, *img); !bad.empty()) {
      return R::err("binding set " + bad);
    }
    next[i].image = img;
  }
  if (std::string bad = load_problem(device, next); !bad.empty()) return R::err("binding set: " + bad);
  for (const auto& [name, smp] : overrides.samplers) {
    const int i = slot_of_name(name);
    if (i < 0 || next[i].kind != Binding::Kind::Sampler) {
      return R::err("binding set names `" + name + "`, which is not a sampler of this kernel");
    }
    if (!smp) return R::err("binding set gives `" + name + "` no sampler");
    next[i].sampler = smp;
  }
  uint32_t views = 0;
  uint32_t samps = 0;
  for (const auto& b : next) {
    if (b.kind == Binding::Kind::Sampler) {
      ++samps;
    } else {
      ++views;
    }
  }
  SetTables t;
  D3D12_DESCRIPTOR_HEAP_DESC hd{};
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  hd.NumDescriptors = std::max(views, 1u);
  hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  HRESULT hr = device.inner->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&t.heap));
  if (FAILED(hr)) return R::err("CreateDescriptorHeap (binding set) failed: " + hr_hex8(hr));
  auto table = write_descriptors(device, t.heap.Get(), next);
  if (!table.ok()) return R::err(std::move(table.error));
  t.table = table.value;
  if (samps > 0) {
    D3D12_DESCRIPTOR_HEAP_DESC sd{};
    sd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    sd.NumDescriptors = samps;
    sd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device.inner->CreateDescriptorHeap(&sd, IID_PPV_ARGS(&t.sampler_heap));
    if (FAILED(hr)) return R::err("CreateDescriptorHeap (binding set sampler) failed: " + hr_hex8(hr));
    t.sampler_table = write_samplers(device, t.sampler_heap.Get(), next);
  }
  extra_sets_.push_back(std::move(t));
  return R::ok(static_cast<uint32_t>(extra_sets_.size()));
}

Status StagedKernel::bind_step(Step& step, uint32_t binding_set,
                               std::span<const std::byte> push) const {
  if (binding_set >= binding_sets()) {
    return Status::fail("binding set " + std::to_string(binding_set) + " does not exist (this kernel has " +
                        std::to_string(binding_sets()) + ")");
  }
  if (push.size() != push_bytes_) {
    if (push_bytes_ == 0) {
      return Status::fail("kernel has no push constants; got " + std::to_string(push.size()) + " bytes");
    }
    return Status::fail("push `" + push_name_ + "` takes exactly " + std::to_string(push_bytes_) +
                        " bytes (manifest stride); got " + std::to_string(push.size()));
  }
  if (binding_set == 0) {
    step.heap = heap_.Get();
    step.table = table_;
    step.sampler_heap = sampler_heap_.Get();
    step.sampler_table = sampler_table_;
  } else {
    const SetTables& t = extra_sets_[binding_set - 1];
    step.heap = t.heap.Get();
    step.table = t.table;
    step.sampler_heap = t.sampler_heap.Get();
    step.sampler_table = t.sampler_table;
  }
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

#endif
