#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace yiri::lab {

[[noreturn]] inline void die(const std::string& what) { throw std::runtime_error(what); }

struct Rng {
  std::uint32_t s;
  std::uint32_t next() {
    const std::uint32_t x = s;
    s = s * 747796405u + 2891336453u;
    const std::uint32_t w = ((x >> ((x >> 28) + 4)) ^ x) * 277803737u;
    return (w >> 22) ^ w;
  }
  float unit() { return static_cast<float>(next() >> 8) / 16777216.0f; }
};

struct Mesh {
  std::vector<std::array<float, 3>> v;
  std::vector<std::uint32_t> i;
};

inline Mesh make_scene(const std::string& kind, std::uint32_t n, float spacing) {
  Mesh m;
  if (kind == "grid") {
    const std::uint32_t side = n + 1;
    for (std::uint32_t z = 0; z < side; ++z)
      for (std::uint32_t x = 0; x < side; ++x)
        m.v.push_back({(static_cast<float>(x) - static_cast<float>(n) * 0.5f) * spacing, 1.0f,
                       (static_cast<float>(z) - static_cast<float>(n) * 0.5f) * spacing});
    for (std::uint32_t z = 0; z < n; ++z) {
      for (std::uint32_t x = 0; x < n; ++x) {
        if ((x + z) % 2 == 1) continue;
        const std::uint32_t a = z * side + x, b = a + 1, c = a + side, e = c + 1;
        m.i.insert(m.i.end(), {a, c, b, b, c, e});
      }
    }
    return m;
  }
  if (kind != "room" && kind != "twin") die("unknown scene `" + kind + "`");
  const float h = 10.0f;
  for (int k = 0; k < 8; ++k) m.v.push_back({k & 1 ? h : -h, k & 2 ? h : -h, k & 4 ? h : -h});
  const std::uint32_t box[36] = {0, 1, 3, 0, 3, 2, 4, 7, 5, 4, 6, 7, 0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
  m.i.assign(box, box + 36);
  Rng rng{12345u};
  constexpr std::uint32_t RINGS = 16, SEGS = 32;
  for (std::uint32_t s = 0; s < n; ++s) {
    const float r = 0.15f + 0.6f * rng.unit() * rng.unit();
    const float cx = (rng.unit() * 2 - 1) * 9.0f, cy = (rng.unit() * 2 - 1) * 9.0f, cz = (rng.unit() * 2 - 1) * 9.0f;
    const std::uint32_t base = static_cast<std::uint32_t>(m.v.size());
    for (std::uint32_t j = 0; j <= RINGS; ++j) {
      const float t = 3.14159265f * static_cast<float>(j) / RINGS;
      for (std::uint32_t k = 0; k < SEGS; ++k) {
        const float p = 6.2831853f * static_cast<float>(k) / SEGS;
        m.v.push_back({cx + r * std::sin(t) * std::cos(p), cy + r * std::cos(t), cz + r * std::sin(t) * std::sin(p)});
      }
    }
    for (std::uint32_t j = 0; j < RINGS; ++j) {
      for (std::uint32_t k = 0; k < SEGS; ++k) {
        const std::uint32_t a = base + j * SEGS + k, b = base + j * SEGS + (k + 1) % SEGS, c = a + SEGS, e = b + SEGS;
        if (j > 0) m.i.insert(m.i.end(), {a, c, b});
        if (j + 1 < RINGS) m.i.insert(m.i.end(), {b, c, e});
      }
    }
  }
  if (kind == "twin") {
    const std::size_t tris = m.i.size() / 3;
    for (std::size_t k = tris; k-- > 0;) {
      const std::uint32_t a = m.i[k * 3], b = m.i[k * 3 + 1], c = m.i[k * 3 + 2];
      m.i.insert(m.i.end(), {a, b, c});
    }
  }
  return m;
}

inline std::vector<std::uint32_t> fill_words(const std::filesystem::path& dir, std::size_t words, const std::vector<std::string>& a) {
  std::vector<std::uint32_t> w(words, 0);
  const std::string k = a.empty() ? "zero" : a[0];
  const auto f = [](float x) { std::uint32_t u; std::memcpy(&u, &x, 4); return u; };
  const auto num = [&](std::size_t i) { return i < a.size() ? std::stof(a[i]) : 0.0f; };
  Rng rng{0x9E3779B9u};
  if (k == "zero") return w;
  if (k == "iota" || k == "mod" || k == "hash") {
    const std::uint32_t n = k == "iota" ? 0 : static_cast<std::uint32_t>(std::stoul(a.at(1)));
    for (std::size_t i = 0; i < words; ++i) {
      std::uint32_t h = static_cast<std::uint32_t>(i);
      if (k == "hash") { h *= 0x27d4eb2du; h ^= h >> 15; }
      w[i] = n ? h % n : h;
    }
    return w;
  }
  if (k == "floats" || k == "uints") {
    if (a.size() < 2) die(k + " needs values");
    for (std::size_t i = 0; i < words; ++i) {
      const auto& s = a[1 + i % (a.size() - 1)];
      w[i] = k == "floats" ? f(std::stof(s)) : static_cast<std::uint32_t>(std::stoul(s, nullptr, 0));
    }
    return w;
  }
  if (k == "rand") {
    const float lo = num(1), hi = num(2);
    for (auto& x : w) x = f(lo + (hi - lo) * rng.unit());
    return w;
  }
  if (k == "frand4") {
    const float lo = num(1), hi = num(2), last = num(3);
    for (std::size_t i = 0; i < words; ++i) w[i] = f(i % 4 == 3 ? last : lo + (hi - lo) * rng.unit());
    return w;
  }
  if (k == "rays") {
    const float e = num(1);
    const std::size_t n = words / 4, side = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(n))));
    for (std::size_t i = 0; i < n; ++i) {
      w[i * 4] = f((static_cast<float>(i % side) / static_cast<float>(side) - 0.5f) * e);
      w[i * 4 + 2] = f((static_cast<float>(i / side) / static_cast<float>(side) - 0.5f) * e);
    }
    return w;
  }
  if (k == "dirs") {
    for (std::size_t i = 0; i + 3 < words; i += 4) {
      const float z = rng.unit() * 2 - 1, p = rng.unit() * 6.2831853f, r = std::sqrt(std::max(0.0f, 1 - z * z));
      w[i] = f(r * std::cos(p));
      w[i + 1] = f(z);
      w[i + 2] = f(r * std::sin(p));
      w[i + 3] = f(0.0f);
    }
    return w;
  }
  if (k == "verts" || k == "normals" || k == "indices") {
    const Mesh m = make_scene(a.at(1), static_cast<std::uint32_t>(std::stoul(a.at(2))), a.size() > 3 ? num(3) : 0.25f);
    if (k == "indices") {
      for (std::size_t i = 0; i < words && i < m.i.size(); ++i) w[i] = m.i[i];
      return w;
    }
    std::vector<std::array<float, 3>> out = m.v;
    if (k == "normals") {
      for (auto& n : out) n = {0, 0, 0};
      for (std::size_t t = 0; t + 2 < m.i.size(); t += 3) {
        const auto &p = m.v[m.i[t]], &q = m.v[m.i[t + 1]], &r = m.v[m.i[t + 2]];
        const float u[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]}, v[3] = {r[0] - p[0], r[1] - p[1], r[2] - p[2]};
        const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        for (int c = 0; c < 3; ++c) for (int e = 0; e < 3; ++e) out[m.i[t + static_cast<std::size_t>(c)]][static_cast<std::size_t>(e)] += n[e];
      }
      for (auto& n : out) {
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (float& x : n) x = l > 0 ? x / l : 0;
      }
    }
    for (std::size_t i = 0; i * 4 + 3 < words && i < out.size(); ++i) for (std::size_t c = 0; c < 3; ++c) w[i * 4 + c] = f(out[i][c]);
    return w;
  }
  if (k == "file") {
    std::ifstream in(dir / a.at(1), std::ios::binary);
    if (!in) die("cannot read " + (dir / a.at(1)).string());
    in.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(words * 4));
    return w;
  }
  die("unknown fill `" + k + "`");
}

