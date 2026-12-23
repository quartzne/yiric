#ifdef _WIN32

#include "yiri/runtime_dx12.hpp"

#include "errors.hpp"
#include "features.hpp"

#include <cstdio>
#include <d3dcommon.h>
#include <algorithm>
#include <mutex>

namespace yiri::dx12 {
struct Device::PipelineCache {
  struct Entry {
    std::vector<std::byte> shader;
    std::vector<std::pair<Binding::Kind, uint32_t>> layout;
    Pipeline pipeline;
  };
  std::vector<Entry> entries;
};
namespace {
std::mutex pipeline_cache_mutex;

std::string hr_hex(HRESULT hr) { return detail::hr_text(hr); }

bool is_srv(const Binding& b) {
  return b.kind == Binding::Kind::Accel || b.kind == Binding::Kind::SampledImage;
}
bool is_uav(const Binding& b) {
  return b.kind == Binding::Kind::Storage || b.kind == Binding::Kind::StorageImage;
}
bool is_cbv(const Binding& b) { return b.kind == Binding::Kind::Uniform; }
bool is_samp(const Binding& b) { return b.kind == Binding::Kind::Sampler; }

D3D12_CPU_DESCRIPTOR_HANDLE offset_cpu(D3D12_CPU_DESCRIPTOR_HANDLE base, uint32_t index,
                                       uint32_t stride) {
  D3D12_CPU_DESCRIPTOR_HANDLE h = base;
  h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(stride);
  return h;
}

uint64_t align256(uint64_t v) { return (v + 255ull) & ~255ull; }

D3D12_RESOURCE_BARRIER transition_of(ID3D12Resource* resource, D3D12_RESOURCE_STATES from,
                                     D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = resource;
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = from;
  barrier.Transition.StateAfter = to;
  return barrier;
}

}

Result<Pipeline> Pipeline::create(const Device& device, std::span<const std::byte> dxil,
                                  const std::vector<Binding>& bindings) {
  uint32_t srv_count = 0, uav_count = 0, cbv_count = 0, samp_count = 0;
  for (const auto& b : bindings) {
    if (is_srv(b)) ++srv_count;
    if (is_uav(b)) ++uav_count;
    if (is_cbv(b)) ++cbv_count;
    if (is_samp(b)) ++samp_count;
  }
  if (srv_count + uav_count + cbv_count + samp_count == 0) {
    return Result<Pipeline>::err("kernel has no bindings");
  }
  if (std::string missing = detail::missing_support(dxil, device.shader_support, device.adapter_name); !missing.empty()) {
    return Result<Pipeline>::err(std::move(missing));
  }
  std::vector<std::pair<Binding::Kind, uint32_t>> layout;
  for (const auto& b : bindings) layout.emplace_back(b.kind, b.slot);
  std::lock_guard lock(pipeline_cache_mutex);
  if (!device.pipeline_cache_) device.pipeline_cache_ = std::make_shared<Device::PipelineCache>();
  auto& entries = device.pipeline_cache_->entries;
  for (const auto& entry : entries)
    if (entry.layout == layout && entry.shader.size() == dxil.size()
        && std::equal(entry.shader.begin(), entry.shader.end(), dxil.begin()))
      return Result<Pipeline>::ok(entry.pipeline);
  int table_index = -1;
  int sampler_index = -1;
  auto root = create_root_signature(device.inner.Get(), bindings, &table_index, &sampler_index);
  if (!root.ok()) return Result<Pipeline>::err(std::move(root.error));

  D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
  desc.pRootSignature = root.value.Get();
  desc.CS.pShaderBytecode = dxil.data();
  desc.CS.BytecodeLength = dxil.size();
  ComPtr<ID3D12PipelineState> pso;
  HRESULT hr = device.inner->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso));
  if (FAILED(hr)) return Result<Pipeline>::err("CreateComputePipelineState failed: " + hr_hex(hr));

  Pipeline out;
  out.pso = std::move(pso);
  out.root_sig = std::move(root.value);
  out.table_root_index = table_index;
  out.sampler_root_index = sampler_index;
  if (entries.size() == 32) entries.erase(entries.begin());
  entries.push_back({std::vector<std::byte>(dxil.begin(), dxil.end()), std::move(layout), out});
  return Result<Pipeline>::ok(std::move(out));
}

