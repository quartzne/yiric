#include "yiri_host_rt.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <process.h>
#else
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_fail = 0;

void check(bool ok, const std::string& what) {
  std::cout << (ok ? "ok   " : "FAIL ") << what << "\n";
  if (!ok) g_fail++;
}

std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream os;
  os << in.rdbuf();
  return os.str();
}

int child_read(const char* path) {
  const yiri::Str s = yiri::read_file(path);
  std::cout << "read " << s.size() << "\n";
  return 0;
}

int child_write(const char* path, const char* n) {
  yiri::write_file(path, yiri::Str(static_cast<size_t>(std::atoll(n)), 'x'));
  std::cout << "wrote\n";
  return 0;
}

int child_argv(int argc, char** argv) {
  std::ofstream out(argv[2], std::ios::binary);
  for (int i = 3; i < argc; i++) out << argv[i] << "\n";
  return out ? 0 : 1;
}

int child_say(const char* tag, const char* n, const char* code) {
  std::string out, err;
  for (int i = 0; i < std::atoi(n); i++) {
    out += std::string("out ") + tag + " " + std::to_string(i) + "\n";
    err += std::string("err ") + tag + " " + std::to_string(i) + "\n";
    if (i % 100 == 99 || i + 1 == std::atoi(n)) {
      std::cout << out << std::flush;
      std::cerr << err;
      out.clear();
      err.clear();
    }
  }
  return std::atoi(code);
}

#ifndef _WIN32
int child_limited(const char* path) {
  std::signal(SIGXFSZ, SIG_IGN);
  rlimit lim{};
  lim.rlim_cur = lim.rlim_max = 4096;
  if (setrlimit(RLIMIT_FSIZE, &lim) != 0) return 3;
  if (yiri::try_write_file(path, yiri::Str(1 << 20, 'x'))) return 4;
  return fs::exists(path) ? 5 : 0;
}
#endif

int run_child(const std::string& self, const std::vector<std::string>& args) {
  return static_cast<int>(yiri::run_argv(self, args));
}

std::string scratch_name(const char* what) {
#ifdef _WIN32
  const long pid = static_cast<long>(_getpid());
#else
  const long pid = static_cast<long>(getpid());
#endif
  return "yiri_host_rt_test." + std::to_string(pid) + "." + what;
}

#ifdef _WIN32
struct RangeLock {
  HANDLE h = INVALID_HANDLE_VALUE;
  OVERLAPPED ov{};
  uint64_t len = 0;
  bool locked = false;
  RangeLock(const fs::path& p, uint64_t n) : len(n) {
    h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    locked = LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0,
                        static_cast<DWORD>(len & 0xffffffffu), static_cast<DWORD>(len >> 32), &ov) != 0;
  }
  void release() {
    if (locked)
      UnlockFileEx(h, 0, static_cast<DWORD>(len & 0xffffffffu), static_cast<DWORD>(len >> 32), &ov);
    locked = false;
  }
  ~RangeLock() {
    release();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  }
};
#endif

void test_read(const std::string& self) {
  const fs::path file = scratch_name("read.bin");
  {
    std::ofstream out(file, std::ios::binary);
    out << std::string(65536, 'r');
  }
  check(run_child(self, {"--read", file.string()}) == 0, "read_file: a readable file reads");
  const fs::path empty = scratch_name("empty.bin");
  {
    std::ofstream out(empty, std::ios::binary);
  }
  check(run_child(self, {"--read", empty.string()}) == 0, "read_file: an empty file is an empty string, not an error");
#ifdef _WIN32
  {
    RangeLock lock(file, 65536);
    check(lock.locked, "setup: the file's bytes are locked");
    check(run_child(self, {"--read", file.string()}) == 1,
          "read_file: a short read exits 1 instead of returning NUL bytes");
  }
  check(run_child(self, {"--read", file.string()}) == 0, "read_file: readable again once the lock is gone");
#else
  check(run_child(self, {"--read", fs::current_path().string()}) == 1,
        "read_file: a directory exits 1 instead of returning an empty or NUL-filled string");
#endif
  check(run_child(self, {"--read", (fs::path(scratch_name("missing.bin"))).string()}) == 1,
        "read_file: a missing file exits 1");
  std::error_code ec;
  fs::remove(file, ec);
  fs::remove(empty, ec);
}

