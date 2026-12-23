#include "yiri/bench.hpp"

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#if !YIRI_HAS_DX12
int main() {
  std::cerr << "yiri_dx12_wave_smoke: this build has no D3D12 runtime\n";
  return 2;
}
#else

#include "yiri/runtime_dx12.hpp"

namespace {
constexpr std::uint32_t GRID_CELLS = 128;
constexpr float GRID_SPACING = 0.25f;
constexpr float ORIGIN_EXTENT = 24.0f;
constexpr std::uint32_t MATERIAL_MODULO = 8;
constexpr std::uint32_t DEFAULT_COST = 24;

constexpr std::uint32_t SENTINEL = 0xDEADBEEFu;

struct Options {
  std::filesystem::path mega;
  std::filesystem::path wave;
  std::string output = "radiance";
  std::uint32_t rays = static_cast<std::uint32_t>(yiri::bench::RAY_COUNT);
  std::uint32_t cost = DEFAULT_COST;
  std::optional<std::uint32_t> cost2;
  std::size_t iters = 200;
  std::size_t warmup = 50;
  bool stages = true;
  std::optional<std::filesystem::path> dump;
  std::optional<std::filesystem::path> against;
};

const char* const USAGE =
    "yiri_dx12_wave_smoke <megakernel prefix> <wavefront prefix> [options]\n"
    "  prefix: the -o of yiric --target dxil [--schedule megakernel] -o <prefix>\n"
    "  --output <name>    output buffer to compare (default radiance)\n"
    "  --rays <n>         number of rays (default 1048576, as in the benchmark)\n"
    "  --cost <n>         shading_cost[0] (default 24; only path_trace_heavy reads it)\n"
    "  --cost2 <n>        second pass: run and compare both schedules again with shading_cost[0] = n\n"
    "                     (output and ray state stay as the first pass left them)\n"
    "  --iters <n>        timed iterations (default 200; 0 measures no time)\n"
    "  --warmup <n>       iterations before the timed ones (default 50)\n"
    "  --no-stages        do not print the time of each wavefront stage\n"
    "  --dump <prefix>    write the outputs of the first run to <prefix>.mega.f32 and <prefix>.wave.f32\n"
    "                     (little-endian float32, no header, in ray order)\n"
    "  --against <file>   compare both outputs with a float32 dump of the same form (for example from Vulkan)\n"
    "                     (printed only: it does not change the exit code; a file of another size is skipped)\n";

template <typename T>
T unwrap_dx(yiri::dx12::Result<T>&& r, const std::string& what) {
  if (!r.ok()) throw std::runtime_error(what + ": " + r.error);
  return std::move(r.value);
}

std::uint32_t parse_u32(const std::string& flag, const char* v) {
  char* end = nullptr;
  const unsigned long long n = std::strtoull(v, &end, 10);
  if (end == v || *end != '\0' || n > 0xFFFFFFFFull) {
    throw std::runtime_error(flag + ": not a number: " + v);
  }
  return static_cast<std::uint32_t>(n);
}

Options parse(int argc, char** argv) {
  Options o;
  std::vector<std::string> pos;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto value = [&]() -> const char* {
      if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
      return argv[++i];
    };
    if (a == "--output") o.output = value();
    else if (a == "--rays") o.rays = parse_u32(a, value());
    else if (a == "--cost") o.cost = parse_u32(a, value());
    else if (a == "--cost2") o.cost2 = parse_u32(a, value());
    else if (a == "--iters") o.iters = parse_u32(a, value());
    else if (a == "--warmup") o.warmup = parse_u32(a, value());
    else if (a == "--no-stages") o.stages = false;
    else if (a == "--dump") o.dump = std::filesystem::path(value());
    else if (a == "--against") o.against = std::filesystem::path(value());
    else if (a == "-h" || a == "--help") {
      std::cout << USAGE;
      std::exit(0);
    } else if (!a.empty() && a[0] == '-') throw std::runtime_error("unknown option: " + a);
    else pos.push_back(a);
  }
  if (pos.size() != 2) throw std::runtime_error(std::string("two prefixes are needed\n") + USAGE);
  o.mega = pos[0];
  o.wave = pos[1];
  if (o.rays == 0) throw std::runtime_error("--rays must be at least 1");
  return o;
}