Result<Pipeline> Pipeline::create(const Device& device, std::span<const std::byte> dxil,
                                  const std::vector<Binding>& bindings, const RootConstants& push) {
  if (push.bytes == 0) return create(device, dxil, bindings);
  if (push.bytes % 4 != 0 || push.bytes > MAX_PUSH_BYTES) {
    return Result<Pipeline>::err("root constants of " + std::to_string(push.bytes) +
                                 " bytes are not a multiple of 4 within " +
                                 std::to_string(MAX_PUSH_BYTES));
  }
  if (std::string missing = detail::missing_support(dxil, device.shader_support, device.adapter_name); !missing.empty()) {
    return Result<Pipeline>::err(std::move(missing));
  }
  int table_index = -1;
  int sampler_index = -1;
  int push_index = -1;
  auto root = create_root_signature(device.inner.Get(), bindings, push, &table_index,
                                    &sampler_index, &push_index);
  if (!root.ok()) return Result<Pipeline>::err(std::move(root.error));

  D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
  desc.pRootSignature = root.value.Get();
  desc.CS.pShaderBytecode = dxil.data();
  desc.CS.BytecodeLength = dxil.size();
  ComPtr<ID3D12PipelineState> pso;
  HRESULT hr = device.inner->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso));
  if (FAILED(hr)) return Result<Pipeline>::err("CreateComputePipelineState failed: " + hr_hex(hr));

  Pipeline out;
  out.pso = std::move(pso);
  out.root_sig = std::move(root.value);
  out.table_root_index = table_index;
  out.sampler_root_index = sampler_index;
  out.push_root_index = push_index;
  out.push_words = push.bytes / 4;
  return Result<Pipeline>::ok(std::move(out));
}

void record_sequence(ID3D12GraphicsCommandList* cmd, const std::vector<Step>& stages) {
  std::vector<std::pair<ID3D12Resource*, D3D12_RESOURCE_STATES>> args;
  std::vector<D3D12_RESOURCE_BARRIER> before;
  for (size_t i = 0; i < stages.size(); ++i) {
    const auto& step = stages[i];
    const bool indirect = step.indirect && step.command_sig;
    before.clear();
    if (i > 0) {
      D3D12_RESOURCE_BARRIER uav{};
      uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      before.push_back(uav);
    }
    if (step.indirect) {
      ID3D12Resource* r = step.indirect->resource.Get();
      auto at = std::find_if(args.begin(), args.end(), [r](const auto& a) { return a.first == r; });
      if (at == args.end()) at = args.insert(args.end(), {r, D3D12_RESOURCE_STATE_COMMON});
      const D3D12_RESOURCE_STATES want =
          indirect ? D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      if (at->second != want) before.push_back(transition_of(r, at->second, want));
      at->second = want;
    }
    if (!before.empty()) cmd->ResourceBarrier(static_cast<UINT>(before.size()), before.data());
    ID3D12DescriptorHeap* heaps[2];
    UINT heap_count = 1;
    heaps[0] = step.heap;
    if (step.sampler_heap) {
      heaps[1] = step.sampler_heap;
      heap_count = 2;
    }
    cmd->SetDescriptorHeaps(heap_count, heaps);
    cmd->SetComputeRootSignature(step.pipeline->root_sig.Get());
    cmd->SetPipelineState(step.pipeline->pso.Get());
    if (step.pipeline->table_root_index >= 0) {
      cmd->SetComputeRootDescriptorTable(static_cast<UINT>(step.pipeline->table_root_index),
                                         step.table);
    }
    if (step.sampler_table && step.pipeline->sampler_root_index >= 0) {
      cmd->SetComputeRootDescriptorTable(static_cast<UINT>(step.pipeline->sampler_root_index),
                                         *step.sampler_table);
    }
    if (step.pipeline->push_root_index >= 0 && step.pipeline->push_words > 0) {
      cmd->SetComputeRoot32BitConstants(static_cast<UINT>(step.pipeline->push_root_index),
                                        step.pipeline->push_words, step.push.data(), 0);
    }

    if (indirect) {
      cmd->ExecuteIndirect(step.command_sig, 1, step.indirect->resource.Get(), 0, nullptr, 0);
    } else {
      cmd->Dispatch(step.groups, step.groups_y < 1 ? 1 : step.groups_y, 1);
    }
  }
  before.clear();
  for (const auto& [r, now] : args) before.push_back(transition_of(r, now, D3D12_RESOURCE_STATE_COMMON));
  if (!before.empty()) cmd->ResourceBarrier(static_cast<UINT>(before.size()), before.data());
}

