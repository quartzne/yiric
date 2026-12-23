#include "yiri_host_rt.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <filesystem>
#include <system_error>

namespace yiri {

int host_rt_anchor = 0;

#ifdef _WIN32
static std::wstring widen(const Str& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 0) return L"";
  std::wstring w(static_cast<size_t>(n - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
  return w;
}

static std::wstring quote_win(const std::wstring& s) {
  std::wstring o = L"\"";
  size_t bs = 0;
  for (wchar_t c : s) {
    if (c == L'\\') {
      ++bs;
      continue;
    }
    if (c == L'"')
      o.append(bs * 2 + 1, L'\\');
    else
      o.append(bs, L'\\');
    o += c;
    bs = 0;
  }
  o.append(bs * 2, L'\\');
  o += L"\"";
  return o;
}
#endif

int64_t run_argv(const Str& exe, const Vec<Str>& args) {
#ifdef _WIN32
  std::wstring wexe = widen(exe);
  std::wstring cmd = quote_win(wexe);
  for (const auto& a : args) {
    cmd += L' ';
    cmd += quote_win(widen(a));
  }
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(0);
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  const bool has_path = exe.find('/') != Str::npos || exe.find('\\') != Str::npos;
  const wchar_t* app = has_path ? wexe.c_str() : nullptr;
  if (!CreateProcessW(app, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si,
                      &pi)) {
    return 1;
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return static_cast<int64_t>(code);
#else
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(exe.c_str()));
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  pid_t pid = fork();
  if (pid == 0) {
    execvp(exe.c_str(), argv.data());
    _exit(127);
  }
  if (pid < 0) return 1;
  int st = 0;
  if (waitpid(pid, &st, 0) < 0) return 1;
  if (WIFEXITED(st)) return WEXITSTATUS(st);
  return 1;
#endif
}

void remove_file(const Str& path) { std::remove(path.c_str()); }

void remove_partial(const Str& path) {
  std::error_code ec;
  const std::filesystem::path p(path);
  if (std::filesystem::is_regular_file(std::filesystem::symlink_status(p, ec))) std::filesystem::remove(p, ec);
}

bool make_dirs(const Str& path) {
  if (path.empty()) return true;
  std::error_code ec;
  const std::filesystem::path p(path);
  if (std::filesystem::is_directory(p, ec)) return true;
  std::filesystem::create_directories(p, ec);
  ec.clear();
  return std::filesystem::is_directory(p, ec);
}

}
