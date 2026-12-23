#include "yiri/runtime_dx12.hpp"

#include "errors.hpp"

#include <chrono>
#include <cstring>

namespace yiri::dx12 {
namespace {

using detail::hr_text;

D3D12_HEAP_PROPERTIES heap_of(D3D12_HEAP_TYPE type) {
  D3D12_HEAP_PROPERTIES h{};
  h.Type = type;
  h.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
  h.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
  h.CreationNodeMask = 1;
  h.VisibleNodeMask = 1;
  return h;
}

D3D12_RESOURCE_DESC linear_desc(uint64_t bytes, D3D12_RESOURCE_FLAGS flags) {
  D3D12_RESOURCE_DESC d{};
  d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  d.Width = bytes < 256 ? 256 : bytes;
  d.Height = 1;
  d.DepthOrArraySize = 1;
  d.MipLevels = 1;
  d.Format = DXGI_FORMAT_UNKNOWN;
  d.SampleDesc.Count = 1;
  d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  d.Flags = flags;
  return d;
}

Result<ComPtr<ID3D12Resource>> make_upload(ID3D12Device5* dev, const void* data, size_t bytes) {
  const auto heap = heap_of(D3D12_HEAP_TYPE_UPLOAD);
  const auto desc = linear_desc(bytes, D3D12_RESOURCE_FLAG_NONE);
  ComPtr<ID3D12Resource> res;
  HRESULT hr = dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                            IID_PPV_ARGS(&res));
  if (FAILED(hr)) {
    return Result<ComPtr<ID3D12Resource>>::err("upload heap failed: " + hr_text(hr));
  }
  if (data != nullptr && bytes > 0) {
    void* p = nullptr;
    D3D12_RANGE none{0, 0};
    hr = res->Map(0, &none, &p);
    if (FAILED(hr)) return Result<ComPtr<ID3D12Resource>>::err("Map failed: " + hr_text(hr));
    std::memcpy(p, data, bytes);
    res->Unmap(0, nullptr);
  }
  return Result<ComPtr<ID3D12Resource>>::ok(std::move(res));
}

Result<ComPtr<ID3D12Resource>> make_accel_buffer(ID3D12Device5* dev, uint64_t bytes) {
  const auto heap = heap_of(D3D12_HEAP_TYPE_DEFAULT);
  const auto desc = linear_desc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  ComPtr<ID3D12Resource> res;
  const HRESULT hr = dev->CreateCommittedResource(
      &heap, D3D12_HEAP_FLAG_NONE, &desc,
      D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, nullptr, IID_PPV_ARGS(&res));
  if (FAILED(hr)) {
    return Result<ComPtr<ID3D12Resource>>::err("accel buffer failed: " + hr_text(hr));
  }
  return Result<ComPtr<ID3D12Resource>>::ok(std::move(res));
}

Result<ComPtr<ID3D12Resource>> make_scratch(ID3D12Device5* dev, uint64_t bytes) {
  const auto heap = heap_of(D3D12_HEAP_TYPE_DEFAULT);
  const auto desc = linear_desc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  ComPtr<ID3D12Resource> res;
  const HRESULT hr =
      dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                   D3D12_RESOURCE_STATE_COMMON, nullptr,
                                   IID_PPV_ARGS(&res));
  if (FAILED(hr)) return Result<ComPtr<ID3D12Resource>>::err("scratch failed: " + hr_text(hr));
  return Result<ComPtr<ID3D12Resource>>::ok(std::move(res));
}

void uav_barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
  b.UAV.pResource = res;
  cmd->ResourceBarrier(1, &b);
}

void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res, D3D12_RESOURCE_STATES from,
                D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = res;
  b.Transition.StateBefore = from;
  b.Transition.StateAfter = to;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  cmd->ResourceBarrier(1, &b);
}

std::optional<std::string> device_removed(const Device& device, ID3D12Fence* fence) {
  const HRESULT reason = device.inner->GetDeviceRemovedReason();
  if (FAILED(reason)) return "device removed: " + hr_text(reason);
  if (fence->GetCompletedValue() == UINT64_MAX) {
    return std::string("device removed: the fence reads UINT64_MAX");
  }
  return std::nullopt;
}

