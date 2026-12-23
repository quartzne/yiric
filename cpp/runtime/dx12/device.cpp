#ifdef _WIN32

#include "yiri/runtime_dx12.hpp"

#include "errors.hpp"
#include "features.hpp"

#include <cstdio>
#include <cstring>

namespace yiri::dx12 {
namespace {

std::string hr_hex(HRESULT hr) { return detail::hr_text(hr); }

std::string wide_to_utf8(const wchar_t* w) {
  if (!w || !w[0]) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return {};
  std::string s(static_cast<size_t>(n - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

std::optional<std::string> adapter_name_from_device(ID3D12Device5* device) {
  const LUID luid = device->GetAdapterLuid();
  ComPtr<IDXGIFactory4> factory;
  if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) return std::nullopt;
  ComPtr<IDXGIAdapter1> adapter;
  if (FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)))) return std::nullopt;
  DXGI_ADAPTER_DESC1 desc{};
  if (FAILED(adapter->GetDesc1(&desc))) return std::nullopt;
  return wide_to_utf8(desc.Description);
}

uint64_t align256(uint64_t v) { return (v + 255ull) & ~255ull; }

ShaderSupport query_shader_support(ID3D12Device5* device, D3D12_RAYTRACING_TIER raytracing) {
  ShaderSupport s;
  s.shader_model = 0x51;
  for (uint32_t model = 0x69; model >= 0x60; --model) {
    D3D12_FEATURE_DATA_SHADER_MODEL sm{static_cast<D3D_SHADER_MODEL>(model)};
    if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm)))) {
      s.shader_model = static_cast<uint32_t>(sm.HighestShaderModel);
      break;
    }
  }
  D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
  D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1{};
  D3D12_FEATURE_DATA_D3D12_OPTIONS4 options4{};
  s.typed_uav_load = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))) &&
                     options.TypedUAVLoadAdditionalFormats;
  s.wave_ops = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof(options1))) &&
               options1.WaveOps;
  s.native_16bit = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &options4, sizeof(options4))) &&
                   options4.Native16BitShaderOpsSupported;
  s.raytracing_1_1 = raytracing >= D3D12_RAYTRACING_TIER_1_1;
  return s;
}

D3D12_HEAP_PROPERTIES default_heap() {
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
  heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
  return heap;
}

D3D12_RESOURCE_DESC buffer_desc(uint64_t size, D3D12_RESOURCE_FLAGS flags) {
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  desc.Width = size;
  desc.Height = 1;
  desc.DepthOrArraySize = 1;
  desc.MipLevels = 1;
  desc.Format = DXGI_FORMAT_UNKNOWN;
  desc.SampleDesc.Count = 1;
  desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  desc.Flags = flags;
  return desc;
}

}

Result<Device> Device::wrap(ComPtr<ID3D12Device5> inner, bool owns) {
  D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
  HRESULT hr = inner->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5));
  if (FAILED(hr)) return Result<Device>::err("CheckFeatureSupport failed: " + hr_hex(hr));

  const char* tier = "not supported";
  if (options5.RaytracingTier == D3D12_RAYTRACING_TIER_1_1) tier = "1.1 (inline ray query)";
  else if (options5.RaytracingTier == D3D12_RAYTRACING_TIER_1_0) tier = "1.0 (no inline ray query)";
  if (options5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) {
    return Result<Device>::err(adapter_name_from_device(inner.Get()).value_or("the device") + ": raytracing tier " +
                               tier + "; ray queries need tier 1.1");
  }

  Device d;
  d.inner = std::move(inner);
  d.owns_ = owns;
  d.raytracing_tier = tier;
  d.adapter_name = adapter_name_from_device(d.inner.Get()).value_or("external");
  d.shader_support = query_shader_support(d.inner.Get(), options5.RaytracingTier);
  return Result<Device>::ok(std::move(d));
}

Result<Device> Device::from_external(ID3D12Device5* inner) {
  if (!inner) return Result<Device>::err("from_external received a null ID3D12Device5");
  ComPtr<ID3D12Device5> ptr(inner);
  return wrap(std::move(ptr), false);
}

Result<Device> Device::create() {
  if (debug_layer_requested()) {
    const Status dbg = enable_debug_layer();
    if (!dbg.ok()) return Result<Device>::err(dbg.error);
  }
  ComPtr<IDXGIFactory4> factory;
  HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
  if (FAILED(hr)) return Result<Device>::err("CreateDXGIFactory2 failed: " + hr_hex(hr));

  ComPtr<ID3D12Device5> device;
  ComPtr<ID3D12Device5> first;
  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(index, &adapter))) break;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter->GetDesc1(&desc))) continue;
    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
    ComPtr<ID3D12Device5> d;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&d)))) continue;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
    if (SUCCEEDED(d->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5,
                                         sizeof(options5))) &&
        options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1) {
      device = std::move(d);
      break;
    }
    if (!first) first = std::move(d);
  }
  if (!device) device = std::move(first);
  if (!device) return Result<Device>::err("no D3D12 device with feature level 12_1");
  return wrap(std::move(device), true);
}