void test_write(const std::string& self) {
  const fs::path file = scratch_name("write.bin");
  check(run_child(self, {"--write", file.string(), "1024"}) == 0, "write_file: a writable path writes");
  check(slurp(file) == std::string(1024, 'x'), "write_file: the bytes are all there");
  {
    FILE* ro = nullptr;
#ifdef _WIN32
    fopen_s(&ro, file.string().c_str(), "rb");
#else
    ro = fopen(file.string().c_str(), "rb");
#endif
    check(ro != nullptr, "setup: a stream that cannot be written");
    if (ro) check(!yiri::write_all_and_close(ro, "abc"), "write_all_and_close: unwritable stream reports failure");
    FILE* rw = nullptr;
#ifdef _WIN32
    fopen_s(&rw, file.string().c_str(), "wb");
#else
    rw = fopen(file.string().c_str(), "wb");
#endif
    if (rw) check(yiri::write_all_and_close(rw, "abc"), "write_all_and_close: writable stream reports success");
    check(slurp(file) == "abc", "write_all_and_close: the bytes are all there");
  }
#ifndef _WIN32
  if (fs::exists("/dev/full")) {
    check(run_child(self, {"--write", "/dev/full", "1024"}) == 1,
          "write_file: /dev/full exits 1 instead of reporting `wrote`");
  }
#endif
  check(run_child(self, {"--write", (fs::path(scratch_name("nodir")) / "x.bin").string(), "1"}) == 1,
        "write_file: a missing directory exits 1");
  check(yiri::try_write_file(file.string(), "tried") && slurp(file) == "tried", "try_write_file: a writable path writes");
  check(!yiri::try_write_file((fs::path(scratch_name("nodir")) / "x.bin").string(), "x"),
        "try_write_file: a missing directory is false, and the program goes on");
  check(!yiri::try_write_file(fs::current_path().string(), "x"), "try_write_file: a directory is false");
  std::error_code ec;
  yiri::remove_partial(file.string());
  check(!fs::exists(file), "remove_partial: a half-written file is gone");
  yiri::remove_partial(file.string());
  const fs::path dir = scratch_name("partial.dir");
  fs::create_directory(dir, ec);
  yiri::remove_partial(dir.string());
  check(fs::is_directory(dir), "remove_partial: a directory stays");
  fs::remove(dir, ec);
#ifndef _WIN32
  const fs::path target = scratch_name("target.bin");
  const fs::path link = scratch_name("link.bin");
  std::ofstream(target) << "x";
  fs::create_symlink(target, link, ec);
  yiri::remove_partial(link.string());
  check(fs::is_symlink(link) && fs::exists(target), "remove_partial: a link stays, and so does what it points to");
  fs::remove(link, ec);
  fs::remove(target, ec);
  check(run_child(self, {"--limited", file.string()}) == 0,
        "try_write_file: a write that stops half-way is false and leaves no file");
#endif
  fs::remove(file, ec);
}

void test_bytes_u32_at() {
  using yiri::bytes_u32_at;
  check(bytes_u32_at("abcdefgh", 0) == 0x64636261, "bytes_u32_at: word 0, little-endian");
  check(bytes_u32_at("abcdefgh", 1) == 0x68676665, "bytes_u32_at: word 1");
  check(bytes_u32_at("abcdefgh", 2) == 0, "bytes_u32_at: past the end is 0");
  check(bytes_u32_at("abcdefg", 1) == 0, "bytes_u32_at: a partial last word is past the end");
  check(bytes_u32_at("abcd", -1) == 0, "bytes_u32_at: negative index is 0");
  check(bytes_u32_at("abcd", INT64_C(4611686018427387903)) == 0, "bytes_u32_at: 2^62 - 1 is 0");
  check(bytes_u32_at("abcd", INT64_C(4611686018427387904)) == 0, "bytes_u32_at: 2^62 is 0 (the product wraps to 0)");
  check(bytes_u32_at("abcdefgh", INT64_C(4611686018427387905)) == 0, "bytes_u32_at: 2^62 + 1 is 0, not word 1");
  check(bytes_u32_at("abcd", INT64_MAX) == 0, "bytes_u32_at: INT64_MAX is 0");
}

template <typename E>
bool parse_throws(const char* s) {
  try {
    (void)yiri::parse_float(s);
  } catch (const E&) {
    return true;
  }
  return false;
}

