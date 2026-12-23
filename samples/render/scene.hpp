#pragma once

#include "mesh.hpp"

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
  float pad = 0;
};
static_assert(sizeof(Material) == 48);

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

struct Pass {
  uint32_t sample_index = 0;
};

struct Scene {
  Mesh mesh;
  std::vector<Material> materials;
  View view;
  float exposure = 1;
};

Scene pool_scene(uint32_t width, uint32_t height);

void turn_into_furnace(Scene& scene);
