#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace yiri::viewer {
struct Harness {
  std::optional<float> aim_deg;
  std::optional<std::uint64_t> shot_frame;
  std::optional<float> spin_deg;
  std::optional<float> dolly_units;
  std::optional<float> strafe_units;
  std::optional<std::uint64_t> hold_frame;
  std::uint64_t input_every = 1;
  std::filesystem::path out{"build/view/shot.bmp"};
  bool armed() const { return shot_frame.has_value(); }
  std::uint64_t camera_frame(std::uint64_t frame) const {
    const auto t = hold_frame && frame > *hold_frame ? *hold_frame : frame;
    const auto every = input_every > 0 ? input_every : 1;
    return t - t % every;
  }
};

inline Harness harness_from_env() {
  Harness h;
  if (const char* a = std::getenv("YIRI_VIEW_AIM")) h.aim_deg = std::strtof(a, nullptr);
  if (const char* s = std::getenv("YIRI_VIEW_SHOT")) h.shot_frame = std::strtoull(s, nullptr, 10);
  if (const char* p = std::getenv("YIRI_VIEW_SPIN")) h.spin_deg = std::strtof(p, nullptr);
  if (const char* d = std::getenv("YIRI_VIEW_DOLLY")) h.dolly_units = std::strtof(d, nullptr);
  if (const char* d = std::getenv("YIRI_VIEW_STRAFE")) h.strafe_units = std::strtof(d, nullptr);
  if (const char* g = std::getenv("YIRI_VIEW_HOLD")) h.hold_frame = std::strtoull(g, nullptr, 10);
  if (const char* p = std::getenv("YIRI_VIEW_INPUT_EVERY")) {
    const auto n = std::strtoull(p, nullptr, 10);
    h.input_every = n > 0 ? n : 1;
  }
  if (const char* o = std::getenv("YIRI_VIEW_OUT")) h.out = o;
  return h;
}

inline void write_bmp(const std::filesystem::path& path, std::uint32_t w, std::uint32_t h,
                      const std::vector<std::uint8_t>& rgba8) {
  if (rgba8.size() < static_cast<std::size_t>(w) * h * 4) {
    throw std::runtime_error("write_bmp: pixel buffer too small");
  }
  const std::uint32_t row_stride = ((w * 3 + 3) / 4) * 4;
  const std::uint32_t pixel_bytes = row_stride * h;
  const std::uint32_t file_size = 14 + 40 + pixel_bytes;
  std::vector<std::uint8_t> out;
  out.reserve(file_size);
  auto put16 = [&](std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
  };
  auto put32 = [&](std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v >> 16));
    out.push_back(static_cast<std::uint8_t>(v >> 24));
  };
  out.push_back('B');
  out.push_back('M');
  put32(file_size);
  put16(0);
  put16(0);
  put32(54);
  put32(40);
  put32(w);
  put32(h);
  put16(1);
  put16(24);
  put32(0);
  put32(pixel_bytes);
  put32(0);
  put32(0);
  put32(0);
  put32(0);
  std::vector<std::uint8_t> row(row_stride, 0);
  for (std::uint32_t y = 0; y < h; ++y) {
    const std::uint32_t src_y = h - 1 - y;
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint8_t* p = &rgba8[(static_cast<std::size_t>(src_y) * w + x) * 4];
      const std::size_t i = static_cast<std::size_t>(x) * 3;
      row[i] = p[2];
      row[i + 1] = p[1];
      row[i + 2] = p[0];
    }
    out.insert(out.end(), row.begin(), row.end());
  }
  std::filesystem::create_directories(path.parent_path().empty() ? "." : path.parent_path());
  std::ofstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("cannot write " + path.string());
  f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
  f.close();
  if (!f) throw std::runtime_error("write failed: " + path.string());
}

inline std::vector<std::uint8_t> to_rgba8(const std::vector<std::array<float, 4>>& px) {
  std::vector<std::uint8_t> out(px.size() * 4);
  for (std::size_t i = 0; i < px.size(); ++i) {
    for (int c = 0; c < 4; ++c) {
      float v = px[i][c];
      v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
      out[i * 4 + c] = static_cast<std::uint8_t>(v * 255.0f + 0.5f);
    }
  }
  return out;
}

struct Camera {
  std::array<float, 3> eye{0.0f, 0.0f, 0.0f};
  float yaw = 0.0f;
  float pitch = 0.0f;

  std::array<float, 3> forward() const {
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp};
  }
  std::array<float, 3> right() const { return {std::cos(yaw), 0.0f, std::sin(yaw)}; }
  std::array<float, 3> up() const {
    const auto f = forward();
    const auto r = right();
    return {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
  }
};

inline std::vector<std::array<float, 4>> camera_bytes(const Camera& cam, float tan_half,
                                                      [[maybe_unused]] float aspect,
                                                      std::uint32_t width, std::uint32_t height) {
  const auto f = cam.forward();
  const auto r = cam.right();
  const auto u = cam.up();
  return {
      {cam.eye[0], cam.eye[1], cam.eye[2], 1.0f},
      {f[0], f[1], f[2], 0.0f},
      {r[0], r[1], r[2], 0.0f},
      {u[0], u[1], u[2], 0.0f},
      {static_cast<float>(width), static_cast<float>(height), tan_half, 0.0f},
  };
}