std::string read_text(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw std::runtime_error("cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::filesystem::path manifest_of(const std::filesystem::path& prefix) {
  return std::filesystem::path(prefix.string() + ".yiri.json");
}

yiri::KernelManifest load_kernel(const std::filesystem::path& prefix) {
  const auto path = manifest_of(prefix);
  if (!std::filesystem::exists(path)) {
    throw std::runtime_error("there is no manifest " + path.string() +
                             "\n  compile the kernel first: yiric <k.yiri> --target dxil"
                             " [--schedule megakernel] -o <prefix>");
  }
  yiri::Manifest m;
  std::string err;
  if (!yiri::Manifest::from_json(read_text(path), m, err)) {
    throw std::runtime_error(path.string() + ": " + err);
  }
  if (m.kernels.empty()) throw std::runtime_error(path.string() + " has no kernel");
  return m.kernels.front();
}

std::uint32_t output_stride(const yiri::KernelManifest& k, const std::string& name) {
  for (const auto& b : k.bindings) {
    if (b.name != name) continue;
    if (b.kind != "buffer") throw std::runtime_error("`" + name + "` is not a buffer");
    if (!b.stride || *b.stride == 0 || *b.stride % 4 != 0) {
      throw std::runtime_error("`" + name + "` has no stride, or one that is not a multiple of 4");
    }
    return *b.stride;
  }
  throw std::runtime_error("kernel `" + k.name + "` has no binding `" + name + "` (--output)");
}

std::vector<float> as_floats(const std::vector<std::uint8_t>& bytes) {
  std::vector<float> f(bytes.size() / 4);
  if (!f.empty()) std::memcpy(f.data(), bytes.data(), f.size() * 4);
  return f;
}

std::size_t count_sentinel(const std::vector<float>& v) {
  std::size_t n = 0;
  for (const float x : v) {
    std::uint32_t u = 0;
    std::memcpy(&u, &x, 4);
    if (u == SENTINEL) ++n;
  }
  return n;
}

std::size_t count_bit_diff(const std::vector<float>& a, const std::vector<float>& b) {
  std::size_t n = 0;
  const std::size_t m = std::min(a.size(), b.size());
  for (std::size_t i = 0; i < m; ++i) {
    if (std::memcmp(&a[i], &b[i], 4) != 0) ++n;
  }
  return n + (a.size() > b.size() ? a.size() - b.size() : b.size() - a.size());
}

std::uint64_t fnv1a(const std::vector<float>& v) {
  std::uint64_t h = 1469598103934665603ull;
  const auto* p = reinterpret_cast<const std::uint8_t*>(v.data());
  for (std::size_t i = 0; i < v.size() * 4; ++i) {
    h ^= p[i];
    h *= 1099511628211ull;
  }
  return h;
}

std::vector<double> component_means(const std::vector<float>& v, std::uint32_t comps) {
  std::vector<double> sum(comps, 0.0);
  const std::size_t n = comps ? v.size() / comps : 0;
  for (std::size_t i = 0; i < n; ++i) {
    for (std::uint32_t c = 0; c < comps; ++c) sum[c] += static_cast<double>(v[i * comps + c]);
  }
  for (auto& s : sum) s = n ? s / static_cast<double>(n) : 0.0;
  return sum;
}

void print_means(const char* label, const std::vector<float>& v, std::uint32_t comps) {
  const auto m = component_means(v, comps);
  std::cout << "  " << label << " mean per component: (";
  for (std::size_t c = 0; c < m.size(); ++c) {
    std::cout << (c ? ", " : "") << std::fixed << std::setprecision(6) << m[c];
  }
  std::cout << ")  fnv1a " << std::hex << std::setw(16) << std::setfill('0') << fnv1a(v)
            << std::dec << std::setfill(' ') << "\n"
            << std::defaultfloat;
}

void print_equivalence(const std::string& indent, const yiri::bench::Equivalence& e,
                       std::size_t words) {
  std::cout << indent << "equivalence: " << e.over_tolerance << " of " << words
            << " floats differ by more than 1e-3\n";
  std::cout << indent << "bit-identical: " << (words - e.not_bit_identical) << " of " << words
            << " (" << e.not_bit_identical << " not bit-identical, max abs diff " << std::scientific
            << std::setprecision(3) << e.max_diff << ")\n"
            << std::defaultfloat << std::setprecision(6);
}

void write_f32(const std::filesystem::path& p, const std::vector<float>& v) {
  if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  if (!out) throw std::runtime_error("cannot write " + p.string());
  out.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * 4));
  if (!out) throw std::runtime_error("writing failed: " + p.string());
}

