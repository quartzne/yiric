#include "landscape.hpp"

#include "noise.hpp"
#include "parallel.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kMoonRadius = 1560800;
constexpr float kBrow = 75;

float radians(float degrees) { return degrees * kPi / 180; }

struct Ridge {
  float x, z, heading, bend;
  float height, half_width, stain;
  uint32_t seed;
};

const Ridge kRidges[] = {
    {215, -1150, 24, 0.00003f, 30, 78, 1.0f, 1},     {-420, -1650, 52, 0.00008f, 27, 80, 1.0f, 2},
    {900, -2100, -66, 0.00005f, 34, 105, 1.0f, 3},   {1100, -3100, -38, -0.00004f, 46, 150, 0.9f, 4},
    {-700, -3900, 68, 0.00003f, 52, 180, 0.9f, 5},   {2600, -6600, -58, 0.00002f, 95, 420, 0.7f, 6},
    {-2300, -9000, 60, 0.00001f, 170, 650, 0.6f, 7}, {40, -1080, -74, 0.00030f, 9, 22, 0.8f, 8},
    {520, -1250, -55, 0.00012f, 12, 28, 0.8f, 9},    {-450, -1900, -50, 0.00020f, 11, 28, 0.9f, 10},
    {150, -2450, 74, 0.00010f, 16, 42, 0.9f, 11},    {-260, -1400, 33, -0.00010f, 9, 22, 0.8f, 12},
};

struct Ground {
  float height = 0;
  float stain = 0;
};

float sharp_profile(float u) {
  constexpr float kCrest = 0.40f, kTrough = 0.12f;
  if (u >= 1) return 0;
  if (u < kCrest) return mix(kTrough, 1, std::pow(u / kCrest, 1.5f));
  const float down = (1 - u) / (1 - kCrest);
  return down * (0.55f + 0.45f * down);
}

float ridge_profile(float u, float blur) {
  float sum = 0;
  for (int i = -2; i <= 2; ++i) sum += sharp_profile(std::fabs(u + blur * static_cast<float>(i) / 2)) / 5;
  return sum;
}

void raise_ridge(Ground& ground, const Ridge& ridge, Vec3 p, float shortest) {
  const float c = std::cos(radians(ridge.heading)), s = std::sin(radians(ridge.heading));
  const float dx = p.x - ridge.x, dz = p.z - ridge.z;
  const float along = dx * s - dz * c, w = ridge.half_width;
  const float shown = std::max(w, 2.5f * shortest);
  const float straight = dx * c + dz * s - ridge.bend * along * along;
  if (std::fabs(straight) > 4 * shown) return;
  const float wander = 0.55f * w * noise({along / (9 * w), 0.5f, 0.3f}, 200 + ridge.seed) + 0.16f * w * rough(p, 1.6f * w, std::max(shortest, 0.2f * w), 0.55f, 210 + ridge.seed);
  const float across = straight + wander, turn = std::fabs(2 * ridge.bend * along);
  const float u = std::fabs(across) / (shown * std::sqrt(1 + turn * turn)), ending = 1 - smooth_step(0.6f, 1.0f, turn);
  if (u > 1.9f) return;
  const float worn = 0.90f + 0.40f * noise({along / (4.0f * w), across > 0 ? 7.5f : 0.5f, 0}, 220 + ridge.seed);
  const float broken = 1 + 0.16f * rough(p, 0.8f * w, std::max(shortest, 0.12f * w), 0.45f, 230 + ridge.seed);
  ground.height += ending * ridge.height * w / shown * ridge_profile(u, shortest / shown) * worn * broken;
  const float patches = 0.70f + 0.8f * rough(p, 0.6f * w, shortest, 0.6f, 240 + ridge.seed);
  const float band = 1 - smooth_step(0.8f, 1.8f, u) - 0.80f * std::max(0.0f, 1 - std::fabs(u - 0.42f) / 0.25f);
  ground.stain = std::max(ground.stain, ending * ridge.stain * band * std::clamp(patches, 0.0f, 1.0f));
}

float plate_height(Vec3 p) {
  const float edge = -p.z + 0.30f * p.x + 14 * noise({p.x / 45, 0, p.z / 45}, 31);
  return kBrow * (1 - smooth_step(24, 170, edge));
}

