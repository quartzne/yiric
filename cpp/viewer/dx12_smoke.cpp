#include "yiri/bench.hpp"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#if !YIRI_HAS_DX12
int main() {
  std::cerr << "yiri_dx12_smoke: this build has no D3D12 runtime\n";
  return 1;
}
#else

#include "yiri/runtime_dx12.hpp"

namespace {

constexpr std::uint32_t CELLS = 64;
constexpr float SPACING = 1.0f;
constexpr std::uint32_t RAYS = 4096;

template <typename T>
T unwrap_dx(yiri::dx12::Result<T>&& r, const char* what) {
  if (!r.ok()) throw std::runtime_error(std::string(what) + ": " + r.error);
  return std::move(r.value);
}

void check_dx(const yiri::dx12::Status& s, const char* what) {
  if (!s.ok()) throw std::runtime_error(std::string(what) + ": " + s.error);
}

}

int main(int argc, char** argv) {
  try {
    if (argc < 2) {
      std::cerr << "yiri_dx12_smoke <output prefix>\n";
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

    const auto scene = yiri::bench::checkered_grid(CELLS, SPACING);
    std::cout << "scene: " << scene.vertices.size() << " vertices, "
              << (scene.indices.size() / 3) << " triangles\n";

    auto accel = unwrap_dx(yiri::dx12::Accel::build(device, queue, scene.vertices, scene.indices),
                           "Accel::build");
    std::cout << "accel: tlas va 0x" << std::hex << accel.tlas_va << std::dec << "\n";

    const auto origins = yiri::bench::ray_origins(RAYS, CELLS * SPACING * 0.5f);
    auto origin_buf = unwrap_dx(
        yiri::dx12::upload_buffer(device, queue, origins.data(),
                                  origins.size() * sizeof(origins[0]), sizeof(origins[0])),
        "origins upload");
    auto vis_buf = unwrap_dx(device.create_buffer(RAYS * sizeof(std::uint32_t),
                                                  sizeof(std::uint32_t)),
                             "visibility buffer");

    yiri::dx12::HostResources host{};
    host.tlas = accel.tlas_va;
    host.named["origins"] = &origin_buf;
    host.named["visibility"] = &vis_buf;
    host.ray_count = RAYS;

    auto staged = unwrap_dx(yiri::dx12::StagedKernel::build(device, manifest.string(),
                                                            prefix.parent_path().string(),
                                                            prefix.filename().string(), host),
                            "StagedKernel::build");
    const auto steps = unwrap_dx(staged.frame_sequence(), "frame_sequence");

    const double ms = unwrap_dx(queue.run_sequence(device, steps), "run_sequence");
    std::cout << "dispatch: " << ms << " ms\n";

    const auto bytes =
        unwrap_dx(yiri::dx12::read_buffer(device, queue, vis_buf, RAYS * sizeof(std::uint32_t)),
                  "read_buffer");
    const auto* vis = reinterpret_cast<const std::uint32_t*>(bytes.data());
    std::uint32_t hits = 0;
    for (std::uint32_t i = 0; i < RAYS; ++i) {
      if (vis[i] == 0) ++hits;
    }
    std::cout << "hits: " << hits << "/" << RAYS << " ("
              << (100.0 * static_cast<double>(hits) / static_cast<double>(RAYS)) << "%)\n";
    const long long dbg = yiri::dx12::debug_layer_report(device, "yiri_dx12_smoke");
    if (hits == 0 || hits == RAYS) {
      std::cerr << "yiri_dx12_smoke: " << (hits == 0 ? "no ray" : "every ray") << " hit something"
                << "; suspect the acceleration structure or a binding\n";
      return 1;
    }
    if (dbg > 0) {
      std::cerr << "yiri_dx12_smoke: D3D12 debug layer reported " << dbg << " message(s)\n";
      return 1;
    }
    std::cout << "ok\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "yiri_dx12_smoke: " << e.what() << "\n";
    return 1;
  }
}

#endif
