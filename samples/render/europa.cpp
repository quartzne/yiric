#include "jupiter.hpp"
#include "landscape.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979;
constexpr float kJupiterRadius = 71492, kJupiterPolarRadius = 66854, kIoRadius = 1821.6f;
constexpr float kEuropaOrbit = 671100, kIoOrbit = 421800;
constexpr float kSunRadius = 0.0512f;

constexpr float kEyeHeight = 2.3f;
constexpr float kFieldOfView = 26, kPitch = 1.9f;
constexpr float kSunAzimuth = -93, kSunElevation = 10.5f;
constexpr float kJupiterAzimuth = 11, kJupiterElevation = 7.9f;
constexpr float kIoAngle = 11.5f;
constexpr float kRedSpotLongitude = -24;

float radians(float degrees) { return static_cast<float>(degrees * kPi / 180); }

Vec3 direction(float azimuth, float elevation) {
  const float level = std::cos(radians(elevation));
  return {level * std::sin(radians(azimuth)), std::sin(radians(elevation)), -level * std::cos(radians(azimuth))};
}

std::vector<Material> kinds_of_ice() {
  constexpr Vec3 kFrost{0.93f, 0.935f, 0.94f}, kSalt{0.31f, 0.165f, 0.105f}, kAbsorption{0.27f, 0.045f, 0.013f};
  std::vector<Material> m(kIceKinds);
  m[kGroundIce] = {.color = kFrost, .accent = kSalt, .ior = 1.31f, .roughness = 0.35f, .absorption = kAbsorption, .grain = 1.0f};
  m[kClearIce] = {.color = {0.97f, 0.97f, 0.97f}, .accent = kSalt, .ior = 1.31f, .roughness = 0.16f, .thickness = 0.35f, .absorption = kAbsorption, .scattering = 0.9f};
  m[kClearCrust] = m[kClearIce];
  m[kClearCrust].thickness = 0.70f;
  m[kCloudyIce] = m[kClearIce];
  m[kCloudyIce].scattering = 3.0f;
  m[kCloudyIce].roughness = 0.25f;
  m[kCloudyCrust] = m[kCloudyIce];
  m[kCloudyCrust].thickness = 0.70f;
  return m;
}

View camera(uint32_t width, uint32_t height) {
  View view;
  view.width = width;
  view.height = height;
  view.eye = {0, ground_height(0, 0, 0.5f) + kEyeHeight, 0};
  view.forward = direction(0, kPitch);
  view.right = {1, 0, 0};
  view.up = cross(view.right, view.forward);
  view.pixel_angle = 2 * std::tan(radians(kFieldOfView) / 2) / height;
  view.sun_direction = direction(kSunAzimuth, kSunElevation);
  return view;
}

Sky sky_above(Vec3 sun) {
  Sky sky;
  const Vec3 to_jupiter = direction(kJupiterAzimuth, kJupiterElevation);
  sky.jupiter = to_jupiter * (kEuropaOrbit / kJupiterRadius);
  sky.jupiter_stretch = kJupiterRadius / kJupiterPolarRadius - 1;
  sky.jupiter_north = normalize(cross(to_jupiter, sun));
  if (sky.jupiter_north.y < 0) sky.jupiter_north = sky.jupiter_north * -1;
  sky.limb = 0.95f;

  const Vec3 towards_sun = normalize(sun - to_jupiter * dot(sun, to_jupiter));
  const float along = kEuropaOrbit * std::cos(radians(kIoAngle)), aside = kEuropaOrbit * std::sin(radians(kIoAngle));
  const float distance = along - std::sqrt(kIoOrbit * kIoOrbit - aside * aside);
  sky.io = (to_jupiter * std::cos(radians(kIoAngle)) + towards_sun * std::sin(radians(kIoAngle))) * (distance / kIoRadius);
  sky.io_color = {0.80f, 0.70f, 0.42f};

  sky.sunlight = {3.30f, 3.12f, 2.95f};
  sky.sun_spread = static_cast<float>(1 - std::cos(kSunRadius * kPi / 180));
  return sky;
}

}

Scene europa_scene(uint32_t width, uint32_t height) {
  Scene scene;
  scene.materials = kinds_of_ice();
  scene.view = camera(width, height);
  scene.sky = sky_above(scene.view.sun_direction);
  const float detail = std::clamp(scene.view.pixel_angle, 0.00055f, 0.004f);
  add_landscape(scene, detail, std::atan(scene.view.pixel_angle * width / 2) + 0.02f);
  scene.sky.map_height = static_cast<uint32_t>(0.45f / detail);
  scene.sky.map_width = 2 * scene.sky.map_height;
  scene.jupiter_map = paint_jupiter(scene.sky.map_width, scene.sky.map_height, kRedSpotLongitude);
  scene.exposure = 2.0f;
  return scene;
}

void turn_europa_into_furnace(Scene& scene) {
  constexpr Vec3 kWhite{1, 1, 1};
  constexpr float kSpread = 2.0f / 3;
  for (Material& m : scene.materials) {
    m.color = m.accent = kWhite;
    m.absorption = {};
  }
  scene.sky.glow = kWhite;
  scene.sky.sun_spread = kSpread;
  scene.sky.sunlight = kWhite * static_cast<float>(2 * kPi * kSpread);
  scene.sky.io = {1, 1e6f, 0};
  for (auto& texel : scene.jupiter_map) texel = {};
}
