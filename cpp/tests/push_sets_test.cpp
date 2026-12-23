#include "yiri/bench.hpp"
#include "yiri/runtime_dx12.hpp"
#include "yiri/runtime_vk.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

template <class R>
auto must(R r, const std::string& what) {
  if (!r.ok()) throw std::runtime_error(what + ": " + r.error);
  return std::move(r.value);
}

struct NoDevice : std::runtime_error {
  using std::runtime_error::runtime_error;
};

constexpr int kSkip = 77;

template <class R>
auto device_or_skip(R r, const std::string& what) {
  if (!r.ok()) throw NoDevice(what + ": " + r.error);
  return std::move(r.value);
}

template <class S>
void must_ok(const S& s, const std::string& what) {
  if (!s.ok()) throw std::runtime_error(what + ": " + s.error);
}

void check(bool ok, const std::string& what) {
  if (!ok) throw std::runtime_error(what);
}

void expect_near(float got, float want, const std::string& what) {
  if (!std::isfinite(got) || std::fabs(got - want) > 1e-4f) {
    throw std::runtime_error(what + ": got " + std::to_string(got) + ", want " + std::to_string(want));
  }
}

template <class T>
std::span<const std::byte> bytes_of(const T& v) {
  return std::as_bytes(std::span<const T, 1>(&v, 1));
}

struct PassPush {
  uint32_t index;
  float value;
};
static_assert(sizeof(PassPush) == 8);

struct StepPush {
  float mul;
  float add;
  uint32_t width;
  uint32_t seed;
};
static_assert(sizeof(StepPush) == 16);

struct FramePush {
  float gain;
  float bias;
  float pad0[2];
  float sky[3];
  uint32_t tag;
};
static_assert(sizeof(FramePush) == 32);

constexpr uint32_t N = 256;
constexpr uint32_t W = 16;
constexpr uint32_t MAT_ID = 3;

const PassPush kPasses[4] = {{0, 0.5f}, {1, 1.5f}, {2, -2.0f}, {3, 0.25f}};
const StepPush kSteps[3] = {{2.0f, 1.0f, W, 1}, {0.5f, -2.0f, W, 0}, {3.0f, 0.25f, W, 0}};
const FramePush kFrameA = {0.5f, 1.0f, {0, 0}, {0.25f, 0.5f, 0.75f}, 7};
const FramePush kFrameB = {-1.0f, 2.0f, {0, 0}, {4.0f, 8.0f, 16.0f}, 9};

float a0(uint32_t i) { return static_cast<float>(i) * 0.25f; }

struct PingExpect {
  std::vector<float> a, b;
  std::vector<std::array<float, 4>> ia, ib;
};

PingExpect ping_expect() {
  PingExpect e;
  e.a.resize(N);
  e.b.resize(N);
  e.ia.resize(N);
  e.ib.resize(N);
  for (uint32_t i = 0; i < N; ++i) e.a[i] = a0(i);
  for (uint32_t i = 0; i < N; ++i) {
    const float x = e.a[i];
    e.b[i] = x * kSteps[0].mul + kSteps[0].add;
    for (int c = 0; c < 4; ++c) e.ib[i][c] = (x + static_cast<float>(c)) * kSteps[0].mul + kSteps[0].add;
  }
  for (uint32_t i = 0; i < N; ++i) {
    e.a[i] = e.b[i] * kSteps[1].mul + kSteps[1].add;
    for (int c = 0; c < 4; ++c) e.ia[i][c] = e.ib[i][c] * kSteps[1].mul + kSteps[1].add;
  }
  for (uint32_t i = 0; i < N; ++i) {
    e.b[i] = e.a[i] * kSteps[2].mul + kSteps[2].add;
    for (int c = 0; c < 4; ++c) e.ib[i][c] = e.ia[i][c] * kSteps[2].mul + kSteps[2].add;
  }
  return e;
}

std::array<float, 4> wave_expect(const FramePush& f) {
  const float base = f.bias + f.gain * static_cast<float>(MAT_ID + 1);
  return {base + f.sky[0], base + f.sky[1], base + f.sky[2], static_cast<float>(f.tag)};
}

