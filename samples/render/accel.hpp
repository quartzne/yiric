#pragma once

#include <yiri/runtime_vk.hpp>

#include <cstdint>
#include <vector>

struct Accel {
  VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
  VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
  std::vector<yiri::vk::Buffer> buffers;

  void destroy(const yiri::vk::Gpu& gpu);
};

Accel build_accel(const yiri::vk::Gpu& gpu, const yiri::vk::Buffer& vertices, uint32_t vertex_count, uint32_t vertex_stride,
                  const yiri::vk::Buffer& indices, uint32_t triangle_count);