float grooves(Vec3 p, float width, float stretch, float shortest) {
  if (width < shortest) return 0;
  const Vec3 bent = p + Vec3{1, 0, 0} * (1.6f * width * noise(p * (0.12f / width), 41)) + Vec3{0, 0, 1} * (1.6f * width * noise(p * (0.12f / width), 42));
  const auto bundle = [&](float degrees, uint32_t seed) {
    const float c = std::cos(radians(degrees)), s = std::sin(radians(degrees));
    return crests({(bent.x * c + bent.z * s) / width, 0.5f, (bent.x * s - bent.z * c) / (stretch * width)}, 1, shortest / width, 0.55f, seed);
  };
  return mix(bundle(28, 43), bundle(-37, 44), smooth_step(-0.12f, 0.12f, noise(p * (0.05f / width), 45)));
}

Ground ground_at(float x, float z, float shortest) {
  const Vec3 p{x, 0, z};
  Ground ground;
  const float distance = std::sqrt(x * x + z * z), away = smooth_step(30, 400, distance), near = smooth_step(50, 130, distance);
  ground.height = plate_height(p) + 4 * away * rough(p, 500, 60, 0.42f, 40) + 2.4f * away * grooves(p, 34, 14, shortest);
  ground.height += 0.8f * rough(p, 34, shortest, 0.40f, 50) + 0.20f * crests(p, 5, shortest, 0.48f, 60) + 0.13f * grooves(p, 3, 4, shortest);
  ground.stain = 0.38f * smooth_step(0.18f, 0.60f, rough(p, 60, shortest, 0.6f, 70));
  if (away > 0) {
    Ground ridges;
    for (const Ridge& ridge : kRidges) raise_ridge(ridges, ridge, p, shortest);
    ground.height += ridges.height * near;
    ground.stain = std::max(ground.stain, ridges.stain * near);
  }
  ground.height -= (x * x + z * z) / (2 * kMoonRadius);
  return ground;
}

struct Builder {
  Mesh& mesh;
  std::vector<Coating>& coating;

  void set(size_t vertex, Vec3 position, Vec3 normal, float stain, float frost) {
    mesh.vertices[vertex] = {position, 0, normal, 0};
    coating[vertex] = {std::clamp(stain, 0.0f, 1.0f), std::clamp(frost, 0.0f, 1.0f)};
  }
};

std::vector<float> spokes(float fine, float half_view) {
  constexpr float kWidest = 0.03f;
  std::vector<float> right;
  float step = fine;
  for (float angle = fine / 2; angle < kPi; angle += step) {
    right.push_back(angle);
    if (angle > half_view) step = std::min(step * 1.06f, kWidest);
  }
  std::vector<float> all;
  for (size_t i = right.size(); i-- > 0;) all.push_back(-right[i]);
  all.insert(all.end(), right.begin(), right.end());
  return all;
}

float ring_step(float r) { return r < 6 ? 12.0f : r < 60 ? 5.0f : r < 200 ? 9.0f : r < 9000 ? 1.8f : 2.4f; }

std::vector<float> rings(float fine) {
  constexpr float kFarthest = 40000;
  std::vector<float> radii{0};
  for (float r = 1; r < kFarthest;) {
    radii.push_back(r);
    r *= 1 + fine * ring_step(r);
  }
  return radii;
}

void add_ground(Builder& out, float pixel_angle, float half_view) {
  const std::vector<float> angles = spokes(pixel_angle * 1.9f, half_view), radii = rings(pixel_angle);
  const uint32_t first = static_cast<uint32_t>(out.mesh.vertices.size()), count = static_cast<uint32_t>(angles.size());
  out.mesh.vertices.resize(first + radii.size() * count);
  out.coating.resize(out.mesh.vertices.size());
  in_parallel(static_cast<uint32_t>(radii.size()), [&](uint32_t j) {
    const float r = radii[j];
    for (uint32_t i = 0; i < count; ++i) {
      const float gap = angles[std::min(i + 1, count - 1)] - angles[std::min(i, count - 2)];
      const float shortest = std::max(r, 1.0f) * std::max(2.5f * gap, pixel_angle * (r < 200 ? 6.0f : 5.75f * ring_step(r)));
      const float x = r * std::sin(angles[i]), z = -r * std::cos(angles[i]);
      const Ground ground = ground_at(x, z, shortest);
      const float frost = 0.72f + 0.55f * rough({x, ground.height, z}, 7, shortest, 0.65f, 90);
      out.set(first + j * count + i, {x, ground.height, z}, {0, 1, 0}, ground.stain, frost);
    }
  });
  for (uint32_t j = 0; j + 1 < radii.size(); ++j) {
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t a = first + j * count + i, b = first + j * count + (i + 1) % count, c = a + count, d = b + count;
      const auto rise = [&](uint32_t from, uint32_t to) { return std::fabs(out.mesh.vertices[to].position.y - out.mesh.vertices[from].position.y); };
      if (rise(a, d) < rise(b, c)) {
        out.mesh.add_triangle(a, b, d, kGroundIce);
        out.mesh.add_triangle(a, d, c, kGroundIce);
      } else {
        out.mesh.add_triangle(a, b, c, kGroundIce);
        out.mesh.add_triangle(b, d, c, kGroundIce);
      }
    }
  }
}