Result<ComPtr<ID3D12RootSignature>> create_root_signature(ID3D12Device5* device,
                                                          const std::vector<Binding>& bindings,
                                                          int* table_index, int* sampler_index) {
  return create_root_signature(device, bindings, RootConstants{}, table_index, sampler_index,
                               nullptr);
}

Result<ComPtr<ID3D12RootSignature>> create_root_signature(ID3D12Device5* device,
                                                          const std::vector<Binding>& bindings,
                                                          const RootConstants& consts,
                                                          int* table_index, int* sampler_index,
                                                          int* push_index) {
  if (table_index) *table_index = -1;
  if (sampler_index) *sampler_index = -1;
  if (push_index) *push_index = -1;

  uint32_t srv_count = 0, uav_count = 0, samp_count = 0;
  for (const auto& b : bindings) {
    if (is_srv(b)) ++srv_count;
    if (is_uav(b)) ++uav_count;
    if (is_samp(b)) ++samp_count;
  }

  std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
  ranges.reserve(bindings.size());
  uint32_t srv_i = 0, uav_i = 0, cbv_i = 0, samp_i = 0;
  auto push = [&ranges](D3D12_DESCRIPTOR_RANGE_TYPE ty, uint32_t reg, uint32_t at) {
    D3D12_DESCRIPTOR_RANGE r{};
    r.RangeType = ty;
    r.NumDescriptors = 1;
    r.BaseShaderRegister = reg;
    r.RegisterSpace = 0;
    r.OffsetInDescriptorsFromTableStart = at;
    ranges.push_back(r);
  };
  auto reg_of = [](const Binding& b, uint32_t fallback) {
    return b.slot == ~0u ? fallback : b.slot;
  };
  for (const auto& b : bindings) {
    if (is_srv(b)) {
      push(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, reg_of(b, srv_i), srv_i);
      ++srv_i;
    }
  }
  for (const auto& b : bindings) {
    if (is_uav(b)) {
      push(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, reg_of(b, uav_i), srv_count + uav_i);
      ++uav_i;
    }
  }
  for (const auto& b : bindings) {
    if (is_cbv(b)) {
      push(D3D12_DESCRIPTOR_RANGE_TYPE_CBV, reg_of(b, cbv_i), srv_count + uav_count + cbv_i);
      ++cbv_i;
    }
  }

  std::vector<D3D12_ROOT_PARAMETER> params;
  if (!ranges.empty()) {
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.size());
    p.DescriptorTable.pDescriptorRanges = ranges.data();
    p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    if (table_index) *table_index = static_cast<int>(params.size());
    params.push_back(p);
  }

  std::vector<D3D12_DESCRIPTOR_RANGE> samp_ranges;
  if (samp_count > 0) {
    samp_ranges.reserve(samp_count);
    for (const auto& b : bindings) {
      if (!is_samp(b)) continue;
      D3D12_DESCRIPTOR_RANGE r{};
      r.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
      r.NumDescriptors = 1;
      r.BaseShaderRegister = b.slot == ~0u ? samp_i : b.slot;
      r.RegisterSpace = 0;
      r.OffsetInDescriptorsFromTableStart = samp_i;
      samp_ranges.push_back(r);
      ++samp_i;
    }
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(samp_ranges.size());
    p.DescriptorTable.pDescriptorRanges = samp_ranges.data();
    p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    if (sampler_index) *sampler_index = static_cast<int>(params.size());
    params.push_back(p);
  }

  if (consts.bytes > 0) {
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p.Constants.ShaderRegister = consts.slot;
    p.Constants.RegisterSpace = 0;
    p.Constants.Num32BitValues = consts.bytes / 4;
    p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    if (push_index) *push_index = static_cast<int>(params.size());
    params.push_back(p);
  }

  D3D12_ROOT_SIGNATURE_DESC desc{};
  desc.NumParameters = static_cast<UINT>(params.size());
  desc.pParameters = params.empty() ? nullptr : params.data();
  desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

  ComPtr<ID3DBlob> blob;
  ComPtr<ID3DBlob> error;
  HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
  if (FAILED(hr)) {
    std::string detail;
    if (error) {
      detail.assign(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize());
    }
    return Result<ComPtr<ID3D12RootSignature>>::err("D3D12SerializeRootSignature failed: " +
                                                    hr_hex(hr) + " " + detail);
  }
  if (!blob) return Result<ComPtr<ID3D12RootSignature>>::err("root signature blob is empty");

  ComPtr<ID3D12RootSignature> root;
  hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                   IID_PPV_ARGS(&root));
  if (FAILED(hr)) {
    return Result<ComPtr<ID3D12RootSignature>>::err("CreateRootSignature failed: " + hr_hex(hr));
  }
  return Result<ComPtr<ID3D12RootSignature>>::ok(std::move(root));
}

