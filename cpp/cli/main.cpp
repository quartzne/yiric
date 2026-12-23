#if !defined(YIRI_VERSION) || !defined(YIRI_LANGUAGE_VERSION)
#error "YIRI_VERSION and YIRI_LANGUAGE_VERSION come from cpp/CMakeLists.txt; build this file with CMake"
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#include <winreg.h>

#include "yiri_file_icon.h"
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <yiri/manifest.hpp>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <initializer_list>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
constexpr const char* kExeSuffix = ".exe";
constexpr char kPathSep = ';';
#else
constexpr const char* kExeSuffix = "";
constexpr char kPathSep = ':';
#endif

std::string exe_name(std::string_view stem) { return std::string(stem) + kExeSuffix; }

std::optional<std::string> env_get(const char* name) {
  const char* v = std::getenv(name);
  if (!v || !*v) return std::nullopt;
  return std::string(v);
}

#ifdef _WIN32
std::optional<fs::path> env_path(const wchar_t* name) {
  const wchar_t* v = _wgetenv(name);
  if (!v || !*v) return std::nullopt;
  return fs::path(v);
}
#endif

fs::path home_dir() {
  if (auto p = env_get("YIRI_HOME")) {
    const fs::path home(*p);
    std::error_code ec;
    fs::path abs = home.is_relative() ? fs::absolute(home, ec) : home;
    return ec ? home : abs.make_preferred();
  }
#ifdef _WIN32
  if (auto base = env_path(L"LOCALAPPDATA")) return *base / "yiri";
  if (auto base = env_path(L"USERPROFILE")) return *base / "yiri";
  return fs::path(".") / "yiri";
#else
  if (auto home = env_get("HOME")) return fs::path(*home) / ".yiri";
  return fs::path(".yiri");
#endif
}

std::string normalize_dir(std::string dir) {
  while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
  return dir;
}

bool dirs_equal(std::string_view a, std::string_view b) {
  std::string aa = normalize_dir(std::string(a));
  std::string bb = normalize_dir(std::string(b));
#ifdef _WIN32
  if (aa.size() != bb.size()) return false;
  for (size_t i = 0; i < aa.size(); i++) {
    char ca = aa[i];
    char cb = bb[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca == '/') ca = '\\';
    if (cb == '/') cb = '\\';
    if (ca != cb) return false;
  }
  return true;
#else
  return aa == bb;
#endif
}

bool paths_same(const fs::path& a, const fs::path& b) {
  return dirs_equal(a.string(), b.string());
}

bool validate_home(const fs::path& home, std::string& err) {
  std::vector<std::optional<std::string>> candidates = {
      env_get("USERPROFILE"),
      env_get("HOME"),
      env_get("LOCALAPPDATA"),
  };
  for (auto& c : candidates) {
    if (!c) continue;
    if (paths_same(home, fs::path(*c))) {
      err = "refusing to install into " + home.string() + " (user profile). Set YIRI_HOME to a subdirectory, e.g. " +
#ifdef _WIN32
            "%LOCALAPPDATA%\\yiri";
#else
            "~/.yiri";
#endif
      return false;
    }
  }
  return true;
}

fs::path bin_dir() { return home_dir() / "bin"; }

std::string g_argv0;

std::optional<fs::path> find_on_path(std::string_view name);

#ifndef _WIN32
fs::path exe_from_argv0() {
  if (g_argv0.empty()) return {};
  std::error_code ec;
  fs::path p;
  if (g_argv0.find('/') != std::string::npos) {
    p = fs::absolute(fs::path(g_argv0), ec);
    if (ec) return {};
  } else if (auto found = find_on_path(g_argv0)) {
    p = *found;
  } else {
    return {};
  }
  if (!fs::is_regular_file(p, ec)) return {};
  fs::path real = fs::canonical(p, ec);
  return ec ? p : real;
}
#endif

fs::path current_exe() {
#ifdef _WIN32
  for (std::wstring buf(MAX_PATH, L'\0'); buf.size() <= 32768; buf.resize(buf.size() * 2)) {
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) break;
    if (n < buf.size()) return fs::path(buf.substr(0, n));
  }
#elif defined(__APPLE__)
  char buf[4096];
  uint32_t size = sizeof(buf);
  if (_NSGetExecutablePath(buf, &size) == 0) {
    if (char* real = realpath(buf, nullptr)) {
      fs::path p(real);
      std::free(real);
      return p;
    }
    return fs::path(buf);
  }
  if (auto p = exe_from_argv0(); !p.empty()) return p;
#else
  char buf[4096];
  ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n > 0) {
    buf[n] = 0;
    return fs::path(buf);
  }
  if (auto p = exe_from_argv0(); !p.empty()) return p;
#endif
  return {};
}

bool find_yiric_source(fs::path& out, std::string& err) {
  if (auto p = env_get("YIRI_YIRIC")) {
    fs::path pb(*p);
    if (fs::is_regular_file(pb)) {
      out = pb;
      return true;
    }
    err = "YIRI_YIRIC is not a file: " + pb.string();
    return false;
  }
  fs::path me = current_exe();
  if (me.empty()) {
    err = "cannot locate yiri executable";
    return false;
  }
  fs::path dir = me.parent_path();
  if (dir.empty()) {
    err = "yiri executable has no parent directory";
    return false;
  }
  std::vector<fs::path> dirs = {dir, dir.parent_path()};
  for (auto& d : dirs) {
    if (d.empty()) continue;
    fs::path cand = d / exe_name("yiric");
    if (fs::is_regular_file(cand)) {
      out = cand;
      return true;
    }
  }
  err = "yiric not found next to " + dir.string() +
        "\n  hint: place yiric next to this executable or set YIRI_YIRIC";
  return false;
}

fs::path installed_yiric() { return bin_dir() / exe_name("yiric"); }
fs::path installed_yiri() { return bin_dir() / exe_name("yiri"); }

bool yiric_to_run(fs::path& out, std::string& err) {
  fs::path inst = installed_yiric();
  if (fs::is_regular_file(inst)) {
    out = inst;
    return true;
  }
  return find_yiric_source(out, err);
}

fs::path move_aside(const fs::path& p);

bool put_in_place(const fs::path& part, const fs::path& to, std::error_code& ec) {
  fs::rename(part, to, ec);
  if (ec) {
    if (const fs::path old = move_aside(to); !old.empty()) {
      fs::rename(part, to, ec);
      if (!ec) {
        std::cout << "yiri: the old " << to.string() << " was in use, so it was moved to " << old.string() << "\n";
      } else {
        std::error_code back;
        fs::rename(old, to, back);
        if (back) std::cerr << "yiri: the old " << to.string() << " is now " << old.string() << "\n";
      }
    }
  }
  std::error_code ignored;
  if (ec) fs::remove(part, ignored);
  return !ec;
}

bool copy_file(const fs::path& from, const fs::path& to, std::string& err) {
  std::error_code ec;
  if (fs::equivalent(from, to, ec) && !ec) return true;
  fs::path part = to;
  part += ".part";
  fs::copy_file(from, part, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    std::error_code ignored;
    fs::remove(part, ignored);
  } else {
    put_in_place(part, to, ec);
  }
  if (ec) {
    err = "cannot copy " + from.string() + " -> " + to.string() + ": " + ec.message();
    return false;
  }
  return true;
}

bool write_file(const fs::path& path, std::string_view data, std::string& err) {
  fs::path part = path;
  part += ".part";
  errno = 0;
  std::ofstream out(part, std::ios::binary);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  const int why = errno;
  std::error_code ec;
  if (!out) {
    ec = std::error_code(why != 0 ? why : EIO, std::generic_category());
    std::error_code ignored;
    fs::remove(part, ignored);
  } else {
    put_in_place(part, path, ec);
  }
  if (!ec) return true;
  err = "cannot write " + path.string() + ": " + ec.message();
  return false;
}

template <class S>
S unquote_path_entry(S part) {
  if (part.size() >= 2 && part.front() == '"' && part.back() == '"')
    part = part.substr(1, part.size() - 2);
  return part;
}