struct Plane {
  Vec3 normal;
  float distance;
};

struct Block {
  Vec3 center, axis_x, axis_y, axis_z;
  Vec3 half;
  std::vector<Plane> planes;
  uint32_t seed = 0;
  bool cloudy = false;

  Vec3 in_world(Vec3 p) const { return center + axis_x * p.x + axis_y * p.y + axis_z * p.z; }
};

Block make_block(Dice& dice, Vec3 center, Vec3 half, float yaw, float tilt) {
  Block block;
  block.center = center;
  block.half = half;
  block.seed = dice.bits() % 100000;
  const float c = std::cos(yaw), s = std::sin(yaw), toward = dice.between(-kPi, kPi);
  const Vec3 up = normalize(Vec3{std::sin(toward) * std::sin(tilt), std::cos(tilt), std::cos(toward) * std::sin(tilt)});
  block.axis_y = up;
  block.axis_x = normalize(cross(up, {s, 0, c}));
  block.axis_z = cross(block.axis_x, up);
  const auto lean = [&](Vec3 n, float distance, float amount) {
    const Vec3 off{dice.between(-amount, amount), dice.between(-amount, amount), dice.between(-amount, amount)};
    block.planes.push_back({normalize(n + off), distance});
  };
  lean({0, 1, 0}, half.y, 0.06f);
  lean({0, -1, 0}, half.y, 0.15f);
  for (const float side : {-1.0f, 1.0f}) {
    lean({side, 0, 0}, half.x * dice.between(0.8f, 1), 0.28f);
    lean({0, 0, side}, half.z * dice.between(0.8f, 1), 0.28f);
  }
  const int cuts = 5 + static_cast<int>(dice.bits() % 5);
  for (int i = 0; i < cuts; ++i) {
    const float around = dice.between(-kPi, kPi);
    const Vec3 n = normalize({std::cos(around), dice.between(-0.7f, 0.7f), std::sin(around)});
    const float reach = std::fabs(n.x) * half.x + std::fabs(n.y) * half.y + std::fabs(n.z) * half.z;
    block.planes.push_back({n, reach * dice.between(0.60f, 0.88f)});
  }
  return block;
}

struct BlockPoint {
  Vec3 position;
  size_t plane = 0;
  float edge = 0;
};

float fracture_relief(const Block& block, Vec3 p, size_t plane, float size, float shortest) {
  const uint32_t seed = block.seed + static_cast<uint32_t>(plane) * 37;
  if (plane == 0) return size * (0.07f * rough(p, 1.6f * size, shortest, 0.5f, seed) + 0.06f * crests(p, 0.6f * size, shortest, 0.5f, seed + 9));
  const float shells = crests(p, 1.3f * size, shortest, 0.42f, seed + 11);
  const float layers = noise({p.x * 0.3f / size, p.y * 6 / size, p.z * 0.3f / size}, seed + 5) + 0.6f * noise({0.5f, p.y * 17 / size, 0.5f}, seed + 6);
  return size * (0.42f * shells + 0.10f * rough(p, 0.9f * size, shortest, 0.5f, seed) + 0.045f * layers - 0.18f);
}