void test_parse_float() {
  using yiri::parse_float;
  using lim = std::numeric_limits<double>;
  check(parse_float("0.5") == 0.5 && parse_float("-2e3") == -2000.0, "parse_float: ordinary numbers");
  check(parse_float("4.9e-324") == lim::denorm_min(), "parse_float: the smallest subnormal");
  check(parse_float("1e-310") > 0.0 && parse_float("1e-310") < lim::min(), "parse_float: a subnormal");
  check(parse_float("1.7976931348623157e308") == lim::max(), "parse_float: DBL_MAX");
  check(parse_float("0.0e999") == 0.0, "parse_float: a zero with a large exponent");
  check(parse_throws<std::out_of_range>("1e309"), "parse_float: overflow throws out_of_range");
  check(parse_throws<std::out_of_range>("1e-400"), "parse_float: underflow to 0 throws out_of_range");
  check(parse_throws<std::invalid_argument>("x"), "parse_float: no number throws invalid_argument");
}

void test_run_argv_quoting(const std::string& self) {
  const std::vector<std::string> tricky = {
      "plain",
      "with space",
      "trailing\\",
      "quote\"inside",
      "back\\\\\"quote",
      "ends with space \\",
      "",
      "C:\\dir with space\\",
      "two\\\\",
      "\"",
      "\\\"",
      "a\\b",
  };
  const fs::path out = scratch_name("argv.txt");
  std::vector<std::string> args = {"--argv", out.string()};
  for (const auto& a : tricky) args.push_back(a);
  const int rc = run_child(self, args);
  check(rc == 0, "run_argv: the child ran");
  std::string want;
  for (const auto& a : tricky) want += a + "\n";
  const std::string got = slurp(out);
  check(got == want, "run_argv: quotes and backslashes reach the child's argv unchanged");
  if (got != want) {
    std::cerr << "  want: " << want << "\n  got:  " << got << "\n";
  }
  std::error_code ec;
  fs::remove(out, ec);
}

std::string said(const char* stream, const std::string& tag, int n) {
  std::string s;
  for (int i = 0; i < n; i++) s += std::string(stream) + " " + tag + " " + std::to_string(i) + "\n";
  return s;
}

void test_run_all(const std::string& self) {
  check(yiri::run_all(self, {}).empty(), "run_all: no commands, no results");
  const int count = 70;
  std::vector<std::vector<std::string>> cmds;
  for (int i = 0; i < count; i++)
    cmds.push_back({"--say", "job " + std::to_string(i), std::to_string(i % 7 == 0 ? 400 : i % 3), std::to_string(i % 5)});
  const std::vector<std::string> got = yiri::run_all(self, cmds);
  check(got.size() == static_cast<size_t>(3 * count), "run_all: three strings per command");
  bool codes = true, outs = true, errs = true;
  for (int i = 0; i < count && got.size() == static_cast<size_t>(3 * count); i++) {
    const std::string tag = "job " + std::to_string(i);
    const int n = i % 7 == 0 ? 400 : i % 3;
    codes = codes && got[3 * i] == std::to_string(i % 5);
    outs = outs && got[3 * i + 1] == said("out", tag, n);
    errs = errs && got[3 * i + 2] == said("err", tag, n);
  }
  check(codes, "run_all: exit codes in the order of the commands");
  check(outs, "run_all: each command's stdout, with the line ends it wrote");
  check(errs, "run_all: each command's stderr");
  const std::vector<std::string> big = yiri::run_all(self, {{"--say", "big", "60000", "0"}});
  check(big.size() == 3 && big[0] == "0" && big[1] == said("out", "big", 60000) && big[2] == said("err", "big", 60000),
        "run_all: a megabyte on each stream");
  const std::vector<std::string> none = yiri::run_all(scratch_name("no such program"), {{"a"}, {"b"}});
#ifdef _WIN32
  check(none == std::vector<std::string>({"1", "", "", "1", "", ""}), "run_all: a program that does not start is exit code 1");
#else
  check(none == std::vector<std::string>({"127", "", "", "127", "", ""}), "run_all: a program that does not start is exit code 127");
#endif
}

#ifdef _WIN32
int child_late(const char* path) {
  std::ofstream(std::string(path) + ".started") << "x";
  Sleep(1500);
  std::ofstream(std::string(path) + ".finished") << "x";
  return 0;
}

void test_run_all_dies_with_its_caller(const std::string& self) {
  const fs::path mark = scratch_name("late");
  const fs::path started = mark.string() + ".started", finished = mark.string() + ".finished";
  std::string cmd = "\"" + self + "\" --run-late \"" + mark.string() + "\"";
  STARTUPINFOA si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  const bool ran = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) != 0;
  for (int i = 0; ran && i < 500 && !fs::exists(started); i++) Sleep(10);
  check(ran && fs::exists(started), "run_all: the child of a caller that is about to die runs");
  if (ran) {
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  }
  Sleep(2500);
  check(!fs::exists(finished), "run_all: a caller that is killed takes its children with it");
  std::error_code ec;
  fs::remove(started, ec);
  fs::remove(finished, ec);
}
#endif

