#include "yiri/runtime_vk.hpp"

#include <string>

namespace yiri::vk {
namespace {

std::string num(uint64_t v) { return std::to_string(v); }

}

Status guard_image_read(const Image& image, uint32_t width, uint32_t height) {
  if (image.image == VK_NULL_HANDLE) return Status::fail("reading an image that does not exist");
  if (width == 0 || height == 0) {
    return Status::fail("reading a " + num(width) + "x" + num(height) + " region is empty");
  }
  if (width > image.width || height > image.height) {
    return Status::fail("refusing to read " + num(width) + "x" + num(height) +
                        " from an image that is " + num(image.width) + "x" + num(image.height) +
                        ".\n  The copy would read past the image. The validation layer reports "
                        "this but does not stop it,\n  and the driver faults -- which resets the "
                        "engine and takes down every other process\n  holding a device on this "
                        "machine.");
  }
  return Status::success();
}

Status guard_buffer_read(const Buffer& buf, uint64_t bytes) {
  if (buf.buffer == VK_NULL_HANDLE) return Status::fail("reading a buffer that does not exist");
  if (bytes > buf.size) {
    return Status::fail("refusing to read " + num(bytes) + " bytes from a buffer of " +
                        num(buf.size) + ".\n  The copy would read past the allocation.");
  }
  return Status::success();
}

Status guard_buffer_write_u32(const Buffer& buf, uint64_t index) {
  if (buf.buffer == VK_NULL_HANDLE) return Status::fail("writing to a buffer that does not exist");
  if (index >= buf.size / sizeof(uint32_t)) {
    return Status::fail("refusing to write u32 at index " + num(index) + " of a buffer holding " +
                        num(buf.size / sizeof(uint32_t)) + ".\n  The write would land past the "
                        "allocation.");
  }
  return Status::success();
}

Status guard_dispatch(const Gpu& gpu, uint32_t groups_x, uint32_t groups_y, uint32_t groups_z) {
  const uint32_t* max_count = gpu.limits.maxComputeWorkGroupCount;
  if (max_count[0] == 0) return Status::success();
  const uint32_t asked[3] = {groups_x, groups_y, groups_z};
  const char* axis[3] = {"x", "y", "z"};
  for (int i = 0; i < 3; ++i) {
    if (asked[i] > max_count[i]) {
      return Status::fail(std::string("refusing to dispatch ") + num(asked[i]) + " groups on " +
                          axis[i] + "; this device allows " + num(max_count[i]) + ".");
    }
  }
  if (groups_x == 0 || groups_y == 0 || groups_z == 0) {
    return Status::fail("refusing to dispatch " + num(groups_x) + "x" + num(groups_y) + "x" +
                        num(groups_z) + " groups; nothing would run.");
  }
  return Status::success();
}

Status guard_image_create(const Gpu& gpu, uint32_t width, uint32_t height) {
  if (width == 0 || height == 0) {
    return Status::fail("refusing a " + num(width) + "x" + num(height) + " image");
  }
  const uint32_t max_dim = gpu.limits.maxImageDimension2D;
  if (max_dim != 0 && (width > max_dim || height > max_dim)) {
    return Status::fail("refusing a " + num(width) + "x" + num(height) +
                        " image; this device allows " + num(max_dim) + " per side.");
  }
  return Status::success();
}

Status guard_image_create_3d(const Gpu& gpu, uint32_t width, uint32_t height, uint32_t depth) {
  if (width == 0 || height == 0 || depth == 0) {
    return Status::fail("refusing a " + num(width) + "x" + num(height) + "x" + num(depth) +
                        " 3D image");
  }
  const uint32_t max_dim = gpu.limits.maxImageDimension3D;
  if (max_dim != 0 && (width > max_dim || height > max_dim || depth > max_dim)) {
    return Status::fail("refusing a " + num(width) + "x" + num(height) + "x" + num(depth) +
                        " 3D image; this device allows " + num(max_dim) + " per side.");
  }
  return Status::success();
}

}
