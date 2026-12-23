#include <yiri/runtime_vk.hpp>
#ifdef YIRI_TEX3D_DX12
#include <yiri/runtime_dx12.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using F4 = std::array<float, 4>;

constexpr uint32_t W = 4, H = 2, D = 8;
constexpr uint32_t N = W * H * D;
constexpr uint32_t NPROBE = 48;
constexpr uint32_t FW = 7, FH = 5;
constexpr uint32_t GW = 9, GH = 3;
constexpr uint32_t NDIMS = 16;

template <class R>
auto unwrap(R r, const char* what) {
  if (!r.ok()) throw std::runtime_error(std::string(what) + ": " + r.error);
  return std::move(r.value);
}

struct NoDevice : std::runtime_error {
  using std::runtime_error::runtime_error;
};

constexpr int kSkip = 77;

template <class R>
auto device_or_skip(R r, const char* what) {
  if (!r.ok()) throw NoDevice(std::string(what) + ": " + r.error);
  return std::move(r.value);
}

int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

F4 texel(int x, int y, int z) {
  x = clampi(x, 0, int(W) - 1);
  y = clampi(y, 0, int(H) - 1);
  z = clampi(z, 0, int(D) - 1);
  const uint32_t i = uint32_t(x) + W * uint32_t(y) + W * H * uint32_t(z);
  return {float(x), float(y), float(z), float(i) * 0.25f};
}

std::vector<F4> make_probes() {
  std::vector<F4> p(NPROBE);
  for (uint32_t k = 0; k < NPROBE; ++k) {
    const double tx = (double(int((k * 7) % 22)) - 3.0) / 4.0;
    const double ty = (double(int((k * 5) % 14)) - 3.0) / 4.0;
    const double tz = (double(int((k * 11) % 38)) - 3.0) / 4.0;
    p[k] = {float((tx + 0.5) / W), float((ty + 0.5) / H), float((tz + 0.5) / D), 0.0f};
  }
  return p;
}

F4 trilinear(const F4& uvw) {
  const double x = double(uvw[0]) * W - 0.5, y = double(uvw[1]) * H - 0.5, z = double(uvw[2]) * D - 0.5;
  const double x0 = std::floor(x), y0 = std::floor(y), z0 = std::floor(z);
  const double fx = x - x0, fy = y - y0, fz = z - z0;
  F4 out{0, 0, 0, 0};
  for (int dz = 0; dz < 2; ++dz)
    for (int dy = 0; dy < 2; ++dy)
      for (int dx = 0; dx < 2; ++dx) {
        const double w = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy) * (dz ? fz : 1 - fz);
        const F4 t = texel(int(x0) + dx, int(y0) + dy, int(z0) + dz);
        for (int c = 0; c < 4; ++c) out[c] += float(w * t[c]);
      }
  return out;
}

struct Readback {
  std::vector<uint32_t> dims;
  std::vector<F4> texels, corners, filtered;
  std::vector<float> masks;
};

void expect_near(float got, float want, float tol, const std::string& what) {
  if (!std::isfinite(got) || std::abs(got - want) > tol) {
    throw std::runtime_error(what + ": got " + std::to_string(got) + ", expected " +
                             std::to_string(want));
  }
}