Status fail_after_execute(const Device& device, ID3D12CommandQueue* queue, ID3D12Fence* fence,
                          uint64_t value, bool signalled, const std::string& error) {
  for (int attempt = 0; !signalled; ++attempt) {
    if (auto removed = device_removed(device, fence)) return Status::fail(error + "; " + *removed);
    if (attempt == 100) {
      return Status::fail(error + "; the list was submitted but could not be fenced, so the GPU "
                                  "may still be using its resources");
    }
    Sleep(10);
    signalled = SUCCEEDED(queue->Signal(fence, value));
  }
  while (fence->GetCompletedValue() < value && !device_removed(device, fence)) Sleep(1);
  if (auto removed = device_removed(device, fence)) return Status::fail(error + "; " + *removed);
  return Status::fail(error);
}

Status guard_steps(const std::vector<Step>& steps) {
  constexpr uint32_t limit = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
  for (size_t i = 0; i < steps.size(); ++i) {
    const Step& s = steps[i];
    if (!s.pipeline) return Status::fail("step " + std::to_string(i) + " has no pipeline");
    if (s.indirect && s.command_sig) continue;
    const uint32_t groups_y = s.groups_y < 1 ? 1 : s.groups_y;
    if (s.groups > limit || groups_y > limit) {
      return Status::fail("step " + std::to_string(i) + ": refusing to dispatch " +
                          std::to_string(s.groups) + "x" + std::to_string(groups_y) +
                          " groups; D3D12 allows " + std::to_string(limit) + " per dimension");
    }
  }
  return Status::success();
}

}

Queue::~Queue() {
  if (event_ != nullptr) CloseHandle(static_cast<HANDLE>(event_));
}

Result<Queue> Queue::create(const Device& device) {
  Queue q;
  D3D12_COMMAND_QUEUE_DESC qd{};
  qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
  HRESULT hr = device.inner->CreateCommandQueue(&qd, IID_PPV_ARGS(&q.queue_));
  if (FAILED(hr)) return Result<Queue>::err("CreateCommandQueue failed: " + hr_text(hr));
  hr = device.inner->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&q.fence_));
  if (FAILED(hr)) return Result<Queue>::err("CreateFence failed: " + hr_text(hr));
  q.event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (q.event_ == nullptr) return Result<Queue>::err("CreateEvent failed");
  return Result<Queue>::ok(std::move(q));
}

Status Queue::submit(const Device& device,
                     const std::function<void(ID3D12GraphicsCommandList*)>& record) {
  ComPtr<ID3D12CommandAllocator> alloc;
  HRESULT hr = device.inner->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                    IID_PPV_ARGS(&alloc));
  if (FAILED(hr)) return Status::fail("CreateCommandAllocator failed: " + hr_text(hr));
  ComPtr<ID3D12GraphicsCommandList4> list;
  hr = device.inner->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr,
                                       IID_PPV_ARGS(&list));
  if (FAILED(hr)) return Status::fail("CreateCommandList failed: " + hr_text(hr));

  record(list.Get());

  hr = list->Close();
  if (FAILED(hr)) return Status::fail("Close failed: " + hr_text(hr));
  ID3D12CommandList* lists[] = {list.Get()};
  queue_->ExecuteCommandLists(1, lists);

  ++value_;
  hr = queue_->Signal(fence_.Get(), value_);
  if (FAILED(hr)) {
    return fail_after_execute(device, queue_.Get(), fence_.Get(), value_, false,
                              "Signal failed: " + hr_text(hr));
  }
  if (fence_->GetCompletedValue() < value_) {
    hr = fence_->SetEventOnCompletion(value_, static_cast<HANDLE>(event_));
    if (FAILED(hr)) {
      return fail_after_execute(device, queue_.Get(), fence_.Get(), value_, true,
                                "SetEventOnCompletion failed: " + hr_text(hr));
    }
    WaitForSingleObject(static_cast<HANDLE>(event_), INFINITE);
  }
  if (auto removed = device_removed(device, fence_.Get())) return Status::fail(*removed);
  return Status::success();
}

Result<double> Queue::run_sequence(const Device& device, const std::vector<Step>& steps) {
  if (const Status g = guard_steps(steps); !g.ok()) return Result<double>::err(g.error);
  const auto t0 = std::chrono::steady_clock::now();
  const Status s = submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    record_sequence(cmd, steps);
  });
  if (!s.ok()) return Result<double>::err(s.error);
  const auto t1 = std::chrono::steady_clock::now();
  return Result<double>::ok(std::chrono::duration<double, std::milli>(t1 - t0).count());
}