bool process_path_has(const fs::path& dir) {
  auto path = env_get("PATH");
  if (!path) return false;
  std::string dir_s = dir.string();
  size_t i = 0;
  while (i <= path->size()) {
    size_t j = path->find(kPathSep, i);
    if (j == std::string::npos) j = path->size();
    std::string part = path->substr(i, j - i);
#ifdef _WIN32
    part = unquote_path_entry(std::move(part));
#endif
    if (!part.empty() && dirs_equal(part, dir_s)) return true;
    if (j == path->size()) break;
    i = j + 1;
  }
  return false;
}

#ifdef _WIN32
const wchar_t* test_registry_root() {
  const wchar_t* v = _wgetenv(L"YIRI_TEST_REGISTRY_ROOT");
  return v && *v ? v : nullptr;
}

std::wstring reg_key(const wchar_t* sub) {
  const wchar_t* root = test_registry_root();
  return root ? std::wstring(root) + L"\\" + sub : std::wstring(sub);
}

bool read_user_path(std::wstring& out, DWORD& type) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, reg_key(L"Environment").c_str(), 0, KEY_READ, &key) !=
      ERROR_SUCCESS)
    return false;
  DWORD size = 0;
  type = REG_EXPAND_SZ;
  LONG rc = RegQueryValueExW(key, L"Path", nullptr, &type, nullptr, &size);
  if (rc == ERROR_FILE_NOT_FOUND) {
    RegCloseKey(key);
    out.clear();
    type = REG_EXPAND_SZ;
    return true;
  }
  if (rc != ERROR_SUCCESS) {
    RegCloseKey(key);
    return false;
  }
  out.assign(size / sizeof(wchar_t), 0);
  rc = RegQueryValueExW(key, L"Path", nullptr, &type, reinterpret_cast<LPBYTE>(out.data()), &size);
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS) return false;
  while (!out.empty() && out.back() == 0) out.pop_back();
  return true;
}

bool write_user_path(const std::wstring& value, DWORD type, std::string& err) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, reg_key(L"Environment").c_str(), 0, KEY_SET_VALUE, &key) !=
      ERROR_SUCCESS) {
    err = "cannot open user Environment key";
    return false;
  }
  LONG rc = RegSetValueExW(key, L"Path", 0, type, reinterpret_cast<const BYTE*>(value.c_str()),
                           static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS) {
    err = "cannot write user PATH";
    return false;
  }
  if (test_registry_root()) return true;
  SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment"),
                      SMTO_ABORTIFHUNG, 5000, nullptr);
  return true;
}

std::wstring path_prepend_w(const std::wstring& path, const std::wstring& dir) {
  std::string dir_n = normalize_dir(fs::path(dir).string());
  std::wstring out;
  size_t i = 0;
  bool found = false;
  while (i <= path.size()) {
    size_t j = path.find(L';', i);
    if (j == std::wstring::npos) j = path.size();
    std::wstring part = path.substr(i, j - i);
    if (!part.empty()) {
      if (dirs_equal(fs::path(part).string(), dir_n)) found = true;
      if (!out.empty()) out += L';';
      out += part;
    }
    if (j == path.size()) break;
    i = j + 1;
  }
  if (found) return out;
  if (out.empty()) return dir;
  return dir + L";" + out;
}

std::wstring path_remove_w(const std::wstring& path, const std::wstring& dir) {
  std::string dir_n = normalize_dir(fs::path(dir).string());
  std::wstring out;
  size_t i = 0;
  while (i <= path.size()) {
    size_t j = path.find(L';', i);
    if (j == std::wstring::npos) j = path.size();
    std::wstring part = path.substr(i, j - i);
    if (!part.empty() && !dirs_equal(fs::path(unquote_path_entry(part)).string(), dir_n)) {
      if (!out.empty()) out += L';';
      out += part;
    }
    if (j == path.size()) break;
    i = j + 1;
  }
  return out;
}

bool add_user_path(const fs::path& dir, std::string& err) {
  std::wstring cur;
  DWORD type = REG_EXPAND_SZ;
  if (!read_user_path(cur, type)) {
    err = "cannot read user PATH";
    return false;
  }
  std::wstring next = path_prepend_w(cur, dir.wstring());
  if (next == cur) {
    std::cout << "yiri: " << dir.string() << " is in the user PATH already\n";
    return true;
  }
  if (!write_user_path(next, type, err)) return false;
  std::cout << "yiri: added " << dir.string() << " to user PATH\n";
  std::cout << "yiri: open a new terminal for PATH to take effect\n";
  return true;
}

bool remove_user_path(const fs::path& dir, std::string& err) {
  std::wstring cur;
  DWORD type = REG_EXPAND_SZ;
  if (!read_user_path(cur, type)) {
    err = "cannot read user PATH";
    return false;
  }
  std::wstring next = path_remove_w(cur, dir.wstring());
  if (next == cur) return true;
  if (!write_user_path(next, type, err)) return false;
  std::cout << "yiri: removed " << dir.string() << " from user PATH\n";
  return true;
}

constexpr const wchar_t* kFileExtKey = L"Software\\Classes\\.yiri";
constexpr const wchar_t* kFileIconKey = L"Software\\Classes\\.yiri\\DefaultIcon";

fs::path file_icon_path() { return home_dir() / "yiri-file.ico"; }

std::wstring file_icon_value() {
  std::error_code ec;
  fs::path p = fs::absolute(file_icon_path(), ec);
  if (ec) p = file_icon_path();
  return p.make_preferred().wstring() + L",0";
}

std::wstring read_reg_default(HKEY root, const std::wstring& sub, const wchar_t* name = nullptr) {
  constexpr DWORD kinds = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_RT_REG_MULTI_SZ | RRF_NOEXPAND;
  DWORD size = 0;
  if (RegGetValueW(root, sub.c_str(), name, kinds, nullptr, nullptr, &size) != ERROR_SUCCESS)
    return {};
  std::wstring v(size / sizeof(wchar_t) + 1, 0);
  size = static_cast<DWORD>(v.size() * sizeof(wchar_t));
  if (RegGetValueW(root, sub.c_str(), name, kinds, nullptr, v.data(), &size) != ERROR_SUCCESS)
    return {};
  v.resize(wcslen(v.c_str()));
  return v;
}

bool write_reg_default(const std::wstring& sub, const std::wstring& value) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                      nullptr) != ERROR_SUCCESS)
    return false;
  const LONG rc =
      RegSetValueExW(key, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                     static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
  RegCloseKey(key);
  return rc == ERROR_SUCCESS;
}

void tell_explorer_icons_changed() {
  if (!test_registry_root()) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void register_file_icon() {
  std::wstring owner = read_reg_default(HKEY_CURRENT_USER, reg_key(kFileExtKey));
  if (owner.empty() && !test_registry_root())
    owner = read_reg_default(HKEY_LOCAL_MACHINE, kFileExtKey);
  if (!owner.empty()) {
    std::cout << "yiri: .yiri files belong to " << fs::path(owner).string()
              << "; their icon is not changed\n";
    return;
  }
  std::string err;
  if (!write_file(file_icon_path(), {reinterpret_cast<const char*>(kYiriFileIcon), sizeof kYiriFileIcon}, err)) {
    std::cerr << "yiri: " << err << "; .yiri files keep their icon\n";
    return;
  }
  if (!write_reg_default(reg_key(kFileIconKey), file_icon_value())) {
    std::cerr << "yiri: could not register the .yiri file icon for this user\n";
    return;
  }
  tell_explorer_icons_changed();
  std::cout << "yiri: .yiri files now show the yiri icon in Explorer\n";
}

void unregister_file_icon() {
  const std::wstring icon_key = reg_key(kFileIconKey);
  if (_wcsicmp(read_reg_default(HKEY_CURRENT_USER, icon_key).c_str(), file_icon_value().c_str()) != 0)
    return;
  if (RegDeleteTreeW(HKEY_CURRENT_USER, icon_key.c_str()) != ERROR_SUCCESS) {
    std::cerr << "yiri: could not remove the .yiri file icon of this user\n";
    return;
  }
  const std::wstring ext = reg_key(kFileExtKey);
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, ext.c_str(), 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
    DWORD subkeys = 0;
    DWORD values = 0;
    const LONG rc = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr,
                                     &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(key);
    if (rc == ERROR_SUCCESS && subkeys == 0 && values == 0)
      RegDeleteKeyW(HKEY_CURRENT_USER, ext.c_str());
  }
  tell_explorer_icons_changed();
  std::cout << "yiri: removed the .yiri file icon\n";
}