std::vector<float> read_f32(const std::filesystem::path& p) {
  const std::string raw = read_text(p);
  if (raw.size() % 4 != 0) throw std::runtime_error(p.string() + ": the size is not a multiple of 4");
  std::vector<float> v(raw.size() / 4);
  if (!v.empty()) std::memcpy(v.data(), raw.data(), raw.size());
  return v;
}

void print_schedule(const char* what, const std::filesystem::path& prefix,
                    const yiri::dx12::StagedKernel& k) {
  std::cout << what << ": " << prefix.string() << "\n";
  std::cout << "  " << k.schedule << " schedule: " << k.stages.size() << " stage(s)";
  if (k.schedule == "wavefront") {
    std::cout << " over " << k.bounces << " bounces";
    if (k.sort) std::cout << ", sort " << *k.sort;
    if (k.fused) std::cout << ", fused";
  }
  std::cout << ", " << k.frame_order().size() << " step(s) per frame\n";
  if (k.schedule != "wavefront") return;
  for (const auto& s : k.stages) {
    const char* disp = s.dispatch == "queue" ? "indirect" : s.dispatch.c_str();
    std::cout << "    " << std::left << std::setw(36) << s.entry << std::right
              << " dispatch=" << std::left << std::setw(8) << disp << std::right
              << (s.per_bounce ? "per bounce" : "once") << "\n";
  }
}

void print_generated(const yiri::KernelManifest& k, std::uint32_t rays) {
  yiri::HostRequest req;
  req.ray_count = rays;
  req.bounces = k.bounces.value_or(1);
  yiri::HostPlan plan;
  std::string err;
  if (!yiri::plan_kernel(k, req, plan, err)) throw std::runtime_error("plan_kernel: " + err);
  bool any = false;
  for (const auto& b : plan.buffers) {
    if (!b.generated) continue;
    if (!any) std::cout << "  generated buffers (plan_kernel):\n";
    any = true;
    std::cout << "    " << std::left << std::setw(36) << b.name << std::right << " "
              << std::left << std::setw(8) << b.domain.value_or("single") << std::right
              << std::setw(9) << b.count << " x " << std::setw(3) << b.stride.value_or(0)
              << " B = " << b.bytes << " B\n";
  }
}

}

