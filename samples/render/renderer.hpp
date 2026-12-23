#pragma once

#include "accel.hpp"
#include "scene.hpp"

#include <array>
#include <string>
#include <vector>

struct Rendering {
  std::vector<std::array<float, 4>> sum;
  uint32_t samples = 0;
  double median_ms = 0;
};

class Renderer {
 public:
  Renderer(const yiri::vk::Gpu& gpu, const Scene& scene);
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  Rendering render(const std::string& kernels, const std::string& schedule, uint32_t samples) const;

 private:
  const yiri::vk::Gpu& gpu_;
  uint32_t pixels_ = 0;
  yiri::vk::Buffer vertices_, indices_, triangle_material_, materials_, view_, coating_, sky_, jupiter_map_;
  Accel accel_;
};