fs::path move_aside(const fs::path& p) {
  std::error_code ec;
  if (!fs::is_regular_file(p, ec)) return {};
  const fs::path tmp = fs::temp_directory_path(ec);
  if (ec) return {};
  const fs::path to = tmp / (p.stem().string() + "-uninstalled-" + std::to_string(GetCurrentProcessId()) +
                             p.extension().string());
  return MoveFileExW(p.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) ? to : fs::path();
}
#else
void register_file_icon() {}
void unregister_file_icon() {}
fs::path move_aside(const fs::path&) { return {}; }

std::string shell_env_line() {
  std::error_code ec;
  fs::path env = fs::absolute(home_dir() / "env", ec);
  if (ec) env = home_dir() / "env";
  if (auto home = env_get("HOME"); home && paths_same(env, fs::path(*home) / ".yiri" / "env"))
    return ". \"$HOME/.yiri/env\"";
  return ". \"" + env.string() + "\"";
}

bool add_user_path(const fs::path&, std::string&) {
  std::cout << "yiri: PATH is not changed. Add this line to the startup file of your shell\n"
            << "      (~/.profile, ~/.bashrc, ~/.zshrc) and open a new terminal:\n"
            << "  " << shell_env_line() << "\n";
  return true;
}
bool remove_user_path(const fs::path&, std::string&) {
  std::cout << "yiri: PATH is not changed. If the startup file of your shell has this line, remove it:\n"
            << "  " << shell_env_line() << "\n";
  return true;
}
#endif

std::optional<fs::path> find_on_path(std::string_view name) {
  auto path = env_get("PATH");
  if (!path) return std::nullopt;
  size_t i = 0;
  while (i <= path->size()) {
    size_t j = path->find(kPathSep, i);
    if (j == std::string::npos) j = path->size();
    std::string part = unquote_path_entry(path->substr(i, j - i));
    if (!part.empty()) {
      std::error_code ec;
      const fs::path exe = fs::path(part) / exe_name(name);
      if (fs::is_regular_file(exe, ec)) return exe;
    }
    if (j == path->size()) break;
    i = j + 1;
  }
  return std::nullopt;
}

std::optional<fs::path> in_vulkan_sdk(std::string_view name) {
  auto sdk = env_get("VULKAN_SDK");
  if (!sdk) return std::nullopt;
  for (const char* sub : {"Bin", "bin"}) {
    std::error_code ec;
    const fs::path exe = fs::path(*sdk) / sub / exe_name(name);
    if (fs::is_regular_file(exe, ec)) return exe;
  }
  return std::nullopt;
}

bool find_dxc(fs::path& out, std::string& err) {
  if (auto e = env_get("YIRI_DXC")) {
    std::error_code ec;
    if (fs::is_regular_file(*e, ec)) {
      out = fs::path(*e);
      return true;
    }
    err = "YIRI_DXC is not a file: " + *e;
    return false;
  }
  if (auto p = find_on_path("dxc")) {
    out = *p;
    return true;
  }
  if (auto p = in_vulkan_sdk("dxc")) {
    out = *p;
    return true;
  }
  err = "not found (needed only for --target dxil; set YIRI_DXC, put dxc on PATH, or set VULKAN_SDK)";
  return false;
}

bool find_spirv_val(fs::path& out, std::string& err) {
  if (auto p = find_on_path("spirv-val")) {
    out = *p;
    return true;
  }
  if (auto p = in_vulkan_sdk("spirv-val")) {
    out = *p;
    return true;
  }
  err = "not found (optional: validates --target spirv output; Vulkan SDK)";
  return false;
}

void doctor_dxc_hint() {
  fs::path p;
  std::string err;
  if (!find_dxc(p, err)) {
    std::cout << "yiri: dxc " << err << "\n";
  }
}

constexpr std::string_view ENV_HEAD = "# generated by yiri install";

bool foreign_env(const fs::path& p) {
  std::error_code ec;
  const fs::file_status st = fs::symlink_status(p, ec);
  if (st.type() == fs::file_type::not_found) return false;
  if (!fs::is_regular_file(st)) return true;
  std::ifstream in(p, std::ios::binary);
  std::string head(ENV_HEAD.size(), '\0');
  in.read(head.data(), static_cast<std::streamsize>(head.size()));
  return static_cast<size_t>(in.gcount()) != head.size() || head != ENV_HEAD;
}

bool install(bool add_path, bool add_icon, std::string& err) {
  fs::path home = home_dir();
  if (!validate_home(home, err)) return false;
  fs::path yiric_src;
  if (!find_yiric_source(yiric_src, err)) return false;
  fs::path me = current_exe();
  if (me.empty()) {
    err = "cannot locate yiri executable";
    return false;
  }
  if (foreign_env(home / "env")) {
    err = (home / "env").string() + " is not from yiri install, which writes a file of that name; rename it, or set YIRI_HOME to another folder";
    return false;
  }
  fs::path bin = bin_dir();
  std::error_code ec;
  fs::create_directories(bin, ec);
  if (ec) {
    err = "cannot create " + bin.string() + ": " + ec.message();
    return false;
  }
  fs::path dest_yiri = installed_yiri();
  fs::path dest_yiric = installed_yiric();
  if (!copy_file(me, dest_yiri, err)) return false;
  if (!copy_file(yiric_src, dest_yiric, err)) return false;

  std::string env_body = std::string(ENV_HEAD) + "\nexport PATH=\"" + bin.string() +
                         std::string(1, kPathSep) + "${PATH}\"\n";
  if (!write_file(home / "env", env_body, err)) return false;

  std::cout << "yiri: installed " << dest_yiri.string() << "\n";
  std::cout << "yiri: installed " << dest_yiric.string() << "\n";
  if (add_path) {
    if (!add_user_path(bin, err)) return false;
  } else {
    std::cout << "yiri: PATH not changed. Add this directory:\n  " << bin.string() << "\n";
  }
  if (add_icon) register_file_icon();
  doctor_dxc_hint();
  return true;
}

bool uninstall(bool remove_path, std::string& err) {
  fs::path bin = bin_dir();
  fs::path home = home_dir();
  unregister_file_icon();
  fs::path files[] = {installed_yiric(), installed_yiri(), home / "env", home / "yiri-file.ico"};
  std::string left;
  bool found = false;
  for (auto& p : files) {
    std::error_code ec;
    fs::path part = p;
    part += ".part";
    if (fs::is_regular_file(part, ec)) fs::remove(part, ec);
    if (fs::is_directory(p, ec) || (p == home / "env" && foreign_env(p))) {
      std::cout << "yiri: left " << p.string() << " alone: it is not from yiri install\n";
      continue;
    }
    if (fs::remove(p, ec)) {
      std::cout << "yiri: removed " << p.string() << "\n";
      found = true;
      continue;
    }
    if (!ec || ec == std::errc::no_such_file_or_directory) continue;
    found = true;
    if (const fs::path to = move_aside(p); !to.empty()) {
      std::cout << "yiri: " << p.string() << " is in use, so it was moved to " << to.string()
                << "; you can delete it there later\n";
      continue;
    }
    std::cerr << "yiri: could not remove " << p.string() << ": " << ec.message() << "\n";
    left += "\n  " + p.string();
  }
  if (!found) std::cout << "yiri: nothing is installed in " << home.string() << "\n";
  std::error_code ec;
  fs::remove(bin, ec);
  fs::remove(home, ec);
  if (remove_path && !remove_user_path(bin, err)) return false;
  if (!left.empty()) {
    err = "the uninstall is not complete; delete by hand:" + left;
    return false;
  }
  return true;
}

void print_doctor() {
  fs::path home = home_dir();
  fs::path bin = bin_dir();
  std::cout << "yiri v" << YIRI_VERSION << " (language v" << YIRI_LANGUAGE_VERSION << ")\n";
  std::cout << "home: " << home.string() << "\n";
  std::cout << "bin:  " << bin.string() << "\n";
  fs::path yiric;
  std::string err;
  if (yiric_to_run(yiric, err))
    std::cout << "yiric: " << yiric.string() << "\n";
  else
    std::cout << "yiric: missing (" << err << ")\n";
  if (process_path_has(bin))
    std::cout << "PATH: this process includes bin/\n";
  else
    std::cout << "PATH: this process does not include bin/ (new terminal after install)\n";
  fs::path tool;
  std::string terr;
  if (find_dxc(tool, terr))
    std::cout << "dxc: " << tool.string() << " (for --target dxil)\n";
  else
    std::cout << "dxc: " << terr << "\n";
  terr.clear();
  if (find_spirv_val(tool, terr))
    std::cout << "spirv-val: " << tool.string() << " (optional)\n";
  else
    std::cout << "spirv-val: " << terr << "\n";
}