Result<Buffer> Device::create_buffer(uint64_t size, uint32_t stride) const {
  const uint64_t bytes = align256(size < 256 ? 256 : size);
  const uint32_t elem = stride < 1 ? 1 : stride;
  const auto heap = default_heap();
  const auto desc = buffer_desc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  ComPtr<ID3D12Resource> resource;
  HRESULT hr = inner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                              D3D12_RESOURCE_STATE_COMMON, nullptr,
                                              IID_PPV_ARGS(&resource));
  if (FAILED(hr)) return Result<Buffer>::err("cannot make a buffer of " + std::to_string(size) + " bytes: " + hr_hex(hr));
  Buffer out;
  out.resource = std::move(resource);
  out.size = size;
  out.gpu_va = out.resource->GetGPUVirtualAddress();
  out.stride = elem;
  return Result<Buffer>::ok(std::move(out));
}

Result<Buffer> Device::create_constant_buffer(uint64_t size) const {
  uint64_t bytes = size < 256 ? 256 : size;
  bytes = align256(bytes);
  const auto heap = default_heap();
  const auto desc = buffer_desc(bytes, D3D12_RESOURCE_FLAG_NONE);
  ComPtr<ID3D12Resource> resource;
  HRESULT hr = inner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                              D3D12_RESOURCE_STATE_COMMON, nullptr,
                                              IID_PPV_ARGS(&resource));
  if (FAILED(hr)) return Result<Buffer>::err("CreateCommittedResource (cbv) failed: " + hr_hex(hr));
  Buffer out;
  out.resource = std::move(resource);
  out.size = bytes;
  out.gpu_va = out.resource->GetGPUVirtualAddress();
  out.stride = 16;
  return Result<Buffer>::ok(std::move(out));
}

Result<Image> Device::create_texture_2d(uint32_t width, uint32_t height, DXGI_FORMAT format,
                                        bool uav) const {
  if (!detail::format_binds(inner.Get(), format, uav)) {
    return Result<Image>::err(adapter_name + " has no textures of the format " + detail::format_name(format) + " for " +
                              (uav ? "`rwtexture2d`" : "`texture2d`") + "; use another format");
  }
  const auto heap = default_heap();
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = width;
  desc.Height = height;
  desc.DepthOrArraySize = 1;
  desc.MipLevels = 1;
  desc.Format = format;
  desc.SampleDesc.Count = 1;
  desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  desc.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
  const D3D12_RESOURCE_STATES state =
      uav ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  ComPtr<ID3D12Resource> resource;
  HRESULT hr = inner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                              IID_PPV_ARGS(&resource));
  if (FAILED(hr)) return Result<Image>::err("CreateCommittedResource (texture) failed: " + hr_hex(hr));
  Image out;
  out.resource = std::move(resource);
  out.width = width;
  out.height = height;
  out.format = format;
  out.uav = uav;
  return Result<Image>::ok(std::move(out));
}

Sampler Device::create_sampler() const {
  Sampler s;
  s.desc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
  s.desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  s.desc.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  s.desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  s.desc.MipLODBias = 0.0f;
  s.desc.MaxAnisotropy = 1;
  s.desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
  s.desc.MinLOD = 0.0f;
  s.desc.MaxLOD = 0.0f;
  return s;
}

Result<Image> Device::create_dummy_texture(bool uav) const {
  return create_texture_2d(8, 8, DXGI_FORMAT_R32G32B32A32_FLOAT, uav);
}

Result<Image> Device::create_texture_3d(uint32_t width, uint32_t height, uint32_t depth,
                                        DXGI_FORMAT format, bool uav) const {
  if (width == 0 || height == 0 || depth == 0 ||
      width > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION ||
      height > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION ||
      depth > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION) {
    return Result<Image>::err("refusing a " + std::to_string(width) + "x" + std::to_string(height) +
                              "x" + std::to_string(depth) + " 3D texture; D3D12 allows 1.." +
                              std::to_string(D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION) + " per side");
  }
  if (!detail::format_binds(inner.Get(), format, uav)) {
    return Result<Image>::err(adapter_name + " has no textures of the format " + detail::format_name(format) + " for " +
                              (uav ? "`rwtexture3d`" : "`texture3d`") + "; use another format");
  }
  const auto heap = default_heap();
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
  desc.Width = width;
  desc.Height = height;
  desc.DepthOrArraySize = static_cast<UINT16>(depth);
  desc.MipLevels = 1;
  desc.Format = format;
  desc.SampleDesc.Count = 1;
  desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  desc.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
  const D3D12_RESOURCE_STATES state =
      uav ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  ComPtr<ID3D12Resource> resource;
  HRESULT hr = inner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                              IID_PPV_ARGS(&resource));
  if (FAILED(hr)) return Result<Image>::err("CreateCommittedResource (3D texture) failed: " + hr_hex(hr));
  Image out;
  out.resource = std::move(resource);
  out.width = width;
  out.height = height;
  out.format = format;
  out.uav = uav;
  out.depth = depth;
  out.dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
  return Result<Image>::ok(std::move(out));
}

Status Device::record_dry_run(const std::vector<Step>& steps) const {
  ComPtr<ID3D12CommandAllocator> alloc;
  HRESULT hr = inner->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
  if (FAILED(hr)) return Status::fail("CreateCommandAllocator failed: " + hr_hex(hr));
  ComPtr<ID3D12GraphicsCommandList> list;
  hr = inner->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr,
                                IID_PPV_ARGS(&list));
  if (FAILED(hr)) return Status::fail("CreateCommandList failed: " + hr_hex(hr));
  record_sequence(list.Get(), steps);
  hr = list->Close();
  if (FAILED(hr)) return Status::fail("Close command list failed: " + hr_hex(hr));
  return Status::success();
}

}

#endif
