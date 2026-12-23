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

}

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--read") return child_read(argv[2]);
  if (argc >= 4 && std::string(argv[1]) == "--write") return child_write(argv[2], argv[3]);
  if (argc >= 3 && std::string(argv[1]) == "--argv") return child_argv(argc, argv);
#ifndef _WIN32
  if (argc >= 3 && std::string(argv[1]) == "--limited") return child_limited(argv[2]);
#endif

  const std::string self = argv[0];
  test_bytes_u32_at();
  test_parse_float();
  test_read(self);
  test_write(self);
  test_run_argv_quoting(self);
  std::cout << (g_fail ? "host_rt_test: FAILED (" + std::to_string(g_fail) + ")" : "host_rt_test: all passed")
            << "\n";
  return g_fail ? 1 : 0;
}
