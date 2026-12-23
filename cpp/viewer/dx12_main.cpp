#include "window.hpp"

#include "yiri/bench.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#if !YIRI_HAS_DX12
int main() {
  std::cerr << "yiri_dx12_view: this build has no D3D12 runtime\n";
  return 1;
}
#else

#include "yiri/runtime_dx12.hpp"

namespace {

constexpr std::uint32_t WIDTH = 1280;
constexpr std::uint32_t HEIGHT = 800;
constexpr DXGI_FORMAT OUT_FORMAT = DXGI_FORMAT_R8G8B8A8_UNORM;

template <typename T>
T unwrap_dx(yiri::dx12::Result<T>&& r, const char* what) {
  if (!r.ok()) throw std::runtime_error(std::string(what) + ": " + r.error);
  return std::move(r.value);
}

struct Swapchain {
  Microsoft::WRL::ComPtr<IDXGISwapChain3> chain;
  std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> buffers;
};

Swapchain make_swapchain(const yiri::dx12::Queue& queue, HWND hwnd, std::uint32_t w,
                         std::uint32_t h) {
  Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
  if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
    throw std::runtime_error("CreateDXGIFactory2 failed");
  }
  DXGI_SWAP_CHAIN_DESC1 d{};
  d.Width = w;
  d.Height = h;
  d.Format = OUT_FORMAT;
  d.SampleDesc.Count = 1;
  d.BufferUsage = DXGI_USAGE_BACK_BUFFER;
  d.BufferCount = 2;
  d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

  Microsoft::WRL::ComPtr<IDXGISwapChain1> chain1;
  if (FAILED(factory->CreateSwapChainForHwnd(queue.raw(), hwnd, &d, nullptr, nullptr, &chain1))) {
    throw std::runtime_error("CreateSwapChainForHwnd failed");
  }
  Swapchain sc;
  if (FAILED(chain1.As(&sc.chain))) throw std::runtime_error("IDXGISwapChain3 unavailable");
  sc.buffers.resize(d.BufferCount);
  for (std::uint32_t i = 0; i < d.BufferCount; ++i) {
    if (FAILED(sc.chain->GetBuffer(i, IID_PPV_ARGS(&sc.buffers[i])))) {
      throw std::runtime_error("GetBuffer failed");
    }
  }
  return sc;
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

}