Result<D3D12_GPU_DESCRIPTOR_HANDLE> write_descriptors(const Device& device,
                                                      ID3D12DescriptorHeap* heap,
                                                      const std::vector<Binding>& bindings) {
  const UINT stride =
      device.inner->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  const D3D12_CPU_DESCRIPTOR_HANDLE cpu0 = heap->GetCPUDescriptorHandleForHeapStart();
  const D3D12_GPU_DESCRIPTOR_HANDLE gpu0 = heap->GetGPUDescriptorHandleForHeapStart();

  uint32_t srv_count = 0, uav_count = 0;
  for (const auto& b : bindings) {
    if (is_srv(b)) ++srv_count;
    if (is_uav(b)) ++uav_count;
  }

  uint32_t srv_i = 0, uav_i = 0, cbv_i = 0;
  for (const auto& b : bindings) {
    switch (b.kind) {
      case Binding::Kind::Accel: {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_UNKNOWN;
        srv.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.RaytracingAccelerationStructure.Location = b.accel;
        device.inner->CreateShaderResourceView(nullptr, &srv, offset_cpu(cpu0, srv_i, stride));
        ++srv_i;
        break;
      }
      case Binding::Kind::SampledImage: {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = b.image->format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = 1;
        if (b.image->dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D) {
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
          srv.Texture3D.MostDetailedMip = 0;
          srv.Texture3D.MipLevels = 1;
          srv.Texture3D.ResourceMinLODClamp = 0.0f;
        }
        device.inner->CreateShaderResourceView(b.image->resource.Get(), &srv,
                                               offset_cpu(cpu0, srv_i, stride));
        ++srv_i;
        break;
      }
      case Binding::Kind::Storage: {
        const uint32_t host_stride = b.buffer->stride;
        const uint32_t stride_elem = (host_stride < 4 && host_stride != 2) ? 4 : host_stride;
        const uint32_t num = static_cast<uint32_t>(b.buffer->size / stride_elem);
        ID3D12Resource* resource = b.buffer->resource.Get();
        if (resource && !(resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) {
          return Result<D3D12_GPU_DESCRIPTOR_HANDLE>::err(
              "the buffer for slot " + std::to_string(b.slot == ~0u ? uav_i : b.slot) +
              " cannot be bound as `buffer<T>`: it was created without "
              "D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS. Make it with create_buffer or "
              "upload_buffer; create_host_buffer and create_constant_buffer are for `constant<T>`");
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = DXGI_FORMAT_UNKNOWN;
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.NumElements = num;
        uav.Buffer.StructureByteStride = stride_elem;
        device.inner->CreateUnorderedAccessView(num == 0 ? nullptr : resource, nullptr, &uav,
                                                offset_cpu(cpu0, srv_count + uav_i, stride));
        ++uav_i;
        break;
      }
      case Binding::Kind::StorageImage: {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = b.image->format;
        uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        if (b.image->dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D) {
          uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
          uav.Texture3D.MipSlice = 0;
          uav.Texture3D.FirstWSlice = 0;
          uav.Texture3D.WSize = b.image->depth;
        }
        device.inner->CreateUnorderedAccessView(b.image->resource.Get(), nullptr, &uav,
                                                offset_cpu(cpu0, srv_count + uav_i, stride));
        ++uav_i;
        break;
      }
      case Binding::Kind::Uniform: {
        D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{};
        cbv.BufferLocation = b.buffer->gpu_va;
        cbv.SizeInBytes = static_cast<UINT>(align256(b.buffer->size));
        device.inner->CreateConstantBufferView(&cbv,
                                               offset_cpu(cpu0, srv_count + uav_count + cbv_i, stride));
        ++cbv_i;
        break;
      }
      case Binding::Kind::Sampler:
        break;
    }
  }
  (void)srv_i;
  (void)uav_i;
  (void)cbv_i;
  return Result<D3D12_GPU_DESCRIPTOR_HANDLE>::ok(gpu0);
}

D3D12_GPU_DESCRIPTOR_HANDLE write_samplers(const Device& device, ID3D12DescriptorHeap* heap,
                                           const std::vector<Binding>& bindings) {
  const UINT stride =
      device.inner->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
  const D3D12_CPU_DESCRIPTOR_HANDLE cpu0 = heap->GetCPUDescriptorHandleForHeapStart();
  const D3D12_GPU_DESCRIPTOR_HANDLE gpu0 = heap->GetGPUDescriptorHandleForHeapStart();
  uint32_t i = 0;
  for (const auto& b : bindings) {
    if (b.kind == Binding::Kind::Sampler) {
      device.inner->CreateSampler(&b.sampler->desc, offset_cpu(cpu0, i, stride));
      ++i;
    }
  }
  return gpu0;
}

Result<ComPtr<ID3D12CommandSignature>> create_dispatch_signature(const Device& device) {
  D3D12_INDIRECT_ARGUMENT_DESC arg{};
  arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
  D3D12_COMMAND_SIGNATURE_DESC desc{};
  desc.ByteStride = 12;
  desc.NumArgumentDescs = 1;
  desc.pArgumentDescs = &arg;
  ComPtr<ID3D12CommandSignature> sig;
  HRESULT hr = device.inner->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&sig));
  if (FAILED(hr)) {
    return Result<ComPtr<ID3D12CommandSignature>>::err("CreateCommandSignature failed: " +
                                                       hr_hex(hr));
  }
  if (!sig) return Result<ComPtr<ID3D12CommandSignature>>::err("CreateCommandSignature returned null");
  return Result<ComPtr<ID3D12CommandSignature>>::ok(std::move(sig));
}

}

#endif
