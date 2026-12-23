#include "yiri/bench.hpp"
#include "yiri/runtime_dx12.hpp"
#include "yiri/runtime_vk.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kSkip = 77;

struct NoDevice : std::runtime_error {
  using std::runtime_error::runtime_error;
};

template <class R>
auto must(R r, const std::string& what) {
  if (!r.ok()) throw std::runtime_error(what + ": " + r.error);
  return std::move(r.value);
}

template <class R>
auto device_or_skip(R r, const std::string& what) {
  if (!r.ok()) throw NoDevice(what + ": " + r.error);
  return std::move(r.value);
}

constexpr uint32_t kRays = 5;
constexpr uint32_t kSlots = 64;
constexpr uint32_t kPartRays = 200;
constexpr uint32_t kPartSlots = 256;
constexpr uint32_t kUntouched = 0xDEADBEEFu;
constexpr const char* kWaves[] = {"few_rays", "few_rays_sort"};

const std::vector<std::array<float, 3>> kVerts = {
    {-100.0f, -100.0f, 5.0f}, {100.0f, -100.0f, 5.0f}, {0.0f, 100.0f, 5.0f}};
const std::vector<uint32_t> kIdx = {0, 1, 2};

void check_few(const std::vector<uint32_t>& got, const std::string& what, uint32_t rays = kRays) {
  for (uint32_t i = 0; i < got.size(); ++i) {
    const uint32_t want = i < rays ? 1000 + i * 10 + 2 : kUntouched;
    if (got[i] != want) {
      throw std::runtime_error(what + ": element " + std::to_string(i) + " is " + std::to_string(got[i]) +
                               ", want " + std::to_string(want) +
                               (i < rays ? "" : " (a ray that does not exist wrote it)"));
    }
  }
  std::cout << what << ": " << rays << " rays, nothing written past them\n";
}

void run_vk(const fs::path& out) {
  using namespace yiri::vk;
  auto gpu = device_or_skip(Gpu::create(), "Vulkan Gpu::create");
  const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  auto build = [&](const std::string& name, const HostResources& host) {
    return must(StagedKernel::build(gpu, (out / (name + ".yiri.json")).string(), out.string(), name, host),
                "Vulkan build " + name);
  };
  {
    auto accel = yiri::bench::Accel::build(gpu, kVerts, kIdx);
    for (const std::string name : kWaves) {
      const std::vector<uint32_t> blank(kSlots, kUntouched);
      auto buf = must(gpu.upload(std::span<const uint32_t>(blank), usage), "out_buf");
      HostResources host;
      host.tlas = accel.tlas;
      host.ray_count = kRays;
      host.named["out_buf"] = &buf;
      auto kernel = build(name, host);
      must(run_sequence(gpu, must(kernel.frame_sequence(), "steps of " + name)), "run " + name);
      check_few(must(gpu.read_back<uint32_t>(buf, kSlots), "read " + name), "Vulkan " + name);
      kernel.destroy();
      gpu.destroy_buffer(buf);
    }
    for (const std::string name : kWaves) {
      const std::vector<uint32_t> blank(kPartSlots, kUntouched);
      auto buf = must(gpu.upload(std::span<const uint32_t>(blank), usage), "out_buf");
      HostResources host;
      host.tlas = accel.tlas;
      host.ray_count = kPartRays;
      host.named["out_buf"] = &buf;
      auto whole = build(name, host);
      host.part_rays = 64;
      auto kernel = build(name, host);
      auto steps = must(kernel.frame_sequence(), "steps of " + name + " in parts");
      if (kernel.frame_order().size() != 4 * whole.frame_order().size() || steps.size() != kernel.frame_order().size())
        throw std::runtime_error(name + " in parts: " + std::to_string(steps.size()) + " steps");
      must(run_sequence(gpu, steps), "run " + name + " in parts");
      check_few(must(gpu.read_back<uint32_t>(buf, kPartSlots), "read " + name), "Vulkan " + name + " in parts", kPartRays);
      must(run_sequence_timed(gpu, steps), "time " + name + " in parts");
      auto wrong = must(whole.frame_sequence(), "steps of " + name);
      wrong[0].base_x = 1;
      if (run_sequence(gpu, wrong).ok()) throw std::runtime_error(name + ": a step with a base group ran on a pipeline that takes none");
      kernel.destroy();
      whole.destroy();
      gpu.destroy_buffer(buf);
    }
    accel.destroy(gpu);
  }

  VkPhysicalDeviceVulkan12Features has12{};
  has12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  VkPhysicalDeviceVulkan11Features has11{};
  has11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  has11.pNext = &has12;
  VkPhysicalDeviceFeatures2 has{};
  has.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  has.pNext = &has11;
  vkGetPhysicalDeviceFeatures2(gpu.physical, &has);
  if (!has12.shaderFloat16 || !has11.storageBuffer16BitAccess) {
    std::cout << "Vulkan half_read: not run, this device has no 16-bit floats in storage buffers\n";
    return;
  }
  const std::vector<uint16_t> bits = {0x0000, 0x3C00, 0xC000, 0x3555, 0x7BFF, 0x3800, 0x4248, 0xB400};
  const std::vector<float> want = {0.0f, 2.0f, -4.0f, 0.66650390625f, 131008.0f, 1.0f, 6.28125f, -0.5f};
  const std::vector<float> blank(16, -1.0f);
  auto src = must(gpu.upload(std::span<const uint16_t>(bits), usage), "src");
  auto dst = must(gpu.upload(std::span<const float>(blank), usage), "dst");
  HostResources host;
  host.ray_count = static_cast<uint32_t>(blank.size());
  host.named["src"] = &src;
  host.named["dst"] = &dst;
  auto kernel = build("half_read", host);
  must(run_sequence(gpu, must(kernel.frame_sequence(), "steps of half_read")), "run half_read");
  const auto got = must(gpu.read_back<float>(dst, blank.size()), "read dst");
  for (size_t i = 0; i < got.size(); ++i) {
    const float w = i < want.size() ? want[i] : -1.0f;
    if (got[i] != w)
      throw std::runtime_error("Vulkan half_read: element " + std::to_string(i) + " is " +
                               std::to_string(got[i]) + ", want " + std::to_string(w));
  }
  std::cout << "Vulkan half_read: " << want.size() << " values ok\n";
  kernel.destroy();
  gpu.destroy_buffer(src);
  gpu.destroy_buffer(dst);
}

