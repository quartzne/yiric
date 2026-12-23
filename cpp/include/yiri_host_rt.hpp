#pragma once
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yiri {

using Str = std::string;

template <typename T>
using Vec = std::vector<T>;

template <typename T>
using Map = std::unordered_map<std::string, T>;

inline Str read_file(const Str& path) {
  FILE* f = nullptr;
#ifdef _WIN32
  fopen_s(&f, path.c_str(), "rb");
#else
  f = fopen(path.c_str(), "rb");
#endif
  if (!f) {
    std::cerr << "yiri: cannot read " << path << "\n";
    std::exit(1);
  }
  long n = -1;
  if (fseek(f, 0, SEEK_END) == 0) {
    n = ftell(f);
    if (fseek(f, 0, SEEK_SET) != 0) n = -1;
  }
  Str s;
  bool ok = n >= 0;
  if (ok) {
    try {
      s.resize(static_cast<size_t>(n));
    } catch (const std::exception&) {
      ok = false;
    }
  }
  if (ok && !s.empty() && fread(s.data(), 1, s.size(), f) != s.size()) ok = false;
  fclose(f);
  if (!ok) {
    std::cerr << "yiri: cannot read " << path << "\n";
    std::exit(1);
  }
  return s;
}

inline bool write_all_and_close(FILE* f, const Str& data) {
  const size_t put = fwrite(data.data(), 1, data.size(), f);
  const int closed = fclose(f);
  return put == data.size() && closed == 0;
}

void remove_partial(const Str& path);

inline bool try_write_file(const Str& path, const Str& data) {
  FILE* f = nullptr;
#ifdef _WIN32
  fopen_s(&f, path.c_str(), "wb");
#else
  f = fopen(path.c_str(), "wb");
#endif
  if (!f) return false;
  if (write_all_and_close(f, data)) return true;
  remove_partial(path);
  return false;
}

inline void write_file(const Str& path, const Str& data) {
  if (!try_write_file(path, data)) {
    std::cerr << "yiri: cannot write " << path << "\n";
    std::exit(1);
  }
}

inline void print(const Str& s) { std::cout << s; }
inline void eprint(const Str& s) { std::cerr << s; }
inline void fail(const Str& s) {
  std::cerr << s << "\n";
  std::exit(1);
}

inline int64_t parse_int(const Str& s) { return std::stoll(s); }
inline double parse_float(const Str& s) {
  char* end = nullptr;
  errno = 0;
  const double v = std::strtod(s.c_str(), &end);
  if (end == s.c_str()) throw std::invalid_argument("parse_float: not a number");
  constexpr double big = (std::numeric_limits<double>::max)();
  if (errno == ERANGE && (v == 0.0 || v > big || v < -big))
    throw std::out_of_range("parse_float: out of the range of a double");
  return v;
}
inline Str int_to_str(int64_t v) { return std::to_string(v); }
int64_t run_argv(const Str& exe, const Vec<Str>& args);
Vec<Str> run_all(const Str& exe, const Vec<Vec<Str>>& argvs);
void remove_file(const Str& path);
bool make_dirs(const Str& path);

inline bool file_exists(const Str& path) {
  FILE* f = nullptr;
#ifdef _WIN32
  fopen_s(&f, path.c_str(), "rb");
#else
  f = fopen(path.c_str(), "rb");
#endif
  if (!f) return false;
  fclose(f);
  return true;
}

inline int64_t run_cmd(const Str& cmd) {
#ifdef _WIN32
  Str wrapped;
  wrapped.reserve(cmd.size() + 2);
  wrapped.push_back('"');
  wrapped += cmd;
  wrapped.push_back('"');
  return std::system(wrapped.c_str());
#else
  return std::system(cmd.c_str());
#endif
}

inline Str env_get(const Str& name) {
  const char* v = std::getenv(name.c_str());
  return v ? Str(v) : Str();
}

inline Str float_to_str(double v) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.15g", v);
  return buf;
}

inline Vec<Str> g_args;

inline Vec<Str> args() { return g_args; }

inline int64_t str_len(const Str& s) { return static_cast<int64_t>(s.size()); }
inline int64_t str_byte(const Str& s, int64_t i) {
  if (i < 0 || static_cast<size_t>(i) >= s.size()) return 0;
  return static_cast<unsigned char>(s[static_cast<size_t>(i)]);
}
inline Str str_slice(const Str& s, int64_t a, int64_t b) {
  if (a < 0) a = 0;
  if (b < a) b = a;
  if (static_cast<size_t>(a) > s.size()) a = static_cast<int64_t>(s.size());
  if (static_cast<size_t>(b) > s.size()) b = static_cast<int64_t>(s.size());
  return s.substr(static_cast<size_t>(a), static_cast<size_t>(b - a));
}
inline bool str_eq(const Str& a, const Str& b) { return a == b; }
inline Str str_from_byte(int64_t c) {
  Str s;
  s.push_back(static_cast<char>(c));
  return s;
}

inline void str_push(Str& s, const Str& x) { s += x; }
inline void bytes_push_u32(Str& b, int64_t w) {
  const uint32_t v = static_cast<uint32_t>(w);
  for (int k = 0; k < 4; ++k) b.push_back(static_cast<char>((v >> (8 * k)) & 0xffu));
}
inline int64_t bytes_u32_at(const Str& b, int64_t i) {
  if (i < 0 || static_cast<size_t>(i) >= b.size() / 4) return 0;
  uint32_t v = 0;
  for (int k = 0; k < 4; ++k)
    v |= static_cast<uint32_t>(static_cast<unsigned char>(b[static_cast<size_t>(i) * 4 + k])) << (8 * k);
  return v;
}

inline double f32_round(double x) { return static_cast<double>(static_cast<float>(x)); }
inline int64_t f32_bits(double x) {
  const float f = static_cast<float>(x);
  uint32_t u = 0;
  std::memcpy(&u, &f, sizeof u);
  return u;
}
inline double f32_from_bits(int64_t bits) {
  const uint32_t u = static_cast<uint32_t>(bits);
  float f = 0.0f;
  std::memcpy(&f, &u, sizeof f);
  return f;
}
inline int64_t i32_wrap(int64_t x) { return static_cast<int32_t>(static_cast<uint32_t>(x)); }
inline int64_t u32_wrap(int64_t x) { return static_cast<uint32_t>(x); }

template <class V>
struct VecPusher {
  V& v;
  V& operator()(typename V::value_type x) {
    if constexpr (!std::is_same_v<typename V::value_type, bool>) {
      if (v.size() == v.capacity()) v.reserve(!v.empty() ? 2 * v.size() : sizeof(x) <= 64 ? 4 : 1);
    }
    v.push_back(std::move(x));
    return v;
  }
};
template <class V>
inline VecPusher<std::remove_reference_t<V>> vec_push(V&& v) {
  return {v};
}

template <class T>
inline void vec_grow(Vec<T>& v, int64_t n, std::type_identity_t<T> x) {
  if (n > 0 && static_cast<size_t>(n) > v.size()) v.resize(static_cast<size_t>(n), x);
}

template <class T>
inline T val_take(T& x) {
  T r = std::move(x);
  x = T();
  return r;
}

}