struct Input {
  bool keys[256] = {};
  bool quit = false;
  bool looking = false;
  int last_x = 0;
  int last_y = 0;
  float dyaw = 0.0f;
  float dpitch = 0.0f;
};

inline Input& input() {
  static Input in;
  return in;
}

inline LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  Input& in = input();
  switch (msg) {
    case WM_CLOSE:
    case WM_DESTROY:
      in.quit = true;
      return 0;
    case WM_KEYDOWN:
      if (wp < 256) in.keys[wp] = true;
      if (wp == VK_ESCAPE) in.quit = true;
      return 0;
    case WM_KEYUP:
      if (wp < 256) in.keys[wp] = false;
      return 0;
    case WM_RBUTTONDOWN:
      SetCapture(hwnd);
      in.looking = true;
      in.last_x = GET_X_LPARAM(lp);
      in.last_y = GET_Y_LPARAM(lp);
      return 0;
    case WM_RBUTTONUP:
      in.looking = false;
      ReleaseCapture();
      return 0;
    case WM_KILLFOCUS:
      for (bool& key : in.keys) key = false;
      in.looking = false;
      in.dyaw = 0.0f;
      in.dpitch = 0.0f;
      return 0;
    case WM_CAPTURECHANGED:
      in.looking = false;
      return 0;
    case WM_MOUSEMOVE: {
      const int x = GET_X_LPARAM(lp);
      const int y = GET_Y_LPARAM(lp);
      if (in.looking) {
        in.dyaw += static_cast<float>(x - in.last_x) * 0.004f;
        in.dpitch -= static_cast<float>(y - in.last_y) * 0.004f;
      }
      in.last_x = x;
      in.last_y = y;
      return 0;
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

inline HWND make_window(const wchar_t* title, std::uint32_t w, std::uint32_t h) {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  wc.lpszClassName = L"yiri_view";
  RegisterClassExW(&wc);
  RECT rc{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
  const DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
  AdjustWindowRect(&rc, style, FALSE);
  std::wstring full = title;
  if (const wchar_t* tag = _wgetenv(L"YIRI_VIEW_TAG"); tag && *tag) {
    full += L" — [";
    full += tag;
    full += L"]";
  }
  int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
  if (const char* pos = std::getenv("YIRI_VIEW_POS"); pos && *pos) {
    int px = 0, py = 0;
    if (std::sscanf(pos, "%d,%d", &px, &py) == 2) { x = px; y = py; }
  }
  HWND hwnd = CreateWindowExW(0, L"yiri_view", full.c_str(), style, x, y, rc.right - rc.left,
                              rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
  if (!hwnd) throw std::runtime_error("CreateWindow failed");
  ShowWindow(hwnd, SW_SHOW);
  return hwnd;
}

inline bool pump() {
  MSG msg;
  while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return !input().quit;
}

inline void drive(Camera& cam, float speed, float dt) {
  Input& in = input();
  cam.yaw += in.dyaw;
  cam.pitch += in.dpitch;
  in.dyaw = 0.0f;
  in.dpitch = 0.0f;
  if (cam.pitch > 1.5f) cam.pitch = 1.5f;
  if (cam.pitch < -1.5f) cam.pitch = -1.5f;

  const float step = speed * (in.keys[VK_SHIFT] ? 4.0f : 1.0f) * dt;
  const auto f = cam.forward();
  const auto r = cam.right();
  std::array<float, 3> dir{0.0f, 0.0f, 0.0f};
  auto add = [&](const std::array<float, 3>& d, float s) {
    for (int i = 0; i < 3; ++i) dir[i] += d[i] * s;
  };
  if (in.keys['W']) add(f, 1.0f);
  if (in.keys['S']) add(f, -1.0f);
  if (in.keys['D']) add(r, 1.0f);
  if (in.keys['A']) add(r, -1.0f);
  if (in.keys['E']) dir[1] += 1.0f;
  if (in.keys['Q']) dir[1] -= 1.0f;
  const float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
  if (len <= 0.0f) return;
  for (int i = 0; i < 3; ++i) cam.eye[i] += dir[i] / len * step;
}

inline float frame_dt() {
  static std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  const float dt = std::chrono::duration<float>(now - last).count();
  last = now;
  return dt > 0.1f ? 0.1f : dt;
}

struct Framing {
  std::array<float, 3> centre{0.0f, 0.0f, 0.0f};
  float diagonal = 1.0f;
};

inline Framing frame_scene(const std::vector<std::array<float, 3>>& verts) {
  Framing out;
  if (verts.empty()) return out;
  std::array<float, 3> lo = verts[0];
  std::array<float, 3> hi = verts[0];
  for (const auto& v : verts) {
    for (int i = 0; i < 3; ++i) {
      lo[i] = v[i] < lo[i] ? v[i] : lo[i];
      hi[i] = v[i] > hi[i] ? v[i] : hi[i];
    }
  }
  for (int i = 0; i < 3; ++i) out.centre[i] = (lo[i] + hi[i]) * 0.5f;
  out.diagonal = std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) +
                           (hi[2] - lo[2]) * (hi[2] - lo[2]));
  return out;
}

}

#endif
