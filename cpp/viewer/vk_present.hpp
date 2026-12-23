#pragma once

#ifdef _WIN32

#include "yiri/bench.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace yiri::viewer {
struct Swapchain {
  VkSwapchainKHR handle = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  std::vector<VkImage> images;
};

inline void vk_check(VkResult r, const char* what) {
  if (r != VK_SUCCESS) {
    throw std::runtime_error(std::string(what) + " failed: " + std::to_string(static_cast<int>(r)));
  }
}

inline Swapchain make_swapchain(const yiri::vk::Gpu& gpu, VkSurfaceKHR surface, std::uint32_t w,
                         std::uint32_t h) {
  VkSurfaceCapabilitiesKHR caps{};
  vk_check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu.physical, surface, &caps),
           "vkGetPhysicalDeviceSurfaceCapabilities");

  std::uint32_t fn = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical, surface, &fn, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(fn);
  vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical, surface, &fn, formats.data());
  VkSurfaceFormatKHR chosen = formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM,
                                                                  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}
                                              : formats[0];
  for (const auto& f : formats) {
    if (f.format == VK_FORMAT_B8G8R8A8_UNORM) {
      chosen = f;
      break;
    }
  }

  Swapchain sc{};
  sc.format = chosen.format;
  sc.extent = caps.currentExtent.width == UINT32_MAX ? VkExtent2D{w, h} : caps.currentExtent;

  VkSwapchainCreateInfoKHR ci{};
  ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  ci.surface = surface;
  ci.minImageCount = caps.minImageCount < 2 ? 2 : caps.minImageCount;
  ci.imageFormat = chosen.format;
  ci.imageColorSpace = chosen.colorSpace;
  ci.imageExtent = sc.extent;
  ci.imageArrayLayers = 1;
  ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ci.preTransform = caps.currentTransform;
  ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  ci.clipped = VK_TRUE;
  vk_check(vkCreateSwapchainKHR(gpu.device, &ci, nullptr, &sc.handle), "vkCreateSwapchain");

  std::uint32_t n = 0;
  vkGetSwapchainImagesKHR(gpu.device, sc.handle, &n, nullptr);
  sc.images.resize(n);
  vkGetSwapchainImagesKHR(gpu.device, sc.handle, &n, sc.images.data());
  return sc;
}

inline void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
             VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
             VkPipelineStageFlags dst_stage) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

inline void present_frame(const yiri::vk::Gpu& gpu, const Swapchain& sc, const yiri::vk::Image& src,
                   VkSemaphore acquired, VkSemaphore rendered, VkFence fence) {
  std::uint32_t index = 0;
  const VkResult acq =
      vkAcquireNextImageKHR(gpu.device, sc.handle, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
  if (acq == VK_ERROR_OUT_OF_DATE_KHR) return;
  if (acq != VK_SUBOPTIMAL_KHR) vk_check(acq, "vkAcquireNextImageKHR");

  VkCommandBufferAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  ai.commandPool = gpu.cmd_pool;
  ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ai.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  vk_check(vkAllocateCommandBuffers(gpu.device, &ai, &cmd), "vkAllocateCommandBuffers");

  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vkBeginCommandBuffer(cmd, &bi);

  barrier(cmd, src.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
          VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  barrier(cmd, sc.images[index], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
          VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT);

  VkImageBlit region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.srcOffsets[1] = {static_cast<int32_t>(src.width), static_cast<int32_t>(src.height), 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstOffsets[1] = {static_cast<int32_t>(sc.extent.width),
                          static_cast<int32_t>(sc.extent.height), 1};
  vkCmdBlitImage(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc.images[index],
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);

  barrier(cmd, sc.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  barrier(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
          VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  vkEndCommandBuffer(cmd);

  const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.waitSemaphoreCount = 1;
  si.pWaitSemaphores = &acquired;
  si.pWaitDstStageMask = &wait_stage;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  si.signalSemaphoreCount = 1;
  si.pSignalSemaphores = &rendered;
  vk_check(vkQueueSubmit(gpu.queue, 1, &si, fence), "vkQueueSubmit(present)");

  VkPresentInfoKHR pi{};
  pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pi.waitSemaphoreCount = 1;
  pi.pWaitSemaphores = &rendered;
  pi.swapchainCount = 1;
  pi.pSwapchains = &sc.handle;
  pi.pImageIndices = &index;
  const VkResult presented = vkQueuePresentKHR(gpu.queue, &pi);

  vk_check(vkWaitForFences(gpu.device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
  vk_check(vkResetFences(gpu.device, 1, &fence), "vkResetFences");
  vkFreeCommandBuffers(gpu.device, gpu.cmd_pool, 1, &cmd);

  static bool warned = false;
  if (!warned && presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR &&
      presented != VK_ERROR_OUT_OF_DATE_KHR) {
    warned = true;
    std::fprintf(stderr, "yiri: warning: vkQueuePresentKHR failed: %d\n", static_cast<int>(presented));
  }
}


}

#endif
