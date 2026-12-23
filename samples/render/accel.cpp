#include "accel.hpp"

#include "take.hpp"

#include <array>
#include <stdexcept>

namespace {

using yiri::vk::Buffer;
using yiri::vk::Gpu;

uint64_t scratch_alignment(const Gpu& gpu) {
  VkPhysicalDeviceAccelerationStructurePropertiesKHR accel{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  properties.pNext = &accel;
  vkGetPhysicalDeviceProperties2(gpu.physical, &properties);
  return accel.minAccelerationStructureScratchOffsetAlignment;
}

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags after, VkAccessFlags written, VkPipelineStageFlags before, VkAccessFlags used) {
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = written;
  b.dstAccessMask = used;
  vkCmdPipelineBarrier(cmd, after, before, 0, 1, &b, 0, nullptr, 0, nullptr);
}

VkAccelerationStructureKHR build(const Gpu& gpu, VkAccelerationStructureTypeKHR type,
                                 const VkAccelerationStructureGeometryKHR& geometry, uint32_t count,
                                 std::vector<Buffer>& buffers) {
  VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  info.type = type;
  info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  info.geometryCount = 1;
  info.pGeometries = &geometry;

  VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
  gpu.as_device.get_acceleration_structure_build_sizes(
      gpu.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &count, &sizes);

  buffers.push_back(take(gpu.create_buffer(sizes.accelerationStructureSize,
                                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false)));
  VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  create.buffer = buffers.back().buffer;
  create.size = sizes.accelerationStructureSize;
  create.type = type;
  VkAccelerationStructureKHR result = VK_NULL_HANDLE;
  if (gpu.as_device.create_acceleration_structure(gpu.device, &create, nullptr, &result) != VK_SUCCESS) {
    throw std::runtime_error("cannot create an acceleration structure");
  }

  const uint64_t alignment = scratch_alignment(gpu);
  const Buffer scratch = take(gpu.create_buffer(sizes.buildScratchSize + alignment, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false));
  info.dstAccelerationStructure = result;
  info.scratchData.deviceAddress = (scratch.address + alignment - 1) / alignment * alignment;

  VkAccelerationStructureBuildRangeInfoKHR range{};
  range.primitiveCount = count;
  const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
  const yiri::vk::Status built = gpu.submit_sync("build acceleration structure", [&](VkCommandBuffer cmd) {
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_SHADER_READ_BIT);
    gpu.as_device.cmd_build_acceleration_structures(cmd, 1, &info, &ranges);
    barrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  });
  gpu.destroy_buffer(scratch);
  if (!built.ok()) throw std::runtime_error(built.error);
  return result;
}

VkAccelerationStructureInstanceKHR instance_of(const Gpu& gpu, VkAccelerationStructureKHR blas) {
  VkAccelerationStructureDeviceAddressInfoKHR where{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
  where.accelerationStructure = blas;
  VkAccelerationStructureInstanceKHR instance{};
  for (int i = 0; i < 3; ++i) instance.transform.matrix[i][i] = 1;
  instance.mask = 0xFF;
  instance.accelerationStructureReference = gpu.as_device.get_acceleration_structure_device_address(gpu.device, &where);
  return instance;
}

}

Accel build_accel(const Gpu& gpu, const Buffer& vertices, uint32_t vertex_count, uint32_t vertex_stride,
                  const Buffer& indices, uint32_t triangle_count) {
  Accel accel;

  VkAccelerationStructureGeometryKHR triangles{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  triangles.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  triangles.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
  auto& mesh = triangles.geometry.triangles;
  mesh.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
  mesh.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
  mesh.vertexData.deviceAddress = vertices.address;
  mesh.vertexStride = vertex_stride;
  mesh.maxVertex = vertex_count - 1;
  mesh.indexType = VK_INDEX_TYPE_UINT32;
  mesh.indexData.deviceAddress = indices.address;
  accel.blas = build(gpu, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, triangles, triangle_count, accel.buffers);

  const std::array instances{instance_of(gpu, accel.blas)};
  accel.buffers.push_back(take(gpu.upload<VkAccelerationStructureInstanceKHR>(
      instances, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR)));

  VkAccelerationStructureGeometryKHR world{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  world.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  world.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
  world.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
  world.geometry.instances.data.deviceAddress = accel.buffers.back().address;
  accel.tlas = build(gpu, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, world, 1, accel.buffers);
  return accel;
}

void Accel::destroy(const Gpu& gpu) {
  gpu.as_device.destroy_acceleration_structure(gpu.device, tlas, nullptr);
  gpu.as_device.destroy_acceleration_structure(gpu.device, blas, nullptr);
  for (const Buffer& buffer : buffers) gpu.destroy_buffer(buffer);
  buffers.clear();
}