#ifdef _WIN32
void run_dx12(const fs::path& out) {
  using namespace yiri::dx12;
  auto device = device_or_skip(Device::create(), "D3D12 Device::create");
  auto queue = must(Queue::create(device), "Queue::create");
  auto accel = must(Accel::build(device, queue, kVerts, kIdx), "Accel::build");
  for (const std::string name : kWaves) {
    const std::vector<uint32_t> blank(kSlots, kUntouched);
    auto buf = must(upload_buffer(device, queue, blank.data(), blank.size() * sizeof(uint32_t), 4), "out_buf");
    HostResources host;
    host.tlas = accel.tlas_va;
    host.ray_count = kRays;
    host.named["out_buf"] = &buf;
    auto kernel = must(StagedKernel::build(device, (out / (name + ".yiri.json")).string(), out.string(), name, host),
                       "D3D12 build " + name);
    must(queue.run_sequence(device, must(kernel.frame_sequence(), "steps of " + name)), "run " + name);
    const auto raw = must(read_buffer(device, queue, buf, kSlots * sizeof(uint32_t)), "read " + name);
    std::vector<uint32_t> got(kSlots);
    std::memcpy(got.data(), raw.data(), raw.size());
    check_few(got, "D3D12 " + name);
  }
}
#endif

}

int main(int argc, char** argv) {
  try {
    const std::string which = argc > 2 ? argv[2] : "both";
    if (argc < 2 || (which != "vk" && which != "dx12" && which != "both"))
      throw std::runtime_error("usage: yiri_small_dispatch_test <out-dir> [vk|dx12|both]");
    const fs::path out = argv[1];
    int skipped = 0;
    auto half = [&](const char* name, auto&& run) {
      try {
        run();
      } catch (const NoDevice& e) {
        std::cout << "small_dispatch: " << name << " half skipped, no device: " << e.what() << '\n';
        ++skipped;
      }
    };
    if (which != "dx12") half("Vulkan", [&] { run_vk(out); });
#ifdef _WIN32
    if (which != "vk") half("D3D12", [&] { run_dx12(out); });
#endif
    if (skipped) return kSkip;
    std::cout << "small_dispatch: ok\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "small_dispatch: " << e.what() << '\n';
    return 1;
  }
}