namespace {
Result<std::vector<double>> timed_frame(const Device& device, Queue& queue,
                                        const std::vector<Step>& steps, bool per_step) {
  using R = Result<std::vector<double>>;
  if (steps.empty()) return R::ok({});
  if (const Status g = guard_steps(steps); !g.ok()) return R::err(g.error);
  const UINT queries = per_step ? static_cast<UINT>(steps.size()) + 1 : 2;

  D3D12_QUERY_HEAP_DESC qd{};
  qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
  qd.Count = queries;
  ComPtr<ID3D12QueryHeap> heap;
  HRESULT hr = device.inner->CreateQueryHeap(&qd, IID_PPV_ARGS(&heap));
  if (FAILED(hr)) return R::err("CreateQueryHeap failed: " + hr_text(hr));

  const uint64_t bytes = static_cast<uint64_t>(queries) * sizeof(uint64_t);
  const auto rb_heap = heap_of(D3D12_HEAP_TYPE_READBACK);
  const auto rb_desc = linear_desc(bytes, D3D12_RESOURCE_FLAG_NONE);
  ComPtr<ID3D12Resource> readback;
  hr = device.inner->CreateCommittedResource(&rb_heap, D3D12_HEAP_FLAG_NONE, &rb_desc,
                                             D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&readback));
  if (FAILED(hr)) return R::err("timestamp readback failed: " + hr_text(hr));

  UINT64 freq = 0;
  hr = queue.raw()->GetTimestampFrequency(&freq);
  if (FAILED(hr) || freq == 0) return R::err("GetTimestampFrequency failed: " + hr_text(hr));

  ID3D12QueryHeap* qh = heap.Get();
  ID3D12Resource* rb = readback.Get();
  const Status s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    cmd->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0);
    if (per_step) {
      for (size_t i = 0; i < steps.size(); ++i) {
        record_sequence(cmd, std::vector<Step>{steps[i]});
        if (i + 1 < steps.size()) {
          D3D12_RESOURCE_BARRIER b{};
          b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
          cmd->ResourceBarrier(1, &b);
        }
        cmd->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(i) + 1);
      }
    } else {
      record_sequence(cmd, steps);
      cmd->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 1);
    }
    cmd->ResolveQueryData(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0, queries, rb, 0);
  });
  if (!s.ok()) return R::err(s.error);

  std::vector<uint64_t> ticks(queries, 0);
  void* p = nullptr;
  D3D12_RANGE all{0, static_cast<SIZE_T>(bytes)};
  hr = rb->Map(0, &all, &p);
  if (FAILED(hr)) return R::err("timestamp Map failed: " + hr_text(hr));
  std::memcpy(ticks.data(), p, static_cast<size_t>(bytes));
  D3D12_RANGE none{0, 0};
  rb->Unmap(0, &none);

  std::vector<double> out;
  out.reserve(queries - 1);
  for (UINT i = 0; i + 1 < queries; ++i) {
    const uint64_t d = ticks[i + 1] > ticks[i] ? ticks[i + 1] - ticks[i] : 0;
    out.push_back(static_cast<double>(d) * 1000.0 / static_cast<double>(freq));
  }
  return R::ok(std::move(out));
}

}

Result<double> Queue::run_sequence_gpu(const Device& device, const std::vector<Step>& steps) {
  auto r = timed_frame(device, *this, steps, false);
  if (!r.ok()) return Result<double>::err(std::move(r.error));
  return Result<double>::ok(r.value.empty() ? 0.0 : r.value.front());
}

Result<std::vector<double>> Queue::run_sequence_timed(const Device& device,
                                                      const std::vector<Step>& steps) {
  return timed_frame(device, *this, steps, true);
}

Result<Buffer> upload_buffer(const Device& device, Queue& queue, const void* data, size_t bytes,
                             uint32_t stride) {
  auto dst = device.create_buffer(bytes, stride);
  if (!dst.ok() || bytes == 0) return dst;
  auto staging = make_upload(device.inner.Get(), data, bytes);
  if (!staging.ok()) return Result<Buffer>::err(staging.error);

  ID3D12Resource* target = dst.value.resource.Get();
  ID3D12Resource* src = staging.value.Get();
  const Status s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    transition(cmd, target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->CopyBufferRegion(target, 0, src, 0, bytes);
    transition(cmd, target, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
  });
  if (!s.ok()) return Result<Buffer>::err(s.error);
  return dst;
}

