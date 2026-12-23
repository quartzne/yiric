#pragma once

#include "mesh.hpp"

#include <array>
#include <cstdint>
#include <vector>

struct Material {
  Vec3 color;
  uint32_t kind = 0;
  Vec3 accent;
  float tile = 0;
  float ior = 1;
  float roughness = 0;
  float joint = 1;
  float thickness = 1;
  Vec3 absorption;
  float scattering = 1;
  float grain = 0;
  float pad[3] = {};
};
static_assert(sizeof(Material) == 80);

struct Coating {
  float stain = 0, frost = 0;
};
static_assert(sizeof(Coating) == 8);

struct View {
  Vec3 eye;
  uint32_t width = 0;
  Vec3 right;
  uint32_t height = 0;
  Vec3 up;
  float lens_radius = 0;
  Vec3 forward;
  float focus_distance = 1;
  Vec3 sun_direction;
  float sun_cos = 1;
  Vec3 sun_in_water;
  float sun_in_water_cos = 1;
  Vec3 sun_radiance;
  float sky_falloff = 1;
  Vec3 horizon;
  float pixel_angle = 0;
  Vec3 zenith;
  float sun_glow = 0;
};
static_assert(sizeof(View) == 144);

struct Sky {
  Vec3 jupiter;
  float jupiter_stretch = 0;
  Vec3 jupiter_north;
  float limb = 1;
  Vec3 io;
  uint32_t map_width = 1;
  Vec3 io_color;
  uint32_t map_height = 1;
  Vec3 sunlight;
  float sun_spread = 0;
  Vec3 glow;
  float pad = 0;
};
static_assert(sizeof(Sky) == 96);

struct Pass {
  uint32_t sample_index = 0;
};

struct Scene {
  Mesh mesh;
  std::vector<Material> materials;
  View view;
  float exposure = 1;
  std::vector<Coating> coating;
  Sky sky;
  std::vector<std::array<float, 4>> jupiter_map;
};

Scene pool_scene(uint32_t width, uint32_t height);
Scene europa_scene(uint32_t width, uint32_t height);

void turn_into_furnace(Scene& scene);
void turn_europa_into_furnace(Scene& scene);