inline Mesh load_mesh(const std::filesystem::path& verts, const std::filesystem::path& indices) {
  const auto bytes = [](const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) die("cannot read " + p.string());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  const std::string v = bytes(verts), i = bytes(indices);
  Mesh m;
  m.v.resize(v.size() / 12);
  std::memcpy(m.v.data(), v.data(), m.v.size() * 12);
  m.i.resize(i.size() / 4);
  std::memcpy(m.i.data(), i.data(), m.i.size() * 4);
  if (m.i.size() < 3) die("no triangles in " + indices.string());
  for (const auto x : m.i) if (x >= m.v.size()) die("an index is out of range in " + indices.string());
  return m;
}

using Groups = std::array<std::uint32_t, 3>;
using Push = std::array<std::uint32_t, 32>;
using Slots = std::vector<std::pair<std::uint32_t, std::string>>;

class Backend {
 public:
  virtual ~Backend() = default;
  virtual std::string describe() const = 0;
  virtual void accel(const std::string& name, const Mesh& mesh, bool opaque) = 0;
  virtual void buffer(const std::string& name, std::uint64_t bytes, bool uniform) = 0;
  virtual std::uint64_t size_of(const std::string& name) const = 0;
  virtual void write(const std::string& name, const std::vector<std::uint32_t>& words) = 0;
  virtual std::vector<std::uint32_t> read(const std::string& name) = 0;
  virtual void copy(const std::vector<std::pair<std::string, std::string>>& dst_src) = 0;
  virtual void image(const std::string& name, std::uint32_t w, std::uint32_t h, const std::string& format,
                     const std::filesystem::path& dir, const std::vector<std::string>& fill) = 0;
  virtual void sampler(const std::string& name) = 0;
  virtual void set(const std::string& name, const Slots& slots) = 0;
  virtual std::vector<std::string> storage(const std::string& set) const = 0;
  virtual int pipeline(const std::filesystem::path& dir, const std::string& spec, const std::string& set) = 0;
  virtual std::vector<double> run(const std::vector<int>& pipes, const std::string& set, const Groups& g, const Push& push,
                                  const std::vector<std::pair<std::string, std::string>>& restore) = 0;
  virtual int errors() const { return 0; }
};