#ifdef _WIN32
std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(n > 0 ? static_cast<size_t>(n) : 0, 0);
  if (n > 0)
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

std::wstring quote_win(const std::wstring& s) {
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : s) {
    if (c == L'\\') {
      slashes++;
      continue;
    }
    if (c == L'"') {
      out.append(slashes * 2 + 1, L'\\');
    } else {
      out.append(slashes, L'\\');
    }
    out += c;
    slashes = 0;
  }
  out.append(slashes * 2, L'\\');
  out += L"\"";
  return out;
}
#endif

int spawn_yiric(const std::vector<std::string>& args, const fs::path* err_file, std::string& err) {
  fs::path yiric;
  if (!yiric_to_run(yiric, err)) return 1;
#ifdef _WIN32
  std::wstring cmd = quote_win(yiric.wstring());
  for (auto& a : args) {
    cmd += L" ";
    cmd += quote_win(widen(a));
  }
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(0);
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  HANDLE err_h = INVALID_HANDLE_VALUE;
  if (err_file) {
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    err_h = CreateFileW(err_file->c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
  }
  if (err_h != INVALID_HANDLE_VALUE) {
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = err_h;
  }
  PROCESS_INFORMATION pi{};
  const BOOL started = CreateProcessW(yiric.c_str(), buf.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                      nullptr, &si, &pi);
  const std::error_code why(started ? 0 : static_cast<int>(GetLastError()), std::system_category());
  if (err_h != INVALID_HANDLE_VALUE) CloseHandle(err_h);
  if (!started) {
    err = "cannot run " + yiric.string() + ": " + why.message();
    return 1;
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  if (code >= 0xC0000000u && code != 0xC000013Au) {
    std::ostringstream hex;
    hex << std::hex << std::uppercase << code;
    err = yiric.string() + " crashed (0x" + hex.str() + ")";
  }
  return static_cast<int>(code);
#else
  std::vector<char*> argv;
  std::string exe = yiric.string();
  argv.push_back(exe.data());
  std::vector<std::string> owned = args;
  for (auto& a : owned) argv.push_back(a.data());
  argv.push_back(nullptr);
  const std::string err_path = err_file ? err_file->string() : std::string();
  pid_t pid = fork();
  if (pid == 0) {
    if (!err_path.empty()) {
      const int fd = open(err_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (fd >= 0) dup2(fd, 2);
    }
    execv(exe.c_str(), argv.data());
    const std::string why = "yiri: cannot run " + exe + ": " + std::generic_category().message(errno) + "\n";
    [[maybe_unused]] const auto told = write(2, why.data(), why.size());
    _exit(1);
  }
  if (pid < 0) {
    err = "cannot run " + yiric.string() + ": " + std::generic_category().message(errno);
    return 1;
  }
  int st = 0;
  waitpid(pid, &st, 0);
  if (WIFEXITED(st)) return WEXITSTATUS(st);
  if (WIFSIGNALED(st) && WTERMSIG(st) != SIGINT)
    err = yiric.string() + " crashed (signal " + std::to_string(WTERMSIG(st)) + ")";
  return 1;
#endif
}

std::string shown(const std::vector<std::string>& words) {
  std::string out;
  for (const auto& w : words) out += " " + w;
  return out;
}

int exec_yiric(const std::vector<std::string>& args, const fs::path* err_file = nullptr) {
  std::string err;
  const int rc = spawn_yiric(args, err_file, err);
  if (!err.empty()) std::cerr << "yiri: " << err << "; the arguments were" << shown(args) << "\n";
  return rc;
}

void print_failed(const std::vector<std::string>& failed, size_t all) {
  if (failed.empty() || all < 2) return;
  std::cerr << "yiri: " << failed.size() << " of " << all << " files failed:" << shown(failed) << "\n";
}

bool is_ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

bool is_ident_char(char c) { return is_ident_start(c) || (c >= '0' && c <= '9'); }

struct SrcShape {
  bool module = false;
  bool kernel = false;
  bool host_ann = false;
  bool has_enum = false;
  std::vector<std::string> imports;
};

SrcShape scan_src(std::string_view src) {
  SrcShape sh;
  const size_t n = src.size();
  size_t i = 0;
  auto skip_trivia = [&]() {
    while (i < n) {
      const char c = src[i];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        i++;
      } else if (c == '/' && i + 1 < n && src[i + 1] == '/') {
        while (i < n && src[i] != '\n') i++;
      } else if (c == '/' && i + 1 < n && src[i + 1] == '*') {
        const size_t close = src.find("*/", i + 2);
        i = close == std::string_view::npos ? n : close + 2;
      } else {
        break;
      }
    }
  };
  auto ident = [&]() {
    const size_t s = i;
    if (i < n && is_ident_start(src[i])) {
      while (i < n && is_ident_char(src[i])) i++;
    }
    return src.substr(s, i - s);
  };
  while (true) {
    skip_trivia();
    if (i >= n) break;
    const char c = src[i];
    if (c == '"') {
      i++;
      while (i < n && src[i] != '\n' && src[i] != '"') i += (src[i] == '\\' && i + 1 < n) ? 2 : 1;
      if (i < n && src[i] == '"') i++;
    } else if (c == '@') {
      i++;
      skip_trivia();
      const auto name = ident();
      if (name == "kernel")
        sh.kernel = true;
      else if (name == "host")
        sh.host_ann = true;
    } else if (is_ident_start(c)) {
      const auto w = ident();
      if (w == "module") {
        sh.module = true;
      } else if (w == "enum") {
        sh.has_enum = true;
      } else if (w == "import") {
        skip_trivia();
        const auto name = ident();
        if (!name.empty()) sh.imports.emplace_back(name);
      }
    } else if (c >= '0' && c <= '9') {
      while (i < n && is_ident_char(src[i])) i++;
    } else {
      i++;
    }
  }
  return sh;
}

SrcShape scan_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return {};
  std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return scan_src(src);
}

bool looks_host(const SrcShape& sh) {
  if (sh.module) return true;
  if (sh.kernel) return false;
  return sh.has_enum || sh.host_ann;
}

bool read_text(const fs::path& p, std::string& out, std::string& err) {
  std::ifstream in(p, std::ios::binary);
  if (!in) {
    err = "cannot read " + p.string();
    return false;
  }
  std::ostringstream os;
  os << in.rdbuf();
  out = os.str();
  return true;
}

bool parse_u64_arg(const std::string& s, uint64_t& out) {
  if (s.empty()) return false;
  char* end = nullptr;
  errno = 0;
  const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
  if (!end || *end != '\0' || errno == ERANGE) return false;
  if (v != 0 && s.find('-') != std::string::npos) return false;
  out = v;
  return true;
}

bool parse_u32_arg(const std::string& s, uint32_t& out) {
  uint64_t v = 0;
  if (!parse_u64_arg(s, v) || v > 0xffffffffull) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

bool flag_takes_value(std::string_view a) {
  return a == "-o" || a == "--output" || a == "-t" || a == "--target" || a == "--schedule" ||
         a == "--emit-xml" || a == "--opt" || a == "--fp-contract" || a == "--wave-queue" ||
         a == "--wave-state" || a == "--spv-selftest" || a == "--tir-spv-selftest" ||
         a == "--tir-hlsl-selftest" || a == "--rays" || a == "--width" || a == "--height" ||
         a == "--bounces";
}

size_t first_positional(const std::vector<std::string>& args) {
  for (size_t i = 0; i < args.size(); i++) {
    if (flag_takes_value(args[i])) {
      if (i + 1 < args.size()) i++;
      continue;
    }
    if (!args[i].empty() && args[i][0] == '-') continue;
    return i;
  }
  return std::string::npos;
}

std::vector<std::string> strip_flags(const std::vector<std::string>& args,
                                     std::initializer_list<const char*> names) {
  std::vector<std::string> out;
  for (size_t i = 0; i < args.size(); i++) {
    bool hit = false;
    for (const char* n : names) {
      if (args[i] == n) {
        hit = true;
        break;
      }
    }
    if (hit) {
      if (i + 1 < args.size() && (args[i + 1].empty() || args[i + 1][0] != '-')) i++;
      continue;
    }
    out.push_back(args[i]);
  }
  return out;
}

std::string take_output_flag(std::vector<std::string>& args, std::string& bad,
                             std::string& trailing) {
  std::string o;
  std::vector<std::string> keep;
  for (size_t i = 0; i < args.size(); i++) {
    if (args[i] == "-o" || args[i] == "--output") {
      if (i + 1 >= args.size())
        trailing = args[i];
      else if (args[i + 1].empty() || args[i + 1][0] == '-')
        bad = args[i];
      else
        o = args[++i];
      continue;
    }
    keep.push_back(args[i]);
  }
  args = std::move(keep);
  return o;
}

bool lib_alone_may_succeed(const std::vector<std::string>& args) {
  for (const auto& a : args) {
    if (a == "--dump-types" || a == "--emit-tir" || a == "--emit-tir-wave" || a == "--emit-xml" ||
        a == "--from-xml" || a == "-h" || a == "--help" || a == "-V" || a == "--version" ||
        a == "--tir-selftest" || a == "--tir-spv-selftest" || a == "--tir-hlsl-selftest" || a == "--spv-selftest")
      return true;
  }
  return false;
}

#ifdef _WIN32
constexpr const char* kTempVar = "TEMP";
#else
constexpr const char* kTempVar = "TMPDIR";
#endif

fs::path make_temp_dir(std::string& err) {
  std::error_code ec;
  const fs::path root = fs::temp_directory_path(ec);
  if (ec) {
    err = "the temporary directory cannot be used: " + ec.message() + "; set " + kTempVar +
          " to a directory that exists";
    return {};
  }
#ifdef _WIN32
  const auto pid = std::to_string(GetCurrentProcessId());
#else
  const auto pid = std::to_string(getpid());
#endif
  for (int attempt = 0; attempt < 16 && !ec; attempt++) {
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = root / ("yiri-cli-" + pid + "-" + std::to_string(ticks + attempt));
    if (fs::create_directory(dir, ec)) return dir;
  }
  err = "cannot write in the temporary directory " + root.string() + ": " + ec.message() + "; set " + kTempVar +
        " to a directory that you can write in";
  return {};
}

void print_host_plan(const yiri::HostPlan& plan) {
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
}

void print_manifest_list(const yiri::Manifest& man) {
  for (const auto& k : man.kernels) {
    std::cout << "kernel " << k.name << " schedule " << k.schedule << "\n";
    for (const auto& st : k.stages) std::cout << "stage " << st.entry << "\n";
  }
}

void relay_yiric_stderr(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("yiric: wrote ", 0) != 0) std::cerr << line << "\n";
  }
}

