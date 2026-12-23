#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#endif

#include "yiri/runtime_vk.hpp"

#include "features.hpp"
#include "submit.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace yiri::vk {
namespace {

const char* kRequiredExts[] = {
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
};

bool family_can_present(VkPhysicalDevice p, uint32_t family) {
#ifdef _WIN32
  return vkGetPhysicalDeviceWin32PresentationSupportKHR(p, family) == VK_TRUE;
#else
  (void)p;
  (void)family;
  return true;
#endif
}

std::string vk_err(VkResult r, const char* what) {
  return std::string(what) + ": " + vk_result_name(r);
}

constexpr const char* kUnnamedSubmit = "unnamed submit";

bool has_ext(VkPhysicalDevice physical, const char* name) {
  uint32_t n = 0;
  if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr) != VK_SUCCESS) {
    return false;
  }
  std::vector<VkExtensionProperties> exts(n);
  if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, exts.data()) != VK_SUCCESS) {
    return false;
  }
  for (const auto& e : exts) {
    if (std::strcmp(e.extensionName, name) == 0) return true;
  }
  return false;
}

uint64_t fence_timeout_ns() {
  const char* e = std::getenv("YIRI_GPU_TIMEOUT_MS");
  uint64_t ms = 60000;
  if (e != nullptr) {
    char* end = nullptr;
    const unsigned long long v = std::strtoull(e, &end, 10);
    if (end != e) ms = v;
  }
  if (ms == 0) return UINT64_MAX;
  return ms * 1000ULL * 1000ULL;
}

std::string lower_copy(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string device_name_of(const VkPhysicalDeviceProperties& props) { return props.deviceName; }

ShaderSupport query_shader_support(VkInstance instance, VkPhysicalDevice physical, uint32_t api_version,
                                   const VkPhysicalDeviceSubgroupProperties& subgroup) {
  auto get_features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
      vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
  VkPhysicalDeviceVulkan12Features f12{};
  f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  VkPhysicalDeviceVulkan11Features f11{};
  f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  f11.pNext = &f12;
  VkPhysicalDeviceFeatures2 f{};
  f.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  f.pNext = &f11;
  if (!get_features2 || api_version < VK_API_VERSION_1_2) {
    ShaderSupport unknown;
    unknown.spirv_version = detail::shader_support(api_version, {}, {}, {}, {}).spirv_version;
    return unknown;
  }
  get_features2(physical, &f);
  return detail::shader_support(api_version, f.features, f11, f12, subgroup);
}

bool has_all_exts(VkPhysicalDevice physical, std::string& err, std::string& missing) {
  uint32_t n = 0;
  VkResult r = vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr);
  if (r != VK_SUCCESS) {
    err = vk_err(r, "cannot query device extensions");
    return false;
  }
  std::vector<VkExtensionProperties> exts(n);
  r = vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, exts.data());
  if (r != VK_SUCCESS) {
    err = vk_err(r, "cannot query device extensions");
    return false;
  }
  for (const char* need : kRequiredExts) {
    bool found = false;
    for (const auto& e : exts) {
      if (std::strcmp(e.extensionName, need) == 0) {
        found = true;
        break;
      }
    }
    if (!found) {
      missing = need;
      return false;
    }
  }
  return true;
}

void load_as(VkDevice device, AccelDevice& as) {
  as.create_acceleration_structure = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
      vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR"));
  as.destroy_acceleration_structure = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
      vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"));
  as.get_acceleration_structure_build_sizes =
      reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
          vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR"));
  as.cmd_build_acceleration_structures = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
      vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR"));
  as.get_acceleration_structure_device_address =
      reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
          vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR"));
}

}

Gpu::Gpu(Gpu&& o) noexcept { *this = std::move(o); }

Gpu& Gpu::operator=(Gpu&& o) noexcept {
  if (this == &o) return *this;
  shutdown();
  instance = o.instance;
  device = o.device;
  physical = o.physical;
  queue = o.queue;
  queue_family = o.queue_family;
  cmd_pool = o.cmd_pool;
  pipeline_cache_ = std::exchange(o.pipeline_cache_, VK_NULL_HANDLE);
  as_device = o.as_device;
  mem_props = o.mem_props;
  limits = o.limits;
  timestamp_period = o.timestamp_period;
  device_name = std::move(o.device_name);
  subgroup_size = o.subgroup_size;
  get_buffer_device_address = o.get_buffer_device_address;
  device_address_enabled = o.device_address_enabled;
  buffer_marker_enabled = o.buffer_marker_enabled;
  device_fault_enabled = o.device_fault_enabled;
  device_coherent_enabled = o.device_coherent_enabled;
  storage_image_extended_formats_enabled = o.storage_image_extended_formats_enabled;
  null_descriptor_enabled = o.null_descriptor_enabled;
  shader_support = o.shader_support;
  ownership_ = o.ownership_;
  o.instance = VK_NULL_HANDLE;
  o.device = VK_NULL_HANDLE;
  o.physical = VK_NULL_HANDLE;
  o.queue = VK_NULL_HANDLE;
  o.cmd_pool = VK_NULL_HANDLE;
  o.get_buffer_device_address = nullptr;
  o.as_device = {};
  o.ownership_ = Ownership::External;
  return *this;
}

Gpu::~Gpu() { shutdown(); }

