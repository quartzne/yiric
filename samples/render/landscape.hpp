#pragma once

#include "scene.hpp"

enum IceId : uint32_t { kGroundIce, kClearIce, kClearCrust, kCloudyIce, kCloudyCrust, kIceKinds };

void add_landscape(Scene& scene, float pixel_angle, float half_view);

float ground_height(float x, float z, float shortest);
