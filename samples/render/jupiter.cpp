#include "jupiter.hpp"

#include "noise.hpp"
#include "parallel.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kSpotLatitude = -22;

struct Band {
  float latitude;
  Vec3 color;
};

constexpr Vec3 kCream{0.60f, 0.53f, 0.43f}, kIvory{0.68f, 0.63f, 0.54f}, kRust{0.33f, 0.18f, 0.10f}, kTan{0.46f, 0.33f, 0.22f},
    kDark{0.25f, 0.135f, 0.08f}, kGray{0.34f, 0.31f, 0.28f}, kPolar{0.25f, 0.24f, 0.23f}, kSalmon{0.50f, 0.185f, 0.095f};

constexpr Band kBands[] = {
    {-90, kPolar}, {-62, kPolar}, {-52, kGray}, {-47, kTan},  {-43, kGray}, {-39, kCream}, {-35, kTan},  {-31, kTan},  {-28, kCream},
    {-22, kIvory}, {-20, kCream}, {-18, kRust}, {-14, kTan},  {-11, kDark}, {-8, kRust},   {-6, kIvory}, {-1.5f, kCream}, {0, kTan},
    {1.5f, kCream}, {6, kIvory},  {8, kDark},   {13, kRust},  {17, kDark},  {19, kCream},  {23, kIvory}, {25, kRust},  {28, kTan},
    {31, kCream},  {36, kTan},    {39, kCream}, {44, kGray},  {50, kTan},   {58, kGray},   {68, kPolar}, {90, kPolar}};

Vec3 blend(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }

Vec3 band_color(float latitude) {
  size_t i = 1;
  while (i + 1 < std::size(kBands) && kBands[i].latitude < latitude) ++i;
  const Band &below = kBands[i - 1], &above = kBands[i];
  return blend(below.color, above.color, smooth_step(below.latitude + 0.2f * (above.latitude - below.latitude),
                                                     above.latitude - 0.2f * (above.latitude - below.latitude), latitude));
}

struct Place {
  float longitude, latitude;
};

Vec3 on_globe(Place p) {
  const float u = p.longitude * kPi / 180, v = p.latitude * kPi / 180;
  return {std::cos(v) * std::cos(u), std::sin(v), std::cos(v) * std::sin(u)};
}

float stream(Place p) {
  const Vec3 at = on_globe(p);
  const float belts = 0.55f + 0.45f * std::sin(p.latitude * 0.42f + 0.6f);
  return belts * (0.55f * noise(at * 9, 71) + 0.42f * noise(at * 19, 72) + 0.22f * noise(at * 41, 73)) * std::cos(p.latitude * kPi / 180);
}

float spot_distance(Place p, float spot_longitude) {
  const float x = (p.longitude - spot_longitude) / 9.0f, y = (p.latitude - kSpotLatitude) / 5.6f;
  return std::sqrt(x * x + y * y);
}

Place blown_from(Place p, float spot_longitude) {
  constexpr int kSteps = 36;
  constexpr float kDelta = 0.25f;
  for (int i = 0; i < kSteps; ++i) {
    const float center = stream(p);
    const float east = (stream({p.longitude, p.latitude + kDelta}) - center) / kDelta;
    const float north = -(stream({p.longitude + kDelta, p.latitude}) - center) / kDelta;
    const float r = spot_distance(p, spot_longitude), whirl = 0.9f * std::exp(-(r - 0.7f) * (r - 0.7f) * 4);
    const float calm = smooth_step(0.8f, 1.5f, r);
    const float x = (p.longitude - spot_longitude) / 9.0f, y = (p.latitude - kSpotLatitude) / 5.6f;
    p.longitude -= calm * (1.7f * east + 0.55f * std::sin(p.latitude * 0.62f)) - whirl * y * 0.9f;
    p.latitude -= calm * 1.1f * north + whirl * x * 0.56f;
  }
  return p;
}

Vec3 color_at(Place p, float spot_longitude) {
  const Place source = blown_from(p, spot_longitude);
  const Vec3 at = on_globe(source);
  const float streaks = noise({at.x * 6, source.latitude * 0.9f, at.z * 6}, 81) + 0.6f * noise({at.x * 14, source.latitude * 2.2f, at.z * 14}, 82);
  Vec3 color = band_color(source.latitude + 1.8f * noise(at * 7, 83) + 1.0f * noise(at * 16, 86)) * (1 + 0.24f * streaks);

  const float r = spot_distance(p, spot_longitude) + 0.05f * noise(on_globe(p) * 30, 84);
  color = blend(color, kIvory, 0.75f * smooth_step(1.65f, 1.25f, r));
  const float swirl = 0.5f + 0.5f * std::sin(9 * r + 2 * noise(on_globe(source) * 40, 85));
  return blend(color, blend(kSalmon, kSalmon * 1.25f, swirl), smooth_step(1.12f, 0.92f, r));
}

}

std::vector<std::array<float, 4>> paint_jupiter(uint32_t width, uint32_t height, float red_spot_longitude) {
  std::vector<std::array<float, 4>> map(size_t{width} * height);
  in_parallel(height, [&](uint32_t y) {
    for (uint32_t x = 0; x < width; ++x) {
      const Place place{(x + 0.5f) / width * 360 - 180, 90 - (y + 0.5f) / height * 180};
      const bool in_view = std::fabs(place.longitude) < 95;
      const Vec3 c = in_view ? color_at(place, red_spot_longitude) : kGray;
      map[size_t{y} * width + x] = {std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f), 0};
    }
  });
  return map;
}