void check(const Readback& r, const std::vector<F4>& probes, const char* backend) {
  const std::string b = backend;
  const uint32_t want_dims[NDIMS] = {W, H, D, W, H, D, FW, FH, GW, GH, NPROBE, N, N, NDIMS, 0, 0};
  const char* names[14] = {"vol.size().x", "vol.size().y", "vol.size().z", "mask.size().x",
                           "mask.size().y", "mask.size().z", "flat.size().x", "flat.size().y",
                           "flat_rw.size().x", "flat_rw.size().y", "probes.len()", "texels.len()",
                           "masks.len()", "dims.len()"};
  for (int k = 0; k < 14; ++k) {
    if (r.dims[k] != want_dims[k]) {
      throw std::runtime_error(b + " " + names[k] + " = " + std::to_string(r.dims[k]) +
                               ", expected " + std::to_string(want_dims[k]));
    }
  }
  for (uint32_t i = 0; i < N; ++i) {
    const int x = int(i % W), y = int((i / W) % H), z = int(i / (W * H));
    const F4 t = texel(x, y, z);
    const F4 c = texel(std::min(x + 1, int(W) - 1), std::min(y + 1, int(H) - 1),
                       std::min(z + 1, int(D) - 1));
    for (int k = 0; k < 4; ++k) {
      expect_near(r.texels[i][k], t[k], 1e-6f, b + " load(int3) texel " + std::to_string(i));
      expect_near(r.corners[i][k], c[k], 1e-6f, b + " load(uint3) texel " + std::to_string(i));
    }
    expect_near(r.masks[i], float(i) + 0.5f, 1e-6f, b + " rwtexture3d[uint3] texel " + std::to_string(i));
  }
  for (uint32_t k = 0; k < NPROBE; ++k) {
    const F4 want = trilinear(probes[k]);
    for (int c = 0; c < 4; ++c) {
      expect_near(r.filtered[k][c], want[c], 1.0f / 64.0f,
                  b + " sample probe " + std::to_string(k) + " channel " + std::to_string(c));
    }
  }
  std::cout << backend << ": texture3d " << W << "x" << H << "x" << D << " load/sample/rw read, "
            << NPROBE << " filtered probes, size()/len() queries and dimension validation passed\n";
}

struct Sized {
  const char* name;
  uint32_t count;
  uint32_t stride;
};
constexpr std::array<Sized, 5> kSized = {{{"none", 0, 4}, {"none4", 0, 16}, {"one_half", 1, 2}, {"three_halves", 3, 2}, {"three", 3, 4}}};
constexpr std::array<uint32_t, 4> kParams = {11, 22, 33, 44};
constexpr uint32_t NLENS = uint32_t(kSized.size() + kParams.size()) + 1;

std::vector<uint8_t> contents(const Sized& s) {
  std::vector<uint8_t> bytes(size_t(s.count) * s.stride);
  if (s.stride == 2) {
    for (size_t i = 0; i < bytes.size(); i += 2) bytes[i + 1] = 0x3C;
  }
  return bytes;
}

void check_lens(const std::vector<uint32_t>& got, bool words, const char* backend) {
  const std::string b = backend;
  std::string note;
  for (size_t i = 0; i < kSized.size(); ++i) {
    const auto& s = kSized[i];
    const uint32_t rounded = (s.count * s.stride + 3) / 4 * 4 / s.stride;
    if (got[i] != s.count && !(words && got[i] == rounded))
      throw std::runtime_error(b + " " + s.name + ".len() = " + std::to_string(got[i]) +
                               ", but the host asked for " + std::to_string(s.count) + " element(s)");
    if (got[i] != s.count) note += std::string(", but ") + s.name + ".len() = " + std::to_string(got[i]);
  }
  for (size_t i = 0; i < kParams.size(); ++i) {
    if (got[kSized.size() + i] != kParams[i])
      throw std::runtime_error(b + " constant<Params> word " + std::to_string(i) + " = " +
                               std::to_string(got[kSized.size() + i]));
  }
  if (got[NLENS - 1] != 2)
    throw std::runtime_error(b + " three_halves[2] * 2 = " + std::to_string(got[NLENS - 1]) + ", want 2");
  std::cout << backend << ": buffer_len: every len() is what the host asked for" << note << '\n';
}

bool refused_for_half(const std::string& error, const char* backend) {
  if (error.find("half") == std::string::npos) throw std::runtime_error(std::string(backend) + " build buffer_len: " + error);
  std::cout << backend << ": buffer_len: not run: " << error << '\n';
  return true;
}

void expect_refusal(bool built, const std::string& error, const char* feature, const char* backend) {
  if (built || error.find("kernel `buffer_len`") == std::string::npos || error.find(feature) == std::string::npos)
    throw std::runtime_error(std::string(backend) + ": without " + feature + " build should name the kernel and the feature, not " +
                             (built ? "succeed" : "`" + error + "`"));
  std::cout << backend << ": refused as it should be: " << error << '\n';
}

