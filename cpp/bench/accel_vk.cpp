#include "yiri/bench.hpp"

#if !YIRI_HAS_VULKAN

namespace yiri::bench {
int accel_vk_unused = 0;
}

#else

#include <cstring>
#include <stdexcept>
#include <vector>

namespace yiri::bench {
namespace {

void identity_transform(VkTransformMatrixKHR& t) {
  const float m[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
  std::memcpy(t.matrix, m, sizeof(m));
}

std::uint64_t scratch_alignment(const yiri::vk::Gpu& gpu) {
  VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  props.pNext = &as_props;
  auto get_props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
      vkGetInstanceProcAddr(gpu.instance, "vkGetPhysicalDeviceProperties2"));
  if (!get_props2) {
    get_props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        vkGetInstanceProcAddr(gpu.instance, "vkGetPhysicalDeviceProperties2KHR"));
  }
  if (!get_props2) return 1;
  get_props2(gpu.physical, &props);
  return as_props.minAccelerationStructureScratchOffsetAlignment
             ? as_props.minAccelerationStructureScratchOffsetAlignment
             : 1;
}

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

}

Accel Accel::build(yiri::vk::Gpu& gpu, const std::vector<std::array<float, 3>>& vertices,
                   const std::vector<std::uint32_t>& indices) {
  if (vertices.empty() || indices.size() < 3) {
    throw std::runtime_error("acceleration structure requires a non-empty triangle mesh");
  }

  const VkBufferUsageFlags as_input =
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  auto vbuf = must_upload(gpu, vertices, as_input);
  auto ibuf = must_upload(gpu, indices, as_input);
  const auto triangle_count = static_cast<std::uint32_t>(indices.size() / 3);
  const auto& as = gpu.as_device;
  if (!as.get_acceleration_structure_build_sizes || !as.create_acceleration_structure ||
      !as.cmd_build_acceleration_structures || !as.get_acceleration_structure_device_address ||
      !as.destroy_acceleration_structure) {
    throw std::runtime_error("device is missing VK_KHR_acceleration_structure entry points");
  }

  VkAccelerationStructureGeometryTrianglesDataKHR triangles{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
  triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
  triangles.vertexData.deviceAddress = vbuf.address;
  triangles.vertexStride = sizeof(std::array<float, 3>);
  triangles.maxVertex = static_cast<std::uint32_t>(vertices.size() - 1);
  triangles.indexType = VK_INDEX_TYPE_UINT32;
  triangles.indexData.deviceAddress = ibuf.address;

  VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  geometry.geometry.triangles = triangles;
  geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;

  VkAccelerationStructureBuildGeometryInfoKHR build_info{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  build_info.geometryCount = 1;
  build_info.pGeometries = &geometry;

  VkAccelerationStructureBuildSizesInfoKHR sizes{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
  as.get_acceleration_structure_build_sizes(gpu.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &build_info, &triangle_count, &sizes);

  auto blas_buffer = must_buffer(gpu, sizes.accelerationStructureSize,
                                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false);
  VkAccelerationStructureCreateInfoKHR blas_ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  blas_ci.buffer = blas_buffer.buffer;
  blas_ci.size = sizes.accelerationStructureSize;
  blas_ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
  if (as.create_acceleration_structure(gpu.device, &blas_ci, nullptr, &blas) != VK_SUCCESS) {
    throw std::runtime_error("cannot create BLAS");
  }

  const std::uint64_t scratch_align = scratch_alignment(gpu);
  auto scratch = must_buffer(gpu, sizes.buildScratchSize + scratch_align,
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
  build_info.dstAccelerationStructure = blas;
  build_info.scratchData.deviceAddress = align_up(scratch.address, scratch_align);

  VkAccelerationStructureBuildRangeInfoKHR range{};
  range.primitiveCount = triangle_count;
  const VkAccelerationStructureBuildRangeInfoKHR* range_ptr = &range;

  check(gpu.submit_sync([&](VkCommandBuffer cmd) {
    as.cmd_build_acceleration_structures(cmd, 1, &build_info, &range_ptr);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &barrier, 0,
                         nullptr, 0, nullptr);
  }),
        "BLAS build");

  VkAccelerationStructureDeviceAddressInfoKHR addr_info{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
  addr_info.accelerationStructure = blas;
  const std::uint64_t blas_address =
      as.get_acceleration_structure_device_address(gpu.device, &addr_info);

  VkAccelerationStructureInstanceKHR instance{};
  identity_transform(instance.transform);
  instance.instanceCustomIndex = 0;
  instance.mask = 0xFF;
  instance.instanceShaderBindingTableRecordOffset = 0;
  instance.flags = 0;
  instance.accelerationStructureReference = blas_address;
  std::vector<VkAccelerationStructureInstanceKHR> inst_vec{instance};
  auto inst_buf = must_upload(gpu, inst_vec, as_input);

  VkAccelerationStructureGeometryInstancesDataKHR instances{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
  instances.arrayOfPointers = VK_FALSE;
  instances.data.deviceAddress = inst_buf.address;

  VkAccelerationStructureGeometryKHR tlas_geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  tlas_geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  tlas_geom.geometry.instances = instances;
  tlas_geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;

  VkAccelerationStructureBuildGeometryInfoKHR tlas_build{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  tlas_build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlas_build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  tlas_build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  tlas_build.geometryCount = 1;
  tlas_build.pGeometries = &tlas_geom;

  VkAccelerationStructureBuildSizesInfoKHR tlas_sizes{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
  const std::uint32_t inst_count = 1;
  as.get_acceleration_structure_build_sizes(gpu.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &tlas_build, &inst_count, &tlas_sizes);

  auto tlas_buffer = must_buffer(gpu, tlas_sizes.accelerationStructureSize,
                                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false);
  VkAccelerationStructureCreateInfoKHR tlas_ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  tlas_ci.buffer = tlas_buffer.buffer;
  tlas_ci.size = tlas_sizes.accelerationStructureSize;
  tlas_ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
  if (as.create_acceleration_structure(gpu.device, &tlas_ci, nullptr, &tlas) != VK_SUCCESS) {
    throw std::runtime_error("cannot create TLAS");
  }

  auto tlas_scratch = must_buffer(gpu, tlas_sizes.buildScratchSize + scratch_align,
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
  tlas_build.dstAccelerationStructure = tlas;
  tlas_build.scratchData.deviceAddress = align_up(tlas_scratch.address, scratch_align);

  VkAccelerationStructureBuildRangeInfoKHR tlas_range{};
  tlas_range.primitiveCount = 1;
  const VkAccelerationStructureBuildRangeInfoKHR* tlas_range_ptr = &tlas_range;

  check(gpu.submit_sync([&](VkCommandBuffer cmd) {
    as.cmd_build_acceleration_structures(cmd, 1, &tlas_build, &tlas_range_ptr);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0,
                         nullptr);
  }),
        "TLAS build");

  gpu.destroy_buffer(scratch);
  gpu.destroy_buffer(tlas_scratch);

  Accel out;
  out.tlas = tlas;
  out.tlas_buffer = tlas_buffer;
  out.blas = blas;
  out.blas_buffer = blas_buffer;
  out.owned = {vbuf, ibuf, inst_buf};
  return out;
}

void Accel::destroy(yiri::vk::Gpu& gpu) {
  const auto& as = gpu.as_device;
  if (tlas && as.destroy_acceleration_structure) {
    as.destroy_acceleration_structure(gpu.device, tlas, nullptr);
  }
  if (blas && as.destroy_acceleration_structure) {
    as.destroy_acceleration_structure(gpu.device, blas, nullptr);
  }
  gpu.destroy_buffer(tlas_buffer);
  gpu.destroy_buffer(blas_buffer);
  for (auto& b : owned) gpu.destroy_buffer(b);
}

}

#endif