BlockPoint surface_of(const Block& block, Vec3 d, float shortest) {
  float nearest = 1e9f, second = 1e9f;
  for (const Plane& plane : block.planes) {
    const float slope = dot(plane.normal, d);
    if (slope <= 1e-5f) continue;
    const float reach = plane.distance / slope;
    second = std::min(second, std::max(reach, nearest));
    nearest = std::min(nearest, reach);
  }
  const float size = std::min({block.half.x, block.half.y, block.half.z});
  const Vec3 p = d * nearest;
  const float gap = (second - nearest) * std::sqrt(dot(d, d));
  BlockPoint out;
  out.edge = std::max(0.0f, 1 - gap / (0.20f * size));
  const float chip = 0.14f * size * out.edge * out.edge * std::max(0.0f, 0.10f + 1.3f * rough(p, 0.9f * size, shortest, 0.6f, block.seed + 3));
  float reach = 1e9f;
  for (size_t i = 0; i < block.planes.size(); ++i) {
    const float slope = dot(block.planes[i].normal, d);
    if (slope <= 1e-5f || block.planes[i].distance / slope > nearest * 1.6f) continue;
    const float here = (block.planes[i].distance + fracture_relief(block, p, i, size, shortest) - chip) / slope;
    if (here < reach) reach = here, out.plane = i;
  }
  out.position = d * std::max(reach, 0.2f * nearest);
  return out;
}

void add_block(Builder& out, const Block& block, float cell) {
  const auto steps = [&](float half) { return std::clamp(static_cast<int>(2 * half / cell), 3, 900); };
  const int count[3] = {steps(block.half.x), steps(block.half.y), steps(block.half.z)};
  const float half[3] = {block.half.x, block.half.y, block.half.z};
  const float size = std::min({half[0], half[1], half[2]});
  const uint32_t ice = block.cloudy ? kCloudyIce : kClearIce, crust = block.cloudy ? kCloudyCrust : kClearCrust;
  for (int face = 0; face < 6; ++face) {
    const int w = face / 2, u = (w + 1) % 3, v = (w + 2) % 3;
    const uint32_t first = static_cast<uint32_t>(out.mesh.vertices.size());
    const uint32_t row = static_cast<uint32_t>(count[u]) + 1, rows = static_cast<uint32_t>(count[v]) + 1;
    std::vector<uint8_t> on_top(size_t{row} * rows);
    out.mesh.vertices.resize(first + on_top.size());
    out.coating.resize(out.mesh.vertices.size());
    const auto make_row = [&](uint32_t j) {
      for (uint32_t i = 0; i < row; ++i) {
        float d[3];
        d[w] = face % 2 ? half[w] : -half[w];
        d[u] = (2.0f * static_cast<float>(i) / count[u] - 1) * half[u];
        d[v] = (2.0f * static_cast<float>(j) / count[v] - 1) * half[v];
        const BlockPoint at = surface_of(block, {d[0], d[1], d[2]}, 2.5f * cell);
        const Vec3 p = at.position;
        const float patches = rough(p, 1.1f * size, 2.5f * cell, 0.68f, block.seed + 21);
        const float veil = 0.10f + 0.85f * smooth_step(-0.15f, 0.55f, patches) + 0.5f * at.edge * at.edge;
        const float band = noise({p.x * 0.35f / size, p.y * 9 / size, p.z * 0.35f / size}, block.seed + 22);
        const float dirt = block.seed % 3 == 0 ? 0.55f * smooth_step(0.25f, 0.50f, band) : 0;
        const bool top = at.plane == 0;
        on_top[size_t{j} * row + i] = top;
        const Vec3 position = block.in_world(p);
        out.set(first + size_t{j} * row + i, position, position - block.center, top ? 0.25f * dirt : dirt, top ? 1 : veil);
      }
    };
    if (on_top.size() > 2000) in_parallel(rows, make_row);
    else for (uint32_t j = 0; j < rows; ++j) make_row(j);
    for (uint32_t j = 0; j + 1 < rows; ++j) {
      for (uint32_t i = 0; i + 1 < row; ++i) {
        const uint32_t a = first + j * row + i;
        const uint32_t material = on_top[a - first] ? crust : ice;
        out.mesh.add_triangle(a, a + 1, a + row, material);
        out.mesh.add_triangle(a + 1, a + row + 1, a + row, material);
      }
    }
  }
}

struct Placement {
  float azimuth, distance;
  Vec3 half;
  float yaw, tilt, sunk;
  bool cloudy;
};