template <class Host, class Build>
void expect_missing_resources(Host& host, Build&& build, const char* backend) {
  const auto want = [&](const char* name, const char* what) {
    const auto r = build();
    const std::string text = std::string("kernel `buffer_len`: the host gives no ") + what + " for `" + name + "` (slot ";
    if (r.ok() || r.error.find(text) != 0)
      throw std::runtime_error(std::string(backend) + ": without " + name + " build should say so, not `" + r.error + "`");
  };
  const auto keep = host.named;
  host.named["three"] = nullptr;
  want("three", "buffer");
  host.named.erase("three");
  want("three", "buffer");
  host.named = keep;
  host.named["params"] = nullptr;
  want("params", "constant buffer");
  host.named = keep;
  std::cout << backend << ": a resource that the host forgot is named\n";
}

bool has_buffer_len(const std::filesystem::path& dir) {
  if (std::filesystem::exists(dir / "buffer_len.yiri.json")) return true;
  std::cout << "buffer_len: not in " << dir.string() << ", not run\n";
  return false;
}

template <class T>
std::vector<T> as_vector(const std::vector<uint8_t>& raw, size_t count) {
  std::vector<T> out(count);
  if (raw.size() < count * sizeof(T)) throw std::runtime_error("short readback");
  std::memcpy(out.data(), raw.data(), count * sizeof(T));
  return out;
}