bool compile_to_manifest(const fs::path& src, yiri::Manifest& man, std::string& err) {
  const fs::path dir = make_temp_dir(err);
  if (dir.empty()) return false;
  const fs::path prefix = dir / "k";
  const fs::path messages = dir / "stderr.txt";
  const int rc = exec_yiric({src.string(), "--target", "spirv", "-o", prefix.string()}, &messages);
  relay_yiric_stderr(messages);
  const fs::path json_path = dir / "k.yiri.json";
  std::string text;
  const bool ok = rc == 0 && read_text(json_path, text, err) && yiri::Manifest::from_json(text, man, err);
  std::error_code ec;
  fs::remove_all(dir, ec);
  if (rc != 0) {
    err = "yiric failed for " + src.string();
    return false;
  }
  return ok;
}

bool load_manifest_arg(const fs::path& p, yiri::Manifest& man, std::string& err) {
  const auto s = p.string();
  if (s.size() >= 5 && s.compare(s.size() - 5, 5, ".json") == 0) {
    std::string text;
    if (!read_text(p, text, err)) return false;
    if (yiri::Manifest::from_json(text, man, err)) return true;
    err = s + ": " + err;
    return false;
  }
  return compile_to_manifest(p, man, err);
}

int cmd_check(const std::vector<std::string>& args) {
  std::vector<std::string> files;
  std::vector<std::string> extra;
  for (const auto& a : args) {
    if (a.size() >= 5 && a.compare(a.size() - 5, 5, ".yiri") == 0)
      files.push_back(a);
    else
      extra.push_back(a);
  }
  if (files.empty()) {
    const size_t named = first_positional(args);
    std::error_code ec;
    if (named == std::string::npos)
      std::cerr << "yiri: check: missing input\n";
    else if (fs::is_directory(args[named], ec))
      std::cerr << "yiri: check: `" << args[named] << "` is a directory; `yiri compile " << args[named]
                << " --check` checks the files in it\n";
    else
      std::cerr << "yiri: check: `" << args[named] << "` is not a .yiri file\n";
    return 2;
  }
  int rc = 0;
  std::vector<std::string> failed;
  for (const auto& f : files) {
    std::vector<std::string> fwd = extra;
    fwd.insert(fwd.begin(), f);
    fwd.push_back("--check");
    const int c = exec_yiric(fwd);
    if (c != 0) {
      rc = c;
      failed.push_back(f);
    }
  }
  print_failed(failed, files.size());
  return rc;
}

int cmd_plan(const std::vector<std::string>& args) {
  std::string input;
  yiri::HostRequest req;
  req.ray_count = 1024;
  for (size_t i = 0; i < args.size(); i++) {
    const auto& a = args[i];
    auto need = [&](uint64_t* u64, uint32_t* u32) -> bool {
      if (i + 1 >= args.size() || (!args[i + 1].empty() && args[i + 1][0] == '-')) {
        std::cerr << "yiri: missing value for " << a << "\n";
        return false;
      }
      if (u64) {
        if (!parse_u64_arg(args[i + 1], *u64)) {
          std::cerr << "yiri: invalid value for " << a << "\n";
          return false;
        }
      } else if (u32) {
        if (!parse_u32_arg(args[i + 1], *u32)) {
          std::cerr << "yiri: invalid value for " << a << "\n";
          return false;
        }
      }
      i++;
      return true;
    };
    if (a == "--rays") {
      if (!need(&req.ray_count, nullptr)) return 2;
      continue;
    }
    if (a == "--width") {
      if (!need(nullptr, &req.width)) return 2;
      continue;
    }
    if (a == "--height") {
      if (!need(nullptr, &req.height)) return 2;
      continue;
    }
    if (a == "--bounces") {
      if (!need(nullptr, &req.bounces)) return 2;
      continue;
    }
    if (!a.empty() && a[0] == '-') {
      std::cerr << "yiri: unknown flag " << a << "\n";
      return 2;
    }
    if (input.empty())
      input = a;
    else {
      std::cerr << "yiri: unexpected argument " << a << "\n";
      return 2;
    }
  }
  if (input.empty()) {
    std::cerr << "yiri: plan: missing input\n";
    return 2;
  }
  yiri::Manifest man;
  std::string err;
  if (!load_manifest_arg(input, man, err)) {
    std::cerr << "yiri: " << err << "\n";
    return 1;
  }
  if (man.kernels.empty()) {
    std::cerr << "yiri: no kernels in " << input << "\n";
    return 1;
  }
  yiri::HostPlan plan;
  if (!yiri::plan_kernel(man.kernels[0], req, plan, err)) {
    std::cerr << "yiri: " << input << ": " << err << "\n";
    return 1;
  }
  print_host_plan(plan);
  return 0;
}

int cmd_validate(const std::vector<std::string>& args) {
  if (args.empty()) {
    std::cerr << "yiri: validate: missing input\n";
    return 2;
  }
  int rc = 0;
  for (const auto& a : args) {
    if (!a.empty() && a[0] == '-') {
      std::cerr << "yiri: unknown flag " << a << "\n";
      return 2;
    }
    yiri::Manifest man;
    std::string err;
    if (!load_manifest_arg(a, man, err)) {
      std::cerr << "yiri: " << err << "\n";
      rc = 1;
      continue;
    }
    if (man.kernels.empty()) {
      std::cerr << "yiri: no kernels in " << a << "\n";
      rc = 1;
      continue;
    }
    for (const auto& k : man.kernels) {
      if (!k.validate(err)) {
        std::cerr << "yiri: " << a << ": " << err << "\n";
        rc = 1;
      }
    }
  }
  return rc;
}

