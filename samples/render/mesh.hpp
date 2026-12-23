#pragma once

#include <cstdint>
#include <functional>
#include <vector>

struct Vec3 {
  float x = 0, y = 0, z = 0;
};

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b);
Vec3 cross(Vec3 a, Vec3 b);
Vec3 normalize(Vec3 v);

struct Vertex {
  Vec3 position;
  float pad0 = 0;
  Vec3 normal;
  float pad1 = 0;
};
static_assert(sizeof(Vertex) == 32);

struct ProfilePoint {
  float radius = 0, height = 0;
  float normal_radius = 0, normal_height = 0;
};

struct Mesh {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<uint32_t> triangle_material;

  uint32_t add_vertex(Vec3 position, Vec3 normal);
  void add_triangle(uint32_t a, uint32_t b, uint32_t c, uint32_t material);
  void add_grid(uint32_t columns, uint32_t rows, uint32_t material,
                const std::function<Vertex(float u, float v)>& at);

  void add_rectangle(Vec3 corner, Vec3 u, Vec3 v, uint32_t material);
  void add_rounded_box(Vec3 center, Vec3 half_size, float edge_radius, uint32_t material);
  void add_turned(Vec3 foot, const std::vector<ProfilePoint>& profile, uint32_t material);
  void add_sphere(Vec3 center, float radius, uint32_t material);
};

void arc(std::vector<ProfilePoint>& profile, float radius, float height, float arc_radius,
         float from_degrees, float to_degrees, bool hollow = false);
