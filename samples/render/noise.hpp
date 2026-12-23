#pragma once

#include "mesh.hpp"

#include <cstdint>

class Dice {
 public:
  explicit Dice(uint32_t seed) : state_(seed) {}
  uint32_t bits();
  float between(float low, float high);

 private:
  uint32_t state_;
};

float smooth_step(float from, float to, float x);
float mix(float a, float b, float t);

float noise(Vec3 p, uint32_t seed);

float rough(Vec3 p, float longest, float shortest, float gain, uint32_t seed);

float crests(Vec3 p, float longest, float shortest, float gain, uint32_t seed);
