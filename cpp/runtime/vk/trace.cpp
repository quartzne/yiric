#include "yiri/runtime_vk.hpp"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace yiri::vk {

std::string vk_result_name(VkResult r) {
  switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_EVENT_SET: return "VK_EVENT_SET";
    case VK_EVENT_RESET: return "VK_EVENT_RESET";
    case VK_INCOMPLETE: return "VK_INCOMPLETE";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
    case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
    case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
    case VK_ERROR_FRAGMENTATION: return "VK_ERROR_FRAGMENTATION";
    case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS:
      return "VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_VALIDATION_FAILED_EXT: return "VK_ERROR_VALIDATION_FAILED_EXT";
    default: break;
  }
  return "VkResult " + std::to_string(static_cast<int>(r));
}

std::string device_fault_report(const Gpu& gpu, bool device_is_lost) {
  if (!device_is_lost) {
    return "  (the device is not in the lost state, so the driver was not asked)";
  }
  if (!gpu.device_fault_enabled) {
    return "  (VK_EXT_device_fault is not enabled on this device, so the driver "
           "was not asked)";
  }
  auto get_info = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(
      vkGetDeviceProcAddr(gpu.device, "vkGetDeviceFaultInfoEXT"));
  if (get_info == nullptr) return "  (vkGetDeviceFaultInfoEXT is missing)";

  VkDeviceFaultCountsEXT counts{};
  counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
  VkResult r = get_info(gpu.device, &counts, nullptr);
  if (r != VK_SUCCESS) {
    return "  (the driver refused to describe the fault: " + vk_result_name(r) + ")";
  }

  std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
  VkDeviceFaultInfoEXT info{};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
  info.pAddressInfos = addresses.empty() ? nullptr : addresses.data();
  info.pVendorInfos = vendors.empty() ? nullptr : vendors.data();
  counts.vendorBinarySize = 0;
  r = get_info(gpu.device, &counts, &info);
  if (r != VK_SUCCESS) {
    return "  (the driver refused to describe the fault: " + vk_result_name(r) + ")";
  }

  std::string out = "  driver says: ";
  out += info.description[0] != '\0' ? info.description : "(no description)";
  out += "\n";
  for (uint32_t i = 0; i < counts.addressInfoCount; ++i) {
    const auto& a = addresses[i];
    char buf[128];
    std::snprintf(buf, sizeof(buf), "  fault address 0x%llx (precision 0x%llx), type %d\n",
                  static_cast<unsigned long long>(a.reportedAddress),
                  static_cast<unsigned long long>(a.addressPrecision),
                  static_cast<int>(a.addressType));
    out += buf;
  }
  for (uint32_t i = 0; i < counts.vendorInfoCount; ++i) {
    const auto& v = vendors[i];
    char buf[256];
    std::snprintf(buf, sizeof(buf), "  vendor: %s (code %llu, data %llu)\n", v.description,
                  static_cast<unsigned long long>(v.vendorFaultCode),
                  static_cast<unsigned long long>(v.vendorFaultData));
    out += buf;
  }
  if (counts.addressInfoCount == 0 && counts.vendorInfoCount == 0) {
    out += "  (no addresses and no vendor detail)\n";
  }
  return out;
}

bool Breadcrumbs::wanted() {
  const char* e = std::getenv("YIRI_GPU_TRACE");
  return e != nullptr && std::strcmp(e, "1") == 0;
}

