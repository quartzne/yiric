#include "noise.hpp"

#include <algorithm>
#include <cmath>

namespace {

uint32_t scramble(uint32_t x) {
  x = (x ^ x >> 16) * 0x7FEB352Du;
  x = (x ^ x >> 15) * 0x846CA68Bu;
  return x ^ x >> 16;
}

float slope_at(int x, int y, int z, uint32_t seed, float dx, float dy, float dz) {
  const uint32_t h = scramble(static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^
                              static_cast<uint32_t>(z) * 83492791u ^ seed * 2654435761u) & 15;
  const float u = h < 8 ? dx : dy, v = h < 4 ? dy : h == 12 || h == 14 ? dx : dz;
  return (h & 1 ? -u : u) + (h & 2 ? -v : v);
}

float fade(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }

Vec3 turned(Vec3 p) {
  return {0.36f * p.x + 0.48f * p.y - 0.80f * p.z, -0.80f * p.x + 0.60f * p.y, 0.48f * p.x + 0.64f * p.y + 0.60f * p.z};
}

template <class Shape>
float layers(Vec3 p, float longest, float shortest, float gain, uint32_t seed, Shape shape) {
  float sum = 0, height = 1;
  for (float size = longest; size > shortest; size /= 2, height *= gain) {
    const float fading = std::min(1.0f, size / shortest - 1);
    p = turned(p);
    sum += shape(noise(p * (1 / size), seed++)) * height * fading;
  }
  return sum;
}

}

uint32_t Dice::bits() {
  state_ += 0x9E3779B9u;
  return scramble(state_);
}

float Dice::between(float low, float high) { return low + (high - low) * static_cast<float>(bits() >> 8) / 16777216.0f; }

float mix(float a, float b, float t) { return a + (b - a) * t; }

float smooth_step(float from, float to, float x) {
  const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

float noise(Vec3 p, uint32_t seed) {
  const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
  const int x = static_cast<int>(fx), y = static_cast<int>(fy), z = static_cast<int>(fz);
  const float dx = p.x - fx, dy = p.y - fy, dz = p.z - fz;
  const float u = fade(dx), v = fade(dy), w = fade(dz);
  float plane[2];
  for (int k = 0; k < 2; ++k) {
    float row[2];
    for (int j = 0; j < 2; ++j) {
      row[j] = mix(slope_at(x, y + j, z + k, seed, dx, dy - j, dz - k), slope_at(x + 1, y + j, z + k, seed, dx - 1, dy - j, dz - k), u);
    }
    plane[k] = mix(row[0], row[1], v);
  }
  return mix(plane[0], plane[1], w);
}

float rough(Vec3 p, float longest, float shortest, float gain, uint32_t seed) {
  return layers(p, longest, shortest, gain, seed, [](float n) { return n; });
}

float crests(Vec3 p, float longest, float shortest, float gain, uint32_t seed) {
  return layers(p, longest, shortest, gain, seed, [](float n) {
    const float crest = 1 - std::fabs(n);
    return crest * crest * 0.5f;
  });
}