int cmd_list(const std::vector<std::string>& args) {
  if (args.size() != 1 || (!args[0].empty() && args[0][0] == '-')) {
    std::cerr << "yiri: list: expected one input\n";
    return 2;
  }
  yiri::Manifest man;
  std::string err;
  if (!load_manifest_arg(args[0], man, err)) {
    std::cerr << "yiri: " << err << "\n";
    return 1;
  }
  if (man.kernels.empty()) {
    std::cerr << "yiri: no kernels in " << args[0] << "\n";
    return 1;
  }
  print_manifest_list(man);
  return 0;
}

constexpr const char* kInitKernel =
    "resource scene: accel;\n"
    "resource origins: buffer<float4>;\n"
    "resource visibility: buffer<uint>;\n"
    "\n"
    "@kernel\n"
    "@numthreads(64, 1, 1)\n"
    "fn trace_visibility(@dispatch_id dtid: uint3) {\n"
    "    let idx = dtid.x;\n"
    "    let o = origins[idx];\n"
    "    let r = ray_make(o.xyz, 0.001, float3(0.0, 1.0, 0.0), 1000.0);\n"
    "    let q = ray_query();\n"
    "    q.trace(scene, flags: 0u, mask: 0xFFu, r);\n"
    "    while q.proceed() {\n"
    "        if q.candidate_is_nonopaque_triangle() {\n"
    "            q.commit_candidate();\n"
    "        }\n"
    "    }\n"
    "    visibility[idx] = q.committed() ? 0u : 1u;\n"
    "}\n";

int cmd_init(const std::vector<std::string>& args) {
  fs::path dir = ".";
  if (args.size() > 1) {
    std::cerr << "yiri: init: unexpected argument `" << args[1] << "`; put a path with blanks in quotes\n";
    return 2;
  }
  if (args.size() == 1) {
    if (!args[0].empty() && args[0][0] == '-') {
      std::cerr << "yiri: unknown flag " << args[0] << "\n";
      return 2;
    }
    dir = args[0];
  }
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    std::cerr << "yiri: cannot create " << dir.string() << ": " << ec.message() << "\n";
    return 1;
  }
  const fs::path dest = dir / "kernel.yiri";
  if (fs::exists(dest, ec)) {
    std::cerr << "yiri: " << dest.string() << " already exists\n";
    return 1;
  }
  std::string err;
  if (!write_file(dest, kInitKernel, err)) {
    std::cerr << "yiri: " << err << "\n";
    return 1;
  }
  std::cout << "yiri: wrote " << dest.string() << "\n";
  return 0;
}

int compile_dir(const fs::path& dir, std::vector<std::string> rest) {
  std::string bad_o;
  std::string trailing_o;
  const std::string outdir = take_output_flag(rest, bad_o, trailing_o);
  if (!bad_o.empty()) {
    std::cerr << "yiri: missing value for " << bad_o << "\n";
    return 2;
  }
  if (!trailing_o.empty())
    std::cerr << "yiri: ignoring " << trailing_o << " at the end: it has no value\n";
  if (!outdir.empty()) {
    std::error_code ec;
    fs::create_directories(outdir, ec);
    if (ec) {
      std::cerr << "yiri: cannot create " << outdir << ": " << ec.message() << "\n";
      return 1;
    }
  }
  std::vector<fs::path> files;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code skip;
    if (!it->is_regular_file(skip)) continue;
    if (it->path().extension() == ".yiri") files.push_back(it->path());
  }
  if (ec) {
    std::cerr << "yiri: cannot read " << dir.string() << ": " << ec.message() << "\n";
    return 1;
  }
  std::sort(files.begin(), files.end());
  if (files.empty()) {
    std::cerr << "yiri: no .yiri files in " << dir.string() << "\n";
    return 2;
  }
  std::vector<SrcShape> shapes;
  shapes.reserve(files.size());
  for (const auto& f : files) shapes.push_back(scan_file(f));
  const bool skip_libs = !lib_alone_may_succeed(rest);
  auto importer_of = [&](size_t self) {
    const std::string stem = files[self].stem().string();
    for (size_t m = 0; m < files.size(); m++) {
      if (m == self) continue;
      for (const auto& name : shapes[m].imports)
        if (name == stem) return m;
    }
    return files.size();
  };
  const auto xml_writers = std::count_if(shapes.begin(), shapes.end(), [](const SrcShape& s) { return !looks_host(s); });
  if (std::find(rest.begin(), rest.end(), "--emit-xml") != rest.end() && xml_writers > 1) {
    std::cerr << "yiri: compile: --emit-xml names one file, and " << xml_writers << " files of " << dir.string()
              << " would write it; compile them one by one\n";
    return 2;
  }
  int rc = 0;
  std::vector<std::string> failed;
  for (size_t n = 0; n < files.size(); n++) {
    const fs::path& f = files[n];
    const bool host = looks_host(shapes[n]);
    if (skip_libs && !host && !shapes[n].kernel) {
      const size_t by = importer_of(n);
      if (by < files.size()) {
        std::cerr << "yiri: skipping " << f.filename().string() << ": a library imported by "
                  << files[by].filename().string() << "\n";
        continue;
      }
    }
    std::vector<std::string> fwd;
    fwd.push_back(f.string());
    if (host) {
      auto stripped = strip_flags(rest, {"-t", "--target"});
      fwd.push_back("--target");
      fwd.push_back("cpp");
      fwd.insert(fwd.end(), stripped.begin(), stripped.end());
    } else {
      fwd.insert(fwd.end(), rest.begin(), rest.end());
    }
    if (!outdir.empty()) {
      fwd.push_back("-o");
      fwd.push_back((fs::path(outdir) / (host ? f.stem().string() + ".cpp" : f.filename().string())).string());
    }
    const int c = exec_yiric(fwd);
    if (c != 0) {
      rc = c;
      failed.push_back(f.string());
    }
  }
  print_failed(failed, files.size());
  return rc;
}

int cmd_compile(std::vector<std::string> args) {
  const size_t i = first_positional(args);
  std::error_code ec;
  if (i != std::string::npos && fs::is_directory(args[i], ec)) {
    const fs::path dir = args[i];
    args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
    return compile_dir(dir, std::move(args));
  }
  return exec_yiric(args);
}

bool is_unknown_command(const std::string& a) {
  std::error_code ec;
  return !a.empty() && a[0] != '-' && a.find_first_of("./\\:") == std::string::npos &&
         !fs::exists(fs::path(a), ec);
}

std::string try_target(const char* target) {
  std::string why;
  const fs::path dir = make_temp_dir(why);
  if (dir.empty()) return why;
  const fs::path src = dir / "kernel.yiri";
  const fs::path messages = dir / "stderr.txt";
  if (write_file(src, kInitKernel, why)) {
    const int rc = spawn_yiric({src.string(), "--target", target, "-o", (dir / "k").string()}, &messages, why);
    std::ifstream in(messages, std::ios::binary);
    for (std::string line; rc != 0 && why.empty() && std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      why = line;
    }
    if (rc != 0 && why.empty()) why = "yiric ended with " + std::to_string(rc) + " and said nothing";
    if (std::string made; rc == 0 && std::string_view(target) == "dxil" &&
                          read_text(dir / "k.trace_visibility.dxil", made, why) &&
                          (made.size() < 20 || made.compare(4, 16, std::string(16, '\0')) == 0))
      why = "dxc does not sign what it writes, and D3D12 takes only signed shaders";
  }
  std::error_code ec;
  fs::remove_all(dir, ec);
  return why;
}

struct VulkanDriver {
  std::string name;
  std::string version;
};