#ifndef _WIN32
void test_run_all_waits_for_descriptors(const std::string& self) {
  int p[2] = {-1, -1};
  rlimit old{};
  if (pipe(p) != 0 || getrlimit(RLIMIT_NOFILE, &old) != 0) return check(false, "setup: the limit on file descriptors");
  close(p[0]);
  close(p[1]);
  rlimit few = old;
  few.rlim_cur = static_cast<rlim_t>(p[0] + 7);
  const int count = 24;
  std::vector<std::vector<std::string>> cmds;
  for (int i = 0; i < count; i++) cmds.push_back({"--say", "few " + std::to_string(i), "3", "0"});
  check(setrlimit(RLIMIT_NOFILE, &few) == 0, "setup: few file descriptors");
  const std::vector<std::string> got = yiri::run_all(self, cmds);
  setrlimit(RLIMIT_NOFILE, &old);
  bool all = got.size() == static_cast<size_t>(3 * count);
  for (int i = 0; all && i < count; i++) all = got[3 * i] == "0" && got[3 * i + 1] == said("out", "few " + std::to_string(i), 3);
  check(all, "run_all: waits for a child to end when the file descriptors run out");
}
#endif

struct Pair {
  int64_t n{};
  yiri::Str s;
};

void test_vec_grow_val_take() {
  yiri::Vec<int64_t> v = {5};
  yiri::vec_grow(v, 4, -1);
  check(v == yiri::Vec<int64_t>({5, -1, -1, -1}), "vec_grow: fills up to n");
  yiri::vec_grow(v, 2, 9);
  yiri::vec_grow(v, -3, 9);
  check(v.size() == 4, "vec_grow: a vec that is long enough stays, and so it does for a negative n");
  yiri::vec_grow(v, 6, v[0]);
  check(v == yiri::Vec<int64_t>({5, -1, -1, -1, 5, 5}), "vec_grow: the fill may be an element of the vec itself");
  yiri::Vec<bool> b;
  yiri::vec_grow(b, 70, true);
  check(b == yiri::Vec<bool>(70, true), "vec_grow: a vec of bool");
  yiri::Vec<yiri::Str> t;
  yiri::vec_grow(t, 2, "ab");
  check(t == yiri::Vec<yiri::Str>({"ab", "ab"}), "vec_grow: a string literal as the fill");

  yiri::Str s = "a string that is longer than the small buffer";
  check(yiri::val_take(s) == "a string that is longer than the small buffer" && s.empty(), "val_take: a string leaves \"\"");
  yiri::Vec<Pair> ps(2);
  ps[1].n = 7;
  ps[1].s = "seven";
  const Pair p = yiri::val_take(ps[1]);
  check(p.n == 7 && p.s == "seven" && ps.size() == 2 && ps[1].n == 0 && ps[1].s.empty(), "val_take: a struct leaves its default");
  int64_t i = 3;
  check(yiri::val_take(i) == 3 && i == 0, "val_take: a number leaves 0");
}

}

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--read") return child_read(argv[2]);
  if (argc >= 4 && std::string(argv[1]) == "--write") return child_write(argv[2], argv[3]);
  if (argc >= 3 && std::string(argv[1]) == "--argv") return child_argv(argc, argv);
  if (argc >= 5 && std::string(argv[1]) == "--say") return child_say(argv[2], argv[3], argv[4]);
#ifdef _WIN32
  if (argc >= 3 && std::string(argv[1]) == "--late") return child_late(argv[2]);
  if (argc >= 3 && std::string(argv[1]) == "--run-late") return yiri::run_all(argv[0], {{"--late", argv[2]}})[0] == "0" ? 0 : 1;
#else
  if (argc >= 3 && std::string(argv[1]) == "--limited") return child_limited(argv[2]);
#endif

  const std::string self = argv[0];
  test_bytes_u32_at();
  test_parse_float();
  test_read(self);
  test_write(self);
  test_run_argv_quoting(self);
  test_run_all(self);
#ifdef _WIN32
  test_run_all_dies_with_its_caller(self);
#else
  test_run_all_waits_for_descriptors(self);
#endif
  test_vec_grow_val_take();
  std::cout << (g_fail ? "host_rt_test: FAILED (" + std::to_string(g_fail) + ")" : "host_rt_test: all passed")
            << "\n";
  return g_fail ? 1 : 0;
}