const std::vector<std::array<float, 3>> kVerts = {{-100.0f, -100.0f, 5.0f},
                                                  {100.0f, -100.0f, 5.0f},
                                                  {0.0f, 100.0f, 5.0f}};
const std::vector<uint32_t> kIdx = {0, 1, 2};

std::vector<float> origins() {
  std::vector<float> o(N * 4);
  for (uint32_t i = 0; i < N; ++i) {
    o[i * 4 + 0] = static_cast<float>(i % 16) - 8.0f;
    o[i * 4 + 1] = static_cast<float>(i / 16) - 8.0f;
    o[i * 4 + 2] = 0.0f;
    o[i * 4 + 3] = 1.0f;
  }
  return o;
}

void check_per_dispatch(const std::vector<float>& out, const char* backend) {
  for (uint32_t k = 0; k < 4; ++k) {
    for (uint32_t i = 0; i < N; ++i) {
      expect_near(out[k * N + i], kPasses[k].value * static_cast<float>(i) + static_cast<float>(k),
           std::string(backend) + " (a) dispatch " + std::to_string(k) + " element " + std::to_string(i));
    }
  }
  std::cout << backend << ": (a) four dispatches, four push values, " << 4 * N << " elements ok\n";
}

void check_pingpong(const std::vector<float>& a, const std::vector<float>& b,
                    const std::vector<std::array<float, 4>>& ia,
                    const std::vector<std::array<float, 4>>& ib, const char* backend) {
  const auto e = ping_expect();
  for (uint32_t i = 0; i < N; ++i) {
    expect_near(a[i], e.a[i], std::string(backend) + " (b) A[" + std::to_string(i) + "]");
    expect_near(b[i], e.b[i], std::string(backend) + " (b) B[" + std::to_string(i) + "]");
    for (int c = 0; c < 4; ++c) {
      expect_near(ia[i][c], e.ia[i][c], std::string(backend) + " (b) image A texel " + std::to_string(i));
      expect_near(ib[i][c], e.ib[i][c], std::string(backend) + " (b) image B texel " + std::to_string(i));
    }
  }
  std::cout << backend << ": (b) ping-pong over two binding sets, three passes, buffers and images ok\n";
}

void check_wave(const std::vector<float>& r, const FramePush& f, const std::string& what) {
  const auto want = wave_expect(f);
  for (uint32_t i = 0; i < N; ++i) {
    for (int c = 0; c < 4; ++c) expect_near(r[i * 4 + c], want[c], what + " ray " + std::to_string(i));
  }
}

