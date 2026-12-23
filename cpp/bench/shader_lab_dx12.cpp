#ifdef _WIN32

#include "shader_lab.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

namespace yiri::lab {
namespace {

using Microsoft::WRL::ComPtr;

void hr(HRESULT r, const char* what) {
  if (SUCCEEDED(r)) return;
  char t[32];
  std::snprintf(t, sizeof t, ": 0x%08X", static_cast<unsigned>(r));
  die(std::string(what) + t);
}

enum class Kind { Storage, Uniform, Accel };

struct Resource {
  ComPtr<ID3D12Resource> res;
  std::uint64_t size = 0;
  Kind kind = Kind::Storage;
};

struct Set {
  Slots slots;
  ComPtr<ID3D12RootSignature> root;
  UINT push_words = 0;
};

class Dx12Lab final : public Backend {
 public:
  Dx12Lab(const std::string& prefer, bool validate) {
    if (validate) {
      ComPtr<ID3D12Debug> dbg;
      hr(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)), "the D3D12 debug layer is not installed");
      dbg->EnableDebugLayer();
    }
    ComPtr<IDXGIFactory4> factory;
    hr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    for (UINT i = 0; !dev_; ++i) {
      ComPtr<IDXGIAdapter1> ad;
      if (FAILED(factory->EnumAdapters1(i, &ad))) break;
      DXGI_ADAPTER_DESC1 desc{};
      if (FAILED(ad->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
      char name[256];
      WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof name, nullptr, nullptr);
      if (!prefer.empty() && std::string(name).find(prefer) == std::string::npos) continue;
      if (FAILED(D3D12CreateDevice(ad.Get(), D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&dev_)))) continue;
      LARGE_INTEGER v{};
      name_ = name;
      if (SUCCEEDED(ad->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v)))
        name_ += ", D3D12, driver " + std::to_string(HIWORD(v.HighPart)) + "." + std::to_string(LOWORD(v.HighPart)) + "." +
                 std::to_string(HIWORD(v.LowPart)) + "." + std::to_string(LOWORD(v.LowPart));
    }
    if (!dev_) die("no D3D12 adapter");
    if (validate) dev_.As(&messages_);
    D3D12_COMMAND_QUEUE_DESC q{};
    q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr(dev_->CreateCommandQueue(&q, IID_PPV_ARGS(&queue_)), "CreateCommandQueue");
    hr(dev_->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&alloc_)), "CreateCommandAllocator");
    hr(dev_->CreateCommandList(0, q.Type, alloc_.Get(), nullptr, IID_PPV_ARGS(&cmd_)), "CreateCommandList");
    hr(cmd_->Close(), "Close");
    hr(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    hr(queue_->GetTimestampFrequency(&freq_), "GetTimestampFrequency");
  }
  ~Dx12Lab() override {
    if (event_) CloseHandle(event_);
  }

  std::string describe() const override { return name_; }
  int errors() const override { return errors_; }

  void accel(const std::string& name, const Mesh& mesh, bool opaque) override {
    auto vb = upload(mesh.v.data(), mesh.v.size() * 12), ib = upload(mesh.i.data(), mesh.i.size() * 4);
    D3D12_RAYTRACING_GEOMETRY_DESC g{};
    g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    g.Flags = opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
    g.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
    g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    g.Triangles.IndexCount = static_cast<UINT>(mesh.i.size());
    g.Triangles.VertexCount = static_cast<UINT>(mesh.v.size());
    g.Triangles.IndexBuffer = ib->GetGPUVirtualAddress();
    g.Triangles.VertexBuffer = {vb->GetGPUVirtualAddress(), 12};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
    in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    in.NumDescs = 1;
    in.pGeometryDescs = &g;
    auto blas = build(in);
    D3D12_RAYTRACING_INSTANCE_DESC inst{};
    inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1.0f;
    inst.InstanceMask = 0xFF;
    inst.AccelerationStructure = blas->GetGPUVirtualAddress();
    auto nb = upload(&inst, sizeof inst);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS top{};
    top.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    top.Flags = in.Flags;
    top.NumDescs = 1;
    top.InstanceDescs = nb->GetGPUVirtualAddress();
    keep_.push_back(blas);
    Resource r;
    r.res = build(top);
    r.kind = Kind::Accel;
    res_[name] = r;
  }
  void buffer(const std::string& name, std::uint64_t bytes, bool uniform) override {
    if (const auto it = res_.find(name); it != res_.end() && it->second.size == bytes && name[0] == '~') return;
    Resource r;
    r.size = bytes;
    r.kind = uniform ? Kind::Uniform : Kind::Storage;
    r.res = make((bytes + 255) / 256 * 256, D3D12_HEAP_TYPE_DEFAULT, uniform ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_COMMON);
    res_[name] = r;
  }
  std::uint64_t size_of(const std::string& name) const override { return find(name).size; }
  void write(const std::string& name, const std::vector<std::uint32_t>& words) override {
    auto up = upload(words.data(), words.size() * 4);
    submit([&] { cmd_->CopyBufferRegion(find(name).res.Get(), 0, up.Get(), 0, words.size() * 4); });
  }
  std::vector<std::uint32_t> read(const std::string& name) override {
    const Resource& r = find(name);
    auto back = make(r.size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    submit([&] { cmd_->CopyBufferRegion(back.Get(), 0, r.res.Get(), 0, r.size); });
    std::vector<std::uint32_t> w(static_cast<std::size_t>(r.size / 4));
    void* p = nullptr;
    hr(back->Map(0, nullptr, &p), "Map");
    std::memcpy(w.data(), p, w.size() * 4);
    back->Unmap(0, nullptr);
    return w;
  }
  void copy(const std::vector<std::pair<std::string, std::string>>& dst_src) override {
    submit([&] {
      for (const auto& [dst, src] : dst_src) cmd_->CopyBufferRegion(find(dst).res.Get(), 0, find(src).res.Get(), 0, find(dst).size);
    });
  }
  void image(const std::string&, std::uint32_t, std::uint32_t, const std::string&, const std::filesystem::path&, const std::vector<std::string>&) override {
    die("images are only supported on Vulkan");
  }
  void sampler(const std::string&) override { die("samplers are only supported on Vulkan"); }
  void set(const std::string& name, const Slots& slots) override {
    Set s;
    s.slots = slots;
    std::vector<D3D12_ROOT_PARAMETER> ps;
    for (const auto& [slot, n] : slots) {
      D3D12_ROOT_PARAMETER p{};
      if (n == "push") {
        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        s.push_words = static_cast<UINT>(std::min<std::size_t>(32, 64 - 2 * (slots.size() - 1)));
        p.Constants = {slot, 0, s.push_words};
        ps.push_back(p);
        continue;
      }
      const Kind k = find(n).kind;
      p.ParameterType = k == Kind::Storage ? D3D12_ROOT_PARAMETER_TYPE_UAV : k == Kind::Uniform ? D3D12_ROOT_PARAMETER_TYPE_CBV : D3D12_ROOT_PARAMETER_TYPE_SRV;
      p.Descriptor = {slot, 0};
      ps.push_back(p);
    }
    D3D12_ROOT_SIGNATURE_DESC d{};
    d.NumParameters = static_cast<UINT>(ps.size());
    d.pParameters = ps.data();
    ComPtr<ID3DBlob> blob, err;
    hr(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), "D3D12SerializeRootSignature");
    hr(dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&s.root)), "CreateRootSignature");
    sets_[name] = s;
  }
  std::vector<std::string> storage(const std::string& set) const override {
    std::vector<std::string> o;
    for (const auto& [slot, n] : sets_.at(set).slots)
      if (n != "push" && find(n).kind == Kind::Storage && std::find(o.begin(), o.end(), n) == o.end()) o.push_back(n);
    return o;
  }
  int pipeline(const std::filesystem::path& dir, const std::string& spec, const std::string& set) override {
    const std::string key = (dir / spec).string() + "|" + set;
    if (const auto it = pipe_of_.find(key); it != pipe_of_.end()) return it->second;
    std::ifstream in(dir / spec, std::ios::binary);
    if (!in) die("cannot read " + (dir / spec).string());
    const std::string code((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
    d.pRootSignature = sets_.at(set).root.Get();
    d.CS = {code.data(), code.size()};
    ComPtr<ID3D12PipelineState> p;
    hr(dev_->CreateComputePipelineState(&d, IID_PPV_ARGS(&p)), ("CreateComputePipelineState " + spec).c_str());
    pipes_.push_back(p);
    const int id = static_cast<int>(pipes_.size() - 1);
    pipe_of_[key] = id;
    return id;
  }
  std::vector<double> run(const std::vector<int>& pipes, const std::string& set, const Groups& g, const Push& push,
                          const std::vector<std::pair<std::string, std::string>>& restore) override {
    const Set& s = sets_.at(set);
    const UINT n = static_cast<UINT>(2 * pipes.size());
    D3D12_QUERY_HEAP_DESC qd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, n, 0};
    ComPtr<ID3D12QueryHeap> q;
    hr(dev_->CreateQueryHeap(&qd, IID_PPV_ARGS(&q)), "CreateQueryHeap");
    auto back = make(n * 8ull, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    submit([&] {
      UINT at = 0;
      for (const int id : pipes) {
        if (!restore.empty()) {
          transition(restore, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST, at > 0);
          for (const auto& [dst, src] : restore) cmd_->CopyBufferRegion(find(dst).res.Get(), 0, find(src).res.Get(), 0, find(dst).size);
          transition(restore, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, true);
        }
        uav_barrier();
        cmd_->EndQuery(q.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at++);
        cmd_->SetComputeRootSignature(s.root.Get());
        cmd_->SetPipelineState(pipes_[static_cast<std::size_t>(id)].Get());
        UINT i = 0;
        for (const auto& [slot, name] : s.slots) {
          if (name == "push") {
            cmd_->SetComputeRoot32BitConstants(i++, s.push_words, push.data(), 0);
            continue;
          }
          const Resource& r = find(name);
          const auto va = r.res->GetGPUVirtualAddress();
          if (r.kind == Kind::Storage) cmd_->SetComputeRootUnorderedAccessView(i, va);
          else if (r.kind == Kind::Uniform) cmd_->SetComputeRootConstantBufferView(i, va);
          else cmd_->SetComputeRootShaderResourceView(i, va);
          ++i;
        }
        cmd_->Dispatch(g[0], g[1], g[2]);
        uav_barrier();
        cmd_->EndQuery(q.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at++);
      }
      cmd_->ResolveQueryData(q.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, n, back.Get(), 0);
    });
    const std::uint64_t* t = nullptr;
    hr(back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<std::uint64_t**>(&t))), "Map");
    std::vector<double> ms;
    for (std::size_t i = 0; i < pipes.size(); ++i) ms.push_back(static_cast<double>(t[2 * i + 1] - t[2 * i]) * 1000.0 / static_cast<double>(freq_));
    back->Unmap(0, nullptr);
    return ms;
  }

 private:
  const Resource& find(const std::string& name) const {
    const auto it = res_.find(name);
    if (it == res_.end()) die("no resource `" + name + "`");
    return it->second;
  }
  ComPtr<ID3D12Resource> make(std::uint64_t bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES h{};
    h.Type = heap;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = flags;
    ComPtr<ID3D12Resource> r;
    hr(dev_->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)), "CreateCommittedResource");
    return r;
  }
  ComPtr<ID3D12Resource> upload(const void* data, std::size_t bytes) {
    auto r = make(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* p = nullptr;
    hr(r->Map(0, nullptr, &p), "Map");
    std::memcpy(p, data, bytes);
    r->Unmap(0, nullptr);
    return r;
  }
  ComPtr<ID3D12Resource> build(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& in) {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    dev_->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
    auto out = make(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    auto scratch = make(info.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC d{};
    d.Inputs = in;
    d.DestAccelerationStructureData = out->GetGPUVirtualAddress();
    d.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
    submit([&] {
      cmd_->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
      uav_barrier();
    });
    return out;
  }
  void uav_barrier() {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    cmd_->ResourceBarrier(1, &b);
  }
  void transition(const std::vector<std::pair<std::string, std::string>>& list, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, bool needed) {
    if (!needed) return;
    std::vector<D3D12_RESOURCE_BARRIER> b;
    for (const auto& [dst, src] : list) {
      D3D12_RESOURCE_BARRIER x{};
      x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
      x.Transition = {find(dst).res.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
      b.push_back(x);
    }
    cmd_->ResourceBarrier(static_cast<UINT>(b.size()), b.data());
  }
  template <typename F>
  void submit(F&& record) {
    hr(alloc_->Reset(), "allocator Reset");
    hr(cmd_->Reset(alloc_.Get(), nullptr), "list Reset");
    record();
    hr(cmd_->Close(), "Close");
    ID3D12CommandList* lists[] = {cmd_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    hr(queue_->Signal(fence_.Get(), ++tick_), "Signal");
    hr(fence_->SetEventOnCompletion(tick_, event_), "SetEventOnCompletion");
    if (WaitForSingleObject(event_, 30000) != WAIT_OBJECT_0) die("the GPU did not finish within 30 s");
    hr(dev_->GetDeviceRemovedReason(), "device removed");
    if (!messages_) return;
    for (UINT64 i = 0; i < messages_->GetNumStoredMessages(); ++i) {
      SIZE_T n = 0;
      messages_->GetMessage(i, nullptr, &n);
      std::vector<char> store(n);
      auto* m = reinterpret_cast<D3D12_MESSAGE*>(store.data());
      messages_->GetMessage(i, m, &n);
      if (m->Severity > D3D12_MESSAGE_SEVERITY_ERROR) continue;
      ++errors_;
      std::fprintf(stderr, "[d3d12] %s\n", m->pDescription);
    }
    messages_->ClearStoredMessages();
  }

  std::string name_;
  ComPtr<ID3D12Device5> dev_;
  ComPtr<ID3D12InfoQueue> messages_;
  ComPtr<ID3D12CommandQueue> queue_;
  ComPtr<ID3D12CommandAllocator> alloc_;
  ComPtr<ID3D12GraphicsCommandList4> cmd_;
  ComPtr<ID3D12Fence> fence_;
  HANDLE event_ = nullptr;
  UINT64 tick_ = 0, freq_ = 0;
  int errors_ = 0;
  std::map<std::string, Resource> res_;
  std::map<std::string, Set> sets_;
  std::map<std::string, int> pipe_of_;
  std::vector<ComPtr<ID3D12PipelineState>> pipes_;
  std::vector<ComPtr<ID3D12Resource>> keep_;
};

}

std::unique_ptr<Backend> open_dx12(const std::string& adapter, bool validate) { return std::make_unique<Dx12Lab>(adapter, validate); }

}

#endif
