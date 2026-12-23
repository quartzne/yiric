#include <yiri/manifest.hpp>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

static const char* const kUsage =
    "usage: yiri_host_plan <manifest.yiri.json> [ray_count] [width] [height] [bounces]\n";

static bool parse_count(const char* s, uint64_t max, uint64_t& out) {
  if (!s || !*s) return false;
  uint64_t v = 0;
  for (const char* p = s; *p; ++p) {
    if (*p < '0' || *p > '9') return false;
    const uint64_t d = static_cast<uint64_t>(*p - '0');
    if (v > (max - d) / 10) return false;
    v = v * 10 + d;
  }
  out = v;
  return true;
}

static std::string read_all(const char* path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    std::cerr << "host-plan: cannot read " << path << "\n";
    std::exit(1);
  }
  std::ostringstream os;
  os << in.rdbuf();
  return os.str();
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << kUsage;
    return 2;
  }
  uint64_t rays = 1024;
  uint64_t width = 0;
  uint64_t height = 0;
  uint64_t bounces = 0;
  if ((argc > 2 && !parse_count(argv[2], UINT64_MAX, rays)) ||
      (argc > 3 && !parse_count(argv[3], UINT32_MAX, width)) ||
      (argc > 4 && !parse_count(argv[4], UINT32_MAX, height)) ||
      (argc > 5 && !parse_count(argv[5], UINT32_MAX, bounces))) {
    std::cerr << kUsage;
    return 2;
  }
  yiri::Manifest man;
  std::string err;
  if (!yiri::Manifest::from_json(read_all(argv[1]), man, err)) {
    std::cerr << "host-plan: " << err << "\n";
    return 1;
  }
  if (man.kernels.empty()) {
    std::cerr << "host-plan: no kernels\n";
    return 1;
  }
  yiri::HostRequest req;
  req.ray_count = rays;
  req.width = static_cast<uint32_t>(width);
  req.height = static_cast<uint32_t>(height);
  req.bounces = static_cast<uint32_t>(bounces);
  yiri::HostPlan plan;
  if (!yiri::plan_kernel(man.kernels[0], req, plan, err)) {
    std::cerr << "host-plan: " << err << "\n";
    return 1;
  }
  std::cout << "kernel " << plan.kernel << " schedule " << plan.schedule << "\n";
  std::cout << "required";
  for (const auto& n : plan.required) std::cout << " " << n;
  std::cout << "\n";
  for (const auto& b : plan.buffers) {
    if (!b.generated) continue;
    std::cout << "generated " << b.name << " slot " << b.slot << " bytes " << b.bytes << "\n";
  }
  std::cout << "sequence";
  for (const auto& d : plan.sequence) {
    std::cout << " " << d.entry;
    if (d.indirect) std::cout << "(indirect)";
  }
  std::cout << "\n";
  return 0;
}
