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
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <thread>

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

namespace {
struct Child {
  size_t job = 0;
#ifdef _WIN32
  HANDLE proc = nullptr;
  std::thread readers[2];
#else
  pid_t pid = -1;
  int fd[2] = {-1, -1};
#endif
};

#ifdef _WIN32
void drain(HANDLE h, Str* out) {
  char buf[4096];
  DWORD n = 0;
  while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) out->append(buf, n);
  CloseHandle(h);
}

void undo_text_mode(Str& s) {
  size_t w = 0;
  for (size_t i = 0; i < s.size(); ++i)
    if (!(s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n')) s[w++] = s[i];
  s.resize(w);
}

struct Job {
  HANDLE h = CreateJobObjectW(nullptr, nullptr);
  bool on = h && limit(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE);
  bool limit(DWORD flags) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = flags;
    return SetInformationJobObject(h, JobObjectExtendedLimitInformation, &li, sizeof li) != 0;
  }
  Job() = default;
  Job(const Job&) = delete;
  Job& operator=(const Job&) = delete;
  ~Job() {
    if (on) limit(0);
    if (h) CloseHandle(h);
  }
};

BOOL create_in_job(const wchar_t* app, wchar_t* cmd, const STARTUPINFOW& si, Job& job, PROCESS_INFORMATION* pi) {
  if (job.on) {
    alignas(16) char room[256];
    SIZE_T n = sizeof room;
    STARTUPINFOEXW ex{};
    ex.StartupInfo = si;
    ex.StartupInfo.cb = sizeof ex;
    ex.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room);
    if (InitializeProcThreadAttributeList(ex.lpAttributeList, 1, 0, &n)) {
      constexpr DWORD_PTR kJobList = 0x0002000D;
      const BOOL ok = UpdateProcThreadAttribute(ex.lpAttributeList, 0, kJobList, &job.h, sizeof job.h, nullptr, nullptr) &&
                      CreateProcessW(app, cmd, nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                     &ex.StartupInfo, pi);
      DeleteProcThreadAttributeList(ex.lpAttributeList);
      if (ok) return TRUE;
    }
  }
  STARTUPINFOW plain = si;
  return CreateProcessW(app, cmd, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &plain, pi);
}

bool start_child(const Str& exe, const Vec<Str>& args, Child& c, Str* out, Str* err, Job& job) {
  std::wstring wexe = widen(exe);
  std::wstring cmd = quote_win(wexe);
  for (const auto& a : args) {
    cmd += L' ';
    cmd += quote_win(widen(a));
  }
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(0);
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE rd[2] = {}, wr[2] = {};
  for (int i = 0; i < 2; ++i) {
    if (!CreatePipe(&rd[i], &wr[i], &sa, 0)) return false;
    SetHandleInformation(rd[i], HANDLE_FLAG_INHERIT, 0);
  }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  si.hStdOutput = wr[0];
  si.hStdError = wr[1];
  PROCESS_INFORMATION pi{};
  const bool has_path = exe.find('/') != Str::npos || exe.find('\\') != Str::npos;
  const BOOL ok = create_in_job(has_path ? wexe.c_str() : nullptr, buf.data(), si, job, &pi);
  for (HANDLE h : wr) CloseHandle(h);
  if (!ok) {
    for (HANDLE h : rd) CloseHandle(h);
    return false;
  }
  CloseHandle(pi.hThread);
  c.proc = pi.hProcess;
  c.readers[0] = std::thread(drain, rd[0], out);
  c.readers[1] = std::thread(drain, rd[1], err);
  return true;
}
#else
struct Job {};

bool start_child(const Str& exe, const Vec<Str>& args, Child& c, Str*, Str*, Job&) {
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(exe.c_str()));
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  int p[2][2];
  for (int i = 0; i < 2; ++i) {
    if (pipe(p[i]) != 0) {
      if (i == 1) {
        close(p[0][0]);
        close(p[0][1]);
      }
      return false;
    }
    fcntl(p[i][0], F_SETFD, FD_CLOEXEC);
    fcntl(p[i][1], F_SETFD, FD_CLOEXEC);
  }
  const pid_t pid = fork();
  if (pid == 0) {
    dup2(p[0][1], 1);
    dup2(p[1][1], 2);
    execvp(exe.c_str(), argv.data());
    _exit(127);
  }
  for (auto& e : p) close(e[1]);
  if (pid < 0) {
    for (auto& e : p) close(e[0]);
    return false;
  }
  c.pid = pid;
  c.fd[0] = p[0][0];
  c.fd[1] = p[1][0];
  return true;
}
#endif

}

Vec<Str> run_all(const Str& exe, const Vec<Vec<Str>>& argvs) {
  Vec<Str> out(argvs.size() * 3);
  const size_t jobs = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), 60);
  Job job;
  std::vector<Child> live;
  size_t next = 0;
  while (next < argvs.size() || !live.empty()) {
    while (next < argvs.size() && live.size() < jobs) {
      Child c;
      c.job = next++;
      out[c.job * 3] = "1";
      if (start_child(exe, argvs[c.job], c, &out[c.job * 3 + 1], &out[c.job * 3 + 2], job)) {
        live.push_back(std::move(c));
      } else if (!live.empty()) {
        --next;
        break;
      }
    }
    if (live.empty()) continue;
#ifdef _WIN32
    std::vector<HANDLE> hs;
    for (const auto& c : live) hs.push_back(c.proc);
    const DWORD w = WaitForMultipleObjects(static_cast<DWORD>(hs.size()), hs.data(), FALSE, INFINITE);
    const size_t i = w < WAIT_OBJECT_0 + hs.size() ? w - WAIT_OBJECT_0 : 0;
    WaitForSingleObject(live[i].proc, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(live[i].proc, &code);
    CloseHandle(live[i].proc);
    for (auto& t : live[i].readers) t.join();
    undo_text_mode(out[live[i].job * 3 + 1]);
    undo_text_mode(out[live[i].job * 3 + 2]);
    out[live[i].job * 3] = std::to_string(static_cast<int64_t>(code));
    live.erase(live.begin() + static_cast<std::ptrdiff_t>(i));
#else
    std::vector<pollfd> ps;
    for (const auto& c : live)
      for (int f : c.fd) ps.push_back({f, POLLIN, 0});
    if (poll(ps.data(), static_cast<nfds_t>(ps.size()), -1) < 0) continue;
    for (size_t i = 0; i < ps.size(); ++i) {
      if (ps[i].fd < 0 || !(ps[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      char buf[4096];
      const ssize_t n = read(ps[i].fd, buf, sizeof buf);
      if (n < 0 && errno == EINTR) continue;
      if (n > 0) {
        out[live[i / 2].job * 3 + 1 + i % 2].append(buf, static_cast<size_t>(n));
      } else {
        close(ps[i].fd);
        live[i / 2].fd[i % 2] = -1;
      }
    }
    for (size_t i = live.size(); i-- > 0;) {
      if (live[i].fd[0] >= 0 || live[i].fd[1] >= 0) continue;
      int st = 0;
      pid_t got = -1;
      do got = waitpid(live[i].pid, &st, 0);
      while (got < 0 && errno == EINTR);
      if (got >= 0 && WIFEXITED(st)) out[live[i].job * 3] = std::to_string(WEXITSTATUS(st));
      live.erase(live.begin() + static_cast<std::ptrdiff_t>(i));
    }
#endif
  }
  return out;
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
