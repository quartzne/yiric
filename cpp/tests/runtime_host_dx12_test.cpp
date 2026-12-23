#include "yiri/runtime_dx12.hpp"

#include "../runtime/dx12/errors.hpp"
#include "../runtime/dx12/features.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

namespace {

int g_failed = 0;

#define CHECK(expr)                                                 \
  do {                                                              \
    if (!(expr)) {                                                  \
      std::printf("fail: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
      ++g_failed;                                                   \
    }                                                               \
  } while (0)

using yiri::dx12::ShaderSupport;
using yiri::dx12::detail::missing_support;
using yiri::dx12::detail::read_needs;

bool contains(const std::string& haystack, const char* needle) {
  return haystack.find(needle) != std::string::npos;
}

void put(std::vector<std::byte>& out, uint32_t v) {
  std::byte b[4];
  std::memcpy(b, &v, 4);
  out.insert(out.end(), b, b + 4);
}
void put(std::vector<std::byte>& out, const char (&fourcc)[5]) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(fourcc[i]));
}

std::vector<std::byte> container(uint32_t model, uint64_t flags) {
  std::vector<std::byte> c;
  put(c, "DXBC");
  for (int i = 0; i < 4; ++i) put(c, 0x11111111u);
  put(c, 1u);
  constexpr uint32_t kHead = 32 + 3 * 4;
  constexpr uint32_t kTotal = kHead + (8 + 4) + (8 + 8) + (8 + 8);
  put(c, kTotal);
  put(c, 3u);
  put(c, kHead);
  put(c, kHead + 12);
  put(c, kHead + 28);
  put(c, "ISG1");
  put(c, 4u);
  put(c, 0u);
  put(c, "SFI0");
  put(c, 8u);
  put(c, static_cast<uint32_t>(flags));
  put(c, static_cast<uint32_t>(flags >> 32));
  put(c, "DXIL");
  put(c, 8u);
  put(c, (5u << 16) | model);
  put(c, 2u);
  return c;
}

void the_needs_are_read_from_the_container() {
  const auto needs = read_needs(container(0x65, 0x100000040800ull));
  CHECK(needs && needs->shader_model == 0x65 && needs->flags == 0x100000040800ull);

  CHECK(!read_needs({}));
  CHECK(!read_needs(std::vector<std::byte>(64)));
  const auto whole = container(0x65, 0);
  for (size_t n = 0; n < whole.size(); ++n) CHECK(!read_needs(std::span(whole).first(n)));
  auto wild = whole;
  const uint32_t outside = 0xfffffff0u;
  std::memcpy(wild.data() + 32, &outside, 4);
  CHECK(!read_needs(wild));
}

void a_shader_that_the_device_cannot_run_is_refused() {
  const ShaderSupport all;
  struct Case {
    uint64_t flag;
    bool ShaderSupport::*has;
    const char* feature;
    const char* use;
  };
  const Case cases[] = {
      {0x40000, &ShaderSupport::native_16bit, "Native16BitShaderOpsSupported", "`half`"},
      {0x4000, &ShaderSupport::wave_ops, "WaveOps", "--wave-queue parity"},
      {0x800, &ShaderSupport::typed_uav_load, "TypedUAVLoadAdditionalFormats", "`rwtexture`"},
      {0x100000, &ShaderSupport::raytracing_1_1, "RaytracingTier 1.1", "ray queries"},
  };
  for (const Case& c : cases) {
    CHECK(missing_support(container(0x65, c.flag), all, "GPU X").empty());
    ShaderSupport lacks;
    lacks.*c.has = false;
    const std::string why = missing_support(container(0x65, c.flag | 0x10), lacks, "GPU X");
    CHECK(contains(why, c.feature) && contains(why, c.use) && contains(why, "GPU X"));
    CHECK(missing_support(container(0x65, 0x10), lacks, "GPU X").empty());
  }
  ShaderSupport old;
  old.shader_model = 0x64;
  const std::string why = missing_support(container(0x65, 0), old, "GPU X");
  CHECK(contains(why, "shader model 6.5") && contains(why, "only 6.4") && contains(why, "GPU X"));
  CHECK(missing_support(container(0x64, 0), old, "GPU X").empty());
  CHECK(contains(missing_support({}, all, "GPU X"), "not a DXIL container"));
}

void real_containers_are_read(const std::vector<std::string>& paths) {
  for (const auto& p : paths) {
    std::ifstream f(p, std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const auto needs = read_needs(std::as_bytes(std::span(raw)));
    if (!needs) {
      std::printf("fail: %s is not read as a DXIL container\n", p.c_str());
      ++g_failed;
      continue;
    }
    std::printf("  %s: shader model %u.%u, flags 0x%llx\n", p.c_str(), needs->shader_model >> 4,
                needs->shader_model & 0xf, static_cast<unsigned long long>(needs->flags));
    CHECK(needs->shader_model == 0x65);
    if (contains(p, "half")) CHECK((needs->flags & yiri::dx12::detail::kNeedsNative16Bit) != 0);
  }
}

void error_codes_have_names() {
  using yiri::dx12::detail::hr_text;
  CHECK(hr_text(static_cast<HRESULT>(0x887A0006)) == "0x887A0006 (DXGI_ERROR_DEVICE_HUNG)");
  CHECK(hr_text(E_OUTOFMEMORY) == "0x8007000E (E_OUTOFMEMORY)");
  CHECK(hr_text(static_cast<HRESULT>(0x80041234)) == "0x80041234");
}

}

int main(int argc, char** argv) {
  error_codes_have_names();
  the_needs_are_read_from_the_container();
  a_shader_that_the_device_cannot_run_is_refused();
  real_containers_are_read(std::vector<std::string>(argv + 1, argv + argc));
  if (g_failed) {
    std::printf("%d check(s) failed\n", g_failed);
    return 1;
  }
  std::printf("runtime_host_dx12: ok\n");
  return 0;
}
