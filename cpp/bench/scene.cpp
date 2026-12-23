#include "yiri/bench.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>

namespace yiri::bench {

Scene checkered_grid(std::uint32_t cells, float spacing) {
  Scene s;
  const std::uint32_t n = cells + 1;
  s.vertices.reserve(static_cast<std::size_t>(n) * n);
  for (std::uint32_t z = 0; z < n; ++z) {
    for (std::uint32_t x = 0; x < n; ++x) {
      s.vertices.push_back({(static_cast<float>(x) - static_cast<float>(cells) * 0.5f) * spacing, 1.0f,
                            (static_cast<float>(z) - static_cast<float>(cells) * 0.5f) * spacing});
    }
  }
  for (std::uint32_t z = 0; z < cells; ++z) {
    for (std::uint32_t x = 0; x < cells; ++x) {
      if ((x + z) % 2 == 1) continue;
      const std::uint32_t i0 = z * n + x;
      const std::uint32_t i1 = i0 + 1;
      const std::uint32_t i2 = i0 + n;
      const std::uint32_t i3 = i2 + 1;
      s.indices.insert(s.indices.end(), {i0, i2, i1, i1, i2, i3});
    }
  }
  return s;
}

std::vector<std::array<float, 4>> ray_origins(std::size_t count, float extent) {
  const auto side = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(count))));
  std::vector<std::array<float, 4>> out;
  out.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    const float x = static_cast<float>(i % side) / static_cast<float>(side) - 0.5f;
    const float z = static_cast<float>(i / side) / static_cast<float>(side) - 0.5f;
    out.push_back({x * extent, 0.0f, z * extent, 0.0f});
  }
  return out;
}

std::vector<std::uint32_t> material_ids(std::size_t triangle_count, std::uint32_t material_count) {
  std::vector<std::uint32_t> ids;
  ids.reserve(triangle_count);
  for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(triangle_count); ++i) {
    std::uint32_t h = i * 0x27d4eb2du;
    h ^= h >> 15;
    ids.push_back(material_count == 0 ? 0 : h % material_count);
  }
  return ids;
}

Measurement summarize(std::vector<double> samples) {
  if (samples.empty()) throw std::runtime_error("no timing samples");
  if (const char* dir = std::getenv("YIRI_BENCH_TRACE")) {
    static int call_index = 0;
    char path[512];
    std::snprintf(path, sizeof(path), "%s/samples-%02d.txt", dir, call_index++);
    if (std::FILE* f = std::fopen(path, "w")) {
      for (double v : samples) std::fprintf(f, "%.6f\n", v);
      std::fclose(f);
    }
  }
  std::sort(samples.begin(), samples.end());
  if (std::getenv("YIRI_BENCH_DIST")) {
    std::fprintf(stderr, "[dist] n=%zu", samples.size());
    const double ps[] = {0.0, 0.01, 0.05, 0.10, 0.25, 0.50, 0.75, 0.95, 1.0};
    for (double p : ps) {
      std::size_t i = static_cast<std::size_t>(p * (samples.size() - 1));
      std::fprintf(stderr, "  p%02d=%.4f", static_cast<int>(p * 100), samples[i]);
    }
    std::fprintf(stderr, "\n");
  }
  return Measurement{samples.front(), samples[samples.size() / 2]};
}

}