Result<Buffer> create_host_buffer(const Device& device, uint64_t bytes, uint32_t stride) {
  const uint64_t width = ((bytes < 256 ? 256 : bytes) + 255) & ~static_cast<uint64_t>(255);
  auto res = make_upload(device.inner.Get(), nullptr, static_cast<size_t>(width));
  if (!res.ok()) return Result<Buffer>::err(res.error);
  Buffer out;
  out.resource = std::move(res.value);
  out.size = bytes;
  out.gpu_va = out.resource->GetGPUVirtualAddress();
  out.stride = stride < 1 ? 1 : stride;
  return Result<Buffer>::ok(std::move(out));
}

Result<std::vector<uint8_t>> read_buffer(const Device& device, Queue& queue, const Buffer& buf,
                                         size_t bytes) {
  if (!buf.resource) {
    return Result<std::vector<uint8_t>>::err("reading a buffer that does not exist");
  }
  const uint64_t width = buf.resource->GetDesc().Width;
  if (bytes > width) {
    return Result<std::vector<uint8_t>>::err(
        "refusing to read " + std::to_string(bytes) + " bytes from a buffer whose allocation is " +
        std::to_string(width) + " bytes.\n  The copy would read past the allocation.");
  }
  if (bytes == 0) return Result<std::vector<uint8_t>>::ok({});
  const auto heap = heap_of(D3D12_HEAP_TYPE_READBACK);
  const auto desc = linear_desc(bytes, D3D12_RESOURCE_FLAG_NONE);
  ComPtr<ID3D12Resource> dst;
  HRESULT hr = device.inner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                     IID_PPV_ARGS(&dst));
  if (FAILED(hr)) {
    return Result<std::vector<uint8_t>>::err("readback heap failed: " + hr_text(hr));
  }

  ID3D12Resource* src = buf.resource.Get();
  ID3D12Resource* target = dst.Get();
  const Status s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    transition(cmd, src, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cmd->CopyBufferRegion(target, 0, src, 0, bytes);
    transition(cmd, src, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
  });
  if (!s.ok()) return Result<std::vector<uint8_t>>::err(s.error);

  std::vector<uint8_t> out(bytes);
  void* p = nullptr;
  D3D12_RANGE all{0, bytes};
  hr = dst->Map(0, &all, &p);
  if (FAILED(hr)) return Result<std::vector<uint8_t>>::err("readback Map failed: " + hr_text(hr));
  std::memcpy(out.data(), p, bytes);
  D3D12_RANGE none{0, 0};
  dst->Unmap(0, &none);
  return Result<std::vector<uint8_t>>::ok(std::move(out));
}

Result<std::vector<uint8_t>> read_texture(const Device& device, Queue& queue, const Image& img) {
  const D3D12_RESOURCE_DESC desc = img.resource->GetDesc();
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
  UINT rows = 0;
  UINT64 row_bytes = 0;
  UINT64 total = 0;
  device.inner->GetCopyableFootprints(&desc, 0, 1, 0, &fp, &rows, &row_bytes, &total);
  if (total == 0 || rows == 0) {
    return Result<std::vector<uint8_t>>::err("GetCopyableFootprints returned nothing");
  }

  const auto heap = heap_of(D3D12_HEAP_TYPE_READBACK);
  const auto bdesc = linear_desc(total, D3D12_RESOURCE_FLAG_NONE);
  ComPtr<ID3D12Resource> dst;
  HRESULT hr = device.inner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bdesc,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                     IID_PPV_ARGS(&dst));
  if (FAILED(hr)) {
    return Result<std::vector<uint8_t>>::err("texture readback heap failed: " + hr_text(hr));
  }

  const D3D12_RESOURCE_STATES rest = img.uav ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                                             : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  ID3D12Resource* src = img.resource.Get();
  ID3D12Resource* target = dst.Get();
  const Status s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    transition(cmd, src, rest, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION d{};
    d.pResource = target;
    d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    d.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION sl{};
    sl.pResource = src;
    sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sl.SubresourceIndex = 0;
    cmd->CopyTextureRegion(&d, 0, 0, 0, &sl, nullptr);
    transition(cmd, src, D3D12_RESOURCE_STATE_COPY_SOURCE, rest);
  });
  if (!s.ok()) return Result<std::vector<uint8_t>>::err(s.error);

  void* p = nullptr;
  D3D12_RANGE all{0, static_cast<SIZE_T>(total)};
  hr = dst->Map(0, &all, &p);
  if (FAILED(hr)) {
    return Result<std::vector<uint8_t>>::err("texture readback Map failed: " + hr_text(hr));
  }
  const UINT depth = fp.Footprint.Depth < 1 ? 1 : fp.Footprint.Depth;
  const size_t slice_pitch = static_cast<size_t>(fp.Footprint.RowPitch) * rows;
  std::vector<uint8_t> out(static_cast<size_t>(row_bytes) * rows * depth);
  const auto* base = static_cast<const uint8_t*>(p) + fp.Offset;
  for (UINT z = 0; z < depth; ++z) {
    for (UINT y = 0; y < rows; ++y) {
      std::memcpy(out.data() + (static_cast<size_t>(z) * rows + y) * row_bytes,
                  base + static_cast<size_t>(z) * slice_pitch +
                      static_cast<size_t>(y) * fp.Footprint.RowPitch,
                  static_cast<size_t>(row_bytes));
    }
  }
  D3D12_RANGE none{0, 0};
  dst->Unmap(0, &none);
  return Result<std::vector<uint8_t>>::ok(std::move(out));
}