std::vector<VulkanDriver> vulkan_drivers() {
  std::vector<std::pair<std::string, fs::path>> files;
  std::optional<std::string> list = env_get("VK_DRIVER_FILES");
  if (!list) list = env_get("VK_ICD_FILENAMES");
  if (list) {
    std::istringstream in(*list);
    for (std::string part; std::getline(in, part, kPathSep);)
      if (!part.empty()) files.emplace_back(fs::path(part).filename().string(), part);
  } else {
#ifdef _WIN32
    wchar_t system[MAX_PATH];
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    std::error_code ec;
    if (n == 0 || n >= MAX_PATH || !fs::exists(fs::path(system) / "vulkan-1.dll", ec)) return {};
    for (const wchar_t* id : {L"{4d36e968-e325-11ce-bfc1-08002be10318}", L"{5c4c3332-344d-483c-8739-259e934c9cc8}"}) {
      const std::wstring cls = std::wstring(L"SYSTEM\\CurrentControlSet\\Control\\Class\\") + id + L"\\";
      for (int i = 0; i < 64; i++) {
        const std::wstring key = cls + (i < 10 ? L"000" : L"00") + std::to_wstring(i);
        const std::wstring json = read_reg_default(HKEY_LOCAL_MACHINE, key, L"VulkanDriverName");
        if (!json.empty())
          files.emplace_back(fs::path(read_reg_default(HKEY_LOCAL_MACHINE, key, L"DriverDesc")).string(), json);
      }
    }
    HKEY list_key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_QUERY_VALUE, &list_key) ==
        ERROR_SUCCESS) {
      for (DWORD i = 0;; i++) {
        std::wstring name(32768, 0);
        DWORD len = static_cast<DWORD>(name.size());
        DWORD type = 0;
        DWORD off = 1;
        DWORD size = sizeof(off);
        const LONG rc = RegEnumValueW(list_key, i, name.data(), &len, nullptr, &type, reinterpret_cast<BYTE*>(&off), &size);
        if (rc == ERROR_MORE_DATA) continue;
        if (rc != ERROR_SUCCESS) break;
        name.resize(len);
        if (type == REG_DWORD && off == 0) files.emplace_back(fs::path(name).filename().string(), name);
      }
      RegCloseKey(list_key);
    }
#else
    std::vector<fs::path> dirs = {"/etc/vulkan/icd.d", "/usr/share/vulkan/icd.d", "/usr/local/share/vulkan/icd.d",
                                  "/usr/local/etc/vulkan/icd.d", "/opt/homebrew/share/vulkan/icd.d"};
    if (auto home = env_get("HOME")) dirs.push_back(fs::path(*home) / ".local/share/vulkan/icd.d");
    for (const auto& dir : dirs) {
      std::error_code ec;
      for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json") files.emplace_back(it->path().filename().string(), it->path());
    }
#endif
  }
  std::vector<VulkanDriver> out;
  for (const auto& [name, file] : files) {
    std::string text;
    std::string err;
    if (!read_text(file, text, err)) continue;
    const std::string key = "\"api_version\"";
    const size_t at = text.find(key);
    const size_t open = at == std::string::npos ? at : text.find('"', at + key.size());
    const size_t close = open == std::string::npos ? open : text.find('"', open + 1);
    if (close != std::string::npos) out.push_back({name, text.substr(open + 1, close - open - 1)});
  }
  return out;
}

bool has_vulkan_1_3(const std::string& version) {
  int major = 0;
  int minor = 0;
  char dot = 0;
  std::istringstream in(version);
  return (in >> major >> dot >> minor) && dot == '.' && (major > 1 || (major == 1 && minor >= 3));
}

void print_verdicts() {
  const auto say = [](const char* what, const std::string& why) {
    std::cout << what << ": " << (why.empty() ? "works" : "does not work: " + why) << "\n";
  };
  fs::path p;
  std::string err;
  const bool has_yiric = yiric_to_run(p, err);
  const std::string spirv =
      has_yiric ? try_target("spirv") : "there is no yiric; put it beside yiri, or set YIRI_YIRIC to it";
  say("compile to SPIR-V (Vulkan)", spirv);

  const std::string get_dxc =
      "install the Vulkan SDK (https://vulkan.lunarg.com), or set YIRI_DXC to a dxc from "
      "https://github.com/microsoft/DirectXShaderCompiler/releases";
  std::string dxil;
  if (!spirv.empty()) {
    dxil = "yiric does not run, see above";
  } else if (!find_dxc(p, err)) {
    dxil = env_get("YIRI_DXC") ? err + "; correct it or unset it" : "there is no dxc; " + get_dxc;
  } else if (dxil = try_target("dxil"); !dxil.empty()) {
    dxil += "; this dxc is too old or broken: " + get_dxc;
  }
  say("compile to DXIL (D3D12)", dxil);

  const auto drivers = vulkan_drivers();
  const auto good = std::find_if(drivers.begin(), drivers.end(),
                                 [](const VulkanDriver& d) { return has_vulkan_1_3(d.version); });
  if (drivers.empty()) {
    say("run on the GPU", "no Vulkan driver is installed; install the driver from the maker of your graphics card");
  } else if (good == drivers.end()) {
    say("run on the GPU", "the driver of " + drivers[0].name + " has Vulkan " + drivers[0].version +
                              ", and yiri's shaders need 1.3; install a newer driver");
  } else {
    std::cout << "run on the GPU: should work: " << good->name << " has a driver with Vulkan " << good->version
              << ". Not looked at, the GPU is not started: kernels that trace rays need VK_KHR_ray_query, or "
                 "raytracing tier 1.1 in D3D12\n";
  }
}

struct CommandUsage {
  std::string_view name;
  const char* text;
};

constexpr CommandUsage kUsages[] = {
    {"install",
     "usage: yiri install [--no-path] [--no-icon]\n"
     "\n"
     "Copies yiri and yiric into bin/ of the install directory (`yiri home` prints it). On\n"
     "Windows, adds bin/ to PATH and gives .yiri files the yiri icon; elsewhere, prints the\n"
     "line that your shell needs.\n"
     "\n"
     "  --no-path    copy only; do not change PATH or the file icon\n"
     "  --no-icon    do not change the file icon\n"},
    {"uninstall",
     "usage: yiri uninstall [--keep-path]\n"
     "\n"
     "Removes what `yiri install` made: the files, the entry in PATH and the file icon.\n"
     "\n"
     "  --keep-path  leave the entry in PATH\n"},
    {"home",
     "usage: yiri home\n"
     "\n"
     "Prints the install directory: YIRI_HOME if it is set, else %LOCALAPPDATA%\\yiri or ~/.yiri.\n"},
    {"env",
     "usage: yiri env\n"
     "\n"
     "Prints bin/ of the install directory, the one that belongs in PATH.\n"},
    {"which",
     "usage: yiri which\n"
     "\n"
     "Prints the yiric that yiri runs: the installed one, else YIRI_YIRIC, else the one beside\n"
     "yiri. Ends with 1 if there is none.\n"},
    {"doctor",
     "usage: yiri doctor\n"
     "\n"
     "Prints the versions, the install directory, PATH, and the yiric, dxc and spirv-val in use.\n"
     "Then says whether compiling to SPIR-V and to DXIL works, by compiling a small kernel in the\n"
     "temporary directory, whether a kernel can run on the GPU, and what to install if not.\n"
     "The GPU is not started.\n"},
    {"help",
     "usage: yiri help [command]\n"
     "\n"
     "Lists the commands, or prints what one of them takes, like `yiri <command> --help`.\n"},
    {"version",
     "usage: yiri version\n"
     "\n"
     "Prints the version of yiri and of the language, and the yiric in use. Also -V, --version.\n"},
    {"check",
     "usage: yiri check <file.yiri...> [options of yiric]\n"
     "\n"
     "Finds the errors that compiling would find (yiric --check) and writes no files.\n"},
    {"plan",
     "usage: yiri plan <file.yiri|file.yiri.json> [options]\n"
     "\n"
     "Prints what a host prepares for the first kernel of the file and the order of the\n"
     "dispatches. A source is compiled in the temporary directory first.\n"
     "\n"
     "  --rays N     number of rays (default 1024)\n"
     "  --width W    width of the image, for a kernel that is dispatched over one\n"
     "  --height H   height of that image\n"
     "  --bounces N  how often the stages of a bounce run (default: what the manifest says)\n"},
    {"validate",
     "usage: yiri validate <file.yiri|file.yiri.json...>\n"
     "\n"
     "Checks manifests against schema 1. Prints nothing if they are right. A source is compiled\n"
     "in the temporary directory first.\n"},
    {"list",
     "usage: yiri list <file.yiri|file.yiri.json>\n"
     "\n"
     "Prints the kernels of a file with their schedule and stages. A source is compiled in the\n"
     "temporary directory first.\n"},
    {"init",
     "usage: yiri init [dir]\n"
     "\n"
     "Writes a small kernel.yiri into dir (default: the current directory). It never replaces one.\n"},
    {"compile",
     "usage: yiri compile <dir> [-o <outdir>] [options of yiric]\n"
     "       yiri compile <file.yiri> [options of yiric]\n"
     "\n"
     "Compiles every .yiri file of dir, not of the directories in it, into outdir (default:\n"
     "beside the sources; the C++ of a host file goes to the current directory), or one\n"
     "file as yiric does. `yiric --help` lists the options.\n"},
};