inline double median(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const std::size_t n = v.size();
  return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

struct Options {
  double budget_ms = 1500.0;
  bool any_diff = false;
};

inline void time_line(Backend& gpu, Options& opt, const std::filesystem::path& dir, const std::vector<std::string>& a, const Push& push, bool timed) {
  if (a.size() < 7) die(a[0] + " LABEL SET GX GY GZ NAME=PATH ...");
  const std::string& set = a[2];
  const auto u = [&](std::size_t i) { return static_cast<std::uint32_t>(std::stoul(a.at(i))); };
  const Groups g{u(3), u(4), u(5)};
  std::vector<std::string> names, restore_names, skip;
  std::vector<int> pipes;
  const auto split = [](const std::string& s) {
    std::vector<std::string> o;
    std::istringstream in(s);
    for (std::string x; std::getline(in, x, ',');) if (!x.empty()) o.push_back(x);
    return o;
  };
  for (std::size_t i = 6; i < a.size(); ++i) {
    const auto eq = a[i].find('=');
    if (eq == std::string::npos) die("expected NAME=PATH: " + a[i]);
    const std::string k = a[i].substr(0, eq), v = a[i].substr(eq + 1);
    if (k == "restore") restore_names = split(v);
    else if (k == "skip") skip = split(v);
    else {
      names.push_back(k);
      pipes.push_back(gpu.pipeline(dir, v, set));
    }
  }
  const std::size_t nv = pipes.size();
  if (nv == 0) die("nothing to time");

  std::vector<std::pair<std::string, std::string>> save, load, restore;
  for (const auto& n : gpu.storage(set)) {
    const std::string s = "~" + n;
    gpu.buffer(s, gpu.size_of(n), false);
    save.push_back({s, n});
    load.push_back({n, s});
  }
  for (const auto& n : restore_names) restore.push_back({n, "~" + n});
  gpu.copy(save);

  std::vector<std::vector<std::uint32_t>> first;
  std::vector<std::string> verdict(nv);
  double one = 0.0;
  for (std::size_t v = 0; v < nv; ++v) {
    gpu.copy(load);
    const double ms = gpu.run({pipes[v]}, set, g, push, {})[0];
    if (ms > 300.0) die("one dispatch of `" + names[v] + "` takes " + std::to_string(ms) + " ms: make the case smaller");
    one += ms;
    std::size_t bad = 0, total = 0, k = 0;
    std::string where;
    for (const auto& [n, s] : load) {
      if (std::find(skip.begin(), skip.end(), n) != skip.end()) continue;
      auto got = gpu.read(n);
      if (v == 0) {
        first.push_back(std::move(got));
        continue;
      }
      const auto& want = first[k++];
      total += got.size();
      for (std::size_t i = 0; i < got.size(); ++i) {
        if (got[i] == want[i]) continue;
        if (bad++ == 0) {
          float x, y;
          std::memcpy(&x, &want[i], 4);
          std::memcpy(&y, &got[i], 4);
          char t[192];
          std::snprintf(t, sizeof t, ", first %s[%zu] %08x->%08x (%g->%g)", n.c_str(), i, want[i], got[i], x, y);
          where = t;
        }
      }
    }
    verdict[v] = v == 0 ? "base" : bad == 0 ? "bits equal" : std::to_string(bad) + " of " + std::to_string(total) + " words differ" + where;
    if (bad) opt.any_diff = true;
  }
  first.clear();
  if (!timed) {
    for (std::size_t v = 1; v < nv; ++v) std::printf("%s  %s: %s\n", a[1].c_str(), names[v].c_str(), verdict[v].c_str());
    std::fflush(stdout);
    gpu.copy(load);
    return;
  }

  gpu.copy(load);
  const std::size_t pairs = static_cast<std::size_t>(std::clamp(30.0 / std::max(one, 0.001), 1.0, 64.0));
  std::size_t phase = 0;
  const auto batch = [&](std::vector<std::vector<double>>& into) {
    std::vector<int> order;
    std::vector<std::size_t> who;
    for (std::size_t p = 0; p < pairs; ++p) {
      for (std::size_t k = 0; k < nv; ++k) {
        const std::size_t v = (p + phase) % 2 ? nv - 1 - k : k;
        order.push_back(pipes[v]);
        who.push_back(v);
      }
    }
    ++phase;
    const auto ms = gpu.run(order, set, g, push, restore);
    double sum = 0.0;
    for (std::size_t i = 0; i < ms.size(); ++i) {
      into[who[i]].push_back(ms[i]);
      sum += ms[i];
    }
    return sum;
  };
  std::vector<std::vector<double>> warm(nv), all(nv), ratio(nv);
  for (double t = 0.0; t < 250.0;) t += batch(warm);
  constexpr int BLOCKS = 10;
  for (int b = 0; b < BLOCKS; ++b) {
    std::vector<std::vector<double>> here(nv);
    for (double t = 0.0; t < opt.budget_ms / BLOCKS || here[0].size() < 4;) t += batch(here);
    const double base = median(here[0]);
    for (std::size_t v = 0; v < nv; ++v) {
      ratio[v].push_back(median(here[v]) / base);
      all[v].insert(all[v].end(), here[v].begin(), here[v].end());
    }
  }
  std::printf("%s  (%zu samples each)\n", a[1].c_str(), all[0].size());
  for (std::size_t v = 0; v < nv; ++v) {
    auto r = ratio[v];
    std::sort(r.begin(), r.end());
    std::printf("  %-14s median %9.4f ms  min %9.4f ms  x%.4f [%.4f .. %.4f]  %s\n", names[v].c_str(), median(all[v]),
                *std::min_element(all[v].begin(), all[v].end()), median(r), r[1], r[r.size() - 2], verdict[v].c_str());
  }
  std::fflush(stdout);
  gpu.copy(load);
}

inline void run_script(Backend& gpu, Options& opt, const std::filesystem::path& path) {
  std::ifstream in(path);
  if (!in) die("cannot read " + path.string());
  const std::filesystem::path dir = path.parent_path();
  Push push{};
  std::string line;
  for (int no = 1; std::getline(in, line); ++no) {
    if (const auto h = line.find('#'); h != std::string::npos) line.resize(h);
    std::istringstream ls(line);
    std::vector<std::string> a;
    for (std::string w; ls >> w;) a.push_back(w);
    if (a.empty()) continue;
    const auto from = [&](std::size_t i) { return std::vector<std::string>(a.begin() + static_cast<std::ptrdiff_t>(std::min(i, a.size())), a.end()); };
    const auto u = [&](std::size_t i) { return static_cast<std::uint32_t>(std::stoul(a.at(i))); };
    try {
      if (a[0] == "accel") {
        const bool soft = a.back() == "nonopaque";
        const std::size_t n = a.size() - (soft ? 1 : 0);
        gpu.accel(a.at(1), a.at(2) == "mesh" ? load_mesh(dir / a.at(3), dir / a.at(4)) : make_scene(a[2], u(3), n > 4 ? std::stof(a[4]) : 0.25f), !soft);
      } else if (a[0] == "buffer" || a[0] == "uniform") {
        gpu.buffer(a.at(1), std::stoull(a.at(2)), a[0] == "uniform");
        gpu.write(a[1], fill_words(dir, static_cast<std::size_t>(gpu.size_of(a[1]) / 4), from(3)));
      } else if (a[0] == "fill") {
        gpu.write(a.at(1), fill_words(dir, static_cast<std::size_t>(gpu.size_of(a[1]) / 4), from(2)));
      } else if (a[0] == "image") {
        gpu.image(a.at(1), u(2), u(3), a.at(4), dir, from(5));
      } else if (a[0] == "sampler") {
        gpu.sampler(a.at(1));
      } else if (a[0] == "set") {
        Slots s;
        for (std::size_t i = 2; i < a.size(); ++i) {
          const auto eq = a[i].find('=');
          if (eq == std::string::npos) die("expected SLOT=RESOURCE: " + a[i]);
          s.push_back({static_cast<std::uint32_t>(std::stoul(a[i].substr(0, eq))), a[i].substr(eq + 1)});
        }
        gpu.set(a.at(1), s);
      } else if (a[0] == "push") {
        push.fill(0);
        for (std::size_t i = 1; i < a.size() && i <= push.size(); ++i) push[i - 1] = static_cast<std::uint32_t>(std::stoul(a[i], nullptr, 16));
      } else if (a[0] == "dispatch") {
        gpu.run({gpu.pipeline(dir, a.at(1), a.at(2))}, a[2], Groups{u(3), u(4), u(5)}, push, {});
      } else if (a[0] == "copy") {
        gpu.copy({{a.at(1), a.at(2)}});
      } else if (a[0] == "dump") {
        const auto w = gpu.read(a.at(1));
        std::ofstream(dir / a.at(2), std::ios::binary).write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
      } else if (a[0] == "time" || a[0] == "check") {
        time_line(gpu, opt, dir, a, push, a[0] == "time");
      } else {
        die("unknown directive `" + a[0] + "`");
      }
    } catch (const std::exception& e) {
      die(path.string() + ":" + std::to_string(no) + ": " + e.what());
    }
  }
}

std::unique_ptr<Backend> open_vulkan(const std::string& adapter, bool validate);
#ifdef _WIN32
std::unique_ptr<Backend> open_dx12(const std::string& adapter, bool validate);
#endif
int vulkan_stats(const std::string& adapter, const std::vector<std::string>& files, const std::string& isa_dir);

}