int main(int argc, char** argv) {
  try {
    const Options opt = parse(argc, argv);

    const auto mega_k = load_kernel(opt.mega);
    const auto wave_k = load_kernel(opt.wave);
    if (mega_k.schedule != "megakernel") {
      throw std::runtime_error("the first prefix is not a megakernel (`" + mega_k.schedule +
                               "`): give the output of yiric ... --schedule megakernel first");
    }
    if (wave_k.schedule != "wavefront") {
      throw std::runtime_error("the second prefix is not a wavefront kernel (`" + wave_k.schedule +
                               "`): give a @wavefront kernel compiled without --schedule");
    }
    if (mega_k.name != wave_k.name) {
      throw std::runtime_error("the two prefixes hold different kernels: `" + mega_k.name + "` / `" + wave_k.name +
                               "`");
    }
    if (wave_k.sort && *wave_k.sort == "none" && !wave_k.fused) {
      throw std::runtime_error("sort: none, but the stages are not fused: this output comes from an old yiric");
    }
    const std::uint32_t out_stride = output_stride(mega_k, opt.output);
    if (output_stride(wave_k, opt.output) != out_stride) {
      throw std::runtime_error("the stride of `" + opt.output + "` differs between the two schedules");
    }
    for (const auto* k : {&mega_k, &wave_k}) {
      const std::uint32_t gx = k->numthreads[0] ? k->numthreads[0] : 1;
      const std::uint64_t groups = (static_cast<std::uint64_t>(opt.rays) + gx - 1) / gx;
      if (groups > static_cast<std::uint64_t>(D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION)) {
        throw std::runtime_error("--rays " + std::to_string(opt.rays) + " needs " +
                                 std::to_string(groups) + " groups, more than the D3D12 limit of 65535");
      }
    }

    auto device = unwrap_dx(yiri::dx12::Device::create(), "Device::create");
    std::cout << "adapter: " << device.adapter_name << "\n";
    std::cout << "raytracing: " << device.raytracing_tier << "\n";
    auto queue = unwrap_dx(yiri::dx12::Queue::create(device), "Queue::create");
    {
      UINT64 freq = 0;
      if (SUCCEEDED(queue.raw()->GetTimestampFrequency(&freq))) {
        std::cout << "timestamp frequency: " << freq << " Hz\n";
      }
    }

    const auto scene = yiri::bench::checkered_grid(GRID_CELLS, GRID_SPACING);
    const std::size_t tri_count = scene.indices.size() / 3;
    std::cout << "scene: " << scene.vertices.size() << " vertices, " << tri_count
              << " triangles (checkered_grid(" << GRID_CELLS << ", " << GRID_SPACING << "))\n";
    auto accel = unwrap_dx(yiri::dx12::Accel::build(device, queue, scene.vertices, scene.indices),
                           "Accel::build");

    const auto origins = yiri::bench::ray_origins(opt.rays, ORIGIN_EXTENT);
    auto origin_buf = unwrap_dx(
        yiri::dx12::upload_buffer(device, queue, origins.data(),
                                  origins.size() * sizeof(origins[0]), sizeof(origins[0])),
        "origins upload");

    std::vector<std::uint32_t> material_ids(std::max<std::size_t>(opt.rays, tri_count));
    for (std::size_t i = 0; i < material_ids.size(); ++i) {
      material_ids[i] = static_cast<std::uint32_t>(i) % MATERIAL_MODULO;
    }
    auto material_buf = unwrap_dx(
        yiri::dx12::upload_buffer(device, queue, material_ids.data(),
                                  material_ids.size() * sizeof(std::uint32_t), 4),
        "material_ids upload");

    const std::uint32_t cost = opt.cost;
    auto cost_buf =
        unwrap_dx(yiri::dx12::upload_buffer(device, queue, &cost, sizeof(cost), 4), "cost upload");

    const std::size_t words = static_cast<std::size_t>(opt.rays) * (out_stride / 4);
    const std::size_t out_bytes = words * 4;
    const std::vector<std::uint32_t> sentinel(words, SENTINEL);
    auto mega_out = unwrap_dx(
        yiri::dx12::upload_buffer(device, queue, sentinel.data(), out_bytes, out_stride),
        "mega output");
    auto wave_out = unwrap_dx(
        yiri::dx12::upload_buffer(device, queue, sentinel.data(), out_bytes, out_stride),
        "wave output");

    std::cout << "rays: " << opt.rays << ", output `" << opt.output << "` stride " << out_stride
              << " (" << words << " floats), shading cost " << opt.cost << "\n";

    auto build = [&](const std::filesystem::path& prefix, const yiri::dx12::Buffer& out) {
      yiri::dx12::HostResources host{};
      host.tlas = accel.tlas_va;
      host.named["origins"] = &origin_buf;
      host.named["material_ids"] = &material_buf;
      host.named["shading_cost"] = &cost_buf;
      host.named[opt.output] = &out;
      host.ray_count = opt.rays;
      const auto dir = prefix.has_parent_path() ? prefix.parent_path() : std::filesystem::path(".");
      return unwrap_dx(yiri::dx12::StagedKernel::build(device, manifest_of(prefix).string(),
                                                       dir.string(), prefix.filename().string(),
                                                       host),
                       "StagedKernel::build(" + prefix.string() + ")");
    };
    auto mega = build(opt.mega, mega_out);
    auto wave = build(opt.wave, wave_out);
    print_schedule("megakernel", opt.mega, mega);
    print_schedule("wavefront", opt.wave, wave);
    print_generated(wave_k, opt.rays);

    const auto mega_seq = unwrap_dx(mega.frame_sequence(), "mega frame_sequence");
    const auto wave_seq = unwrap_dx(wave.frame_sequence(), "wave frame_sequence");

    auto read_out = [&](const yiri::dx12::Buffer& b, const char* what) {
      return as_floats(unwrap_dx(yiri::dx12::read_buffer(device, queue, b, out_bytes), what));
    };

    std::cout << "\n[run] one frame each, outputs pre-filled with 0x" << std::hex << SENTINEL
              << std::dec << "\n";
    const double mega_first = unwrap_dx(queue.run_sequence_gpu(device, mega_seq), "mega run");
    const auto a = read_out(mega_out, "mega read_buffer");
    const double wave_first = unwrap_dx(queue.run_sequence_gpu(device, wave_seq), "wave run");
    const auto b = read_out(wave_out, "wave read_buffer");
    std::cout << "  first frame (GPU): megakernel " << std::fixed << std::setprecision(4)
              << mega_first << " ms, wavefront " << wave_first << " ms\n"
              << std::defaultfloat;

    const std::size_t mega_unwritten = count_sentinel(a);
    const std::size_t wave_unwritten = count_sentinel(b);
    std::cout << "  unwritten: megakernel " << mega_unwritten << ", wavefront " << wave_unwritten
              << " of " << words << " floats\n";
    const std::uint32_t comps = out_stride / 4;
    print_means("megakernel", a, comps);
    print_means("wavefront ", b, comps);
    const auto eq = yiri::bench::compare_outputs(a.data(), b.data(), std::min(a.size(), b.size()));
    print_equivalence("  ", eq, words);

    std::vector<yiri::dx12::Step> mega_last = mega_seq;
    std::vector<yiri::dx12::Step> wave_last = wave_seq;
    std::vector<float> a_last = a;
    std::vector<float> b_last = b;
    std::size_t over2 = 0;
    std::optional<yiri::dx12::Buffer> cost2_buf;
    if (opt.cost2) {
      const std::uint32_t c2 = *opt.cost2;
      cost2_buf = unwrap_dx(yiri::dx12::upload_buffer(device, queue, &c2, sizeof(c2), 4), "cost2 upload");
      yiri::dx12::BindingOverrides ov;
      ov.named["shading_cost"] = &*cost2_buf;
      const std::uint32_t mset = unwrap_dx(mega.add_binding_set(device, ov), "mega add_binding_set");
      const std::uint32_t wset = unwrap_dx(wave.add_binding_set(device, ov), "wave add_binding_set");
      mega_last = unwrap_dx(mega.frame_sequence(mset, {}), "mega frame_sequence (cost2)");
      wave_last = unwrap_dx(wave.frame_sequence(wset, {}), "wave frame_sequence (cost2)");
      std::cout << "\n[run] second pass, shading cost " << c2
                << " (outputs and wavefront ray state as the first pass left them)\n";
      (void)unwrap_dx(queue.run_sequence_gpu(device, mega_last), "mega run (cost2)");
      a_last = read_out(mega_out, "mega read_buffer (cost2)");
      (void)unwrap_dx(queue.run_sequence_gpu(device, wave_last), "wave run (cost2)");
      b_last = read_out(wave_out, "wave read_buffer (cost2)");
      const std::size_t mega_changed = count_bit_diff(a, a_last);
      const std::size_t wave_changed = count_bit_diff(b, b_last);
      std::cout << "  changed vs first pass: megakernel " << mega_changed << ", wavefront "
                << wave_changed << " of " << words << " floats\n";
      if (mega_changed == 0 && wave_changed == 0) {
        std::cout << "  (neither output changed -- expected only if the kernel does not read"
                     " shading_cost; otherwise the second pass did not run)\n";
      }
      print_means("megakernel", a_last, comps);
      print_means("wavefront ", b_last, comps);
      const auto eq2 = yiri::bench::compare_outputs(a_last.data(), b_last.data(),
                                                    std::min(a_last.size(), b_last.size()));
      print_equivalence("  ", eq2, words);
      over2 = eq2.over_tolerance;
    }

    if (opt.iters > 0) {
      for (std::size_t i = 0; i < opt.warmup; ++i) {
        (void)unwrap_dx(queue.run_sequence_gpu(device, mega_seq), "mega warmup");
        (void)unwrap_dx(queue.run_sequence_gpu(device, wave_seq), "wave warmup");
      }
      std::vector<double> ms_mega, ms_wave;
      ms_mega.reserve(opt.iters);
      ms_wave.reserve(opt.iters);
      for (std::size_t i = 0; i < opt.iters; ++i) {
        ms_mega.push_back(unwrap_dx(queue.run_sequence_gpu(device, mega_seq), "mega timed"));
        ms_wave.push_back(unwrap_dx(queue.run_sequence_gpu(device, wave_seq), "wave timed"));
      }
      const auto m = yiri::bench::summarize(std::move(ms_mega));
      const auto w = yiri::bench::summarize(std::move(ms_wave));
      std::cout << "\n[time] GPU timestamps, " << opt.iters << " frames each after " << opt.warmup
                << " warm-up pairs, alternating\n";
      std::cout << "  " << std::left << std::setw(12) << "schedule" << std::right << std::setw(12)
                << "min (ms)" << std::setw(14) << "median (ms)" << "\n";
      std::cout << std::fixed << std::setprecision(4);
      std::cout << "  " << std::left << std::setw(12) << "megakernel" << std::right
                << std::setw(12) << m.min << std::setw(14) << m.median << "\n";
      std::cout << "  " << std::left << std::setw(12) << "wavefront" << std::right
                << std::setw(12) << w.min << std::setw(14) << w.median << "\n";
      std::cout << "  mega/wave (min): " << std::setprecision(2) << (m.min / w.min)
                << "x  (>1 means the wavefront is faster)\n"
                << std::defaultfloat;
    }

    if (opt.stages) {
      const auto per = unwrap_dx(queue.run_sequence_timed(device, wave_seq), "wave timed stages");
      const auto& order = wave.frame_order();
      std::cout << "\n[stages] wavefront, one frame, a timestamp after every step (GPU ms)\n";
      double total = 0.0, single = 0.0;
      for (std::size_t i = 0; i < per.size() && i < order.size(); ++i) {
        const yiri::dx12::Stage* st = nullptr;
        for (const auto& cand : wave.stages) {
          if (cand.entry == order[i]) {
            st = &cand;
            break;
          }
        }
        const bool one = st && st->dispatch == "single";
        total += per[i];
        if (one) single += per[i];
        std::cout << "  " << std::setw(3) << i << " " << std::left << std::setw(36) << order[i]
                  << std::right << std::fixed << std::setprecision(4) << std::setw(9) << per[i]
                  << " ms" << (st && st->dispatch == "queue" ? "  indirect" : "")
                  << (one ? "  single" : "") << "\n"
                  << std::defaultfloat;
      }
      std::cout << "  total " << std::fixed << std::setprecision(4) << total << " ms, single-thread "
                << "steps " << single << " ms\n"
                << std::defaultfloat;
    }

    (void)unwrap_dx(queue.run_sequence_gpu(device, mega_last), "mega repeat");
    (void)unwrap_dx(queue.run_sequence_gpu(device, wave_last), "wave repeat");
    const auto a2 = read_out(mega_out, "mega read_buffer (repeat)");
    const auto b2 = read_out(wave_out, "wave read_buffer (repeat)");
    const std::size_t mega_drift = count_bit_diff(a_last, a2);
    const std::size_t wave_drift = count_bit_diff(b_last, b2);
    std::cout << "\n[repeat] first frame vs last frame: megakernel " << mega_drift
              << ", wavefront " << wave_drift << " floats changed\n";

    if (opt.dump) {
      const auto pm = std::filesystem::path(opt.dump->string() + ".mega.f32");
      const auto pw = std::filesystem::path(opt.dump->string() + ".wave.f32");
      write_f32(pm, a);
      write_f32(pw, b);
      std::cout << "\n[dump] " << pm.string() << ", " << pw.string() << " (" << words
                << " float32 each, little-endian, no header)\n";
    }

    if (opt.against) {
      const auto ref = read_f32(*opt.against);
      std::cout << "\n[against] " << opt.against->string() << " (" << ref.size() << " floats)\n";
      if (ref.size() != words) {
        std::cout << "  size mismatch: expected " << words << " floats -- not compared\n";
        std::cerr << "yiri_dx12_wave_smoke: warning: --against has " << ref.size() << " floats, expected "
                  << words << " -- not compared (the verdict does not use --against)\n";
      } else {
        std::cout << "  megakernel vs file:\n";
        print_equivalence("    ", yiri::bench::compare_outputs(a.data(), ref.data(), words), words);
        std::cout << "  wavefront vs file:\n";
        print_equivalence("    ", yiri::bench::compare_outputs(b.data(), ref.data(), words), words);
      }
    }

    const long long dbg = yiri::dx12::debug_layer_report(device, "yiri_dx12_wave_smoke");
    const bool pass = mega_unwritten == 0 && wave_unwritten == 0 && eq.over_tolerance == 0 &&
                      over2 == 0 && mega_drift == 0 && wave_drift == 0 && dbg <= 0;
    std::cout << "\nVERDICT: " << (pass ? "PASS" : "FAIL");
    if (pass) {
      std::cout << (eq.not_bit_identical == 0 ? " (bit-identical)"
                                              : " (within 1e-3, not bit-identical)");
      if (opt.cost2) std::cout << " (second pass: within 1e-3)";
    } else {
      std::cout << " --";
      if (mega_unwritten || wave_unwritten) std::cout << " unwritten output;";
      if (eq.over_tolerance) std::cout << " schedules disagree;";
      if (over2) std::cout << " schedules disagree on the second pass;";
      if (mega_drift || wave_drift) std::cout << " output changed between runs;";
      if (dbg > 0) std::cout << " D3D12 debug layer messages;";
    }
    std::cout << "\n";
    return pass ? 0 : 1;
  } catch (const std::exception& e) {
    std::cerr << "yiri_dx12_wave_smoke: " << e.what() << "\n";
    return 2;
  }
}

#endif