Status copy_buffer(const Device& device, Queue& queue, const Buffer& src, const Buffer& dst,
                   uint64_t bytes) {
  if (!src.resource || !dst.resource) {
    return Status::fail("copying between buffers that do not exist");
  }
  const uint64_t src_width = src.resource->GetDesc().Width;
  const uint64_t dst_width = dst.resource->GetDesc().Width;
  if (bytes > src_width || bytes > dst_width) {
    return Status::fail("refusing to copy " + std::to_string(bytes) +
                        " bytes from a buffer whose allocation is " + std::to_string(src_width) +
                        " bytes into one of " + std::to_string(dst_width) +
                        " bytes.\n  The copy would run past an allocation.");
  }
  ID3D12Resource* s = src.resource.Get();
  ID3D12Resource* d = dst.resource.Get();
  return queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    transition(cmd, s, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(cmd, d, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->CopyBufferRegion(d, 0, s, 0, bytes);
    transition(cmd, d, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    transition(cmd, s, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
  });
}

Status zero_buffers(const Device& device, Queue& queue, const std::vector<const Buffer*>& bufs) {
  if (bufs.empty()) return Status::success();
  uint64_t widest = 0;
  for (const Buffer* b : bufs) {
    if (b && b->size > widest) widest = b->size;
  }
  if (widest == 0) return Status::success();
  const std::vector<uint8_t> blank(static_cast<size_t>(widest), 0);
  auto zeros = make_upload(device.inner.Get(), blank.data(), blank.size());
  if (!zeros.ok()) return Status::fail(zeros.error);
  ID3D12Resource* z = zeros.value.Get();
  return queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    for (const Buffer* b : bufs) {
      if (!b || b->size == 0) continue;
      ID3D12Resource* d = b->resource.Get();
      transition(cmd, d, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
      cmd->CopyBufferRegion(d, 0, z, 0, b->size);
      transition(cmd, d, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    }
  });
}

Result<Accel> Accel::build(const Device& device, Queue& queue,
                           const std::vector<std::array<float, 3>>& verts,
                           const std::vector<uint32_t>& idx) {
  Accel out;
  auto vb = upload_buffer(device, queue, verts.data(), verts.size() * sizeof(verts[0]), 12);
  if (!vb.ok()) return Result<Accel>::err("vertex upload: " + vb.error);
  auto ib = upload_buffer(device, queue, idx.data(), idx.size() * sizeof(idx[0]), 4);
  if (!ib.ok()) return Result<Accel>::err("index upload: " + ib.error);
  out.vertices = std::move(vb.value);
  out.indices = std::move(ib.value);

  D3D12_RAYTRACING_GEOMETRY_DESC geo{};
  geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
  geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
  geo.Triangles.VertexBuffer.StartAddress = out.vertices.gpu_va;
  geo.Triangles.VertexBuffer.StrideInBytes = 12;
  geo.Triangles.VertexCount = static_cast<UINT>(verts.size());
  geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
  geo.Triangles.IndexBuffer = out.indices.gpu_va;
  geo.Triangles.IndexCount = static_cast<UINT>(idx.size());
  geo.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;

  D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bl{};
  bl.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
  bl.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
  bl.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
  bl.NumDescs = 1;
  bl.pGeometryDescs = &geo;

  D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bl_info{};
  device.inner->GetRaytracingAccelerationStructurePrebuildInfo(&bl, &bl_info);
  if (bl_info.ResultDataMaxSizeInBytes == 0) {
    return Result<Accel>::err("BLAS prebuild returned zero size");
  }

  auto blas = make_accel_buffer(device.inner.Get(), bl_info.ResultDataMaxSizeInBytes);
  if (!blas.ok()) return Result<Accel>::err(blas.error);
  auto bl_scratch = make_scratch(device.inner.Get(), bl_info.ScratchDataSizeInBytes);
  if (!bl_scratch.ok()) return Result<Accel>::err(bl_scratch.error);
  out.blas = std::move(blas.value);

  D3D12_RAYTRACING_INSTANCE_DESC inst{};
  inst.Transform[0][0] = 1.0f;
  inst.Transform[1][1] = 1.0f;
  inst.Transform[2][2] = 1.0f;
  inst.InstanceMask = 0xFF;
  inst.AccelerationStructure = out.blas->GetGPUVirtualAddress();
  auto inst_buf = make_upload(device.inner.Get(), &inst, sizeof(inst));
  if (!inst_buf.ok()) return Result<Accel>::err(inst_buf.error);

  D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tl{};
  tl.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
  tl.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
  tl.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
  tl.NumDescs = 1;
  tl.InstanceDescs = inst_buf.value->GetGPUVirtualAddress();

  D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tl_info{};
  device.inner->GetRaytracingAccelerationStructurePrebuildInfo(&tl, &tl_info);
  auto tlas = make_accel_buffer(device.inner.Get(), tl_info.ResultDataMaxSizeInBytes);
  if (!tlas.ok()) return Result<Accel>::err(tlas.error);
  auto tl_scratch = make_scratch(device.inner.Get(), tl_info.ScratchDataSizeInBytes);
  if (!tl_scratch.ok()) return Result<Accel>::err(tl_scratch.error);
  out.tlas = std::move(tlas.value);

  ID3D12Resource* blas_res = out.blas.Get();
  ID3D12Resource* tlas_res = out.tlas.Get();
  const uint64_t bl_scratch_va = bl_scratch.value->GetGPUVirtualAddress();
  const uint64_t tl_scratch_va = tl_scratch.value->GetGPUVirtualAddress();
  ID3D12Resource* bl_scratch_res = bl_scratch.value.Get();
  ID3D12Resource* tl_scratch_res = tl_scratch.value.Get();
  ID3D12Resource* vb_res = out.vertices.resource.Get();
  ID3D12Resource* ib_res = out.indices.resource.Get();
  const Status s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    ComPtr<ID3D12GraphicsCommandList4> rt;
    if (FAILED(cmd->QueryInterface(IID_PPV_ARGS(&rt)))) return;
    transition(cmd, bl_scratch_res, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    transition(cmd, tl_scratch_res, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    transition(cmd, vb_res, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(cmd, ib_res, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd{};
    bd.Inputs = bl;
    bd.DestAccelerationStructureData = blas_res->GetGPUVirtualAddress();
    bd.ScratchAccelerationStructureData = bl_scratch_va;
    rt->BuildRaytracingAccelerationStructure(&bd, 0, nullptr);
    uav_barrier(cmd, blas_res);

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC td{};
    td.Inputs = tl;
    td.DestAccelerationStructureData = tlas_res->GetGPUVirtualAddress();
    td.ScratchAccelerationStructureData = tl_scratch_va;
    rt->BuildRaytracingAccelerationStructure(&td, 0, nullptr);
    uav_barrier(cmd, tlas_res);
    transition(cmd, ib_res, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    transition(cmd, vb_res, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
  });
  if (!s.ok()) return Result<Accel>::err("accel build submit: " + s.error);

  out.tlas_va = out.tlas->GetGPUVirtualAddress();
  return Result<Accel>::ok(std::move(out));
}

}
