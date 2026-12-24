#include "yiri/bench.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace yiri::bench {
namespace {

struct Case {
  const char* name;
  const char* yiri;
  const char* hlsl;
  const char* entry;
  std::uint64_t out_elem;
};

constexpr Case kCases[] = {
    {"visibility", "visibility.yiri", "control/visibility_control.hlsl", "trace_visibility", 4},
    {"reflect_gi", "reflect_gi.yiri", "control/reflect_gi_control.hlsl", "trace_gi", 16},
    {"path_trace_wavefront", "path_trace_wavefront.yiri", "control/path_trace_control.hlsl",
     "path_trace", 16},
};

struct ScheduleCase {
  const char* name;
  const char* source;
  const char* output;
  std::uint64_t out_elem;
  const char* note;
  const std::uint32_t* sweep;
  std::size_t sweep_n;
  bool stochastic;
};

constexpr std::uint32_t kHeavySweep[] = {24, 60, 120, 240, 480, 960};

constexpr ScheduleCase kScheduleCases[] = {
    {"path_trace", "path_trace_wavefront.yiri", "radiance", 16,
     "trivial shading (a few ALU ops per hit)", nullptr, 0, false},
    {"path_trace_nosort", "path_trace_nosort.yiri", "radiance", 16,
     "same algorithm as path_trace, sort: none (generate and shade in one stage)", nullptr, 0, false},
    {"path_trace_heavy", "path_trace_heavy.yiri", "radiance", 16,
     "shading cost diverges by material; sweeping the cost to find the crossover", kHeavySweep,
     sizeof(kHeavySweep) / sizeof(kHeavySweep[0]), false},
    {"path_trace_random", "path_trace_random.yiri", "radiance", 16,
     "hemisphere sampling, so the two schedules agree in the mean and not per ray",
     nullptr, 0, true},
};

std::string_view entry_suffix(const std::string& entry) {
  const auto pos = entry.rfind('_');
  if (pos == std::string::npos) return entry;
  return std::string_view(entry).substr(pos + 1);
}

#ifdef _WIN32
std::wstring to_wide(const std::string& s) {
  if (s.empty()) return L"";
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 1) return L"";
  std::wstring w(static_cast<std::size_t>(n - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
  return w;
}

std::wstring quote_win(const std::wstring& s) {
  if (s.find_first_of(L" \t\"") == std::wstring::npos) return s;
  std::wstring o = L"\"";
  for (wchar_t c : s) {
    if (c == L'"') o += L"\\\"";
    else o += c;
  }
  o += L'"';
  return o;
}
#endif

}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("cannot read " + path.string());
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_text(const std::filesystem::path& path, std::string_view data) {
  std::ofstream out(path, std::ios::binary);
  if (!out) throw std::runtime_error("cannot write " + path.string());
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::filesystem::path executable_path() {
#ifdef _WIN32
  wchar_t buf[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n == 0) throw std::runtime_error("cannot locate self");
  return std::filesystem::path(std::wstring(buf, n));
#else
  char buf[4096];
  const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n < 0) throw std::runtime_error("cannot locate self");
  buf[n] = 0;
  return std::filesystem::path(buf);
#endif
}

std::filesystem::path repo_root() {
  std::vector<std::filesystem::path> starts;
  starts.push_back(std::filesystem::current_path());
  try {
    starts.push_back(executable_path().parent_path());
  } catch (...) {
  }
  for (auto p : starts) {
    for (int i = 0; i < 8; ++i) {
      if (std::filesystem::exists(p / "bench" / "kernels") &&
          std::filesystem::exists(p / "examples" / "view-primary.yiri")) {
        return p;
      }
      if (!p.has_parent_path() || p.parent_path() == p) break;
      p = p.parent_path();
    }
  }
  throw std::runtime_error("cannot find repo root (bench/kernels + examples/view-primary.yiri)");
}

std::filesystem::path yiric_path() {
  if (const char* env = std::getenv("YIRI_YIRIC")) {
    std::filesystem::path p(env);
#ifdef _WIN32
    if (!std::filesystem::exists(p) && p.extension().empty()) {
      auto with_exe = p;
      with_exe += ".exe";
      if (std::filesystem::exists(with_exe)) p = with_exe;
    }
#endif
    if (!std::filesystem::exists(p)) {
      throw std::runtime_error("YIRI_YIRIC does not exist: " + p.string());
    }
    return p;
  }
  const auto dir = executable_path().parent_path();
#ifdef _WIN32
  const auto cand = dir / "yiric.exe";
#else
  const auto cand = dir / "yiric";
#endif
  if (std::filesystem::exists(cand)) return cand;
  throw std::runtime_error("yiric not found at " + cand.string() +
                           " — set YIRI_YIRIC or place yiric next to yiri_bench");
}

ProcessResult run_process(const std::filesystem::path& exe, const std::vector<std::string>& args,
                          const std::filesystem::path& cwd) {
  static std::atomic<std::uint64_t> seq{0};
  const auto id = seq++;
#ifdef _WIN32
  const auto self_pid = static_cast<std::uint64_t>(GetCurrentProcessId());
#else
  const auto self_pid = static_cast<std::uint64_t>(getpid());
#endif
  const auto tmp = std::filesystem::temp_directory_path();
  const std::string tag = std::to_string(self_pid) + "-" + std::to_string(id);
  const auto outp = tmp / ("yiri-bench-out-" + tag + ".txt");
  const auto errp = tmp / ("yiri-bench-err-" + tag + ".txt");

  ProcessResult r;
#ifdef _WIN32
  std::wstring cmd = quote_win(exe.wstring());
  for (const auto& a : args) {
    cmd += L' ';
    cmd += quote_win(to_wide(a));
  }
  std::wstring cwd_w = cwd.empty() ? std::wstring() : cwd.wstring();

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE hOut = CreateFileW(outp.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
  HANDLE hErr = CreateFileW(errp.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
  if (hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE) {
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
    std::error_code ec;
    std::filesystem::remove(outp, ec);
    std::filesystem::remove(errp, ec);
    throw std::runtime_error("cannot create process log files");
  }

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = hOut;
  si.hStdError = hErr;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION pi{};
  std::wstring mutable_cmd = cmd;
  const wchar_t* app = nullptr;
  std::wstring app_s;
  if (exe.is_absolute()) {
    app_s = exe.wstring();
    app = app_s.c_str();
  }
  const BOOL ok = CreateProcessW(app, mutable_cmd.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                 cwd_w.empty() ? nullptr : cwd_w.c_str(), &si, &pi);
  CloseHandle(hOut);
  CloseHandle(hErr);
  if (!ok) {
    std::filesystem::remove(outp);
    std::filesystem::remove(errp);
    throw std::runtime_error("cannot run " + exe.string());
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  r.exit_code = static_cast<int>(code);
#else
  const pid_t pid = fork();
  if (pid < 0) throw std::runtime_error("fork failed");
  if (pid == 0) {
    if (!cwd.empty()) {
      if (chdir(cwd.string().c_str()) != 0) _exit(127);
    }
    const int fdout = open(outp.string().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const int fderr = open(errp.string().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fdout < 0 || fderr < 0) _exit(127);
    dup2(fdout, STDOUT_FILENO);
    dup2(fderr, STDERR_FILENO);
    close(fdout);
    close(fderr);
    std::vector<std::string> storage;
    storage.push_back(exe.string());
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : storage) argv.push_back(s.data());
    argv.push_back(nullptr);
    if (exe.is_absolute()) execv(exe.string().c_str(), argv.data());
    else execvp(exe.string().c_str(), argv.data());
    _exit(127);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  if (WIFEXITED(status)) r.exit_code = WEXITSTATUS(status);
  else r.exit_code = 1;
#endif

  if (std::filesystem::exists(outp)) {
    r.out = read_text(outp);
    std::filesystem::remove(outp);
  }
  if (std::filesystem::exists(errp)) {
    r.err = read_text(errp);
    std::filesystem::remove(errp);
  }
  return r;
}

void compile_yiri(const std::filesystem::path& root, const std::filesystem::path& src,
                  const std::filesystem::path& out_prefix, Schedule schedule) {
  std::vector<std::string> args{src.string(), "--target", "spirv", "-o", out_prefix.string()};
  if (schedule == Schedule::Megakernel) {
    args.insert(args.end(), {"--schedule", "megakernel"});
  }
  const auto st = run_process(yiric_path(), args, root);
  if (st.exit_code != 0) {
    throw std::runtime_error("yiric failed for " + src.string() + ":\n" + st.err);
  }
}

void compile_yiri_dxil(const std::filesystem::path& root, const std::filesystem::path& src,
                       const std::filesystem::path& out_prefix) {
  const auto st = run_process(yiric_path(),
                              {src.string(), "--target", "dxil", "--schedule", "megakernel", "-o",
                               out_prefix.string()},
                              root);
  if (st.exit_code != 0) {
    throw std::runtime_error("yiric failed to emit DXIL for " + src.string() + ":\n" + st.err);
  }
}

namespace {
std::filesystem::path find_on_path(const std::string& name) {
  const char* path = std::getenv("PATH");
  if (!path) return {};
#ifdef _WIN32
  constexpr char sep = ';';
#else
  constexpr char sep = ':';
#endif
  std::string_view rest(path);
  while (true) {
    const auto cut = rest.find(sep);
    std::string dir(rest.substr(0, cut));
    if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
    if (!dir.empty()) {
      std::error_code ec;
#ifdef _WIN32
      const auto exe = std::filesystem::path(dir) / (name + ".exe");
      if (std::filesystem::is_regular_file(exe, ec)) return exe;
#endif
      const auto plain = std::filesystem::path(dir) / name;
      if (std::filesystem::is_regular_file(plain, ec)) return plain;
    }
    if (cut == std::string_view::npos) break;
    rest.remove_prefix(cut + 1);
  }
  return {};
}

}

std::filesystem::path dxc_path() {
  if (const char* env = std::getenv("YIRI_DXC"); env && env[0]) {
    const std::filesystem::path p(env);
    if (!std::filesystem::exists(p)) throw std::runtime_error("YIRI_DXC does not exist: " + p.string());
    return p;
  }
  if (auto p = find_on_path("dxc"); !p.empty()) return p;
  if (const char* sdk = std::getenv("VULKAN_SDK"); sdk && sdk[0]) {
    for (const auto* sub : {"Bin/dxc.exe", "Bin/dxc", "bin/dxc"}) {
      const auto p = std::filesystem::path(sdk) / sub;
      if (std::filesystem::exists(p)) return p;
    }
  }
  throw std::runtime_error(
      "dxc not found (needed for the hand-written HLSL controls): set YIRI_DXC, put dxc on PATH, "
      "or set VULKAN_SDK");
}

void compile_control(const std::filesystem::path& src, const std::string& entry,
                     const std::filesystem::path& out, ControlTarget target) {
  std::vector<std::string> args{src.string(), "-T", "cs_6_5", "-E", entry, "-HV", "2021"};
  if (target == ControlTarget::Spirv) {
    args.insert(args.end(), {"-spirv", "-fspv-target-env=vulkan1.3"});
  }
  args.insert(args.end(), {"-Fo", out.string()});
  const auto exe = dxc_path();
  const auto st = run_process(exe, args);
  if (st.exit_code != 0) {
    throw std::runtime_error("dxc failed for " + src.string() + " (" + exe.string() + "):\n" +
                             st.err + st.out);
  }
}

void check_sort_bucket_artifacts(const std::filesystem::path& out_dir, std::uint32_t buckets);

yiri::Manifest load_manifest(const std::filesystem::path& json) {
  yiri::Manifest m;
  std::string err;
  if (!yiri::Manifest::from_json(read_text(json), m, err)) {
    throw std::runtime_error(json.string() + ": " + err);
  }
  if (m.kernels.empty()) throw std::runtime_error(json.string() + " has no kernels");
  return m;
}

#if YIRI_HAS_VULKAN

template <typename Dispatch>
void settle(Dispatch&& dispatch) {
  constexpr std::size_t WINDOW = 16;
  constexpr std::size_t PROBE = 1024;
  constexpr double MIN_MS = 250.0;
  constexpr double MAX_MS = 2000.0;
  const bool diag = std::getenv("YIRI_BENCH_DIST") != nullptr;
  const char* probe_dir = std::getenv("YIRI_BENCH_SETTLE");
  std::vector<double> probe;
  if (probe_dir) probe.reserve(PROBE);
  double first = 0;
  double best = std::numeric_limits<double>::max();
  double elapsed = 0;
  std::size_t stopped_at = 0;
  std::vector<double> w(WINDOW);
  for (std::size_t done = 0;; done += WINDOW) {
    if (probe_dir != nullptr ? (done >= PROBE) : (elapsed >= MAX_MS)) break;
    for (std::size_t i = 0; i < WINDOW; ++i) {
      w[i] = dispatch();
      elapsed += w[i];
      if (probe_dir) probe.push_back(w[i]);
    }
    std::sort(w.begin(), w.end());
    const double window = w[WINDOW / 2];
    if (first == 0) first = window;
    if (window >= best * 0.995 && elapsed >= MIN_MS) {
      if (diag && stopped_at == 0) {
        std::fprintf(stderr, "[settle] %zu iters, %.1f ms, %.4f -> %.4f (converged)\n",
                     done + WINDOW, elapsed, first, window);
      }
      if (probe_dir == nullptr) return;
      if (stopped_at == 0) stopped_at = done + WINDOW;
    }
    if (window < best) best = window;
  }
  if (probe_dir != nullptr) {
    static int settle_index = 0;
    char path[512];
    std::snprintf(path, sizeof(path), "%s/settle-%02d.txt", probe_dir, settle_index++);
    if (std::FILE* f = std::fopen(path, "w")) {
      std::fprintf(f, "# shipped_rule_stopped_at %zu\n", stopped_at);
      for (double v : probe) std::fprintf(f, "%.6f\n", v);
      std::fclose(f);
    }
    return;
  }
  if (diag) std::fprintf(stderr, "[settle] %.1f ms cap, %.4f -> %.4f (gave up)\n", MAX_MS, first, best);
}

Measurement measure_single_pipeline(yiri::vk::Gpu& gpu, yiri::vk::Pipeline& pipeline,
                                    std::uint32_t groups) {
  settle([&] { return unwrap(pipeline.dispatch_timed(gpu, groups)); });
  std::vector<double> samples;
  samples.reserve(ITERATIONS);
  for (std::size_t i = 0; i < ITERATIONS; ++i) {
    samples.push_back(unwrap(pipeline.dispatch_timed(gpu, groups)));
  }
  return summarize(std::move(samples));
}

Measurement measure_sequence(yiri::vk::Gpu& gpu, const std::vector<yiri::vk::Step>& seq) {
  settle([&] { return unwrap(yiri::vk::run_sequence(gpu, seq)); });
  std::vector<double> samples;
  samples.reserve(ITERATIONS);
  for (std::size_t i = 0; i < ITERATIONS; ++i) {
    samples.push_back(unwrap(yiri::vk::run_sequence(gpu, seq)));
  }
  return summarize(std::move(samples));
}

struct PairMeasurement {
  Measurement a;
  Measurement b;
  std::vector<std::uint32_t> a_out;
  std::vector<std::uint32_t> b_out;
};

PairMeasurement measure_pair(yiri::vk::Gpu& gpu, Accel& accel, const yiri::vk::Buffer& origins,
                             const yiri::vk::Buffer& materials,
                             const std::filesystem::path& spirv_a,
                             const std::filesystem::path& spirv_b, const Case& c,
                             std::uint32_t groups) {
  const bool wants_materials = std::strcmp(c.name, "path_trace_wavefront") == 0;
  const auto build = [&](const std::filesystem::path& path) {
    const auto spirv = unwrap(yiri::vk::load_spirv(path.string()), "load_spirv");
    auto out_buf =
        must_buffer(gpu, static_cast<std::uint64_t>(RAY_COUNT) * c.out_elem,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false);
    std::vector<yiri::vk::Binding> bindings;
    bindings.push_back(yiri::vk::Binding::accel_as(accel.tlas));
    bindings.push_back(yiri::vk::Binding::storage(origins));
    bindings.push_back(yiri::vk::Binding::storage(out_buf));
    if (wants_materials) bindings.push_back(yiri::vk::Binding::storage(materials));
    auto pipeline = unwrap(yiri::vk::Pipeline::create(gpu, spirv, c.entry, bindings), "Pipeline");
    return std::pair{out_buf, std::move(pipeline)};
  };

  auto [out_a, pipe_a] = build(spirv_a);
  auto [out_b, pipe_b] = build(spirv_b);

  settle([&] {
    const double a = unwrap(pipe_a.dispatch_timed(gpu, groups));
    return std::min(a, unwrap(pipe_b.dispatch_timed(gpu, groups)));
  });
  std::vector<double> samples_a;
  std::vector<double> samples_b;
  samples_a.reserve(ITERATIONS);
  samples_b.reserve(ITERATIONS);
  for (std::size_t i = 0; i < ITERATIONS; ++i) {
    samples_a.push_back(unwrap(pipe_a.dispatch_timed(gpu, groups)));
    samples_b.push_back(unwrap(pipe_b.dispatch_timed(gpu, groups)));
  }

  const std::size_t words = (static_cast<std::size_t>(c.out_elem) / 4) * RAY_COUNT;
  PairMeasurement r;
  r.a_out = unwrap(gpu.read_back_staged<std::uint32_t>(out_a, words), "read_back");
  r.b_out = unwrap(gpu.read_back_staged<std::uint32_t>(out_b, words), "read_back");
  r.a = summarize(std::move(samples_a));
  r.b = summarize(std::move(samples_b));
  pipe_a.destroy();
  pipe_b.destroy();
  gpu.destroy_buffer(out_a);
  gpu.destroy_buffer(out_b);
  return r;
}

std::uint32_t bench_part_rays(const std::filesystem::path& manifest) {
  const char* mb = std::getenv("YIRI_BENCH_CACHE_MB");
  if (mb == nullptr) return 0;
  yiri::Manifest m;
  std::string err;
  if (!yiri::Manifest::from_json(read_text(manifest), m, err) || m.kernels.empty()) return 0;
  return static_cast<std::uint32_t>(yiri::part_rays_for_cache(m.kernels.front(), RAY_COUNT, std::strtoull(mb, nullptr, 10) << 20));
}

bool compare_one_schedule(yiri::vk::Gpu& gpu, const std::filesystem::path& root,
                          const std::filesystem::path& kernels, const std::filesystem::path& out_dir,
                          Accel& accel, const yiri::vk::Buffer& origins,
                          const yiri::vk::Buffer& materials, const ScheduleCase& c) {
  const auto src = kernels / c.source;
  std::cout << "\n  " << c.name << " — " << c.note << "\n";

  auto mega_out = must_buffer(gpu, static_cast<std::uint64_t>(RAY_COUNT) * c.out_elem,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              false);
  auto wave_out = must_buffer(gpu, static_cast<std::uint64_t>(RAY_COUNT) * c.out_elem,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              false);
  auto cost_buf = must_buffer(gpu, 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
  check(gpu.write_u32(cost_buf, 0, c.sweep_n ? c.sweep[0] : 24u));

  auto build = [&](const yiri::vk::Buffer& out_buf, const char* label, Schedule schedule,
                   std::uint32_t part_rays = 0) -> yiri::vk::StagedKernel {
    const std::string prefix = std::string(c.name) + "_sched_" + label;
    if (part_rays == 0) compile_yiri(root, src, out_dir / prefix, schedule);
    yiri::vk::HostResources host{};
    host.tlas = accel.tlas;
    host.named["origins"] = &origins;
    host.named["material_ids"] = &materials;
    host.named["shading_cost"] = &cost_buf;
    host.named[c.output] = &out_buf;
    host.ray_count = static_cast<std::uint32_t>(RAY_COUNT);
    host.part_rays = part_rays;
    return unwrap(yiri::vk::StagedKernel::build(gpu, (out_dir / (prefix + ".yiri.json")).string(),
                                               out_dir.string(), prefix, host),
                  "StagedKernel::build");
  };

  auto mega = build(mega_out, "megakernel", Schedule::Megakernel);
  auto wave = build(wave_out, "wavefront", Schedule::Auto);
  if (wave.schedule != "wavefront") {
    throw std::runtime_error(std::string(c.name) + " compiled as `" + wave.schedule +
                             "` instead of wavefront — is yiric stale? Rebuild yiric first.");
  }
  if (wave.sort && *wave.sort == "none" && !wave.fused) {
    throw std::runtime_error(std::string(c.name) +
                             " is sort: none but not fused — is yiric stale? Rebuild yiric.");
  }

  std::cout << "    " << mega.schedule << " schedule: " << mega.stages.size() << " stage(s)\n";
  std::cout << "    " << wave.schedule << " schedule: " << wave.stages.size() << " stages over "
            << wave.bounces << " bounces\n";
  for (const auto& s : wave.stages) {
    const auto entry = entry_suffix(s.entry);
    const char* disp = s.dispatch == "queue" ? "indirect" : s.dispatch.c_str();
    std::cout << "      " << std::left << std::setw(14) << entry
              << " dispatch=" << std::setw(6) << disp << std::right << " "
              << (s.per_bounce ? "per bounce" : "once") << "\n";
  }

  std::vector<std::uint32_t> weights;
  if (c.sweep_n == 0) weights.push_back(0);
  else weights.assign(c.sweep, c.sweep + c.sweep_n);

  const std::uint32_t part_rays = bench_part_rays(out_dir / (std::string(c.name) + "_sched_wavefront.yiri.json"));
  std::optional<yiri::vk::StagedKernel> in_parts;
  std::vector<yiri::vk::Step> parts_seq;
  if (part_rays != 0) {
    in_parts = build(wave_out, "wavefront", Schedule::Auto, part_rays);
    parts_seq = unwrap(in_parts->frame_sequence(), "parts frame_sequence");
  }

  std::cout << "    " << std::setw(14) << "shading cost" << std::setw(18) << "megakernel (ms)"
            << std::setw(18) << "wavefront (ms)" << std::setw(12) << "speed ratio";
  if (in_parts) std::cout << "   in parts of " << part_rays << " rays (ms)";
  std::cout << "\n" << std::flush;

  const auto mega_seq = unwrap(mega.frame_sequence(), "mega frame_sequence");
  const auto wave_seq = unwrap(wave.frame_sequence(), "wave frame_sequence");
  std::optional<std::uint32_t> crossover;

  const std::size_t words = (static_cast<std::size_t>(c.out_elem) / 4) * RAY_COUNT;

  Equivalence eq;
  bool equivalent = true;
  std::uint32_t bad_w = 0;
  bool have_bad = false;

  bool broke_down = false;
  for (const auto w : weights) {
    if (c.sweep_n) check(gpu.write_u32(cost_buf, 0, w));
    const auto m = measure_sequence(gpu, mega_seq);
    const auto v = measure_sequence(gpu, wave_seq);
    const double ratio = m.min / v.min;

    if (!broke_down) {
      broke_down = true;
      const auto per = yiri::vk::run_sequence_timed(gpu, wave_seq);
      const auto& order = wave.frame_order();
      if (per.ok() && per.value.size() == order.size()) {
        double single = 0.0, total = 0.0;
        for (std::size_t i = 0; i < per.value.size(); ++i) total += per.value[i];
        std::cerr << "    [diag] wavefront stages at cost " << (c.sweep_n ? w : 0) << ":\n";
        for (std::size_t i = 0; i < per.value.size(); ++i) {
          const auto suf = entry_suffix(order[i]);
          const yiri::vk::Stage* st = nullptr;
          for (const auto& cand : wave.stages) {
            if (cand.entry == order[i]) { st = &cand; break; }
          }
          const bool one = st && st->dispatch == "single";
          if (one) single += per.value[i];
          std::cerr << "      " << std::left << std::setw(14) << suf << std::right << std::fixed
                    << std::setprecision(4) << std::setw(9) << per.value[i] << " ms"
                    << (one ? "   <- single-thread dispatch" : "") << "\n";
        }
        std::cerr << "      " << std::left << std::setw(14) << "single total" << std::right
                  << std::fixed << std::setprecision(4) << std::setw(9) << single << " ms of "
                  << total << " ms\n";
      }
    }
    {
      const auto a = unwrap(gpu.read_back_staged<float>(mega_out, words), "mega read_back");
      const auto b = unwrap(gpu.read_back_staged<float>(wave_out, words), "wave read_back");
      const auto e = compare_outputs(a.data(), b.data(), std::min(a.size(), b.size()));
      const bool ok = c.stochastic ? e.agrees_stochastically() : (e.over_tolerance == 0);
      if (!have_bad) eq = e;
      if (!ok && !have_bad) {
        eq = e;
        bad_w = w;
        have_bad = true;
        equivalent = false;
      }
    }
    if (ratio >= 1.0 && !crossover) crossover = w;
    std::ostringstream label;
    if (c.sweep_n == 0) label << "n/a";
    else label << w;
    std::cout << "    " << std::setw(14) << label.str() << std::setw(18) << std::fixed
              << std::setprecision(4) << m.min << std::setw(18) << v.min << std::setw(11)
              << std::setprecision(2) << ratio << "x";
    if (in_parts) {
      const auto whole = unwrap(gpu.read_back_staged<std::uint32_t>(wave_out, words), "wave read_back");
      const auto p = measure_sequence(gpu, parts_seq);
      const auto got = unwrap(gpu.read_back_staged<std::uint32_t>(wave_out, words), "parts read_back");
      if (got != whole) throw std::runtime_error(std::string(c.name) + ": the frame in parts differs from the whole frame");
      std::cout << "  " << std::setw(14) << std::setprecision(4) << p.min << std::setw(11) << std::setprecision(2)
                << m.min / p.min << "x";
    }
    std::cout << "\n";
  }

  if (have_bad && c.sweep_n) {
    std::cout << "    equivalence: first disagreement at shading cost " << bad_w << "\n";
  }
  if (!c.stochastic) {
    std::cout << "    equivalence: " << eq.over_tolerance << " of " << words
              << " floats differ by more than 1e-3\n";
    std::cout << "    bit-identical: " << (words - eq.not_bit_identical) << " of " << words
              << " (max abs diff " << std::scientific << std::setprecision(3) << eq.max_diff
              << ")\n" << std::defaultfloat << std::setprecision(4);
  } else {
    std::cout << "    equivalence (stochastic): mean diff " << std::scientific
              << std::setprecision(3) << eq.mean_diff << ", 4 x stderr "
              << (4.0 * eq.stderr_of_diff) << ", worst tile " << eq.worst_tile_bias
              << ", worst element " << eq.max_diff << "\n"
              << std::defaultfloat << std::setprecision(4);
    std::cout << "    " << eq.over_tolerance << " of " << words
              << " floats differ by more than 1e-3 (expected: this kernel samples randomly)\n";
  }
  const std::size_t mismatches = equivalent ? 0 : 1;
  if (crossover) {
    std::cout << "    crossover: wavefront wins from shading cost " << *crossover << " onward\n";
  } else if (c.sweep_n) {
    std::cout << "    crossover: none within the swept range\n";
  }

  mega.destroy();
  wave.destroy();
  if (in_parts) in_parts->destroy();
  gpu.destroy_buffer(cost_buf);
  gpu.destroy_buffer(mega_out);
  gpu.destroy_buffer(wave_out);

  if (mismatches > 0) {
    std::cout << "    VERDICT: FAIL — schedules disagree, so the speed comparison is void\n";
    return false;
  }
  return true;
}

bool schedule_comparison(yiri::vk::Gpu& gpu, const std::filesystem::path& root,
                         const std::filesystem::path& kernels, const std::filesystem::path& out_dir,
                         Accel& accel, const yiri::vk::Buffer& origins,
                         const yiri::vk::Buffer& materials) {
  std::cout << "\n[Phase 3] same source, two schedules\n";
  std::cout << std::string(72, '-') << "\n";
  bool ok = true;
  for (const auto& c : kScheduleCases) {
    ok = compare_one_schedule(gpu, root, kernels, out_dir, accel, origins, materials, c) && ok;
  }
  return ok;
}

void sort_bucket_matrix(yiri::vk::Gpu& gpu, const std::filesystem::path& root,
                        const std::filesystem::path& kernels, const std::filesystem::path& out_dir) {
  std::cout << "\n[Phase 3b] production-scale scene: materials x sort buckets\n";
  std::cout << std::string(72, '-') << "\n";

  const auto s = checkered_grid(2048, 0.25f);
  const auto tri_count = s.indices.size() / 3;
  std::cout << "scene: " << s.vertices.size() << " vertices, " << tri_count << " triangles\n";
  auto accel = Accel::build(gpu, s.vertices, s.indices);

  const auto origins = ray_origins(RAY_COUNT, 384.0f);
  auto origin_buf = must_upload(gpu, origins, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  auto cost_buf = must_buffer(gpu, 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);

  const auto base_src_path = kernels / "path_trace_heavy.yiri";
  const auto base_src = read_text(base_src_path);
  auto out_buf = must_buffer(gpu, static_cast<std::uint64_t>(RAY_COUNT) * 16,
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                             false);
  auto wave_out =
      must_buffer(gpu, static_cast<std::uint64_t>(RAY_COUNT) * 16,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false);

  const auto mega_prefix = out_dir / "p3b_mega";
  compile_yiri(root, base_src_path, mega_prefix, Schedule::Megakernel);
  const auto mega_spv =
      unwrap(yiri::vk::load_spirv((out_dir / "p3b_mega.path_trace_heavy.spv").string()), "load_spirv");

  constexpr std::uint32_t buckets_set[] = {8, 64, 256};
  constexpr std::uint32_t materials_set[] = {8, 64, 256};

  for (const auto b : buckets_set) {
    std::string patched = base_src;
    const std::string from = "sort: \"material\"";
    const std::string to = "sort: \"material\", sort_buckets: " + std::to_string(b);
    const auto pos = patched.find(from);
    if (pos == std::string::npos) {
      throw std::runtime_error("path_trace_heavy.yiri: missing sort: \"material\"");
    }
    patched.replace(pos, from.size(), to);
    const auto patched_path = out_dir / ("p3b_b" + std::to_string(b) + ".yiri");
    write_text(patched_path, patched);
    compile_yiri(root, patched_path, out_dir / ("p3b_b" + std::to_string(b)), Schedule::Auto);
    check_sort_bucket_artifacts(out_dir, b);
  }

  std::cout << "shading cost: 2048/materials (max iterations per hit ~= 2048 in every row)\n";
  std::cout << std::setw(10) << "materials" << std::setw(9) << "mega(ms)";
  for (const auto b : buckets_set) {
    std::cout << " " << std::setw(18) << ("b=" + std::to_string(b) + " ms (x)");
  }
  std::cout << "\n";

  const auto groups = div_ceil_u32(static_cast<std::uint32_t>(RAY_COUNT), GROUP_SIZE);
  for (const auto mats : materials_set) {
    check(gpu.write_u32(cost_buf, 0, 2048 / mats));
    const auto ids = material_ids(tri_count, mats);
    auto mat_buf = must_upload(gpu, ids, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    std::vector<yiri::vk::Binding> mega_binds;
    mega_binds.push_back(yiri::vk::Binding::accel_as(accel.tlas));
    mega_binds.push_back(yiri::vk::Binding::storage(origin_buf));
    mega_binds.push_back(yiri::vk::Binding::storage(out_buf));
    mega_binds.push_back(yiri::vk::Binding::storage(mat_buf));
    mega_binds.push_back(yiri::vk::Binding::storage(cost_buf));
    auto mega_pipeline =
        unwrap(yiri::vk::Pipeline::create(gpu, mega_spv, "path_trace_heavy", mega_binds), "Pipeline");
    const auto mega = measure_single_pipeline(gpu, mega_pipeline, groups);
    const auto reference =
        unwrap(gpu.read_back_staged<float>(out_buf, RAY_COUNT * 4), "read_back");
    mega_pipeline.destroy();

    std::cout << std::setw(10) << mats << " " << std::setw(8) << std::fixed << std::setprecision(4)
              << mega.min;

    std::ostringstream diag;
    for (const auto b : buckets_set) {
      yiri::vk::HostResources host{};
      host.tlas = accel.tlas;
      host.named["origins"] = &origin_buf;
      host.named["material_ids"] = &mat_buf;
      host.named["shading_cost"] = &cost_buf;
      host.named["radiance"] = &wave_out;
      host.ray_count = static_cast<std::uint32_t>(RAY_COUNT);
      const std::string prefix = "p3b_b" + std::to_string(b);
      auto kernel = unwrap(yiri::vk::StagedKernel::build(
                               gpu, (out_dir / (prefix + ".yiri.json")).string(), out_dir.string(),
                               prefix, host),
                           "StagedKernel::build");
      if (kernel.schedule != "wavefront") {
        throw std::runtime_error(prefix + " compiled as `" + kernel.schedule +
                                 "` instead of wavefront — is yiric stale? Rebuild yiric first.");
      }
      const auto seq = unwrap(kernel.frame_sequence(), "frame_sequence");
      const auto m = measure_sequence(gpu, seq);
      const auto actual =
          unwrap(gpu.read_back_staged<float>(wave_out, RAY_COUNT * 4), "read_back");
      std::size_t mismatches = 0;
      for (std::size_t i = 0; i < reference.size() && i < actual.size(); ++i) {
        const bool one_nan = std::isnan(reference[i]) != std::isnan(actual[i]);
        if (one_nan || std::abs(reference[i] - actual[i]) > 1e-3f) ++mismatches;
      }
      const double ratio = mega.min / m.min;
      std::cout << "   " << std::setw(8) << std::setprecision(4) << m.min << " (" << std::setw(4)
                << std::setprecision(2) << ratio << "x)";
      if (mismatches > 0) {
        std::cout << " WRONG(" << mismatches << ")";
        throw std::runtime_error("p3b_b" + std::to_string(b) + " GPU output mismatch vs megakernel");
      }

      if (mats == materials_set[0] && b == buckets_set[0]) {
        std::vector<yiri::vk::Step> partial;
        for (const auto& st : kernel.stages) {
          const auto suf = entry_suffix(st.entry);
          if (suf == "init" || suf == "reset" || suf == "generate" || suf == "dispatch") {
            yiri::vk::Step step{};
            step.pipeline = &st.pipeline;
            step.groups = st.groups;
            step.groups_y = st.groups_y;
            step.indirect = nullptr;
            partial.push_back(step);
          }
        }
        unwrap(yiri::vk::run_sequence(gpu, partial), "partial sequence");
        if (const auto* h = kernel.queue_header()) {
          const auto depth_v = unwrap(gpu.read_back_staged<std::uint32_t>(*h, 1), "queue_header");
          const std::uint32_t depth = depth_v.empty() ? 0 : depth_v[0];
          diag << "    [diag] first-bounce queue depth = " << depth << " of " << RAY_COUNT
                    << " rays (" << (static_cast<double>(depth) / static_cast<double>(RAY_COUNT) * 100.0)
                    << "% hit)\n";
          if (const auto* d = kernel.dispatch_args()) {
            const auto args = unwrap(gpu.read_back_staged<std::uint32_t>(*d, 3), "dispatch_args");
            const std::uint32_t got = args.empty() ? 0 : args[0];
            diag << "    [diag] indirect groups = " << got << " (expected "
                      << div_ceil_u32(depth, GROUP_SIZE) << ", full would be "
                      << div_ceil_u32(static_cast<std::uint32_t>(RAY_COUNT), GROUP_SIZE) << ")\n";
          }
        }
      }
      kernel.destroy();
    }
    std::cout << "\n" << std::flush;
    std::cerr << diag.str();
    gpu.destroy_buffer(mat_buf);
  }

  gpu.destroy_buffer(wave_out);
  gpu.destroy_buffer(out_buf);
  gpu.destroy_buffer(cost_buf);
  gpu.destroy_buffer(origin_buf);
  accel.destroy(gpu);
}

void report_heap(const yiri::vk::Gpu& gpu, const char* what, VkMemoryPropertyFlags want) {
  for (std::uint32_t i = 0; i < gpu.mem_props.memoryTypeCount; ++i) {
    const auto f = gpu.mem_props.memoryTypes[i].propertyFlags;
    if ((f & want) != want) continue;
    const auto heap = gpu.mem_props.memoryTypes[i].heapIndex;
    std::cout << "  " << what << ": type " << i << ", heap " << heap << " ("
              << (gpu.mem_props.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT
                      ? "device"
                      : "system, across PCIe")
              << ", " << (gpu.mem_props.memoryHeaps[heap].size >> 20) << " MB)\n";
    return;
  }
  std::cout << "  " << what << ": no matching memory type\n";
}

bool run_gpu_gate(const std::filesystem::path& root, const std::filesystem::path& kernels,
                  const std::filesystem::path& out_dir) {
  std::cerr << "[devices]\n";
  auto gpu = open_gpu();
  std::cout << "device: " << gpu.device_name << "\n";
  report_heap(gpu, "device-local (origins, materials, ray state, output)",
              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  report_heap(gpu, "host-visible (staging copies, shading-cost constant)",
              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  std::cout << "subgroup width: " << gpu.subgroup_size << ", timestamp period: "
            << gpu.timestamp_period << " ns\n";

  const auto s = checkered_grid(128, 0.25f);
  std::cout << "scene: " << s.vertices.size() << " vertices, " << (s.indices.size() / 3)
            << " triangles\n";
  auto accel = Accel::build(gpu, s.vertices, s.indices);

  const auto origins = ray_origins(RAY_COUNT, 24.0f);
  auto origin_buf = must_upload(gpu, origins, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  std::vector<std::uint32_t> material_id_vec(RAY_COUNT);
  for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(RAY_COUNT); ++i) material_id_vec[i] = i % 8;
  auto material_buf = must_upload(gpu, material_id_vec, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

  const auto groups = div_ceil_u32(static_cast<std::uint32_t>(RAY_COUNT), GROUP_SIZE);
  bool all_passed = true;

  if (g_phase3_only) {
    std::cout << "\n[Phase 2] skipped (--phase3-only)\n";
  } else {
  std::cout << "\n[Phase 2] yiri vs hand-tuned HLSL (megakernel schedule)\n";
  std::cout << std::left << std::setw(22) << "case" << std::right << std::setw(12) << "yiri (ms)"
            << std::setw(12) << "hlsl (ms)" << std::setw(9) << "ratio"
            << "  verdict\n";
  std::cout << std::string(72, '-') << "\n";

  for (const auto& c : kCases) {
    const auto yiri_src = kernels / c.yiri;
    const auto hlsl_src = kernels / c.hlsl;
    const std::string yiri_prefix = std::string(c.name) + "_mega";
    const auto yiri_spv = out_dir / (yiri_prefix + "." + c.entry + ".spv");
    const auto hlsl_spv = out_dir / (std::string(c.name) + ".hlsl.spv");

    compile_yiri(root, yiri_src, out_dir / yiri_prefix, Schedule::Megakernel);
    compile_control(hlsl_src, c.entry, hlsl_spv, ControlTarget::Spirv);

    const auto paired =
        measure_pair(gpu, accel, origin_buf, material_buf, yiri_spv, hlsl_spv, c, groups);
    const Measurement& yiri_time = paired.a;
    const Measurement& hlsl_time = paired.b;
    const std::vector<std::uint32_t>& yiri_out = paired.a_out;
    const std::vector<std::uint32_t>& hlsl_out = paired.b_out;

    if (yiri_out != hlsl_out) {
      std::size_t diff = 0;
      for (std::size_t i = 0; i < yiri_out.size() && i < hlsl_out.size(); ++i) {
        if (yiri_out[i] != hlsl_out[i]) ++diff;
      }
      throw std::runtime_error(std::string(c.name) + ": yiri and control disagree on " +
                               std::to_string(diff) + " of " + std::to_string(yiri_out.size()) +
                               " output words — a performance comparison would be meaningless");
    }

    const double ratio = hlsl_time.min / yiri_time.min;
    const bool passed = ratio >= GATE_RATIO;
    all_passed = all_passed && passed;
    std::cout << std::left << std::setw(22) << c.name << std::right << std::setw(12) << std::fixed
              << std::setprecision(4) << yiri_time.min << std::setw(12) << hlsl_time.min
              << std::setw(8) << std::setprecision(1) << (ratio * 100.0) << "%  "
              << (passed ? "PASS" : "FAIL") << "\n";
    std::cout << std::setw(22) << "" << std::setw(12) << std::setprecision(4) << yiri_time.median
              << std::setw(12) << hlsl_time.median << "  (median)\n";
  }
  }

  all_passed = schedule_comparison(gpu, root, kernels, out_dir, accel, origin_buf, material_buf) &&
               all_passed;
  if (!g_phase3_only) sort_bucket_matrix(gpu, root, kernels, out_dir);

  gpu.destroy_buffer(material_buf);
  gpu.destroy_buffer(origin_buf);
  accel.destroy(gpu);

  if (!g_phase3_only) all_passed = validate_dxil(root, kernels, out_dir) && all_passed;
  return all_passed;
}

#endif

void compile_schedule_artifacts(const std::filesystem::path& root,
                                const std::filesystem::path& kernels,
                                const std::filesystem::path& out_dir) {
  for (const auto& c : kCases) {
    compile_yiri(root, kernels / c.yiri, out_dir / (std::string(c.name) + "_mega"),
                 Schedule::Megakernel);
    compile_control(kernels / c.hlsl, c.entry, out_dir / (std::string(c.name) + ".hlsl.spv"),
                    ControlTarget::Spirv);
  }
  for (const auto& c : kScheduleCases) {
    compile_yiri(root, kernels / c.source, out_dir / (std::string(c.name) + "_sched_megakernel"),
                 Schedule::Megakernel);
    compile_yiri(root, kernels / c.source, out_dir / (std::string(c.name) + "_sched_wavefront"),
                 Schedule::Auto);
    const auto wave = load_manifest(out_dir / (std::string(c.name) + "_sched_wavefront.yiri.json"));
    if (wave.kernels.front().schedule != "wavefront") {
      throw std::runtime_error(std::string(c.name) + " compiled as `" +
                               wave.kernels.front().schedule +
                               "` instead of wavefront — is yiric stale? Rebuild yiric first.");
    }
    if (wave.kernels.front().sort && *wave.kernels.front().sort == "none" &&
        !wave.kernels.front().fused) {
      throw std::runtime_error(std::string(c.name) +
                               " is sort: none but not fused — is yiric stale? Rebuild yiric.");
    }
  }
  const auto base_src_path = kernels / "path_trace_heavy.yiri";
  const auto base_src = read_text(base_src_path);
  compile_yiri(root, base_src_path, out_dir / "p3b_mega", Schedule::Megakernel);
  for (const std::uint32_t b : {8u, 64u, 256u}) {
    std::string patched = base_src;
    const std::string from = "sort: \"material\"";
    const auto pos = patched.find(from);
    if (pos == std::string::npos) {
      throw std::runtime_error("path_trace_heavy.yiri: missing sort: \"material\"");
    }
    patched.replace(pos, from.size(),
                    "sort: \"material\", sort_buckets: " + std::to_string(b));
    const auto patched_path = out_dir / ("p3b_b" + std::to_string(b) + ".yiri");
    write_text(patched_path, patched);
    compile_yiri(root, patched_path, out_dir / ("p3b_b" + std::to_string(b)), Schedule::Auto);
    check_sort_bucket_artifacts(out_dir, b);
  }
}

void check_sort_bucket_artifacts(const std::filesystem::path& out_dir, std::uint32_t buckets) {
  const std::string prefix = "p3b_b" + std::to_string(buckets);
  const auto m = load_manifest(out_dir / (prefix + ".yiri.json"));
  if (m.kernels.front().schedule != "wavefront") {
    throw std::runtime_error(prefix + " compiled as `" + m.kernels.front().schedule +
                             "` instead of wavefront — is yiric stale? Rebuild yiric first.");
  }
  if (!m.kernels.front().sort_buckets || *m.kernels.front().sort_buckets != buckets) {
    throw std::runtime_error(prefix + " sort_buckets was not " + std::to_string(buckets));
  }
  const std::uint32_t want = yiri::queue_header_stride(buckets);
  bool saw_header = false;
  for (const auto& b : m.kernels.front().bindings) {
    if (b.name.size() >= 7 && b.name.substr(b.name.size() - 7) == "_header") {
      if (!b.stride || *b.stride != want) {
        throw std::runtime_error(prefix + " header stride mismatch");
      }
      saw_header = true;
    }
  }
  if (!saw_header) throw std::runtime_error(prefix + " missing queue header binding");
  const yiri::StageInfo* sort_stage = nullptr;
  for (const auto& st : m.kernels.front().stages) {
    const std::string_view e = st.entry;
    constexpr std::string_view tail = "_sort_scatter";
    if (e.size() > tail.size() && e.substr(e.size() - tail.size()) == tail) sort_stage = &st;
  }
  if (!sort_stage) throw std::runtime_error(prefix + " has no *_sort_scatter stage");
  const auto spv_path = out_dir / (prefix + "." + sort_stage->entry + ".spv");
  const auto bytes = read_text(spv_path);
  std::vector<std::uint32_t> words(bytes.size() / 4);
  if (!words.empty()) std::memcpy(words.data(), bytes.data(), words.size() * 4);
  const auto ev = scan_sort_buckets(words, buckets);
  const auto n = std::to_string(buckets);
  if (!ev.valid) throw std::runtime_error(spv_path.string() + " is not SPIR-V");
  if (!ev.array) {
    throw std::runtime_error(spv_path.string() + " has no array of length " + n +
                             " (bucket_offset[" + n + "])");
  }
  if (!ev.umod) {
    throw std::runtime_error(spv_path.string() + " has no OpUMod by " + n + " (key % " + n + "u)");
  }
}

bool run_compile_only_gate(const std::filesystem::path& root, const std::filesystem::path& kernels,
                           const std::filesystem::path& out_dir) {
  std::cout << "\n[Phase 2] compile only (Vulkan runtime not linked)\n";
  compile_schedule_artifacts(root, kernels, out_dir);
  std::cout << "\n[Phase 3] compile only — wavefront manifests checked\n";
  std::cout << "\n[Phase 3b] compile only — material x sort_buckets sources compiled\n";
  const bool dx_ok = validate_dxil(root, kernels, out_dir);
  std::cerr << "yiri-bench: GPU measurement skipped (YIRI_HAS_VULKAN=0)\n";
  return dx_ok;
}

bool run_gate() {
  const auto root = repo_root();
  const auto kernels = root / "bench" / "kernels";
  const auto out_dir = root / "build" / "bench";
  std::filesystem::create_directories(out_dir);
#if YIRI_HAS_VULKAN
  return run_gpu_gate(root, kernels, out_dir);
#else
  return run_compile_only_gate(root, kernels, out_dir);
#endif
}

}

namespace {

bool ends_with_ext(std::string_view path, std::string_view ext) {
  if (path.size() < ext.size()) return false;
  const auto tail = path.substr(path.size() - ext.size());
  for (std::size_t i = 0; i < ext.size(); ++i) {
    const char a = tail[i];
    const char b = ext[i];
    if (std::tolower(static_cast<unsigned char>(a)) !=
        std::tolower(static_cast<unsigned char>(b))) {
      return false;
    }
  }
  return true;
}

}

int main(int argc, char** argv) {
  using namespace yiri::bench;
  bool want_view = false;
  const char* view_kernel = nullptr;
  const char* view_obj = nullptr;

  try {
    for (int i = 1; i < argc; ++i) {
      const std::string a = argv[i];
      if (a == "--view") {
        want_view = true;
        while (i + 1 < argc && argv[i + 1][0] != '-') {
          const std::string next = argv[i + 1];
          if (ends_with_ext(next, ".yiri")) {
            view_kernel = argv[++i];
          } else if (ends_with_ext(next, ".obj")) {
            view_obj = argv[++i];
          } else {
            throw std::runtime_error("--view expects .yiri and/or .obj paths, got: " + next);
          }
        }
      } else if (a == "--adapter" && i + 1 < argc) {
        g_adapter = argv[++i];
      } else if (a == "--phase3-only") {
        g_phase3_only = true;
      }
    }

    if (want_view) {
      if (run_view(view_kernel, view_obj)) {
        std::cerr << "\nVIEW: HIT\n";
        return 0;
      }
      std::cerr << "\nVIEW: MISS\n";
      return 1;
    }
    if (run_gate()) {
      std::cerr << "\nGATE: PASS\n";
      return 0;
    }
    std::cerr << "\nGATE: FAIL\n";
    return 1;
  } catch (const std::exception& e) {
    std::cerr << "yiri-bench: " << e.what() << "\n";
    return 2;
  }
}