const CommandUsage* usage_of(std::string_view cmd) {
  for (const auto& u : kUsages)
    if (u.name == cmd) return &u;
  return nullptr;
}

bool is_help_flag(std::string_view a) { return a == "-h" || a == "--help"; }

void warn_ignored(std::string_view cmd, const std::vector<std::string>& args,
                  std::initializer_list<std::string_view> known = {}) {
  for (size_t i = 1; i < args.size(); i++) {
    if (std::find(known.begin(), known.end(), args[i]) != known.end()) continue;
    std::cerr << "yiri: warning: ignoring `" << args[i] << "`: `yiri " << cmd
              << "` does not know it; `yiri " << cmd << " --help` shows what it takes\n";
  }
}

void print_help() {
  std::cout << "yiri v" << YIRI_VERSION << " (language v" << YIRI_LANGUAGE_VERSION
            << ") - toolchain manager (compile with yiric)\n"
            << "\n"
            << "Install\n"
            << "  yiri install            copy yiri/yiric into the user home. On Windows, add them\n"
            << "                          to PATH and give .yiri files the yiri icon; elsewhere,\n"
            << "                          print the line that your shell needs\n"
            << "  yiri install --no-path  copy only; do not change PATH or the file icon\n"
            << "  yiri install --no-icon  do not change the file icon\n"
            << "  yiri uninstall          remove the install\n"
            << "  yiri uninstall --keep-path\n"
            << "                          remove the install, but not its entry in PATH\n"
            << "  yiri home               print install directory\n"
            << "  yiri env                print the bin directory in it, the one for PATH\n"
            << "  yiri which              print yiric path that would run\n"
            << "  yiri doctor             PATH, yiric, dxc, spirv-val; whether compiling and\n"
            << "                          running on the GPU will work\n"
            << "  yiri version\n"
            << "  yiri help [command]     this text, or what one command takes; also\n"
            << "                          yiri <command> --help\n"
            << "\n"
            << "Inspect\n"
            << "  yiri check <file.yiri...>              yiric --check (no output files)\n"
            << "  yiri plan <src|*.yiri.json> [options]  host plan (required / generated / sequence)\n"
            << "      --rays N --width W --height H --bounces N\n"
            << "  yiri validate <src|*.yiri.json...>     manifest schema 1\n"
            << "  yiri list <src|*.yiri.json>            kernel name, schedule, stages\n"
            << "\n"
            << "Project\n"
            << "  yiri init [dir]         write a minimal kernel.yiri\n"
            << "  yiri compile <dir>      compile *.yiri in a directory (not recursive)\n"
            << "  yiri compile <args>     a file as the first arg is forwarded to yiric\n"
            << "  yiri kernel.yiri ...    same as compile\n"
            << "\n"
            << "Environment\n"
            << "  YIRI_HOME               install root (default: %LOCALAPPDATA%\\yiri or ~/.yiri)\n"
            << "  YIRI_YIRIC              yiric binary to copy on install, and to run when none\n"
            << "                          is installed\n"
            << "  YIRI_LIB                directories that `import` searches after the one of the\n"
            << "                          importing file, separated by `;` or `:`\n"
            << "  YIRI_DXC                dxc path (else PATH, then %VULKAN_SDK%\\Bin)\n"
            << "\n"
            << "SPIR-V (the default target) needs no external tool. DXIL needs dxc,\n"
            << "which this command does not install.\n";
}

}

static int run(int argc, char** argv) {
  if (argc > 0 && argv[0]) g_argv0 = argv[0];
  std::vector<std::string> args;
  for (int i = 1; i < argc; i++) args.emplace_back(argv[i]);
  if (args.empty()) {
    print_help();
    return 0;
  }
  const std::string& cmd = args[0];
  if (is_help_flag(cmd) || cmd == "help") {
    const CommandUsage* one = args.size() > 1 ? usage_of(args[1]) : nullptr;
    if (one) {
      std::cout << one->text;
      return 0;
    }
    for (size_t i = 1; i < args.size(); i++)
      if (!is_help_flag(args[i])) std::cerr << "yiri: warning: `" << args[i] << "` is no command of yiri\n";
    print_help();
    return 0;
  }
  if (const CommandUsage* usage = usage_of(cmd);
      usage && std::any_of(args.begin() + 1, args.end(), is_help_flag)) {
    std::cout << usage->text;
    return 0;
  }
  if (cmd == "-V" || cmd == "--version" || cmd == "version") {
    warn_ignored("version", args);
    std::cout << "yiri v" << YIRI_VERSION << " (language v" << YIRI_LANGUAGE_VERSION << ")\n";
    fs::path p;
    std::string err;
    if (yiric_to_run(p, err))
      std::cout << "yiric " << p.string() << "\n";
    else
      std::cout << "yiric not installed\n";
    return 0;
  }
  if (cmd == "home") {
    warn_ignored(cmd, args);
    std::cout << home_dir().string() << "\n";
    return 0;
  }
  if (cmd == "which") {
    warn_ignored(cmd, args);
    fs::path p;
    std::string err;
    if (!yiric_to_run(p, err)) {
      std::cerr << "yiri: " << err << "\n";
      return 1;
    }
    std::cout << p.string() << "\n";
    return 0;
  }
  if (cmd == "doctor") {
    warn_ignored(cmd, args);
    print_doctor();
    print_verdicts();
    return 0;
  }
  if (cmd == "env") {
    warn_ignored(cmd, args);
    std::cout << bin_dir().string() << "\n";
    return 0;
  }
  if (cmd == "install") {
    warn_ignored(cmd, args, {"--no-path", "--no-icon"});
    bool add_path = true;
    bool add_icon = true;
    for (auto& a : args) {
      if (a == "--no-path") add_path = add_icon = false;
      if (a == "--no-icon") add_icon = false;
    }
    std::string err;
    if (!install(add_path, add_icon, err)) {
      std::cerr << "yiri: " << err << "\n";
      return 1;
    }
    return 0;
  }
  if (cmd == "uninstall") {
    warn_ignored(cmd, args, {"--keep-path"});
    bool remove_path = true;
    for (auto& a : args)
      if (a == "--keep-path") remove_path = false;
    std::string err;
    if (!uninstall(remove_path, err)) {
      std::cerr << "yiri: " << err << "\n";
      return 1;
    }
    return 0;
  }
  if (cmd == "check") {
    args.erase(args.begin());
    return cmd_check(args);
  }
  if (cmd == "plan") {
    args.erase(args.begin());
    return cmd_plan(args);
  }
  if (cmd == "validate") {
    args.erase(args.begin());
    return cmd_validate(args);
  }
  if (cmd == "list") {
    args.erase(args.begin());
    return cmd_list(args);
  }
  if (cmd == "init") {
    args.erase(args.begin());
    return cmd_init(args);
  }
  if (cmd == "compile") {
    args.erase(args.begin());
    return cmd_compile(std::move(args));
  }
  if (is_unknown_command(cmd)) {
    std::cerr << "yiri: unknown command `" << cmd << "`; `yiri help` lists the commands\n";
    return 2;
  }
  return exec_yiric(args);
}

int main(int argc, char** argv) try {
  const int rc = run(argc, argv);
  std::cout.flush();
  if (rc == 0 && !std::cout) {
    std::cerr << "yiri: cannot write to the standard output\n";
    return 1;
  }
  return rc;
} catch (const std::exception& e) {
  std::cerr << "yiri: " << e.what() << "\n";
  return 1;
}