Readback run_vk(const std::filesystem::path& dir, const std::vector<F4>& probes) {
  namespace vk = yiri::vk;
  auto gpu = device_or_skip(vk::Gpu::create(), "Vulkan Gpu::create");
  const VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  auto vol = unwrap(gpu.create_rw_image_3d(W, H, D, VK_FORMAT_R16G16B16A16_SFLOAT), "vol");
  auto mask = unwrap(gpu.create_storage_image_3d(W, H, D, VK_FORMAT_R32_SFLOAT), "mask");
  auto flat = unwrap(gpu.create_sampled_image(FW, FH, VK_FORMAT_R16G16B16A16_SFLOAT), "flat");
  auto flat_rw = unwrap(gpu.create_storage_image(GW, GH, VK_FORMAT_R32_SFLOAT), "flat_rw");
  auto samp = unwrap(gpu.create_sampler(), "sampler");
  auto probe_buf = unwrap(gpu.upload_bytes(probes.data(), probes.size() * sizeof(F4), use), "probes");
  auto texels = unwrap(gpu.create_buffer(N * sizeof(F4), use, true), "texels");
  auto corners = unwrap(gpu.create_buffer(N * sizeof(F4), use, true), "corners");
  auto masks = unwrap(gpu.create_buffer(N * sizeof(float), use, true), "masks");
  auto filtered = unwrap(gpu.create_buffer(NPROBE * sizeof(F4), use, true), "filtered");
  auto dims = unwrap(gpu.create_buffer(NDIMS * sizeof(uint32_t), use, true), "dims");

  Readback out;
  {
    vk::HostResources host;
    host.ray_count = N;
    host.images["vol"] = &vol;
    host.images["mask"] = &mask;
    host.images["flat"] = &flat;
    host.images["flat_rw"] = &flat_rw;
    host.samplers["samp"] = &samp;
    host.named["probes"] = &probe_buf;
    host.named["texels"] = &texels;
    host.named["corners"] = &corners;
    host.named["masks"] = &masks;
    host.named["filtered"] = &filtered;
    host.named["dims"] = &dims;
    auto writer = unwrap(vk::StagedKernel::build(gpu, (dir / "tex3d_write.yiri.json").string(),
                                                 dir.string(), "tex3d_write", host),
                         "Vulkan build tex3d_write");
    auto reader = unwrap(vk::StagedKernel::build(gpu, (dir / "tex3d_read.yiri.json").string(),
                                                 dir.string(), "tex3d_read", host),
                         "Vulkan build tex3d_read");
    auto steps = unwrap(writer.frame_sequence(), "writer steps");
    auto read_steps = unwrap(reader.frame_sequence(), "reader steps");
    steps.insert(steps.end(), read_steps.begin(), read_steps.end());
    unwrap(vk::run_sequence(gpu, steps), "Vulkan run");
    host.images["vol"] = &flat;
    if (vk::StagedKernel::build(gpu, (dir / "tex3d_read.yiri.json").string(), dir.string(),
                                "tex3d_read", host).ok()) {
      throw std::runtime_error("Vulkan accepted a 2D image for a texture3d binding");
    }
  }
  out.dims = unwrap(gpu.read_back<uint32_t>(dims, NDIMS), "dims");
  out.texels = unwrap(gpu.read_back<F4>(texels, N), "texels");
  out.corners = unwrap(gpu.read_back<F4>(corners, N), "corners");
  out.masks = unwrap(gpu.read_back<float>(masks, N), "masks");
  out.filtered = unwrap(gpu.read_back<F4>(filtered, NPROBE), "filtered");
  for (auto* b : {&probe_buf, &texels, &corners, &masks, &filtered, &dims}) gpu.destroy_buffer(*b);
  for (auto* im : {&vol, &mask, &flat, &flat_rw}) gpu.destroy_image(*im);
  gpu.destroy_sampler(samp);

  if (has_buffer_len(dir)) {
    vk::HostResources host;
    host.ray_count = 1;
    std::array<vk::Buffer, kSized.size()> sized;
    for (size_t i = 0; i < kSized.size(); ++i) {
      const std::vector<uint8_t> bytes = contents(kSized[i]);
      sized[i] = unwrap(i % 2 == 0 ? gpu.create_buffer(bytes.size(), use, false)
                                   : gpu.upload_staged_bytes(bytes.data(), bytes.size(), use),
                        kSized[i].name);
      host.named[kSized[i].name] = &sized[i];
    }
    auto params = unwrap(gpu.upload_bytes(kParams.data(), sizeof(kParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT), "params");
    auto lens = unwrap(gpu.create_buffer(NLENS * sizeof(uint32_t), use, true), "lens");
    host.named["params"] = &params;
    host.named["lens"] = &lens;
    {
      auto kernel = vk::StagedKernel::build(gpu, (dir / "buffer_len.yiri.json").string(), dir.string(), "buffer_len", host);
      if (kernel.ok() || !refused_for_half(kernel.error, "Vulkan")) {
        unwrap(vk::run_sequence(gpu, unwrap(kernel.value.frame_sequence(), "buffer_len steps")), "Vulkan run buffer_len");
        check_lens(unwrap(gpu.read_back<uint32_t>(lens, NLENS), "lens"), true, "Vulkan");
        for (auto [has, feature] : {std::pair{&vk::ShaderSupport::float16, "shaderFloat16"},
                                    std::pair{&vk::ShaderSupport::storage_buffer_16bit, "storageBuffer16BitAccess"}}) {
          gpu.shader_support.*has = false;
          const auto r = vk::StagedKernel::build(gpu, (dir / "buffer_len.yiri.json").string(), dir.string(), "buffer_len", host);
          expect_refusal(r.ok(), r.error, feature, "Vulkan");
          gpu.shader_support.*has = true;
        }
        expect_missing_resources(host, [&] {
          return vk::StagedKernel::build(gpu, (dir / "buffer_len.yiri.json").string(), dir.string(), "buffer_len", host);
        }, "Vulkan");
      }
    }
    for (auto& b : sized) gpu.destroy_buffer(b);
    gpu.destroy_buffer(params);
    gpu.destroy_buffer(lens);
  }
  return out;
}

#ifdef YIRI_TEX3D_DX12
void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res, D3D12_RESOURCE_STATES from,
                D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = res;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = from;
  b.Transition.StateAfter = to;
  cmd->ResourceBarrier(1, &b);
}