const Placement kLargeBlocks[] = {
    {-16.5f, 17, {2.9f, 0.80f, 1.8f}, 0.5f, 0.66f, 0.75f, false},  {-7.5f, 23, {1.9f, 0.60f, 1.4f}, 1.4f, 0.42f, 0.25f, false},
    {-20.0f, 29, {3.0f, 1.10f, 2.0f}, 2.2f, 0.55f, 0.60f, true},   {-1.0f, 36, {2.0f, 0.70f, 1.5f}, 0.2f, 0.60f, 0.30f, true},
    {-11.0f, 38, {3.4f, 1.20f, 2.0f}, 1.0f, 0.75f, 0.60f, false},  {3.0f, 18, {0.8f, 0.30f, 0.6f}, 0.8f, 0.45f, 0.10f, false},
    {14.5f, 30, {1.7f, 0.55f, 1.2f}, 1.9f, 0.50f, 0.20f, false},   {20.0f, 40, {2.4f, 0.90f, 1.6f}, 0.1f, 0.45f, 0.40f, true},
    {10.0f, 14, {0.45f, 0.18f, 0.35f}, 2.6f, 0.30f, 0.06f, false},
};

struct Yard {
  Builder& out;
  float pixel_angle, half_view;

  void place(Dice& dice, float azimuth, float distance, Vec3 half, float yaw, float tilt, float sunk, bool cloudy) const {
    const float x = distance * std::sin(azimuth), z = -distance * std::cos(azimuth);
    Block block = make_block(dice, {x, ground_height(x, z, 0.5f) + sunk, z}, half, yaw, tilt);
    block.cloudy = cloudy;
    const bool seen = std::fabs(azimuth) < half_view + 2 * half.x / distance;
    add_block(out, block, distance * pixel_angle * (seen ? 2.5f : 8.0f));
  }

  void surround(Dice& dice, const Placement& p) const {
    const Vec3 at{p.distance * std::sin(radians(p.azimuth)), 0, -p.distance * std::cos(radians(p.azimuth))};
    for (int i = 0; i < 90; ++i) {
      const float turn = dice.between(-kPi, kPi), away = p.half.x * (0.7f + 1.6f * std::pow(dice.between(0, 1), 1.7f));
      const float x = at.x + away * std::sin(turn), z = at.z + away * std::cos(turn), size = p.half.x * 0.018f * std::pow(9.0f, std::pow(dice.between(0, 1), 2.2f));
      place(dice, std::atan2(x, -z), std::sqrt(x * x + z * z), {size, size * dice.between(0.35f, 0.7f), size * dice.between(0.5f, 0.9f)},
            dice.between(-kPi, kPi), dice.between(0, 0.8f), 0.25f * size, i % 3 == 0);
    }
  }

  void scatter(Dice& dice, int count, float from, float to, float smallest, float largest, float from_azimuth, float to_azimuth) const {
    for (int i = 0; i < count; ++i) {
      const float distance = std::sqrt(mix(from * from, to * to, dice.between(0, 1)));
      const float azimuth = radians(dice.between(from_azimuth, to_azimuth));
      const float size = smallest * std::pow(largest / smallest, std::pow(dice.between(0, 1), 3.0f));
      const Vec3 at{distance * std::sin(azimuth), 0, -distance * std::cos(azimuth)};
      const float crowd = noise(at * (6 / to), 300) + 0.5f * noise(at * (17 / to), 301);
      const Vec3 half{size, size * dice.between(0.30f, 0.65f), size * dice.between(0.55f, 0.9f)};
      const float yaw = dice.between(-kPi, kPi), tilt = dice.between(0.05f, 0.75f);
      const bool cloudy = dice.bits() % 3 == 0;
      if (crowd < dice.between(-0.1f, 0.35f)) continue;
      place(dice, azimuth, distance, half, yaw, tilt, 0.35f * half.y, cloudy);
    }
  }
};

}

float ground_height(float x, float z, float shortest) { return ground_at(x, z, shortest).height; }

void add_landscape(Scene& scene, float pixel_angle, float half_view) {
  Builder out{scene.mesh, scene.coating};
  add_ground(out, pixel_angle, half_view);
  const Yard yard{out, pixel_angle, half_view};
  Dice dice(5);
  for (const Placement& p : kLargeBlocks) {
    yard.place(dice, radians(p.azimuth), p.distance, p.half, p.yaw, p.tilt, p.sunk, p.cloudy);
    yard.surround(dice, p);
  }
  yard.scatter(dice, 5000, 6, 50, 0.03f, 0.35f, -40, 40);
  yard.scatter(dice, 160, 20, 90, 0.5f, 2.2f, -60, 60);
}
