#include "scene.hpp"

#include <cmath>

namespace {

constexpr float kPi = 3.14159265f;

enum Kind : uint32_t { kDielectric, kMetal, kMatte };
enum MaterialId : uint32_t { kWater, kGlass, kGold, kTiles, kStone, kWall, kCoral, kCream };

constexpr float kDepth = 0.50f;
constexpr float kPoolLeft = -3.2f, kPoolRight = 1.95f, kPoolBack = -2.4f, kPoolFront = 4.0f;
constexpr float kRimTop = 0.13f;

float radians(float degrees) { return degrees * kPi / 180; }

std::vector<Material> pool_materials() {
  std::vector<Material> m(8);
  m[kWater] = {.color = {0.62f, 0.090f, 0.055f}, .kind = kDielectric, .ior = 1.333f};
  m[kGlass] = {.color = {0.10f, 0.03f, 0.05f}, .kind = kDielectric, .ior = 1.5f};
  m[kGold] = {.color = {1.0f, 0.71f, 0.29f}, .kind = kMetal, .roughness = 0.03f};
  m[kTiles] = {.color = {0.80f, 0.80f, 0.76f}, .kind = kMatte, .accent = {0.52f, 0.68f, 0.70f}, .tile = 0.2f, .joint = 0.55f};
  m[kStone] = {.color = {0.74f, 0.69f, 0.62f}, .kind = kMatte};
  m[kWall] = {.color = {0.70f, 0.40f, 0.31f}, .kind = kMatte};
  m[kCoral] = {.color = {0.82f, 0.15f, 0.07f}, .kind = kMatte};
  m[kCream] = {.color = {0.86f, 0.80f, 0.70f}, .kind = kMatte};
  return m;
}

struct Wave {
  float x, z, phase, height;
};

std::vector<Wave> gentle_waves() {
  constexpr int kWaves = 22;
  std::vector<Wave> waves;
  for (int i = 0; i < kWaves; ++i) {
    const float golden = std::fmod(0.5f + 0.618034f * i, 1.0f), other = std::fmod(0.10f + 0.754878f * i, 1.0f);
    const float length = 0.24f * std::pow(6.0f, static_cast<float>(i) / (kWaves - 1));
    const float direction = radians(25) + (golden - 0.5f) * radians(260);
    const float number = 2 * kPi / length;
    waves.push_back({number * std::cos(direction), number * std::sin(direction), 2 * kPi * other, 0.048f / number});
  }
  return waves;
}

void add_water(Mesh& mesh) {
  constexpr float kStep = 0.01f, kIntoTheWall = 0.02f;
  const float left = kPoolLeft - kIntoTheWall, back = kPoolBack - kIntoTheWall;
  const float across = kPoolRight + kIntoTheWall - left, along = kPoolFront + kIntoTheWall - back;
  const std::vector<Wave> waves = gentle_waves();
  mesh.add_grid(static_cast<uint32_t>(across / kStep), static_cast<uint32_t>(along / kStep), kWater, [&](float u, float v) {
    const float x = left + across * u, z = back + along * v;
    float height = 0, slope_x = 0, slope_z = 0;
    for (const Wave& w : waves) {
      const float angle = w.x * x + w.z * z + w.phase;
      height += w.height * std::sin(angle);
      slope_x += w.height * w.x * std::cos(angle);
      slope_z += w.height * w.z * std::cos(angle);
    }
    return Vertex{{x, height, z}, 0, normalize({-slope_x, 1, -slope_z}), 0};
  });
}

void add_pool(Mesh& mesh) {
  const float across = kPoolRight - kPoolLeft, along = kPoolFront - kPoolBack, tall = kDepth + kRimTop - 0.02f;
  mesh.add_rectangle({kPoolLeft, -kDepth, kPoolFront}, {across, 0, 0}, {0, 0, -along}, kTiles);
  mesh.add_rectangle({kPoolLeft, -kDepth, kPoolBack}, {across, 0, 0}, {0, tall, 0}, kTiles);
  mesh.add_rectangle({kPoolRight, -kDepth, kPoolFront}, {-across, 0, 0}, {0, tall, 0}, kTiles);
  mesh.add_rectangle({kPoolLeft, -kDepth, kPoolFront}, {0, 0, -along}, {0, tall, 0}, kTiles);
  mesh.add_rectangle({kPoolRight, -kDepth, kPoolBack}, {0, 0, along}, {0, tall, 0}, kTiles);
}

void add_slabs(Mesh& mesh, float x0, float x1, float z0, float z1, int columns, int rows) {
  constexpr float kGap = 0.012f, kThick = 0.05f;
  const float w = (x1 - x0) / columns, d = (z1 - z0) / rows;
  for (int j = 0; j < rows; ++j) {
    for (int i = 0; i < columns; ++i) {
      mesh.add_rounded_box({x0 + w * (i + 0.5f), kRimTop - kThick, z0 + d * (j + 0.5f)},
                           {(w - kGap) / 2, kThick, (d - kGap) / 2}, 0.018f, kStone);
    }
  }
}

void add_terrace(Mesh& mesh) {
  constexpr float kOverhang = 0.04f, kBehind = 1.5f;
  const float back = kPoolBack + kOverhang, wall = back - kBehind;
  add_slabs(mesh, -9.0f, 9.0f, wall, back, 18, 2);
  add_slabs(mesh, kPoolRight - kOverhang, kPoolRight + 4, back, back + 7, 4, 7);
  add_slabs(mesh, kPoolLeft - 4, kPoolLeft + kOverhang, back, back + 7, 4, 7);
  mesh.add_rectangle({-12, 0.02f, back}, {24, 0, 0}, {0, 0, back - 6}, kStone);
  mesh.add_rectangle({-12, 0, wall}, {24, 0, 0}, {0, 3.2f, 0}, kWall);
  mesh.add_rectangle({-12, 3.2f, wall}, {24, 0, 0}, {0, 0, -0.3f}, kWall);
}

void add_tumbler(Mesh& mesh, Vec3 foot, float radius, float height) {
  constexpr float kThick = 0.022f, kBase = 0.055f;
  const float inner = radius - kThick;
  std::vector<ProfilePoint> glass{{0, 0, 0, -1}};
  arc(glass, radius - 0.02f, 0.02f, 0.02f, -90, 0);
  arc(glass, radius - kThick / 2, height, kThick / 2, 0, 180);
  arc(glass, inner - 0.03f, kBase + 0.03f, 0.03f, 0, -90, true);
  glass.push_back({0, kBase, 0, 1});
  mesh.add_turned(foot, glass, kGlass);

  const float level = height * 0.62f, edge = inner + kThick / 2, bottom = kBase / 2;
  mesh.add_turned(foot, {{0, bottom, 0, -1}, {edge, bottom, 0, -1}, {edge, bottom, 1, 0},
                         {edge, level, 1, 0}, {edge, level, 0, 1}, {0, level, 0, 1}}, kWater);
}

void add_things(Mesh& mesh) {
  constexpr float kHair = 0.002f;
  const auto stand = [&](float x, float z, float ground, float radius, uint32_t material) {
    mesh.add_sphere({x, ground + radius + kHair, z}, radius, material);
  };
  stand(-0.45f, 0.45f, -kDepth, 0.58f, kGlass);
  stand(0.90f, -0.70f, -kDepth, 0.55f, kGold);
  stand(-1.75f, -1.35f, -kDepth, 0.50f, kCoral);
  stand(0.10f, -2.95f, kRimTop, 0.26f, kCream);
  add_tumbler(mesh, {2.13f, kRimTop + kHair, 0.25f}, 0.165f, 0.43f);
}

void look(View& view, Vec3 eye, Vec3 target, float field_of_view, float lens_radius) {
  view.eye = eye;
  view.forward = normalize(target - eye);
  view.right = normalize(cross(view.forward, {0, 1, 0}));
  view.up = cross(view.right, view.forward);
  view.pixel_angle = 2 * std::tan(radians(field_of_view) / 2) / view.height;
  view.focus_distance = std::sqrt(dot(target - eye, target - eye));
  view.lens_radius = lens_radius;
}

void light(View& view, float elevation, float azimuth, float radius) {
  const float level = std::cos(radians(elevation));
  view.sun_direction = {level * std::sin(radians(azimuth)), std::sin(radians(elevation)), level * std::cos(radians(azimuth))};
  view.sun_cos = std::cos(radians(radius));
  const float bent = level / 1.333f;
  view.sun_in_water = {bent * std::sin(radians(azimuth)), std::sqrt(1 - bent * bent), bent * std::cos(radians(azimuth))};
  view.sun_in_water_cos = std::cos(radians(10));
}

}

Scene pool_scene(uint32_t width, uint32_t height) {
  Scene scene;
  scene.materials = pool_materials();
  add_water(scene.mesh);
  add_pool(scene.mesh);
  add_terrace(scene.mesh);
  add_things(scene.mesh);

  View& view = scene.view;
  view.width = width;
  view.height = height;
  look(view, {0.55f, 0.84f, 4.15f}, {0.45f, 0.03f, -0.3f}, 32, 0.012f);
  light(view, 48, -62, 4);
  view.sun_radiance = {1650, 1380, 1050};
  view.horizon = {1.35f, 1.17f, 0.95f};
  view.zenith = {0.42f, 0.66f, 1.10f};
  view.sky_falloff = 1.3f;
  view.sun_glow = 2.2f;
  scene.exposure = 0.22f;
  return scene;
}

void turn_into_furnace(Scene& scene) {
  constexpr Vec3 kWhite{1, 1, 1};
  for (Material& m : scene.materials) {
    m.color = m.accent = m.kind == kDielectric ? Vec3{} : kWhite;
    m.joint = 1;
  }
  scene.view.sun_glow = 0;
  scene.view.sun_radiance = scene.view.horizon = scene.view.zenith = kWhite;
}
