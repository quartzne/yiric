#include "mesh.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265f;
constexpr uint32_t kTurnSegments = 256;

}

float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Vec3 cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 normalize(Vec3 v) { return v * (1.0f / std::sqrt(dot(v, v))); }

uint32_t Mesh::add_vertex(Vec3 position, Vec3 normal) {
  vertices.push_back({position, 0, normal, 0});
  return static_cast<uint32_t>(vertices.size() - 1);
}

void Mesh::add_triangle(uint32_t a, uint32_t b, uint32_t c, uint32_t material) {
  const Vec3 face = cross(vertices[b].position - vertices[a].position,
                          vertices[c].position - vertices[a].position);
  if (dot(face, face) < 1e-16f) return;
  if (dot(face, vertices[a].normal + vertices[b].normal + vertices[c].normal) < 0) std::swap(b, c);
  indices.insert(indices.end(), {a, b, c});
  triangle_material.push_back(material);
}

void Mesh::add_grid(uint32_t columns, uint32_t rows, uint32_t material,
                    const std::function<Vertex(float u, float v)>& at) {
  const uint32_t first = static_cast<uint32_t>(vertices.size());
  for (uint32_t j = 0; j <= rows; ++j) {
    for (uint32_t i = 0; i <= columns; ++i) {
      vertices.push_back(at(static_cast<float>(i) / columns, static_cast<float>(j) / rows));
    }
  }
  for (uint32_t j = 0; j < rows; ++j) {
    for (uint32_t i = 0; i < columns; ++i) {
      const uint32_t a = first + j * (columns + 1) + i;
      const uint32_t c = a + columns + 1;
      add_triangle(a, a + 1, c, material);
      add_triangle(a + 1, c + 1, c, material);
    }
  }
}

void Mesh::add_rectangle(Vec3 corner, Vec3 u, Vec3 v, uint32_t material) {
  const Vec3 normal = normalize(cross(u, v));
  add_grid(1, 1, material, [&](float s, float t) { return Vertex{corner + u * s + v * t, 0, normal, 0}; });
}

void Mesh::add_rounded_box(Vec3 center, Vec3 half_size, float edge_radius, uint32_t material) {
  constexpr uint32_t kSteps = 12;
  const Vec3 core = half_size - Vec3{edge_radius, edge_radius, edge_radius};
  const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  const auto along = [&](float t, float flat) {
    const float step = t * (2 * kSteps + 1);
    const bool first = step < kSteps + 0.5f;
    const float bend = first ? step / kSteps - 1 : (step - kSteps - 1) / kSteps;
    return std::pair<float, float>(first ? -flat : flat, std::tan(bend * kPi / 4));
  };
  for (int k = 0; k < 6; ++k) {
    const Vec3 w = axes[k / 2] * (k % 2 ? 1.0f : -1.0f), u = axes[(k / 2 + 1) % 3], v = axes[(k / 2 + 2) % 3];
    add_grid(2 * kSteps + 1, 2 * kSteps + 1, material, [&](float s, float t) {
      const auto [flat_u, bend_u] = along(s, dot(core, u));
      const auto [flat_v, bend_v] = along(t, dot(core, v));
      const Vec3 normal = normalize(w + u * bend_u + v * bend_v);
      const float flat_w = std::fabs(dot(core, w));
      return Vertex{center + w * flat_w + u * flat_u + v * flat_v + normal * edge_radius, 0, normal, 0};
    });
  }
}

void Mesh::add_turned(Vec3 foot, const std::vector<ProfilePoint>& profile, uint32_t material) {
  const uint32_t rows = static_cast<uint32_t>(profile.size() - 1);
  add_grid(kTurnSegments, rows, material, [&](float u, float v) {
    const ProfilePoint& p = profile[static_cast<size_t>(std::lround(v * rows))];
    const uint32_t step = static_cast<uint32_t>(std::lround(u * kTurnSegments)) % kTurnSegments;
    const float turn = 2 * kPi * step / kTurnSegments;
    const float c = std::cos(turn), s = std::sin(turn);
    const Vec3 normal = normalize({p.normal_radius * c, p.normal_height, p.normal_radius * s});
    return Vertex{foot + Vec3{p.radius * c, p.height, p.radius * s}, 0, normal, 0};
  });
}

void Mesh::add_sphere(Vec3 center, float radius, uint32_t material) {
  std::vector<ProfilePoint> profile;
  arc(profile, 0, 0, radius, -90, 90);
  add_turned(center, profile, material);
}

void arc(std::vector<ProfilePoint>& profile, float radius, float height, float arc_radius,
         float from_degrees, float to_degrees, bool hollow) {
  const float side = hollow ? -1.0f : 1.0f;
  const int steps = std::max(4, static_cast<int>(std::fabs(to_degrees - from_degrees) * kTurnSegments / 360));
  for (int i = 0; i <= steps; ++i) {
    const float a = (from_degrees + (to_degrees - from_degrees) * i / steps) * kPi / 180;
    const float r = std::max(0.0f, radius + arc_radius * std::cos(a));
    profile.push_back({r, height + arc_radius * std::sin(a), side * std::cos(a), side * std::sin(a)});
  }
}
