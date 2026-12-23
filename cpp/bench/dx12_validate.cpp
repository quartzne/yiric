#define YIRI_BENCH_NO_VK_RUNTIME 1
#include "yiri/bench.hpp"

#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if YIRI_HAS_DX12
#include "yiri/runtime_dx12.hpp"
#endif

namespace yiri::bench {
namespace {

struct Case {
  const char* name;
  const char* yiri;
  const char* control;
  const char* entry;
};

constexpr Case kCases[] = {
    {"visibility", "visibility.yiri", "control/visibility_control.hlsl", "trace_visibility"},
    {"reflect_gi", "reflect_gi.yiri", "control/reflect_gi_control.hlsl", "trace_gi"},
    {"path_trace_wavefront", "path_trace_wavefront.yiri", "control/path_trace_control.hlsl",
     "path_trace"},
};

#if YIRI_HAS_DX12
template <typename T>
T unwrap_dx(yiri::dx12::Result<T>&& r, std::string_view ctx) {
  if (!r.ok()) {
    throw std::runtime_error(std::string(ctx) + ": " + r.error);
  }
  return std::move(r.value);
}

struct Report {
  std::string adapter;
  std::string raytracing_tier;
  std::vector<std::string> pso_created;
};

Report validate_pso(const std::filesystem::path& manifest_path, const std::filesystem::path& dxil_dir,
                    const std::string& dxil_prefix) {
  auto device = unwrap_dx(yiri::dx12::Device::create(), "Device::create");
  const auto text = read_text(manifest_path);
  yiri::Manifest manifest;
  std::string err;
  if (!yiri::Manifest::from_json(text, manifest, err)) {
    throw std::runtime_error(manifest_path.string() + ": " + err);
  }
  if (manifest.kernels.empty()) {
    throw std::runtime_error(manifest_path.string() + " has no kernels");
  }
  const auto& kernel = manifest.kernels.front();

  std::vector<std::pair<std::string, yiri::dx12::Buffer>> owned;
  std::vector<std::pair<std::string, yiri::dx12::Image>> owned_images;
  std::vector<std::pair<std::string, yiri::dx12::Sampler>> owned_samplers;
  for (const auto& b : kernel.bindings) {
    if (b.generated || b.kind == "accel") continue;
    if (b.kind == "texture2d") {
      owned_images.emplace_back(b.name,
                                unwrap_dx(device.create_dummy_texture(false), "dummy texture"));
    } else if (b.kind == "rwtexture2d") {
      owned_images.emplace_back(b.name,
                                unwrap_dx(device.create_dummy_texture(true), "dummy rwtexture"));
    } else if (b.kind == "texture3d" || b.kind == "rwtexture3d") {
      owned_images.emplace_back(
          b.name, unwrap_dx(device.create_texture_3d(4, 4, 4, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                                     b.kind == "rwtexture3d"),
                            "dummy 3D texture"));
    } else if (b.kind == "sampler") {
      owned_samplers.emplace_back(b.name, device.create_sampler());
    } else if (b.kind == "constant") {
      owned.emplace_back(b.name, unwrap_dx(device.create_constant_buffer(256), "cbv"));
    } else {
      const std::uint32_t stride = b.stride.value_or(16);
      owned.emplace_back(b.name, unwrap_dx(device.create_buffer(256, stride), "uav"));
    }
  }

  yiri::dx12::HostResources host{};
  host.tlas = 0;
  for (const auto& [n, buf] : owned) host.named[n] = &buf;
  for (const auto& [n, img] : owned_images) host.images[n] = &img;
  for (const auto& [n, samp] : owned_samplers) host.samplers[n] = &samp;
  host.ray_count = 64;
  host.extent = std::pair<std::uint32_t, std::uint32_t>{8, 8};

  auto staged = unwrap_dx(yiri::dx12::StagedKernel::build(device, manifest_path.string(),
                                                         dxil_dir.string(), dxil_prefix, host),
                          "StagedKernel::build");
  const auto steps = unwrap_dx(staged.frame_sequence(), "frame_sequence");
  const auto dry = device.record_dry_run(steps);
  if (!dry.ok()) throw std::runtime_error(dry.error);
  if (yiri::dx12::debug_layer_report(device, dxil_prefix.c_str()) > 0) {
    throw std::runtime_error("D3D12 debug layer messages while validating " + dxil_prefix);
  }

  Report r;
  r.adapter = device.adapter_name;
  r.raytracing_tier = device.raytracing_tier;
  for (const auto& s : staged.stages) r.pso_created.push_back(s.entry);
  return r;
}
#endif

}

bool validate_dxil(const std::filesystem::path& root, const std::filesystem::path& kernels,
                   const std::filesystem::path& out_dir) {
  std::cout << "\n[portability] D3D12 DXIL validation\n";
  std::cout << std::string(72, '-') << "\n";

#if !defined(_WIN32)
  (void)root;
  (void)kernels;
  (void)out_dir;
  std::cout << "  skipped (not Windows)\n";
  return true;
#else
  bool ok = true;
#if YIRI_HAS_DX12
  std::string adapter;
  std::string tier;
#endif
  for (const auto& c : kCases) {
    const auto src = kernels / c.yiri;
    const std::string prefix = std::string(c.name) + "_dxil";
    compile_yiri_dxil(root, src, out_dir / prefix);
    const std::string control_prefix = std::string(c.name) + "_control_dxil";
    compile_control(kernels / c.control, c.entry,
                    out_dir / (control_prefix + "." + c.entry + ".dxil"), ControlTarget::Dxil);
#if YIRI_HAS_DX12
    try {
      const auto report = validate_pso(out_dir / (prefix + ".yiri.json"), out_dir, prefix);
      adapter = report.adapter;
      tier = report.raytracing_tier;
      for (const auto& name : report.pso_created) {
        std::cout << "  compute PSO created: " << name << "\n";
      }
    } catch (const std::exception& e) {
      std::cout << "  FAILED (" << c.name << "): " << e.what() << "\n";
      ok = false;
    }
    try {
      const auto report = validate_pso(out_dir / (prefix + ".yiri.json"), out_dir, control_prefix);
      for (const auto& name : report.pso_created) {
        std::cout << "  compute PSO created: " << name << " (hand-written HLSL control)\n";
      }
    } catch (const std::exception& e) {
      std::cout << "  FAILED (" << c.name << " control): " << e.what() << "\n";
      ok = false;
    }
#else
    std::cout << "  DXIL emitted: " << prefix << ", " << control_prefix
              << " (PSO dry-run skipped; D3D12 runtime not linked)\n";
#endif
  }
#if YIRI_HAS_DX12
  if (!adapter.empty()) std::cout << "  adapter: " << adapter << "\n";
  if (!tier.empty()) std::cout << "  raytracing tier: " << tier << "\n";
#endif
  return ok;
#endif
}

}