int main(int argc, char** argv) {
  try {
    if (argc < 3) {
      std::cerr << "yiri_dx12_view <output prefix> <scene.obj>\n";
      return 1;
    }
    const std::filesystem::path prefix(argv[1]);
    const auto manifest = std::filesystem::path(prefix.string() + ".yiri.json");
    if (!std::filesystem::exists(manifest)) {
      std::cerr << "there is no manifest " << manifest.string()
                << "\n  compile the kernel first: yiric --target dxil --schedule megakernel -o <prefix>\n";
      return 1;
    }

    auto device = unwrap_dx(yiri::dx12::Device::create(), "Device::create");
    std::cout << "adapter: " << device.adapter_name << "\n";
    std::cout << "raytracing: " << device.raytracing_tier << "\n";
    auto queue = unwrap_dx(yiri::dx12::Queue::create(device), "Queue::create");

    const auto mesh = yiri::bench::load_obj(argv[2]);
    std::cout << "scene: " << mesh.vertices.size() << " vertices, "
              << (mesh.indices.size() / 3) << " triangles\n";
    auto accel = unwrap_dx(yiri::dx12::Accel::build(device, queue, mesh.vertices, mesh.indices),
                           "Accel::build");

    const auto framing = yiri::viewer::frame_scene(mesh.vertices);
    yiri::viewer::Camera cam{};
    cam.eye = framing.centre;
    const float speed = framing.diagonal * 0.18f;
    const float aspect = static_cast<float>(WIDTH) / static_cast<float>(HEIGHT);
    const auto harness = yiri::viewer::harness_from_env();
    if (harness.aim_deg) cam.yaw = *harness.aim_deg * 3.14159265f / 180.0f;

    auto radiance = unwrap_dx(device.create_texture_2d(WIDTH, HEIGHT, OUT_FORMAT, true),
                              "radiance texture");
    const auto cam0 = yiri::viewer::camera_bytes(cam, 0.6f, aspect, WIDTH, HEIGHT);
    const std::size_t cam_bytes = cam0.size() * sizeof(cam0[0]);
    auto camera_buf = unwrap_dx(yiri::dx12::create_host_buffer(device, cam_bytes, 16),
                                "camera buffer");
    const auto mat_ids = yiri::bench::material_ids(mesh.indices.size() / 3, 8);
    auto material_buf = unwrap_dx(
        yiri::dx12::upload_buffer(device, queue, mat_ids.data(),
                                  mat_ids.size() * sizeof(mat_ids[0]), sizeof(mat_ids[0])),
        "material upload");

    yiri::dx12::HostResources host{};
    host.tlas = accel.tlas_va;
    host.named["camera"] = &camera_buf;
    host.named["material_ids"] = &material_buf;
    host.images["radiance"] = &radiance;
    host.ray_count = WIDTH * HEIGHT;
    host.extent = std::pair<std::uint32_t, std::uint32_t>{WIDTH, HEIGHT};

    auto staged = unwrap_dx(yiri::dx12::StagedKernel::build(device, manifest.string(),
                                                            prefix.parent_path().string(),
                                                            prefix.filename().string(), host),
                            "StagedKernel::build");
    const auto steps = unwrap_dx(staged.frame_sequence(), "frame_sequence");

    HWND hwnd = yiri::viewer::make_window(L"yiri — D3D12", WIDTH, HEIGHT);
    Swapchain sc = make_swapchain(queue, hwnd, WIDTH, HEIGHT);
    std::cout << "swapchain: " << WIDTH << "x" << HEIGHT << ", " << sc.buffers.size()
              << " buffers\n";

    std::uint64_t frames = 0;
    double accum = 0.0;
    bool present_warned = false;
    while (yiri::viewer::pump()) {
      if (!harness.armed()) yiri::viewer::drive(cam, speed, yiri::viewer::frame_dt());

      const auto cbytes = yiri::viewer::camera_bytes(cam, 0.6f, aspect, WIDTH, HEIGHT);
      void* p = nullptr;
      D3D12_RANGE none{0, 0};
      if (FAILED(camera_buf.resource->Map(0, &none, &p))) {
        throw std::runtime_error("camera Map failed");
      }
      std::memcpy(p, cbytes.data(), cam_bytes);
      camera_buf.resource->Unmap(0, nullptr);

      accum += unwrap_dx(queue.run_sequence(device, steps), "run_sequence");

      if (harness.armed() && frames == *harness.shot_frame) {
        const auto px = unwrap_dx(yiri::dx12::read_texture(device, queue, radiance),
                                  "read_texture");
        yiri::viewer::write_bmp(harness.out, WIDTH, HEIGHT, px);
        std::cout << "wrote " << harness.out.string() << " (frame " << frames << ")\n";
        yiri::viewer::input().quit = true;
      }

      const std::uint32_t index = sc.chain->GetCurrentBackBufferIndex();
      ID3D12Resource* back = sc.buffers[index].Get();
      ID3D12Resource* src = radiance.resource.Get();
      const auto s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
        transition(cmd, src, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        transition(cmd, back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyResource(back, src);
        transition(cmd, back, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
        transition(cmd, src, D3D12_RESOURCE_STATE_COPY_SOURCE,
                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
      });
      if (!s.ok()) throw std::runtime_error("present submit: " + s.error);
      const HRESULT presented = sc.chain->Present(1, 0);
      if (FAILED(presented)) {
        char hex[16];
        std::snprintf(hex, sizeof(hex), "0x%08X", static_cast<unsigned>(presented));
        const std::string what = std::string("Present failed: ") + hex;
        if (!harness.armed()) throw std::runtime_error(what);
        if (!present_warned) {
          std::cerr << "yiri_dx12_view: warning: " << what << " (capture run: continuing)\n";
          present_warned = true;
        }
      }

      if (++frames % 120 == 0) {
        std::cout << "frame " << frames << ": " << (accum / 120.0) << " ms/trace\n";
        accum = 0.0;
      }
    }
    if (const auto idle = queue.submit(device, [](ID3D12GraphicsCommandList*) {}); !idle.ok()) {
      throw std::runtime_error("final drain: " + idle.error);
    }
    if (yiri::dx12::debug_layer_report(device, "yiri_dx12_view") > 0) return 1;
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "yiri_dx12_view: " << e.what() << "\n";
    return 1;
  }
}

#endif