void run_vk(const fs::path& out) {
  using namespace yiri::vk;
  auto gpu = device_or_skip(Gpu::create(), "Vulkan Gpu::create");
  const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  auto manifest = [&](const char* k) { return (out / (std::string(k) + ".yiri.json")).string(); };

  {
    auto buf = must(gpu.create_buffer(4 * N * sizeof(float), usage, true), "buffer");
    HostResources host;
    host.ray_count = N;
    host.named["out_buf"] = &buf;
    auto kernel = must(StagedKernel::build(gpu, manifest("push-per-dispatch"), out.string(),
                                           "push-per-dispatch", host), "build (a)");
    check(kernel.push_bytes() == sizeof(PassPush), "Vulkan (a): manifest push size");
    check(!kernel.frame_sequence().ok(), "Vulkan (a): frame_sequence() must refuse a push kernel");
    std::vector<Step> steps;
    for (const auto& p : kPasses) {
      auto s = must(kernel.frame_sequence(0, bytes_of(p)), "frame_sequence (a)");
      steps.insert(steps.end(), s.begin(), s.end());
    }
    must(run_sequence(gpu, steps), "run (a)");
    check_per_dispatch(must(gpu.read_back<float>(buf, 4 * N), "read (a)"), "Vulkan");
    kernel.destroy();
    gpu.destroy_buffer(buf);
  }

  {
    std::vector<float> init(N);
    for (uint32_t i = 0; i < N; ++i) init[i] = a0(i);
    auto a = must(gpu.upload(std::span<const float>(init), usage), "upload A");
    auto b = must(gpu.create_buffer(N * sizeof(float), usage, true), "buffer B");
    auto ia = must(gpu.create_rw_image(W, W, VK_FORMAT_R32G32B32A32_SFLOAT), "image A");
    auto ib = must(gpu.create_rw_image(W, W, VK_FORMAT_R32G32B32A32_SFLOAT), "image B");
    HostResources host;
    host.ray_count = N;
    host.named["src"] = &a;
    host.named["dst"] = &b;
    host.images["src_img"] = &ia;
    host.images["dst_img"] = &ib;
    auto kernel = must(StagedKernel::build(gpu, manifest("push-pingpong"), out.string(),
                                           "push-pingpong", host), "build (b)");
    BindingOverrides swap;
    swap.named["src"] = &b;
    swap.named["dst"] = &a;
    swap.images["src_img"] = &ib;
    swap.images["dst_img"] = &ia;
    const uint32_t set1 = must(kernel.add_binding_set(gpu, swap), "add_binding_set");
    check(set1 == 1 && kernel.binding_sets() == 2, "Vulkan (b): binding set numbering");
    BindingOverrides typo;
    typo.named["scr"] = &b;
    check(!kernel.add_binding_set(gpu, typo).ok(), "Vulkan (b): an unknown name must be refused");
    Step probe;
    check(!kernel.bind_step(probe, 0, std::span<const std::byte>()).ok(),
          "Vulkan (b): a push kernel must refuse zero push bytes");
    check(!kernel.bind_step(probe, 2, bytes_of(kSteps[0])).ok(), "Vulkan (b): set 2 does not exist");
    std::vector<Step> steps;
    const uint32_t order[3] = {0, set1, 0};
    for (int p = 0; p < 3; ++p) {
      auto s = must(kernel.frame_sequence(order[p], bytes_of(kSteps[p])), "frame_sequence (b)");
      steps.insert(steps.end(), s.begin(), s.end());
    }
    must(run_sequence(gpu, steps), "run (b)");
    auto ra = must(gpu.read_back<float>(a, N), "read A");
    auto rb = must(gpu.read_back<float>(b, N), "read B");
    auto ria = must(gpu.read_image_float4(ia, W, W), "read image A");
    auto rib = must(gpu.read_image_float4(ib, W, W), "read image B");
    check_pingpong(ra, rb, ria, rib, "Vulkan");
    kernel.destroy();
    gpu.destroy_buffer(a);
    gpu.destroy_buffer(b);
    gpu.destroy_image(ia);
    gpu.destroy_image(ib);
  }

  {
    auto accel = yiri::bench::Accel::build(gpu, kVerts, kIdx);
    const auto o = origins();
    const std::vector<uint32_t> mats = {MAT_ID};
    auto org = must(gpu.upload(std::span<const float>(o), usage), "origins");
    auto mat = must(gpu.upload(std::span<const uint32_t>(mats), usage), "material_ids");
    auto r1 = must(gpu.create_buffer(N * 16, usage, true), "radiance 1");
    auto r2 = must(gpu.create_buffer(N * 16, usage, true), "radiance 2");
    HostResources host;
    host.tlas = accel.tlas;
    host.ray_count = N;
    host.named["origins"] = &org;
    host.named["material_ids"] = &mat;
    host.named["radiance"] = &r1;
    auto kernel = must(StagedKernel::build(gpu, manifest("push-wavefront"), out.string(),
                                           "push-wavefront", host), "build (c)");
    check(kernel.schedule == "wavefront" && kernel.stages.size() == 9, "Vulkan (c): nine stages");
    BindingOverrides other;
    other.named["radiance"] = &r2;
    const uint32_t set1 = must(kernel.add_binding_set(gpu, other), "add_binding_set (c)");
    auto steps = must(kernel.frame_sequence(0, bytes_of(kFrameA)), "frame_sequence (c) A");
    auto more = must(kernel.frame_sequence(set1, bytes_of(kFrameB)), "frame_sequence (c) B");
    steps.insert(steps.end(), more.begin(), more.end());
    must(run_sequence(gpu, steps), "run (c)");
    check_wave(must(gpu.read_back<float>(r1, N * 4), "read radiance 1"), kFrameA, "Vulkan (c) frame A");
    check_wave(must(gpu.read_back<float>(r2, N * 4), "read radiance 2"), kFrameB, "Vulkan (c) frame B");
    std::cout << "Vulkan: (c) wavefront, " << steps.size() << " steps, two frames with their own push ok\n";
    kernel.destroy();
    gpu.destroy_buffer(org);
    gpu.destroy_buffer(mat);
    gpu.destroy_buffer(r1);
    gpu.destroy_buffer(r2);
    accel.destroy(gpu);
  }
}