void Gpu::shutdown() {
  if (device) {
    if (ownership_ == Ownership::Owned) {
      vkDeviceWaitIdle(device);
    }
    if (cmd_pool) {
      vkDestroyCommandPool(device, cmd_pool, nullptr);
      cmd_pool = VK_NULL_HANDLE;
    }
    if (pipeline_cache_) {
      vkDestroyPipelineCache(device, pipeline_cache_, nullptr);
      pipeline_cache_ = VK_NULL_HANDLE;
    }
    if (ownership_ == Ownership::Owned) {
      vkDestroyDevice(device, nullptr);
      if (instance) vkDestroyInstance(instance, nullptr);
    }
  }
  device = VK_NULL_HANDLE;
  instance = VK_NULL_HANDLE;
  physical = VK_NULL_HANDLE;
  queue = VK_NULL_HANDLE;
}

Result<Gpu> Gpu::wrap(VkInstance instance, VkDevice device, VkPhysicalDevice physical, VkQueue queue,
                      uint32_t queue_family, Ownership ownership) {
  uint32_t qn = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(physical, &qn, nullptr);
  std::vector<VkQueueFamilyProperties> families(qn);
  vkGetPhysicalDeviceQueueFamilyProperties(physical, &qn, families.data());
  if (queue_family >= qn) {
    if (ownership == Ownership::Owned) {
      vkDestroyDevice(device, nullptr);
      vkDestroyInstance(instance, nullptr);
    }
    return Result<Gpu>::err("queue_family " + std::to_string(queue_family) + " is out of range");
  }
  if ((families[queue_family].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0) {
    if (ownership == Ownership::Owned) {
      vkDestroyDevice(device, nullptr);
      vkDestroyInstance(instance, nullptr);
    }
    return Result<Gpu>::err("queue_family " + std::to_string(queue_family) +
                            " is not compute-capable");
  }

  VkPhysicalDeviceSubgroupProperties subgroup{};
  subgroup.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
  VkPhysicalDeviceProperties2 props2{};
  props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  props2.pNext = &subgroup;
  auto get_props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
      vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2"));
  if (!get_props2) {
    get_props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR"));
  }
  if (get_props2) {
    get_props2(physical, &props2);
  } else {
    vkGetPhysicalDeviceProperties(physical, &props2.properties);
  }
  const std::string name = device_name_of(props2.properties);

  std::string ext_err;
  std::string missing;
  if (!has_all_exts(physical, ext_err, missing)) {
    if (!ext_err.empty()) {
      if (ownership == Ownership::Owned) {
        vkDestroyDevice(device, nullptr);
        vkDestroyInstance(instance, nullptr);
      }
      return Result<Gpu>::err(ext_err);
    }
    if (ownership == Ownership::Owned) {
      vkDestroyDevice(device, nullptr);
      vkDestroyInstance(instance, nullptr);
    }
    return Result<Gpu>::err(name + " has no " + missing + ", which ray queries need");
  }

  VkCommandPoolCreateInfo pool_ci{};
  pool_ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  pool_ci.queueFamilyIndex = queue_family;
  pool_ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VkCommandPool pool = VK_NULL_HANDLE;
  VkResult r = vkCreateCommandPool(device, &pool_ci, nullptr, &pool);
  if (r != VK_SUCCESS) {
    if (ownership == Ownership::Owned) {
      vkDestroyDevice(device, nullptr);
      vkDestroyInstance(instance, nullptr);
    }
    return Result<Gpu>::err(vk_err(r, "cannot create command pool"));
  }

  Gpu gpu;
  gpu.instance = instance;
  gpu.device = device;
  gpu.physical = physical;
  gpu.queue = queue;
  gpu.queue_family = queue_family;
  gpu.cmd_pool = pool;
  gpu.ownership_ = ownership;
  VkPipelineCacheCreateInfo cache_info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  if (vkCreatePipelineCache(device, &cache_info, nullptr, &gpu.pipeline_cache_) != VK_SUCCESS)
    gpu.pipeline_cache_ = VK_NULL_HANDLE;
  gpu.device_name = name;
  gpu.timestamp_period = props2.properties.limits.timestampPeriod;
  gpu.subgroup_size = subgroup.subgroupSize;
  gpu.shader_support = query_shader_support(instance, physical, props2.properties.apiVersion, subgroup);
  vkGetPhysicalDeviceMemoryProperties(physical, &gpu.mem_props);
  gpu.limits = props2.properties.limits;
  load_as(device, gpu.as_device);
  gpu.get_buffer_device_address = reinterpret_cast<PFN_vkGetBufferDeviceAddress>(
      vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddress"));
  if (!gpu.get_buffer_device_address) {
    gpu.get_buffer_device_address = reinterpret_cast<PFN_vkGetBufferDeviceAddress>(
        vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR"));
  }
  return Result<Gpu>::ok(std::move(gpu));
}

Result<Gpu> Gpu::from_external(const ExternalDevice& ext) {
  if (ext.instance == VK_NULL_HANDLE) return Result<Gpu>::err("from_external: instance is null");
  if (ext.physical == VK_NULL_HANDLE) return Result<Gpu>::err("from_external: physical device is null");
  if (ext.device == VK_NULL_HANDLE) return Result<Gpu>::err("from_external: device is null");
  if (ext.queue == VK_NULL_HANDLE) return Result<Gpu>::err("from_external: queue is null");
  auto g = wrap(ext.instance, ext.device, ext.physical, ext.queue, ext.queue_family,
                Ownership::External);
  if (g.ok()) {
    g.value.device_address_enabled = ext.buffer_device_address;
    g.value.buffer_marker_enabled = ext.buffer_marker;
    g.value.device_fault_enabled = ext.device_fault;
    g.value.storage_image_extended_formats_enabled = ext.storage_image_extended_formats;
    g.value.null_descriptor_enabled = ext.null_descriptor;
  }
  return g;
}

Result<Gpu> Gpu::create(const char* prefer, bool present) {
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "yiri";
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ici.pApplicationInfo = &app;
  std::vector<const char*> iexts;
  if (present) {
    iexts.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef _WIN32
    iexts.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#endif
    ici.enabledExtensionCount = static_cast<uint32_t>(iexts.size());
    ici.ppEnabledExtensionNames = iexts.data();
  }
  VkInstance instance = VK_NULL_HANDLE;
  VkResult r = vkCreateInstance(&ici, nullptr, &instance);
  if (r == VK_ERROR_INCOMPATIBLE_DRIVER) {
    return Result<Gpu>::err("no Vulkan driver was found (VK_ERROR_INCOMPATIBLE_DRIVER); install the driver of the graphics card");
  }
  if (r != VK_SUCCESS) return Result<Gpu>::err(vk_err(r, "vkCreateInstance failed"));

  uint32_t pdn = 0;
  r = vkEnumeratePhysicalDevices(instance, &pdn, nullptr);
  if (r != VK_SUCCESS) {
    vkDestroyInstance(instance, nullptr);
    return Result<Gpu>::err(vk_err(r, "cannot enumerate devices"));
  }
  std::vector<VkPhysicalDevice> physicals(pdn);
  r = vkEnumeratePhysicalDevices(instance, &pdn, physicals.data());
  if (r != VK_SUCCESS) {
    vkDestroyInstance(instance, nullptr);
    return Result<Gpu>::err(vk_err(r, "cannot enumerate devices"));
  }

  struct Cand {
    VkPhysicalDevice p;
    int score;
    VkPhysicalDeviceProperties props;
  };
  std::vector<Cand> candidates;
  for (VkPhysicalDevice p : physicals) {
    std::string ext_err;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(p, &props);
    const std::string name = device_name_of(props);
    std::string missing;
    if (!has_all_exts(p, ext_err, missing)) {
      if (!ext_err.empty()) {
        vkDestroyInstance(instance, nullptr);
        return Result<Gpu>::err(ext_err);
      }
      std::fprintf(stderr, "  (skipping %s: no %s)\n", name.c_str(), missing.c_str());
      continue;
    }
    if (props.apiVersion < VK_API_VERSION_1_3) {
      std::fprintf(stderr, "  (skipping %s: its driver has Vulkan %u.%u, and yiri's shaders need 1.3)\n", name.c_str(),
                   VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion));
      continue;
    }
    int score = 0;
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 2;
    else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 1;
    std::fprintf(stderr, "  device: %s\n", name.c_str());
    candidates.push_back({p, score, props});
  }

  Cand chosen{};
  bool have = false;
  if (prefer && prefer[0]) {
    const std::string needle = lower_copy(prefer);
    for (auto& c : candidates) {
      if (lower_copy(device_name_of(c.props)).find(needle) != std::string::npos) {
        chosen = c;
        have = true;
        break;
      }
    }
    if (!have) {
      vkDestroyInstance(instance, nullptr);
      return Result<Gpu>::err(std::string("no device with Vulkan 1.3 and VK_KHR_ray_query has `") + prefer +
                              "` in its name");
    }
  } else {
    for (auto& c : candidates) {
      if (!have || c.score > chosen.score) {
        chosen = c;
        have = true;
      }
    }
    if (!have) {
      vkDestroyInstance(instance, nullptr);
      return Result<Gpu>::err("no device with Vulkan 1.3 and VK_KHR_ray_query was found; update the driver of the "
                              "graphics card, or use a card that can trace rays");
    }
  }

  uint32_t qn = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(chosen.p, &qn, nullptr);
  std::vector<VkQueueFamilyProperties> qf(qn);
  vkGetPhysicalDeviceQueueFamilyProperties(chosen.p, &qn, qf.data());
  uint32_t queue_family = 0;
  bool found_q = false;
  for (uint32_t i = 0; i < qn; ++i) {
    if ((qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0) continue;
    if (present && !family_can_present(chosen.p, i)) continue;
    queue_family = i;
    found_q = true;
    break;
  }
  if (!found_q) {
    vkDestroyInstance(instance, nullptr);
    return Result<Gpu>::err(present ? "no queue family with both compute and present"
                                    : "no compute queue family");
  }

  float prio = 1.0f;
  VkDeviceQueueCreateInfo qci{};
  qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  qci.queueFamilyIndex = queue_family;
  qci.queueCount = 1;
  qci.pQueuePriorities = &prio;

  VkPhysicalDeviceVulkan12Features f12{};
  f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  f12.bufferDeviceAddress = VK_TRUE;
  f12.hostQueryReset = VK_TRUE;
  VkPhysicalDeviceVulkan13Features f13{};
  f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
  f13.synchronization2 = VK_TRUE;
  VkPhysicalDeviceAccelerationStructureFeaturesKHR f_as{};
  f_as.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
  f_as.accelerationStructure = VK_TRUE;
  VkPhysicalDeviceRayQueryFeaturesKHR f_rq{};
  f_rq.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
  f_rq.rayQuery = VK_TRUE;
  f12.pNext = &f13;
  f13.pNext = &f_as;
  f_as.pNext = &f_rq;

  std::vector<const char*> exts(std::begin(kRequiredExts), std::end(kRequiredExts));
  const bool want_marker = has_ext(chosen.p, VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
  const bool want_fault = has_ext(chosen.p, VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
  const bool want_coherent = has_ext(chosen.p, VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
  if (want_marker) exts.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
  if (want_fault) exts.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
  if (want_coherent) exts.push_back(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
  if (present) exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);

  VkPhysicalDeviceFaultFeaturesEXT f_fault{};
  f_fault.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
  f_fault.deviceFault = VK_TRUE;
  VkPhysicalDeviceCoherentMemoryFeaturesAMD f_coherent{};
  f_coherent.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COHERENT_MEMORY_FEATURES_AMD;
  f_coherent.deviceCoherentMemory = VK_TRUE;
  if (want_fault) {
    f_rq.pNext = &f_fault;
    if (want_coherent) f_fault.pNext = &f_coherent;
  } else if (want_coherent) {
    f_rq.pNext = &f_coherent;
  }

#ifdef VK_KHR_compute_shader_derivatives
  VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR f_derivatives{};
  f_derivatives.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR;
  if (has_ext(chosen.p, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) {
    VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    supported.pNext = &f_derivatives;
    vkGetPhysicalDeviceFeatures2(chosen.p, &supported);
    if (f_derivatives.computeDerivativeGroupQuads || f_derivatives.computeDerivativeGroupLinear) {
      exts.push_back(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
      f_derivatives.pNext = f_rq.pNext;
      f_rq.pNext = &f_derivatives;
    }
  }
#endif

  VkPhysicalDeviceRobustness2FeaturesEXT f_null{};
  f_null.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT;
  bool want_null = false;
  if (has_ext(chosen.p, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME)) {
    VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    supported.pNext = &f_null;
    vkGetPhysicalDeviceFeatures2(chosen.p, &supported);
    want_null = f_null.nullDescriptor != VK_FALSE;
  }
  if (want_null) {
    exts.push_back(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
    f_null.robustBufferAccess2 = VK_FALSE;
    f_null.robustImageAccess2 = VK_FALSE;
    f_null.pNext = f_rq.pNext;
    f_rq.pNext = &f_null;
  }

  VkPhysicalDeviceVulkan12Features has12{};
  has12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  VkPhysicalDeviceVulkan11Features has11{};
  has11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  has11.pNext = &has12;
  VkPhysicalDeviceFeatures2 has{};
  has.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  has.pNext = &has11;
  vkGetPhysicalDeviceFeatures2(chosen.p, &has);
  VkPhysicalDeviceFeatures enabled_core{};
  VkPhysicalDeviceVulkan11Features f11{};
  f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  detail::enable_offered(has.features, has11, has12, enabled_core, f11, f12);
  f11.pNext = &f12;

  VkDeviceCreateInfo dci{};
  dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  dci.pNext = &f11;
  dci.pEnabledFeatures = &enabled_core;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
  dci.ppEnabledExtensionNames = exts.data();

  VkDevice device = VK_NULL_HANDLE;
  r = vkCreateDevice(chosen.p, &dci, nullptr, &device);
  if (r != VK_SUCCESS) {
    vkDestroyInstance(instance, nullptr);
    return Result<Gpu>::err(vk_err(r, "vkCreateDevice failed"));
  }
  VkQueue queue = VK_NULL_HANDLE;
  vkGetDeviceQueue(device, queue_family, 0, &queue);
  auto made = wrap(instance, device, chosen.p, queue, queue_family, Ownership::Owned);
  if (made.ok()) {
    made.value.buffer_marker_enabled = want_marker;
    made.value.device_fault_enabled = want_fault;
    made.value.device_coherent_enabled = want_coherent;
    made.value.storage_image_extended_formats_enabled = enabled_core.shaderStorageImageExtendedFormats != VK_FALSE;
    made.value.null_descriptor_enabled = want_null;
  }
  return made;
}

uint32_t Gpu::find_memory_type(uint32_t bits, VkMemoryPropertyFlags flags, std::string& err) const {
  for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
    const bool suitable = (bits & (1u << i)) != 0;
    const bool has = (mem_props.memoryTypes[i].propertyFlags & flags) == flags;
    if (suitable && has) return i;
  }
  err = "no memory type for requested flags";
  return 0;
}

Result<Buffer> Gpu::create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible) const {
  const uint64_t bytes = size == 0 ? 4 : size;
  if (device_address_enabled) usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  VkBufferCreateInfo bci{};
  bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bci.size = bytes;
  bci.usage = usage;
  bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkBuffer buffer = VK_NULL_HANDLE;
  VkResult r = vkCreateBuffer(device, &bci, nullptr, &buffer);
  if (r != VK_SUCCESS) return Result<Buffer>::err(vk_err(r, "vkCreateBuffer failed"));

  VkMemoryRequirements req{};
  vkGetBufferMemoryRequirements(device, buffer, &req);
  const VkMemoryPropertyFlags props =
      host_visible ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                   : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  std::string mem_err;
  const uint32_t index = find_memory_type(req.memoryTypeBits, props, mem_err);
  if (!mem_err.empty()) {
    vkDestroyBuffer(device, buffer, nullptr);
    return Result<Buffer>::err(mem_err);
  }

  VkMemoryAllocateFlagsInfo flags_info{};
  flags_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
  flags_info.flags = device_address_enabled ? VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT : 0;
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.pNext = &flags_info;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = index;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  r = vkAllocateMemory(device, &ai, nullptr, &memory);
  if (r != VK_SUCCESS) {
    vkDestroyBuffer(device, buffer, nullptr);
    return Result<Buffer>::err("cannot allocate a buffer of " + std::to_string(size) + " bytes: " + vk_result_name(r));
  }
  r = vkBindBufferMemory(device, buffer, memory, 0);
  if (r != VK_SUCCESS) {
    vkFreeMemory(device, memory, nullptr);
    vkDestroyBuffer(device, buffer, nullptr);
    return Result<Buffer>::err(vk_err(r, "vkBindBufferMemory failed"));
  }

  uint64_t address = 0;
  if (device_address_enabled && get_buffer_device_address) {
    VkBufferDeviceAddressInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    dai.buffer = buffer;
    address = get_buffer_device_address(device, &dai);
  }

  Buffer out;
  out.buffer = buffer;
  out.memory = memory;
  out.size = size;
  out.address = address;
  return Result<Buffer>::ok(std::move(out));
}

Result<Buffer> Gpu::upload_bytes(const void* data, size_t bytes, VkBufferUsageFlags usage) const {
  auto buf = create_buffer(bytes, usage, true);
  if (!buf.ok() || bytes == 0) return buf;
  void* ptr = nullptr;
  VkResult r = vkMapMemory(device, buf.value.memory, 0, buf.value.size, 0, &ptr);
  if (r != VK_SUCCESS) {
    destroy_buffer(buf.value);
    return Result<Buffer>::err(vk_err(r, "vkMapMemory failed"));
  }
  if (data && bytes) std::memcpy(ptr, data, bytes);
  vkUnmapMemory(device, buf.value.memory);
  return buf;
}

Result<std::vector<std::byte>> Gpu::read_back_bytes(const Buffer& buf, size_t bytes) const {
  if (auto ok = guard_buffer_read(buf, bytes); !ok.ok()) {
    return Result<std::vector<std::byte>>::err(std::move(ok.error));
  }
  if (bytes == 0) return Result<std::vector<std::byte>>::ok({});
  void* ptr = nullptr;
  VkResult r = vkMapMemory(device, buf.memory, 0, buf.size, 0, &ptr);
  if (r != VK_SUCCESS) return Result<std::vector<std::byte>>::err(vk_err(r, "vkMapMemory failed"));
  std::vector<std::byte> out(bytes);
  if (bytes) std::memcpy(out.data(), ptr, bytes);
  vkUnmapMemory(device, buf.memory);
  return Result<std::vector<std::byte>>::ok(std::move(out));
}

Result<Buffer> Gpu::upload_staged_bytes(const void* data, size_t bytes,
                                        VkBufferUsageFlags usage) const {
  auto dst = create_buffer(bytes, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
  if (!dst.ok() || bytes == 0) return dst;
  auto staging = upload_bytes(data, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  if (!staging.ok()) {
    destroy_buffer(dst.value);
    return Result<Buffer>::err(std::move(staging.error));
  }
  bool pending = false;
  auto st = detail::submit_sync(*this, kUnnamedSubmit, [&](VkCommandBuffer cmd) {
    VkBufferCopy copy{};
    copy.size = bytes;
    vkCmdCopyBuffer(cmd, staging.value.buffer, dst.value.buffer, 1, &copy);
  }, pending);
  if (pending) return Result<Buffer>::err(std::move(st.error));
  destroy_buffer(staging.value);
  if (!st.ok()) {
    destroy_buffer(dst.value);
    return Result<Buffer>::err(std::move(st.error));
  }
  return dst;
}

Result<std::vector<std::byte>> Gpu::read_back_staged_bytes(const Buffer& buf, size_t bytes) const {
  if (auto ok = guard_buffer_read(buf, bytes); !ok.ok()) {
    return Result<std::vector<std::byte>>::err(std::move(ok.error));
  }
  if (bytes == 0) return Result<std::vector<std::byte>>::ok({});
  auto staging = create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
  if (!staging.ok()) return Result<std::vector<std::byte>>::err(std::move(staging.error));
  bool pending = false;
  auto st = detail::submit_sync(*this, kUnnamedSubmit, [&](VkCommandBuffer cmd) {
    VkBufferCopy copy{};
    copy.size = bytes;
    vkCmdCopyBuffer(cmd, buf.buffer, staging.value.buffer, 1, &copy);
  }, pending);
  if (!st.ok()) {
    if (!pending) destroy_buffer(staging.value);
    return Result<std::vector<std::byte>>::err(std::move(st.error));
  }
  auto out = read_back_bytes(staging.value, bytes);
  destroy_buffer(staging.value);
  return out;
}

Status Gpu::write_u32(const Buffer& buf, size_t index, uint32_t value) const {
  if (auto ok = guard_buffer_write_u32(buf, index); !ok.ok()) return ok;
  void* ptr = nullptr;
  VkResult r = vkMapMemory(device, buf.memory, 0, buf.size, 0, &ptr);
  if (r != VK_SUCCESS) return Status::fail(vk_err(r, "vkMapMemory failed"));
  static_cast<uint32_t*>(ptr)[index] = value;
  vkUnmapMemory(device, buf.memory);
  return Status::success();
}

void Gpu::destroy_buffer(const Buffer& buf) const {
  if (buf.buffer) vkDestroyBuffer(device, buf.buffer, nullptr);
  if (buf.memory) vkFreeMemory(device, buf.memory, nullptr);
}

Status Gpu::submit_sync(const std::function<void(VkCommandBuffer)>& record) const {
  return submit_sync(kUnnamedSubmit, record);
}

Status Gpu::submit_sync(const char* label,
                        const std::function<void(VkCommandBuffer)>& record) const {
  bool pending = false;
  return detail::submit_sync(*this, label, record, pending);
}

std::string detail::trace_hint(const Gpu& gpu) {
  if (!Breadcrumbs::wanted()) return "\n  set YIRI_GPU_TRACE=1 to record how far the work got";
  if (!gpu.buffer_marker_enabled) {
    return "\n  YIRI_GPU_TRACE=1 is set, but there is no record of how far the work got: "
           "VK_AMD_buffer_marker is not enabled on this device";
  }
  return {};
}

Status detail::submit_sync(const Gpu& gpu, const char* label,
                           const std::function<void(VkCommandBuffer)>& record, bool& pending) {
  pending = false;
  const VkDevice device = gpu.device;
  const VkCommandPool cmd_pool = gpu.cmd_pool;
  VkCommandBufferAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  ai.commandPool = cmd_pool;
  ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ai.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkResult r = vkAllocateCommandBuffers(device, &ai, &cmd);
  if (r != VK_SUCCESS) return Status::fail(vk_err(r, "cannot allocate command buffer"));

  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  r = vkBeginCommandBuffer(cmd, &bi);
  if (r != VK_SUCCESS) {
    vkFreeCommandBuffers(device, cmd_pool, 1, &cmd);
    return Status::fail(vk_err(r, "vkBeginCommandBuffer failed"));
  }
  record(cmd);
  r = vkEndCommandBuffer(cmd);
  if (r != VK_SUCCESS) {
    vkFreeCommandBuffers(device, cmd_pool, 1, &cmd);
    return Status::fail(vk_err(r, "vkEndCommandBuffer failed"));
  }

  VkFence fence = VK_NULL_HANDLE;
  VkFenceCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  r = vkCreateFence(device, &fi, nullptr, &fence);
  if (r != VK_SUCCESS) {
    vkFreeCommandBuffers(device, cmd_pool, 1, &cmd);
    return Status::fail(vk_err(r, "cannot create fence"));
  }
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  r = vkQueueSubmit(gpu.queue, 1, &si, fence);
  if (r != VK_SUCCESS) {
    vkDestroyFence(device, fence, nullptr);
    vkFreeCommandBuffers(device, cmd_pool, 1, &cmd);
    return Status::fail(std::string("submitting '") + label + "' failed: " + vk_result_name(r) +
                        (r == VK_ERROR_DEVICE_LOST ? "\n" + device_fault_report(gpu, true)
                                                   : std::string()));
  }
  r = vkWaitForFences(device, 1, &fence, VK_TRUE, fence_timeout_ns());
  if (r == VK_TIMEOUT) {
    pending = true;
    return Status::fail(std::string("submit '") + label + "' did not finish in time (" +
                        vk_result_name(r) + "). The device is still busy or hung.\n" +
                        "  set YIRI_GPU_TIMEOUT_MS to wait longer, or 0 to wait forever" +
                        trace_hint(gpu));
  }
  vkDestroyFence(device, fence, nullptr);
  vkFreeCommandBuffers(device, cmd_pool, 1, &cmd);
  if (r == VK_ERROR_DEVICE_LOST) {
    return Status::fail(std::string("the device was lost during '") + label + "'" +
                        trace_hint(gpu) + "\n" + device_fault_report(gpu, true));
  }
  if (r != VK_SUCCESS) {
    return Status::fail(std::string("waiting for '") + label + "' failed: " + vk_result_name(r));
  }
  return Status::success();
}

namespace {
Status guard_image_format(const Gpu& gpu, const VkImageCreateInfo& ici) {
  VkImageFormatProperties props{};
  if (vkGetPhysicalDeviceImageFormatProperties(gpu.physical, ici.format, ici.imageType, ici.tiling, ici.usage,
                                               ici.flags, &props) != VK_ERROR_FORMAT_NOT_SUPPORTED) {
    return Status::success();
  }
  const std::string dims = ici.imageType == VK_IMAGE_TYPE_3D ? "3d" : "2d";
  const bool storage = (ici.usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0;
  const bool sampled = (ici.usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0;
  std::string use = storage ? "`rwtexture" + dims + "`" : "`texture" + dims + "`";
  if (storage && sampled) use += " and `texture" + dims + "`";
  return Status::fail(gpu.device_name + " has no images of the format " + detail::format_name(ici.format) +
                      " for " + use + "; use another format");
}

}

Result<Image> Gpu::create_storage_image(uint32_t width, uint32_t height, VkFormat format) const {
  return create_image(width, height, format, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                      VK_IMAGE_LAYOUT_GENERAL);
}

Result<Image> Gpu::create_sampled_image(uint32_t width, uint32_t height, VkFormat format) const {
  return create_image(width, height, format, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

Result<Image> Gpu::create_rw_image(uint32_t width, uint32_t height, VkFormat format) const {
  return create_image(width, height, format,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_LAYOUT_GENERAL);
}

Result<Image> Gpu::create_image(uint32_t width, uint32_t height, VkFormat format,
                                VkImageUsageFlags usage, VkImageLayout final_layout) const {
  if (auto ok = guard_image_create(*this, width, height); !ok.ok()) {
    return Result<Image>::err(std::move(ok.error));
  }
  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.format = format;
  ici.extent = {width, height, 1};
  ici.mipLevels = 1;
  ici.arrayLayers = 1;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.usage = usage;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (auto ok = guard_image_format(*this, ici); !ok.ok()) return Result<Image>::err(std::move(ok.error));
  VkImage image = VK_NULL_HANDLE;
  VkResult r = vkCreateImage(device, &ici, nullptr, &image);
  if (r != VK_SUCCESS) return Result<Image>::err(vk_err(r, "vkCreateImage failed"));

  VkMemoryRequirements req{};
  vkGetImageMemoryRequirements(device, image, &req);
  std::string mem_err;
  const uint32_t index = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mem_err);
  if (!mem_err.empty()) {
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(mem_err);
  }
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = index;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  r = vkAllocateMemory(device, &ai, nullptr, &memory);
  if (r != VK_SUCCESS) {
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(vk_err(r, "vkAllocateMemory (image) failed"));
  }
  r = vkBindImageMemory(device, image, memory, 0);
  if (r != VK_SUCCESS) {
    vkFreeMemory(device, memory, nullptr);
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(vk_err(r, "vkBindImageMemory failed"));
  }

  VkImageViewCreateInfo vci{};
  vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vci.image = image;
  vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vci.format = format;
  vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  vci.subresourceRange.levelCount = 1;
  vci.subresourceRange.layerCount = 1;
  VkImageView view = VK_NULL_HANDLE;
  r = vkCreateImageView(device, &vci, nullptr, &view);
  if (r != VK_SUCCESS) {
    vkFreeMemory(device, memory, nullptr);
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(vk_err(r, "vkCreateImageView failed"));
  }

  bool pending = false;
  auto st = detail::submit_sync(*this, kUnnamedSubmit, [&](VkCommandBuffer cmd) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = final_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
  }, pending);
  if (!st.ok()) {
    if (!pending) {
      vkDestroyImageView(device, view, nullptr);
      vkDestroyImage(device, image, nullptr);
      vkFreeMemory(device, memory, nullptr);
    }
    return Result<Image>::err(std::move(st.error));
  }

  Image out;
  out.image = image;
  out.view = view;
  out.memory = memory;
  out.width = width;
  out.height = height;
  out.format = format;
  out.layout = final_layout;
  return Result<Image>::ok(std::move(out));
}

Result<Sampler> Gpu::create_sampler() const { return create_sampler(VK_FILTER_LINEAR); }

Result<Sampler> Gpu::create_sampler(VkFilter filter) const {
  VkSamplerCreateInfo sci{};
  sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sci.magFilter = filter;
  sci.minFilter = filter;
  sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.maxLod = 0.0f;
  VkSampler sampler = VK_NULL_HANDLE;
  VkResult r = vkCreateSampler(device, &sci, nullptr, &sampler);
  if (r != VK_SUCCESS) return Result<Sampler>::err(vk_err(r, "vkCreateSampler failed"));
  Sampler out;
  out.sampler = sampler;
  return Result<Sampler>::ok(out);
}

Result<std::vector<std::array<float, 4>>> Gpu::read_buffer_float4(const Buffer& src,
                                                                 size_t count) const {
  using R = Result<std::vector<std::array<float, 4>>>;
  const size_t bytes = count * 16;
  if (bytes == 0) return R::ok({});
  if (src.size < bytes) return R::err("read_buffer_float4: buffer is smaller than the read");
  auto staging = create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
  if (!staging.ok()) return R::err(std::move(staging.error));
  bool pending = false;
  auto st = detail::submit_sync(*this, kUnnamedSubmit, [&](VkCommandBuffer cmd) {
    VkBufferCopy region{};
    region.size = bytes;
    vkCmdCopyBuffer(cmd, src.buffer, staging.value.buffer, 1, &region);
  }, pending);
  if (!st.ok()) {
    if (!pending) destroy_buffer(staging.value);
    return R::err(std::move(st.error));
  }
  auto raw = read_back_bytes(staging.value, bytes);
  destroy_buffer(staging.value);
  if (!raw.ok()) return R::err(std::move(raw.error));
  std::vector<std::array<float, 4>> out(count);
  std::memcpy(out.data(), raw.value.data(), bytes);
  return R::ok(std::move(out));
}

Result<std::vector<std::array<float, 4>>> Gpu::read_image_float4(const Image& image, uint32_t width,
                                                                uint32_t height) const {
  if (auto ok = guard_image_read(image, width, height); !ok.ok()) {
    return Result<std::vector<std::array<float, 4>>>::err(std::move(ok.error));
  }
  const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
  const size_t bytes = count * 16;
  auto staging = create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
  if (!staging.ok()) return Result<std::vector<std::array<float, 4>>>::err(std::move(staging.error));
  bool pending = false;
  auto st = detail::submit_sync(*this, kUnnamedSubmit, [&](VkCommandBuffer cmd) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = image.layout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyImageToBuffer(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging.value.buffer, 1, &region);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = image.layout;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
  }, pending);
  if (!st.ok()) {
    if (!pending) destroy_buffer(staging.value);
    return Result<std::vector<std::array<float, 4>>>::err(std::move(st.error));
  }
  auto raw = read_back_bytes(staging.value, bytes);
  destroy_buffer(staging.value);
  if (!raw.ok()) return Result<std::vector<std::array<float, 4>>>::err(std::move(raw.error));
  std::vector<std::array<float, 4>> out(count);
  if (count) std::memcpy(out.data(), raw.value.data(), bytes);
  return Result<std::vector<std::array<float, 4>>>::ok(std::move(out));
}

void Gpu::destroy_image(const Image& img) const {
  if (img.view) vkDestroyImageView(device, img.view, nullptr);
  if (img.image) vkDestroyImage(device, img.image, nullptr);
  if (img.memory) vkFreeMemory(device, img.memory, nullptr);
}

void Gpu::destroy_sampler(const Sampler& s) const {
  if (s.sampler) vkDestroySampler(device, s.sampler, nullptr);
}

Result<Image> Gpu::create_storage_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                           VkFormat format) const {
  return create_image_3d(width, height, depth, format,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         VK_IMAGE_LAYOUT_GENERAL);
}

Result<Image> Gpu::create_sampled_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                           VkFormat format) const {
  return create_image_3d(width, height, depth, format,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

Result<Image> Gpu::create_rw_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                      VkFormat format) const {
  return create_image_3d(width, height, depth, format,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_LAYOUT_GENERAL);
}

Result<Image> Gpu::create_image_3d(uint32_t width, uint32_t height, uint32_t depth,
                                   VkFormat format, VkImageUsageFlags usage,
                                   VkImageLayout final_layout) const {
  if (auto ok = guard_image_create_3d(*this, width, height, depth); !ok.ok()) {
    return Result<Image>::err(std::move(ok.error));
  }
  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_3D;
  ici.format = format;
  ici.extent = {width, height, depth};
  ici.mipLevels = 1;
  ici.arrayLayers = 1;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.usage = usage;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (auto ok = guard_image_format(*this, ici); !ok.ok()) return Result<Image>::err(std::move(ok.error));
  VkImage image = VK_NULL_HANDLE;
  VkResult r = vkCreateImage(device, &ici, nullptr, &image);
  if (r != VK_SUCCESS) return Result<Image>::err(vk_err(r, "vkCreateImage (3D) failed"));

  VkMemoryRequirements req{};
  vkGetImageMemoryRequirements(device, image, &req);
  std::string mem_err;
  const uint32_t index = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mem_err);
  if (!mem_err.empty()) {
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(mem_err);
  }
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = index;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  r = vkAllocateMemory(device, &ai, nullptr, &memory);
  if (r != VK_SUCCESS) {
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(vk_err(r, "vkAllocateMemory (3D image) failed"));
  }
  r = vkBindImageMemory(device, image, memory, 0);
  if (r != VK_SUCCESS) {
    vkFreeMemory(device, memory, nullptr);
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(vk_err(r, "vkBindImageMemory (3D) failed"));
  }

  VkImageViewCreateInfo vci{};
  vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vci.image = image;
  vci.viewType = VK_IMAGE_VIEW_TYPE_3D;
  vci.format = format;
  vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  vci.subresourceRange.levelCount = 1;
  vci.subresourceRange.layerCount = 1;
  VkImageView view = VK_NULL_HANDLE;
  r = vkCreateImageView(device, &vci, nullptr, &view);
  if (r != VK_SUCCESS) {
    vkFreeMemory(device, memory, nullptr);
    vkDestroyImage(device, image, nullptr);
    return Result<Image>::err(vk_err(r, "vkCreateImageView (3D) failed"));
  }

  bool pending = false;
  auto st = detail::submit_sync(*this, "create_image_3d", [&](VkCommandBuffer cmd) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = final_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
  }, pending);
  if (!st.ok()) {
    if (!pending) {
      vkDestroyImageView(device, view, nullptr);
      vkDestroyImage(device, image, nullptr);
      vkFreeMemory(device, memory, nullptr);
    }
    return Result<Image>::err(std::move(st.error));
  }

  Image out;
  out.image = image;
  out.view = view;
  out.memory = memory;
  out.width = width;
  out.height = height;
  out.format = format;
  out.layout = final_layout;
  out.depth = depth;
  out.view_type = VK_IMAGE_VIEW_TYPE_3D;
  return Result<Image>::ok(std::move(out));
}

}