Readback run_dx(const std::filesystem::path& dir, const std::vector<F4>& probes) {
  namespace dx = yiri::dx12;
  auto device = device_or_skip(dx::Device::create(), "D3D12 Device::create");
  auto queue = unwrap(dx::Queue::create(device), "Queue::create");
  auto vol = unwrap(device.create_texture_3d(W, H, D, DXGI_FORMAT_R16G16B16A16_FLOAT, true), "vol");
  auto mask = unwrap(device.create_texture_3d(W, H, D, DXGI_FORMAT_R32_FLOAT, true), "mask");
  auto flat = unwrap(device.create_texture_2d(FW, FH, DXGI_FORMAT_R16G16B16A16_FLOAT, false), "flat");
  auto flat_rw = unwrap(device.create_texture_2d(GW, GH, DXGI_FORMAT_R32_FLOAT, true), "flat_rw");
  auto samp = device.create_sampler();
  auto probe_buf = unwrap(dx::upload_buffer(device, queue, probes.data(), probes.size() * sizeof(F4),
                                            sizeof(F4)),
                          "probes");
  auto texels = unwrap(device.create_buffer(N * sizeof(F4), sizeof(F4)), "texels");
  auto corners = unwrap(device.create_buffer(N * sizeof(F4), sizeof(F4)), "corners");
  auto masks = unwrap(device.create_buffer(N * sizeof(float), sizeof(float)), "masks");
  auto filtered = unwrap(device.create_buffer(NPROBE * sizeof(F4), sizeof(F4)), "filtered");
  auto dims = unwrap(device.create_buffer(NDIMS * sizeof(uint32_t), sizeof(uint32_t)), "dims");

  dx::HostResources host;
  host.ray_count = N;
  host.images["vol"] = &vol;
  host.images["mask"] = &mask;
  host.images["flat"] = &flat;
  host.images["flat_rw"] = &flat_rw;
  host.samplers["samp"] = &samp;
  host.named["probes"] = &probe_buf;
  host.named["texels"] = &texels;
  host.named["corners"] = &corners;
  host.named["masks"] = &masks;
  host.named["filtered"] = &filtered;
  host.named["dims"] = &dims;
  auto writer = unwrap(dx::StagedKernel::build(device, (dir / "tex3d_write.yiri.json").string(),
                                               dir.string(), "tex3d_write", host),
                       "D3D12 build tex3d_write");
  auto reader = unwrap(dx::StagedKernel::build(device, (dir / "tex3d_read.yiri.json").string(),
                                               dir.string(), "tex3d_read", host),
                       "D3D12 build tex3d_read");
  unwrap(queue.run_sequence(device, unwrap(writer.frame_sequence(), "writer steps")), "D3D12 write");
  ID3D12Resource* v = vol.resource.Get();
  auto to_srv = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    transition(cmd, v, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  });
  if (!to_srv.ok()) throw std::runtime_error("D3D12 transition: " + to_srv.error);
  unwrap(queue.run_sequence(device, unwrap(reader.frame_sequence(), "reader steps")), "D3D12 read");
  auto to_uav = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
    transition(cmd, v, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  });
  if (!to_uav.ok()) throw std::runtime_error("D3D12 transition back: " + to_uav.error);
  host.images["vol"] = &flat;
  if (dx::StagedKernel::build(device, (dir / "tex3d_read.yiri.json").string(), dir.string(),
                              "tex3d_read", host).ok()) {
    throw std::runtime_error("D3D12 accepted a 2D texture for a texture3d binding");
  }
  Readback out;
  out.dims = as_vector<uint32_t>(unwrap(dx::read_buffer(device, queue, dims, NDIMS * 4), "dims"), NDIMS);
  out.texels = as_vector<F4>(unwrap(dx::read_buffer(device, queue, texels, N * 16), "texels"), N);
  out.corners = as_vector<F4>(unwrap(dx::read_buffer(device, queue, corners, N * 16), "corners"), N);
  out.masks = as_vector<float>(unwrap(dx::read_buffer(device, queue, masks, N * 4), "masks"), N);
  out.filtered =
      as_vector<F4>(unwrap(dx::read_buffer(device, queue, filtered, NPROBE * 16), "filtered"), NPROBE);

  if (has_buffer_len(dir)) {
    dx::HostResources lh;
    lh.ray_count = 1;
    std::array<dx::Buffer, kSized.size()> sized;
    for (size_t i = 0; i < kSized.size(); ++i) {
      const std::vector<uint8_t> bytes = contents(kSized[i]);
      sized[i] = unwrap(i % 2 == 0 ? device.create_buffer(bytes.size(), kSized[i].stride)
                                   : dx::upload_buffer(device, queue, bytes.data(), bytes.size(), kSized[i].stride),
                        kSized[i].name);
      lh.named[kSized[i].name] = &sized[i];
    }
    auto params = unwrap(dx::create_host_buffer(device, sizeof(kParams), 16), "params");
    if (params.size != sizeof(kParams))
      throw std::runtime_error("create_host_buffer says " + std::to_string(params.size) + " bytes, asked for " +
                               std::to_string(sizeof(kParams)));
    void* mapped = nullptr;
    D3D12_RANGE none{0, 0};
    if (FAILED(params.resource->Map(0, &none, &mapped))) throw std::runtime_error("cannot map params");
    std::memcpy(mapped, kParams.data(), sizeof(kParams));
    params.resource->Unmap(0, nullptr);
    auto lens = unwrap(device.create_buffer(NLENS * sizeof(uint32_t), sizeof(uint32_t)), "lens");
    lh.named["params"] = &params;
    lh.named["lens"] = &lens;
    const auto build = [&] {
      return dx::StagedKernel::build(device, (dir / "buffer_len.yiri.json").string(), dir.string(), "buffer_len", lh);
    };
    auto kernel = build();
    if (kernel.ok() || !refused_for_half(kernel.error, "D3D12")) {
      unwrap(queue.run_sequence(device, unwrap(kernel.value.frame_sequence(), "buffer_len steps")), "D3D12 run buffer_len");
      check_lens(as_vector<uint32_t>(unwrap(dx::read_buffer(device, queue, lens, NLENS * sizeof(uint32_t)), "lens"), NLENS),
                 false, "D3D12");
      lh.named["three"] = &params;
      const auto refused = build();
      if (refused.ok() || refused.error.find("buffer<T>") == std::string::npos)
        throw std::runtime_error("D3D12 bound a create_host_buffer buffer as buffer<T>: " + refused.error);
      lh.named["three"] = &sized[4];
      device.shader_support.native_16bit = false;
      const auto no_half = build();
      expect_refusal(no_half.ok(), no_half.error, "Native16BitShaderOpsSupported", "D3D12");
      device.shader_support.native_16bit = true;
      expect_missing_resources(lh, build, "D3D12");
      if (const auto r = queue.run_sequence(device, {dx::Step{}}); r.ok() || r.error != "step 0 has no pipeline")
        throw std::runtime_error("D3D12 ran a step without a pipeline: " + r.error);
    }
  }
  const auto packed = device.create_texture_2d(16, 16, DXGI_FORMAT_BC1_UNORM, true);
  if (packed.ok() || packed.error.find("DXGI_FORMAT 71") == std::string::npos)
    throw std::runtime_error("D3D12 made an rwtexture2d of BC1, or did not name the format: " + packed.error);
  if (dx::debug_layer_report(device, "texture3d") > 0) throw std::runtime_error("the D3D12 debug layer complained");
  return out;
}
#endif

}

int main(int argc, char** argv) {
  try {
    if (argc != 2) throw std::runtime_error("usage: yiri_texture3d_test SHADER_DIRECTORY");
    const std::filesystem::path dir = argv[1];
    const auto probes = make_probes();
    int skipped = 0;
    auto half = [&](const char* name, auto&& run) {
      try {
        check(run(), probes, name);
      } catch (const NoDevice& e) {
        std::cout << "texture3d: " << name << " half skipped, no device: " << e.what() << '\n';
        ++skipped;
      }
    };
    half("Vulkan", [&] { return run_vk(dir, probes); });
#ifdef YIRI_TEX3D_DX12
    half("D3D12", [&] { return run_dx(dir, probes); });
#endif
    if (skipped) {
      std::cout << "texture3d: skipped (" << skipped << " half without a device; the rest passed)\n";
      return kSkip;
    }
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