#ifdef _WIN32
std::vector<float> read_floats(const yiri::dx12::Device& d, yiri::dx12::Queue& q,
                               const yiri::dx12::Buffer& b, size_t count) {
  auto raw = must(yiri::dx12::read_buffer(d, q, b, count * sizeof(float)), "read_buffer");
  std::vector<float> out(count);
  std::memcpy(out.data(), raw.data(), count * sizeof(float));
  return out;
}

std::vector<std::array<float, 4>> read_texels(const yiri::dx12::Device& d, yiri::dx12::Queue& q,
                                              const yiri::dx12::Image& img) {
  auto raw = must(yiri::dx12::read_texture(d, q, img), "read_texture");
  std::vector<std::array<float, 4>> out(raw.size() / 16);
  std::memcpy(out.data(), raw.data(), out.size() * 16);
  return out;
}

void run_dx12(const fs::path& out) {
  using namespace yiri::dx12;
  auto device = device_or_skip(Device::create(), "D3D12 Device::create");
  auto queue = must(Queue::create(device), "Queue::create");
  auto manifest = [&](const char* k) {
    return (out / (std::string(k) + ".yiri.json")).string();
  };
  auto prefix = [](const char* k) { return std::string(k); };

  {
    auto buf = must(device.create_buffer(4 * N * sizeof(float), sizeof(float)), "buffer");
    HostResources host;
    host.ray_count = N;
    host.named["out_buf"] = &buf;
    auto kernel = must(StagedKernel::build(device, manifest("push-per-dispatch"), out.string(),
                                           prefix("push-per-dispatch"), host), "build (a)");
    check(kernel.push_bytes() == sizeof(PassPush), "D3D12 (a): manifest push size");
    check(!kernel.frame_sequence().ok(), "D3D12 (a): frame_sequence() must refuse a push kernel");
    std::vector<Step> steps;
    for (const auto& p : kPasses) {
      auto s = must(kernel.frame_sequence(0, bytes_of(p)), "frame_sequence (a)");
      steps.insert(steps.end(), s.begin(), s.end());
    }
    must(queue.run_sequence(device, steps), "run (a)");
    check_per_dispatch(read_floats(device, queue, buf, 4 * N), "D3D12");
  }

  {
    std::vector<float> init(N);
    for (uint32_t i = 0; i < N; ++i) init[i] = a0(i);
    auto a = must(upload_buffer(device, queue, init.data(), N * sizeof(float), sizeof(float)), "A");
    auto b = must(device.create_buffer(N * sizeof(float), sizeof(float)), "B");
    auto ia = must(device.create_texture_2d(W, W, DXGI_FORMAT_R32G32B32A32_FLOAT, true), "image A");
    auto ib = must(device.create_texture_2d(W, W, DXGI_FORMAT_R32G32B32A32_FLOAT, true), "image B");
    HostResources host;
    host.ray_count = N;
    host.named["src"] = &a;
    host.named["dst"] = &b;
    host.images["src_img"] = &ia;
    host.images["dst_img"] = &ib;
    auto kernel = must(StagedKernel::build(device, manifest("push-pingpong"), out.string(),
                                           prefix("push-pingpong"), host), "build (b)");
    BindingOverrides swap;
    swap.named["src"] = &b;
    swap.named["dst"] = &a;
    swap.images["src_img"] = &ib;
    swap.images["dst_img"] = &ia;
    const uint32_t set1 = must(kernel.add_binding_set(device, swap), "add_binding_set");
    check(set1 == 1 && kernel.binding_sets() == 2, "D3D12 (b): binding set numbering");
    BindingOverrides typo;
    typo.images["dst"] = &ia;
    check(!kernel.add_binding_set(device, typo).ok(), "D3D12 (b): a buffer name in images must be refused");
    std::vector<Step> steps;
    const uint32_t order[3] = {0, set1, 0};
    for (int p = 0; p < 3; ++p) {
      auto s = must(kernel.frame_sequence(order[p], bytes_of(kSteps[p])), "frame_sequence (b)");
      steps.insert(steps.end(), s.begin(), s.end());
    }
    must(queue.run_sequence(device, steps), "run (b)");
    check_pingpong(read_floats(device, queue, a, N), read_floats(device, queue, b, N),
                   read_texels(device, queue, ia), read_texels(device, queue, ib), "D3D12");
  }

  {
    auto accel = must(Accel::build(device, queue, kVerts, kIdx), "Accel::build");
    const auto o = origins();
    const std::vector<uint32_t> mats = {MAT_ID};
    auto org = must(upload_buffer(device, queue, o.data(), o.size() * sizeof(float), 16), "origins");
    auto mat = must(upload_buffer(device, queue, mats.data(), mats.size() * sizeof(uint32_t), 4),
                    "material_ids");
    auto r1 = must(device.create_buffer(N * 16, 16), "radiance 1");
    auto r2 = must(device.create_buffer(N * 16, 16), "radiance 2");
    HostResources host;
    host.tlas = accel.tlas_va;
    host.ray_count = N;
    host.named["origins"] = &org;
    host.named["material_ids"] = &mat;
    host.named["radiance"] = &r1;
    auto kernel = must(StagedKernel::build(device, manifest("push-wavefront"), out.string(),
                                           prefix("push-wavefront"), host), "build (c)");
    check(kernel.schedule == "wavefront" && kernel.stages.size() == 9, "D3D12 (c): nine stages");
    BindingOverrides other;
    other.named["radiance"] = &r2;
    const uint32_t set1 = must(kernel.add_binding_set(device, other), "add_binding_set (c)");
    auto steps = must(kernel.frame_sequence(0, bytes_of(kFrameA)), "frame_sequence (c) A");
    auto more = must(kernel.frame_sequence(set1, bytes_of(kFrameB)), "frame_sequence (c) B");
    steps.insert(steps.end(), more.begin(), more.end());
    must(queue.run_sequence(device, steps), "run (c)");
    check_wave(read_floats(device, queue, r1, N * 4), kFrameA, "D3D12 (c) frame A");
    check_wave(read_floats(device, queue, r2, N * 4), kFrameB, "D3D12 (c) frame B");
    std::cout << "D3D12: (c) wavefront, " << steps.size() << " steps, two frames with their own push ok\n";
  }
}
#endif

}

int main(int argc, char** argv) {
  try {
    if (argc < 2) throw std::runtime_error("usage: yiri_push_sets_test <out-dir> [vk|dx12|both]");
    const fs::path out = argv[1];
    const std::string which = argc > 2 ? argv[2] : "both";
    if (which != "vk" && which != "dx12" && which != "both") {
      throw std::runtime_error("unknown backend `" + which +
                               "`; usage: yiri_push_sets_test <out-dir> [vk|dx12|both]");
    }
    int skipped = 0;
    auto half = [&](const char* name, auto&& run) {
      try {
        run();
      } catch (const NoDevice& e) {
        std::cout << "push_sets: " << name << " half skipped, no device: " << e.what() << '\n';
        ++skipped;
      }
    };
    if (which == "vk" || which == "both") half("Vulkan", [&] { run_vk(out); });
#ifdef _WIN32
    if (which == "dx12" || which == "both") half("D3D12", [&] { run_dx12(out); });
#endif
    if (skipped) {
      std::cout << "push_sets: skipped (" << skipped << " half without a device; the rest passed)\n";
      return kSkip;
    }
    std::cout << "push_sets: ok\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "push_sets: " << e.what() << '\n';
    return 1;
  }
}