Status Breadcrumbs::begin(const Gpu& gpu, uint32_t capacity) {
  end();
  if (!wanted()) {
    why_inactive_ = "YIRI_GPU_TRACE is not 1";
    return Status::success();
  }
  if (!gpu.buffer_marker_enabled) {
    why_inactive_ = "VK_AMD_buffer_marker is not enabled on this device";
    return Status::success();
  }

  gpu_ = &gpu;
  capacity_ = capacity;
  const VkDeviceSize bytes = static_cast<VkDeviceSize>(capacity) * sizeof(uint32_t);

  VkBufferCreateInfo bci{};
  bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bci.size = bytes;
  bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult r = vkCreateBuffer(gpu.device, &bci, nullptr, &buffer_);
  if (r != VK_SUCCESS) {
    buffer_ = VK_NULL_HANDLE;
    return Status::fail(vk_result_name(r) + ": cannot create breadcrumb buffer");
  }

  VkMemoryRequirements req{};
  vkGetBufferMemoryRequirements(gpu.device, buffer_, &req);

  std::string mem_err;
  uint32_t index = 0;
  bool have = false;
  if (gpu.device_coherent_enabled) {
    index = gpu.find_memory_type(req.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                     VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD,
                                 mem_err);
    have = mem_err.empty();
    coherent_ = have;
  }
  if (!have) {
    mem_err.clear();
    index = gpu.find_memory_type(
        req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, mem_err);
    have = mem_err.empty();
  }
  if (!have) {
    vkDestroyBuffer(gpu.device, buffer_, nullptr);
    buffer_ = VK_NULL_HANDLE;
    return Status::fail("no memory for breadcrumbs: " + mem_err);
  }

  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = index;
  r = vkAllocateMemory(gpu.device, &ai, nullptr, &memory_);
  if (r != VK_SUCCESS) {
    vkDestroyBuffer(gpu.device, buffer_, nullptr);
    buffer_ = VK_NULL_HANDLE;
    memory_ = VK_NULL_HANDLE;
    return Status::fail(vk_result_name(r) + ": cannot allocate breadcrumbs");
  }
  r = vkBindBufferMemory(gpu.device, buffer_, memory_, 0);
  if (r != VK_SUCCESS) {
    end();
    return Status::fail(vk_result_name(r) + ": cannot bind breadcrumbs");
  }

  void* ptr = nullptr;
  r = vkMapMemory(gpu.device, memory_, 0, bytes, 0, &ptr);
  if (r != VK_SUCCESS) {
    end();
    return Status::fail(vk_result_name(r) + ": cannot map breadcrumbs");
  }
  host_ = static_cast<volatile uint32_t*>(ptr);
  for (uint32_t i = 0; i < capacity_; ++i) host_[i] = 0;
  labels_.clear();
  why_inactive_.clear();
  return Status::success();
}

void Breadcrumbs::write(VkCommandBuffer cmd, const std::string& label,
                        VkPipelineStageFlagBits stage) {
  if (!active()) return;
  if (labels_.size() >= capacity_) return;
  auto write_marker = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(
      vkGetDeviceProcAddr(gpu_->device, "vkCmdWriteBufferMarkerAMD"));
  if (write_marker == nullptr) return;

  const uint32_t slot = static_cast<uint32_t>(labels_.size());
  labels_.push_back(label);
  write_marker(cmd, stage, buffer_, static_cast<VkDeviceSize>(slot) * sizeof(uint32_t),
               slot + 1);
}

void Breadcrumbs::started(VkCommandBuffer cmd, const std::string& label) {
  write(cmd, "-> " + label, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
}

void Breadcrumbs::finished(VkCommandBuffer cmd, const std::string& label) {
  write(cmd, "ok " + label, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
}

std::string Breadcrumbs::trail() const {
  if (!active()) {
    return "  (no trail: " +
           (why_inactive_.empty() ? std::string("tracing was never started; set YIRI_GPU_TRACE=1")
                                  : why_inactive_) +
           ")";
  }
  if (labels_.empty()) return "  (no trail: nothing was marked)";

  std::string out;
  uint32_t reached = 0;
  for (uint32_t i = 0; i < labels_.size(); ++i) {
    const bool hit = host_[i] == i + 1;
    if (hit) ++reached;
    out += hit ? "  passed  " : "  MISSING ";
    out += labels_[i];
    out += "\n";
  }
  out += "  reached " + std::to_string(reached) + " of " + std::to_string(labels_.size()) +
         " marks";
  if (!coherent_) {
    out += " (host-coherent memory, not device-coherent: the tail of this trail "
           "may be missing writes the device never flushed)";
  }
  out += "\n";
  return out;
}

void Breadcrumbs::end() {
  if (gpu_ != nullptr) {
    if (host_ != nullptr) vkUnmapMemory(gpu_->device, memory_);
    if (buffer_ != VK_NULL_HANDLE) vkDestroyBuffer(gpu_->device, buffer_, nullptr);
    if (memory_ != VK_NULL_HANDLE) vkFreeMemory(gpu_->device, memory_, nullptr);
  }
  gpu_ = nullptr;
  host_ = nullptr;
  buffer_ = VK_NULL_HANDLE;
  memory_ = VK_NULL_HANDLE;
  capacity_ = 0;
  coherent_ = false;
  labels_.clear();
}

Breadcrumbs::~Breadcrumbs() { end(); }

}
