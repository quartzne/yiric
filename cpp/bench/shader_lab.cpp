#include "shader_lab.hpp"

#include <vulkan/vulkan.h>

#include <set>

namespace yiri::lab {
namespace {

namespace fs = std::filesystem;

void vk(VkResult r, const char* what) {
  if (r != VK_SUCCESS) die(std::string(what) + ": VkResult " + std::to_string(static_cast<int>(r)));
}

struct Slot {
  std::uint32_t binding = 0;
  VkDescriptorType type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  bool operator<(const Slot& o) const { return binding < o.binding; }
};

struct Module {
  std::vector<std::uint32_t> words;
  std::string entry;
  std::array<std::uint32_t, 3> local{1, 1, 1};
  std::vector<Slot> slots;
  bool push = false;
};

Module load_module(const fs::path& path, const std::string& want_entry) {
  std::ifstream in(path, std::ios::binary);
  if (!in) die("cannot read " + path.string());
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (bytes.size() < 20 || bytes.size() % 4 != 0) die(path.string() + " is not SPIR-V");
  Module m;
  m.words.resize(bytes.size() / 4);
  std::memcpy(m.words.data(), bytes.data(), bytes.size());
  if (m.words[0] != 0x07230203u) die(path.string() + " is not SPIR-V");

  struct Type { std::uint32_t op = 0, a = 0, sampled = 0; };
  std::map<std::uint32_t, Type> types;
  std::map<std::uint32_t, std::uint32_t> binding;
  std::set<std::uint32_t> buffer_block;
  std::vector<std::array<std::uint32_t, 3>> vars;
  std::map<std::uint32_t, std::string> entries;
  std::map<std::uint32_t, std::array<std::uint32_t, 3>> locals;
  std::map<std::uint32_t, std::uint32_t> constants;
  for (std::size_t i = 5; i < m.words.size();) {
    const std::uint32_t op = m.words[i] & 0xFFFFu, n = m.words[i] >> 16;
    if (n == 0 || i + n > m.words.size()) die(path.string() + ": broken instruction");
    const std::uint32_t* w = &m.words[i];
    switch (op) {
      case 15:
        if (w[1] == 5) entries[w[2]] = reinterpret_cast<const char*>(w + 3);
        break;
      case 16:
        if (w[2] == 17) locals[w[1]] = {w[3], w[4], w[5]};
        break;
      case 331:
        if (w[2] == 38) locals[w[1]] = {constants[w[3]], constants[w[4]], constants[w[5]]};
        break;
      case 25: types[w[1]] = {op, w[2], w[7]}; break;
      case 26: case 27: case 30: case 5341: types[w[1]] = {op, 0, 0}; break;
      case 28: case 29: types[w[1]] = {op, w[2], 0}; break;
      case 32: types[w[1]] = {op, w[3], 0}; break;
      case 43: if (n == 4) constants[w[2]] = w[3]; break;
      case 59: vars.push_back({w[1], w[2], w[3]}); break;
      case 71:
        if (w[2] == 33) binding[w[1]] = w[3];
        if (w[2] == 3) buffer_block.insert(w[1]);
        break;
      default: break;
    }
    i += n;
  }
  if (entries.empty()) die(path.string() + " has no compute entry point");
  std::uint32_t fn = entries.begin()->first;
  if (!want_entry.empty()) {
    fn = 0;
    for (const auto& [id, name] : entries) if (name == want_entry) fn = id;
    if (fn == 0) die(path.string() + " has no entry `" + want_entry + "`");
  }
  m.entry = entries[fn];
  if (locals.count(fn)) m.local = locals[fn];
  for (const auto& v : vars) {
    if (v[2] == 9) m.push = true;
    if (!binding.count(v[1])) continue;
    const Type pointee = types[types[v[0]].a];
    Slot s;
    s.binding = binding[v[1]];
    if (pointee.op == 5341) s.type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    else if (pointee.op == 26) s.type = VK_DESCRIPTOR_TYPE_SAMPLER;
    else if (pointee.op == 25) s.type = pointee.sampled == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    else if (v[2] == 2 && !buffer_block.count(types[v[0]].a)) s.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    else s.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    m.slots.push_back(s);
  }
  std::sort(m.slots.begin(), m.slots.end());
  return m;
}

struct Device {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  VkCommandPool pool = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties props{};
  VkPhysicalDeviceMemoryProperties mem{};
  std::string driver;
  std::uint32_t family = 0;
  std::uint32_t scratch_align = 256;
  std::uint32_t min_wave = 0, max_wave = 0;
  bool amd_info = false, exec_props = false, ray = false;
  PFN_vkGetShaderInfoAMD get_shader_info = nullptr;
  PFN_vkGetPipelineExecutablePropertiesKHR exec_properties = nullptr;
  PFN_vkGetPipelineExecutableStatisticsKHR exec_statistics = nullptr;
  PFN_vkGetPipelineExecutableInternalRepresentationsKHR exec_reprs = nullptr;
  PFN_vkCreateAccelerationStructureKHR create_as = nullptr;
  PFN_vkGetAccelerationStructureBuildSizesKHR as_sizes = nullptr;
  PFN_vkCmdBuildAccelerationStructuresKHR build_as = nullptr;
  PFN_vkGetAccelerationStructureDeviceAddressKHR as_address = nullptr;
};

int g_validation_errors = 0;

VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                          const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
  if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    ++g_validation_errors;
    std::fprintf(stderr, "[validation] %s\n", data->pMessage);
  }
  return VK_FALSE;
}

Device open_device(const std::string& prefer, bool validate) {
  Device d;
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "yiri_shader_lab";
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  const char* layers[] = {"VK_LAYER_KHRONOS_validation"};
  const char* iexts[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
  if (validate) {
    ici.enabledLayerCount = 1;
    ici.ppEnabledLayerNames = layers;
    ici.enabledExtensionCount = 1;
    ici.ppEnabledExtensionNames = iexts;
  }
  vk(vkCreateInstance(&ici, nullptr, &d.instance), "vkCreateInstance");
  if (validate) {
    VkDebugUtilsMessengerCreateInfoEXT mi{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
    mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
    mi.pfnUserCallback = on_message;
    auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(d.instance, "vkCreateDebugUtilsMessengerEXT"));
    if (create) create(d.instance, &mi, nullptr, &d.messenger);
  }
  std::uint32_t n = 0;
  vk(vkEnumeratePhysicalDevices(d.instance, &n, nullptr), "vkEnumeratePhysicalDevices");
  std::vector<VkPhysicalDevice> all(n);
  vk(vkEnumeratePhysicalDevices(d.instance, &n, all.data()), "vkEnumeratePhysicalDevices");
  int best = -1;
  for (VkPhysicalDevice p : all) {
    VkPhysicalDeviceProperties pr{};
    vkGetPhysicalDeviceProperties(p, &pr);
    int score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 1 : 0;
    if (!prefer.empty()) score = std::string(pr.deviceName).find(prefer) != std::string::npos ? 3 : -1;
    if (score > best) {
      best = score;
      d.physical = p;
      d.props = pr;
    }
  }
  if (best < 0) die("no Vulkan device" + (prefer.empty() ? std::string() : " matches `" + prefer + "`"));
  vkGetPhysicalDeviceMemoryProperties(d.physical, &d.mem);

  std::set<std::string> have;
  vk(vkEnumerateDeviceExtensionProperties(d.physical, nullptr, &n, nullptr), "device extensions");
  std::vector<VkExtensionProperties> ext(n);
  vk(vkEnumerateDeviceExtensionProperties(d.physical, nullptr, &n, ext.data()), "device extensions");
  for (const auto& e : ext) have.insert(e.extensionName);
  std::vector<const char*> on;
  const auto want = [&](const char* name) {
    if (!have.count(name)) return false;
    on.push_back(name);
    return true;
  };

  VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
  VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceAccelerationStructureFeaturesKHR fas{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
  VkPhysicalDeviceRayQueryFeaturesKHR frq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
  VkPhysicalDeviceRayTracingPipelineFeaturesKHR frt{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
  VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR fex{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
  VkPhysicalDeviceShaderExpectAssumeFeaturesKHR fea{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_EXPECT_ASSUME_FEATURES_KHR};
  VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR fcd{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR};
  VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  void** tail = &f2.pNext;
  const auto chain = [&](auto& f) {
    *tail = &f;
    tail = &f.pNext;
  };
  chain(f11);
  chain(f12);
  chain(f13);
  d.ray = want(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && want(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
          want(VK_KHR_RAY_QUERY_EXTENSION_NAME);
  if (d.ray) {
    chain(fas);
    chain(frq);
    if (want(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME)) chain(frt);
  }
  d.exec_props = want(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
  if (d.exec_props) chain(fex);
  if (want(VK_KHR_SHADER_EXPECT_ASSUME_EXTENSION_NAME)) chain(fea);
  if (want(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) chain(fcd);
  d.amd_info = want(VK_AMD_SHADER_INFO_EXTENSION_NAME);
  want(VK_KHR_SHADER_NON_SEMANTIC_INFO_EXTENSION_NAME);
  vkGetPhysicalDeviceFeatures2(d.physical, &f2);
  f2.features.robustBufferAccess = VK_FALSE;
  f12.bufferDeviceAddressCaptureReplay = VK_FALSE;
  fas.accelerationStructureCaptureReplay = VK_FALSE;
  frt.rayTracingPipelineShaderGroupHandleCaptureReplay = VK_FALSE;
  frt.rayTracingPipelineShaderGroupHandleCaptureReplayMixed = VK_FALSE;

  std::uint32_t qn = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(d.physical, &qn, nullptr);
  std::vector<VkQueueFamilyProperties> qf(qn);
  vkGetPhysicalDeviceQueueFamilyProperties(d.physical, &qn, qf.data());
  bool found = false;
  for (std::uint32_t i = 0; i < qn && !found; ++i) {
    if ((qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && qf[i].timestampValidBits) {
      d.family = i;
      found = true;
    }
  }
  if (!found) die("no compute queue with timestamps");
  const float prio = 1.0f;
  VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueFamilyIndex = d.family;
  qci.queueCount = 1;
  qci.pQueuePriorities = &prio;
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.pNext = &f2;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = static_cast<std::uint32_t>(on.size());
  dci.ppEnabledExtensionNames = on.data();
  vk(vkCreateDevice(d.physical, &dci, nullptr, &d.device), "vkCreateDevice");
  vkGetDeviceQueue(d.device, d.family, 0, &d.queue);
  VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pci.queueFamilyIndex = d.family;
  vk(vkCreateCommandPool(d.device, &pci, nullptr, &d.pool), "vkCreateCommandPool");

  VkPhysicalDeviceDriverProperties drv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
  VkPhysicalDeviceSubgroupSizeControlProperties sub{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES};
  VkPhysicalDeviceAccelerationStructurePropertiesKHR asp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  p2.pNext = &drv;
  drv.pNext = &sub;
  if (d.ray) sub.pNext = &asp;
  vkGetPhysicalDeviceProperties2(d.physical, &p2);
  d.driver = std::string(drv.driverName) + " " + drv.driverInfo;
  d.min_wave = sub.minSubgroupSize;
  d.max_wave = sub.maxSubgroupSize;
  if (asp.minAccelerationStructureScratchOffsetAlignment) d.scratch_align = asp.minAccelerationStructureScratchOffsetAlignment;
  const auto get = [&](const char* name) { return vkGetDeviceProcAddr(d.device, name); };
  d.get_shader_info = reinterpret_cast<PFN_vkGetShaderInfoAMD>(get("vkGetShaderInfoAMD"));
  d.exec_properties = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(get("vkGetPipelineExecutablePropertiesKHR"));
  d.exec_statistics = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(get("vkGetPipelineExecutableStatisticsKHR"));
  d.exec_reprs = reinterpret_cast<PFN_vkGetPipelineExecutableInternalRepresentationsKHR>(get("vkGetPipelineExecutableInternalRepresentationsKHR"));
  d.create_as = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(get("vkCreateAccelerationStructureKHR"));
  d.as_sizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(get("vkGetAccelerationStructureBuildSizesKHR"));
  d.build_as = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(get("vkCmdBuildAccelerationStructuresKHR"));
  d.as_address = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(get("vkGetAccelerationStructureDeviceAddressKHR"));
  return d;
}

struct Resource {
  VkDescriptorType type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  void* mapped = nullptr;
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
};

std::uint32_t memory_type(const Device& d, std::uint32_t bits, VkMemoryPropertyFlags flags) {
  for (std::uint32_t i = 0; i < d.mem.memoryTypeCount; ++i) {
    if ((bits & (1u << i)) && (d.mem.memoryTypes[i].propertyFlags & flags) == flags) return i;
  }
  die("no memory type");
}

Resource make_buffer(const Device& d, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
  Resource r;
  r.size = size;
  VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  ci.size = size;
  ci.usage = usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  vk(vkCreateBuffer(d.device, &ci, nullptr, &r.buffer), "vkCreateBuffer");
  VkMemoryRequirements req{};
  vkGetBufferMemoryRequirements(d.device, r.buffer, &req);
  VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
  flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &flags;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = memory_type(d, req.memoryTypeBits,
                                   host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                        : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  vk(vkAllocateMemory(d.device, &ai, nullptr, &r.memory), "vkAllocateMemory");
  vk(vkBindBufferMemory(d.device, r.buffer, r.memory, 0), "vkBindBufferMemory");
  if (host) vk(vkMapMemory(d.device, r.memory, 0, VK_WHOLE_SIZE, 0, &r.mapped), "vkMapMemory");
  return r;
}

void free_buffer(const Device& d, Resource& r) {
  if (r.buffer) vkDestroyBuffer(d.device, r.buffer, nullptr);
  if (r.memory) vkFreeMemory(d.device, r.memory, nullptr);
  r = {};
}

template <typename F>
void submit(const Device& d, F&& record) {
  VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ai.commandPool = d.pool;
  ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ai.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  vk(vkAllocateCommandBuffers(d.device, &ai, &cmd), "vkAllocateCommandBuffers");
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");
  record(cmd);
  vk(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
  VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  vk(vkCreateFence(d.device, &fi, nullptr, &fence), "vkCreateFence");
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  vk(vkQueueSubmit(d.queue, 1, &si, fence), "vkQueueSubmit");
  vk(vkWaitForFences(d.device, 1, &fence, VK_TRUE, 30ull * 1000 * 1000 * 1000), "vkWaitForFences");
  vkDestroyFence(d.device, fence, nullptr);
  vkFreeCommandBuffers(d.device, d.pool, 1, &cmd);
}

void full_barrier(VkCommandBuffer cmd) {
  VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  di.memoryBarrierCount = 1;
  di.pMemoryBarriers = &b;
  vkCmdPipelineBarrier2(cmd, &di);
}

void copy_buffer(VkCommandBuffer cmd, const Resource& dst, const Resource& src) {
  VkBufferCopy c{0, 0, std::min(dst.size, src.size)};
  vkCmdCopyBuffer(cmd, src.buffer, dst.buffer, 1, &c);
}

void upload(const Device& d, Resource& dst, const void* data, std::size_t bytes) {
  Resource stage = make_buffer(d, bytes, 0, true);
  std::memcpy(stage.mapped, data, bytes);
  submit(d, [&](VkCommandBuffer cmd) { copy_buffer(cmd, dst, stage); });
  free_buffer(d, stage);
}

VkDeviceAddress address_of(const Device& d, const Resource& r) {
  VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
  ai.buffer = r.buffer;
  return vkGetBufferDeviceAddress(d.device, &ai);
}

VkAccelerationStructureKHR build_one(const Device& d, const VkAccelerationStructureGeometryKHR& geo, VkAccelerationStructureTypeKHR type,
                                     std::uint32_t count) {
  VkAccelerationStructureBuildGeometryInfoKHR bi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  bi.type = type;
  bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  bi.geometryCount = 1;
  bi.pGeometries = &geo;
  VkAccelerationStructureBuildSizesInfoKHR sz{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
  d.as_sizes(d.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &count, &sz);
  Resource store = make_buffer(d, sz.accelerationStructureSize,
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false);
  VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  ci.buffer = store.buffer;
  ci.size = sz.accelerationStructureSize;
  ci.type = type;
  VkAccelerationStructureKHR as = VK_NULL_HANDLE;
  vk(d.create_as(d.device, &ci, nullptr, &as), "vkCreateAccelerationStructureKHR");
  Resource scratch = make_buffer(d, sz.buildScratchSize + d.scratch_align,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false);
  const VkDeviceAddress at = address_of(d, scratch);
  bi.dstAccelerationStructure = as;
  bi.scratchData.deviceAddress = (at + d.scratch_align - 1) / d.scratch_align * d.scratch_align;
  VkAccelerationStructureBuildRangeInfoKHR range{};
  range.primitiveCount = count;
  const VkAccelerationStructureBuildRangeInfoKHR* rp = &range;
  submit(d, [&](VkCommandBuffer cmd) {
    d.build_as(cmd, 1, &bi, &rp);
    full_barrier(cmd);
  });
  free_buffer(d, scratch);
  return as;
}

Resource make_accel(const Device& d, const Mesh& m, bool opaque) {
  const VkBufferUsageFlags in = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  Resource vb = make_buffer(d, m.v.size() * 12, in, false), ib = make_buffer(d, m.i.size() * 4, in, false);
  upload(d, vb, m.v.data(), m.v.size() * 12);
  upload(d, ib, m.i.data(), m.i.size() * 4);
  VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  g.flags = opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
  auto& t = g.geometry.triangles;
  t = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
  t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
  t.vertexData.deviceAddress = address_of(d, vb);
  t.vertexStride = 12;
  t.maxVertex = static_cast<std::uint32_t>(m.v.size() - 1);
  t.indexType = VK_INDEX_TYPE_UINT32;
  t.indexData.deviceAddress = address_of(d, ib);
  const auto blas = build_one(d, g, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, static_cast<std::uint32_t>(m.i.size() / 3));
  VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
  ai.accelerationStructure = blas;
  VkAccelerationStructureInstanceKHR inst{};
  inst.transform.matrix[0][0] = inst.transform.matrix[1][1] = inst.transform.matrix[2][2] = 1.0f;
  inst.mask = 0xFF;
  inst.accelerationStructureReference = d.as_address(d.device, &ai);
  Resource nb = make_buffer(d, sizeof(inst), in, false);
  upload(d, nb, &inst, sizeof(inst));
  VkAccelerationStructureGeometryKHR tg{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  tg.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  tg.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
  tg.geometry.instances.data.deviceAddress = address_of(d, nb);
  Resource r;
  r.type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
  r.tlas = build_one(d, tg, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 1);
  return r;
}

struct Pipe {
  Module mod;
  VkShaderModule module = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
};

VkDescriptorSetLayout make_set_layout(const Device& d, const std::vector<Slot>& slots) {
  std::vector<VkDescriptorSetLayoutBinding> b;
  for (const auto& s : slots) b.push_back({s.binding, s.type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
  VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  ci.bindingCount = static_cast<std::uint32_t>(b.size());
  ci.pBindings = b.data();
  VkDescriptorSetLayout l = VK_NULL_HANDLE;
  vk(vkCreateDescriptorSetLayout(d.device, &ci, nullptr, &l), "vkCreateDescriptorSetLayout");
  return l;
}

VkPipelineLayout make_layout(const Device& d, VkDescriptorSetLayout set) {
  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 128};
  VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  ci.setLayoutCount = 1;
  ci.pSetLayouts = &set;
  ci.pushConstantRangeCount = 1;
  ci.pPushConstantRanges = &range;
  VkPipelineLayout l = VK_NULL_HANDLE;
  vk(vkCreatePipelineLayout(d.device, &ci, nullptr, &l), "vkCreatePipelineLayout");
  return l;
}

Pipe make_pipe(const Device& d, Module mod, VkPipelineLayout layout, std::uint32_t wave, bool capture) {
  Pipe p;
  p.mod = std::move(mod);
  VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  mi.codeSize = p.mod.words.size() * 4;
  mi.pCode = p.mod.words.data();
  vk(vkCreateShaderModule(d.device, &mi, nullptr, &p.module), "vkCreateShaderModule");
  VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sz{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};
  sz.requiredSubgroupSize = wave;
  VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  if (capture && d.exec_props)
    ci.flags = VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
  ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  if (wave) ci.stage.pNext = &sz;
  ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  ci.stage.module = p.module;
  ci.stage.pName = p.mod.entry.c_str();
  ci.layout = layout;
  vk(vkCreateComputePipelines(d.device, VK_NULL_HANDLE, 1, &ci, nullptr, &p.pipeline), "vkCreateComputePipelines");
  return p;
}

struct Isa {
  int total = 0, valu = 0, trans = 0, salu = 0, smem = 0, load = 0, store = 0, bvh = 0, image = 0, lds = 0, scratch = 0, branch = 0, wait = 0;
};

Isa count_isa(const std::string& text) {
  Isa c;
  std::istringstream in(text);
  std::string line;
  const auto has = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
  while (std::getline(in, line)) {
    const auto at = line.find_first_not_of(" \t");
    if (at == std::string::npos) continue;
    const std::string op = line.substr(at, line.find_first_of(" \t\r", at) - at);
    const bool known = has(op, "s_") || has(op, "v_") || has(op, "buffer_") || has(op, "tbuffer_") || has(op, "image_") || has(op, "ds_") ||
                       has(op, "scratch_") || has(op, "global_") || has(op, "flat_");
    if (!known || op.back() == ':') continue;
    if (has(op, "s_code_end")) continue;
    ++c.total;
    if (has(op, "v_")) {
      ++c.valu;
      static const char* slow[] = {"v_rcp", "v_rsq", "v_sqrt", "v_exp", "v_log", "v_sin", "v_cos", "v_s_"};
      for (const char* s : slow) if (has(op, s)) { ++c.trans; break; }
    } else if (has(op, "s_load") || has(op, "s_buffer_load")) {
      ++c.smem;
    } else if (has(op, "s_wait") || has(op, "s_delay") || has(op, "s_clause") || has(op, "s_nop") || has(op, "s_sendmsg")) {
      ++c.wait;
    } else if (has(op, "s_cbranch") || has(op, "s_branch") || has(op, "s_setpc") || has(op, "s_swappc")) {
      ++c.branch;
    } else if (has(op, "s_")) {
      ++c.salu;
    } else if (has(op, "image_bvh")) {
      ++c.bvh;
    } else if (has(op, "image_")) {
      ++c.image;
    } else if (has(op, "ds_")) {
      ++c.lds;
    } else if (has(op, "scratch_")) {
      ++c.scratch;
    } else if (op.find("store") != std::string::npos) {
      ++c.store;
    } else {
      ++c.load;
    }
  }
  return c;
}

int cmd_stats(const Device& d, const std::vector<std::string>& files, const std::string& isa_dir) {
  std::printf("%-44s %4s %5s %5s %7s %5s %6s | %5s %5s %5s %5s %4s %4s %4s %3s %4s %4s %4s %4s\n", "module", "wave", "vgpr", "sgpr", "scratch",
              "lds", "bytes", "insts", "valu", "trans", "salu", "smem", "load", "stor", "bvh", "img", "ds", "br", "wait");
  for (const auto& arg : files) {
    std::string path = arg;
    std::uint32_t wave = 0;
    if (const auto at = path.rfind('@'); at != std::string::npos) {
      wave = static_cast<std::uint32_t>(std::stoul(path.substr(at + 1)));
      path.resize(at);
    }
    try {
      Module m = load_module(path, "");
      const auto set = make_set_layout(d, m.slots);
      const auto layout = make_layout(d, set);
      Pipe p = make_pipe(d, m, layout, wave, true);
      const std::string stem = fs::path(path).stem().string() + (wave ? "@" + std::to_string(wave) : "");
      bool said = false;
      if (d.amd_info && d.get_shader_info) {
        VkShaderStatisticsInfoAMD st{};
        std::size_t n = sizeof(st);
        std::string text;
        std::size_t bytes = 0;
        if (d.get_shader_info(d.device, p.pipeline, VK_SHADER_STAGE_COMPUTE_BIT, VK_SHADER_INFO_TYPE_STATISTICS_AMD, &n, &st) == VK_SUCCESS) {
          d.get_shader_info(d.device, p.pipeline, VK_SHADER_STAGE_COMPUTE_BIT, VK_SHADER_INFO_TYPE_BINARY_AMD, &bytes, nullptr);
          std::size_t tn = 0;
          if (d.get_shader_info(d.device, p.pipeline, VK_SHADER_STAGE_COMPUTE_BIT, VK_SHADER_INFO_TYPE_DISASSEMBLY_AMD, &tn, nullptr) == VK_SUCCESS && tn) {
            text.resize(tn);
            d.get_shader_info(d.device, p.pipeline, VK_SHADER_STAGE_COMPUTE_BIT, VK_SHADER_INFO_TYPE_DISASSEMBLY_AMD, &tn, text.data());
          }
          const Isa c = count_isa(text);
          std::string w = text.find("wavefront_size: 32") != std::string::npos || text.find("wave32") != std::string::npos ? "32" : "?";
          if (text.find("exec_lo") == std::string::npos && text.find("exec") != std::string::npos) w = "64";
          else if (text.find("exec_lo") != std::string::npos && text.find(" exec,") == std::string::npos) w = "32";
          std::printf("%-44s %4s %5u %5u %7zu %5u %6zu | %5d %5d %5d %5d %4d %4d %4d %3d %4d %4d %4d %4d\n", stem.c_str(), w.c_str(),
                      st.resourceUsage.numUsedVgprs, st.resourceUsage.numUsedSgprs, st.resourceUsage.scratchMemUsageInBytes,
                      st.resourceUsage.ldsSizePerLocalWorkGroup, bytes, c.total, c.valu, c.trans, c.salu, c.smem, c.load, c.store, c.bvh, c.image,
                      c.lds, c.branch, c.wait);
          said = true;
          if (!isa_dir.empty()) {
            fs::create_directories(isa_dir);
            std::ofstream(fs::path(isa_dir) / (stem + ".isa"), std::ios::binary) << text.c_str();
          }
        }
      }
      if (d.exec_props && d.exec_properties && (!said || !isa_dir.empty())) {
        VkPipelineInfoKHR pi{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
        pi.pipeline = p.pipeline;
        std::uint32_t n = 0;
        d.exec_properties(d.device, &pi, &n, nullptr);
        std::vector<VkPipelineExecutablePropertiesKHR> ex(n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
        d.exec_properties(d.device, &pi, &n, ex.data());
        for (std::uint32_t e = 0; e < n; ++e) {
          VkPipelineExecutableInfoKHR ei{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
          ei.pipeline = p.pipeline;
          ei.executableIndex = e;
          std::uint32_t sn = 0;
          d.exec_statistics(d.device, &ei, &sn, nullptr);
          std::vector<VkPipelineExecutableStatisticKHR> st(sn, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
          d.exec_statistics(d.device, &ei, &sn, st.data());
          if (!said) {
            std::printf("%s: %s, subgroup %u\n", stem.c_str(), ex[e].name, ex[e].subgroupSize);
            for (const auto& s : st) {
              std::printf("    %-40s ", s.name);
              if (s.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR) std::printf("%s\n", s.value.b32 ? "true" : "false");
              else if (s.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR) std::printf("%lld\n", static_cast<long long>(s.value.i64));
              else if (s.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR) std::printf("%llu\n", static_cast<unsigned long long>(s.value.u64));
              else std::printf("%g\n", s.value.f64);
            }
          }
          if (!isa_dir.empty() && d.exec_reprs) {
            std::uint32_t rn = 0;
            d.exec_reprs(d.device, &ei, &rn, nullptr);
            std::vector<VkPipelineExecutableInternalRepresentationKHR> rs(rn, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
            d.exec_reprs(d.device, &ei, &rn, rs.data());
            std::vector<std::string> store(rn);
            for (std::uint32_t r = 0; r < rn; ++r) {
              store[r].resize(rs[r].dataSize);
              rs[r].pData = store[r].data();
            }
            d.exec_reprs(d.device, &ei, &rn, rs.data());
            fs::create_directories(isa_dir);
            for (std::uint32_t r = 0; r < rn; ++r) {
              std::string nm = rs[r].name;
              for (char& ch : nm) if (!std::isalnum(static_cast<unsigned char>(ch))) ch = '_';
              std::ofstream(fs::path(isa_dir) / (stem + ".repr" + std::to_string(r) + "." + nm + ".txt"), std::ios::binary) << store[r].c_str();
            }
          }
        }
      }
      vkDestroyPipeline(d.device, p.pipeline, nullptr);
      vkDestroyShaderModule(d.device, p.module, nullptr);
      vkDestroyPipelineLayout(d.device, layout, nullptr);
      vkDestroyDescriptorSetLayout(d.device, set, nullptr);
    } catch (const std::exception& e) {
      std::printf("%-44s %s\n", fs::path(path).stem().string().c_str(), e.what());
    }
  }
  return 0;
}

struct Set {
  Slots slots;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
};

class VulkanLab final : public Backend {
 public:
  explicit VulkanLab(Device d) : d_(std::move(d)) {}
  ~VulkanLab() override { vkDeviceWaitIdle(d_.device); }

  std::string describe() const override {
    return std::string(d_.props.deviceName) + ", Vulkan, " + d_.driver + ", subgroup " + std::to_string(d_.min_wave) + ".." +
           std::to_string(d_.max_wave);
  }
  int errors() const override { return g_validation_errors; }

  void accel(const std::string& name, const Mesh& mesh, bool opaque) override {
    if (!d_.ray) die("this device has no ray query");
    res_[name] = make_accel(d_, mesh, opaque);
  }
  void buffer(const std::string& name, std::uint64_t bytes, bool uniform) override {
    if (const auto it = res_.find(name); it != res_.end()) {
      if (it->second.size == bytes && name[0] == '~') return;
      free_buffer(d_, it->second);
    }
    Resource r = make_buffer(d_, bytes, uniform ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    r.type = uniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    res_[name] = r;
  }
  std::uint64_t size_of(const std::string& name) const override { return find(name).size; }
  void write(const std::string& name, const std::vector<std::uint32_t>& words) override {
    Resource stage = make_buffer(d_, words.size() * 4, 0, true);
    std::memcpy(stage.mapped, words.data(), words.size() * 4);
    submit(d_, [&](VkCommandBuffer cmd) {
      full_barrier(cmd);
      copy_buffer(cmd, find(name), stage);
      full_barrier(cmd);
    });
    free_buffer(d_, stage);
  }
  std::vector<std::uint32_t> read(const std::string& name) override {
    const Resource& r = find(name);
    Resource back = make_buffer(d_, r.size, 0, true);
    submit(d_, [&](VkCommandBuffer cmd) {
      full_barrier(cmd);
      copy_buffer(cmd, back, r);
      full_barrier(cmd);
    });
    std::vector<std::uint32_t> w(static_cast<std::size_t>(r.size / 4));
    std::memcpy(w.data(), back.mapped, w.size() * 4);
    free_buffer(d_, back);
    return w;
  }
  void copy(const std::vector<std::pair<std::string, std::string>>& dst_src) override {
    submit(d_, [&](VkCommandBuffer cmd) {
      full_barrier(cmd);
      for (const auto& [dst, src] : dst_src) copy_buffer(cmd, find(dst), find(src));
      full_barrier(cmd);
    });
  }
  void image(const std::string& name, std::uint32_t w, std::uint32_t h, const std::string& format, const fs::path& dir,
             const std::vector<std::string>& fill) override;
  void sampler(const std::string& name) override {
    Resource r;
    r.type = VK_DESCRIPTOR_TYPE_SAMPLER;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = VK_LOD_CLAMP_NONE;
    vk(vkCreateSampler(d_.device, &si, nullptr, &r.sampler), "vkCreateSampler");
    res_[name] = r;
  }
  void set(const std::string& name, const Slots& slots) override {
    Set s;
    for (const auto& x : slots) if (x.second != "push") s.slots.push_back(x);
    sets_[name] = s;
  }
  std::vector<std::string> storage(const std::string& set) const override {
    std::vector<std::string> o;
    for (const auto& [slot, n] : sets_.at(set).slots) {
      const Resource& r = find(n);
      if (r.buffer && r.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && std::find(o.begin(), o.end(), n) == o.end()) o.push_back(n);
    }
    return o;
  }
  int pipeline(const fs::path& dir, const std::string& spec, const std::string& set) override;
  std::vector<double> run(const std::vector<int>& pipes, const std::string& set, const Groups& g, const Push& push,
                          const std::vector<std::pair<std::string, std::string>>& restore) override;

 private:
  const Resource& find(const std::string& name) const {
    const auto it = res_.find(name);
    if (it == res_.end()) die("no resource `" + name + "`");
    return it->second;
  }
  void build_set(Set& s, const std::vector<Slot>& slots);

  Device d_;
  std::map<std::string, Resource> res_;
  std::map<std::string, Set> sets_;
  std::map<std::string, int> pipe_of_;
  std::vector<std::unique_ptr<Pipe>> pipes_;
};

void VulkanLab::image(const std::string& name, std::uint32_t w, std::uint32_t h, const std::string& format, const fs::path& dir,
                      const std::vector<std::string>& fill) {
  struct F { const char* n; VkFormat f; std::uint32_t bytes; };
  static const F table[] = {{"rgba32_float", VK_FORMAT_R32G32B32A32_SFLOAT, 16}, {"rgba16_float", VK_FORMAT_R16G16B16A16_SFLOAT, 8},
                            {"rgba8_unorm", VK_FORMAT_R8G8B8A8_UNORM, 4}, {"r32_float", VK_FORMAT_R32_SFLOAT, 4}, {"rg32_float", VK_FORMAT_R32G32_SFLOAT, 8},
                            {"rg16_float", VK_FORMAT_R16G16_SFLOAT, 4}, {"r32_uint", VK_FORMAT_R32_UINT, 4}};
  const F* f = nullptr;
  for (const auto& t : table) if (format == t.n) f = &t;
  if (!f) die("unknown image format `" + format + "`");
  Resource r;
  r.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.imageType = VK_IMAGE_TYPE_2D;
  ci.format = f->f;
  ci.extent = {w, h, 1};
  ci.mipLevels = ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  vk(vkCreateImage(d_.device, &ci, nullptr, &r.image), "vkCreateImage");
  VkMemoryRequirements req{};
  vkGetImageMemoryRequirements(d_.device, r.image, &req);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = memory_type(d_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  vk(vkAllocateMemory(d_.device, &ai, nullptr, &r.memory), "vkAllocateMemory");
  vk(vkBindImageMemory(d_.device, r.image, r.memory, 0), "vkBindImageMemory");
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = r.image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = f->f;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vk(vkCreateImageView(d_.device, &vi, nullptr, &r.view), "vkCreateImageView");
  const auto words = fill_words(dir, (static_cast<std::size_t>(w) * h * f->bytes + 3) / 4, fill);
  Resource stage = make_buffer(d_, words.size() * 4, 0, true);
  std::memcpy(stage.mapped, words.data(), words.size() * 4);
  submit(d_, [&](VkCommandBuffer cmd) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.image = r.image;
    b.subresourceRange = vi.subresourceRange;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, stage.buffer, r.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    full_barrier(cmd);
  });
  free_buffer(d_, stage);
  res_[name] = r;
}

void VulkanLab::build_set(Set& s, const std::vector<Slot>& slots) {
  s.set_layout = make_set_layout(d_, slots);
  s.layout = make_layout(d_, s.set_layout);
  std::vector<VkDescriptorPoolSize> ps;
  for (const auto& sl : slots) ps.push_back({sl.type, 1});
  VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pi.maxSets = 1;
  pi.poolSizeCount = static_cast<std::uint32_t>(ps.size());
  pi.pPoolSizes = ps.data();
  VkDescriptorPool pool = VK_NULL_HANDLE;
  vk(vkCreateDescriptorPool(d_.device, &pi, nullptr, &pool), "vkCreateDescriptorPool");
  VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool = pool;
  ai.descriptorSetCount = 1;
  ai.pSetLayouts = &s.set_layout;
  vk(vkAllocateDescriptorSets(d_.device, &ai, &s.set), "vkAllocateDescriptorSets");
  for (const auto& sl : slots) {
    std::string name;
    for (const auto& [slot, n] : s.slots) if (slot == sl.binding) name = n;
    const Resource& r = find(name);
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = s.set;
    w.dstBinding = sl.binding;
    w.descriptorCount = 1;
    w.descriptorType = sl.type;
    VkWriteDescriptorSetAccelerationStructureKHR wa{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    const VkDescriptorBufferInfo bi{r.buffer, 0, VK_WHOLE_SIZE};
    const VkDescriptorImageInfo ii{r.sampler, r.view, VK_IMAGE_LAYOUT_GENERAL};
    if (sl.type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) {
      if (!r.tlas) die("`" + name + "` is not an accel");
      wa.accelerationStructureCount = 1;
      wa.pAccelerationStructures = &r.tlas;
      w.pNext = &wa;
    } else if (sl.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || sl.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
      if (!r.buffer) die("`" + name + "` is not a buffer");
      w.pBufferInfo = &bi;
    } else {
      if (!r.view && !r.sampler) die("`" + name + "` is not an image or a sampler");
      w.pImageInfo = &ii;
    }
    vkUpdateDescriptorSets(d_.device, 1, &w, 0, nullptr);
  }
}

int VulkanLab::pipeline(const fs::path& dir, const std::string& spec, const std::string& set_name) {
  const std::string key = (dir / spec).string() + "|" + set_name;
  if (const auto it = pipe_of_.find(key); it != pipe_of_.end()) return it->second;
  Set& set = sets_.at(set_name);
  std::string path = spec, entry;
  std::uint32_t wave = 0;
  if (const auto at = path.rfind('@'); at != std::string::npos) {
    wave = static_cast<std::uint32_t>(std::stoul(path.substr(at + 1)));
    path.resize(at);
  }
  if (const auto c = path.rfind(':'); c != std::string::npos && c > 1) {
    entry = path.substr(c + 1);
    path.resize(c);
  }
  Module m = load_module(dir / path, entry);
  for (const auto& ms : m.slots) {
    if (std::none_of(set.slots.begin(), set.slots.end(), [&](const auto& s) { return s.first == ms.binding; }))
      die(path + " uses slot " + std::to_string(ms.binding) + ", which set `" + set_name + "` does not bind");
  }
  if (!set.set) {
    std::vector<Slot> slots;
    for (const auto& [slot, name] : set.slots) {
      Slot s;
      s.binding = slot;
      s.type = find(name).type;
      for (const auto& ms : m.slots) if (ms.binding == slot) s.type = ms.type;
      slots.push_back(s);
    }
    std::sort(slots.begin(), slots.end());
    build_set(set, slots);
  }
  pipes_.push_back(std::make_unique<Pipe>(make_pipe(d_, std::move(m), set.layout, wave, false)));
  const int id = static_cast<int>(pipes_.size() - 1);
  pipe_of_[key] = id;
  return id;
}

std::vector<double> VulkanLab::run(const std::vector<int>& pipes, const std::string& set_name, const Groups& g, const Push& push,
                                   const std::vector<std::pair<std::string, std::string>>& restore) {
  const Set& s = sets_.at(set_name);
  VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qi.queryCount = static_cast<std::uint32_t>(2 * pipes.size());
  VkQueryPool pool = VK_NULL_HANDLE;
  vk(vkCreateQueryPool(d_.device, &qi, nullptr, &pool), "vkCreateQueryPool");
  submit(d_, [&](VkCommandBuffer cmd) {
    vkCmdResetQueryPool(cmd, pool, 0, qi.queryCount);
    std::uint32_t at = 0;
    for (const int id : pipes) {
      const Pipe& p = *pipes_[static_cast<std::size_t>(id)];
      if (!restore.empty()) {
        full_barrier(cmd);
        for (const auto& [dst, src] : restore) copy_buffer(cmd, find(dst), find(src));
      }
      full_barrier(cmd);
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, at++);
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1, &s.set, 0, nullptr);
      vkCmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push.data());
      vkCmdDispatch(cmd, g[0], g[1], g[2]);
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, at++);
    }
    full_barrier(cmd);
  });
  std::vector<std::uint64_t> t(qi.queryCount);
  vk(vkGetQueryPoolResults(d_.device, pool, 0, qi.queryCount, t.size() * 8, t.data(), 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "timestamps");
  vkDestroyQueryPool(d_.device, pool, nullptr);
  std::vector<double> ms;
  for (std::size_t i = 0; i < pipes.size(); ++i) ms.push_back(static_cast<double>(t[2 * i + 1] - t[2 * i]) * d_.props.limits.timestampPeriod * 1e-6);
  return ms;
}

}

std::unique_ptr<Backend> open_vulkan(const std::string& adapter, bool validate) {
  return std::make_unique<VulkanLab>(open_device(adapter, validate));
}

int vulkan_stats(const std::string& adapter, const std::vector<std::string>& files, const std::string& isa_dir) {
  const Device d = open_device(adapter, false);
  std::printf("device: %s, %s\n", d.props.deviceName, d.driver.c_str());
  return cmd_stats(d, files, isa_dir);
}

}

namespace {

constexpr const char* USAGE =
    "usage: yiri_shader_lab stats [--isa DIR] [--adapter NAME] FILE.spv[@32|@64] | LIST.lst ...\n"
    "       yiri_shader_lab run [--dx12] [--validate] [--budget MS] [--adapter NAME] SCRIPT ...\n";

constexpr const char* HELP = R"(
stats creates the pipelines and prints what the driver reports about them. Nothing is dispatched.
run creates the resources of a script, runs the versions of a shader in turn in one submission, and compares
their outputs bit for bit. Neither needs a manifest: the bindings are read from the module.

A script has one command on each line. Text after # is ignored. Paths are relative to the folder of the script.
With --dx12 the shaders are DXIL, and there are no images.

  accel    NAME grid CELLS SPACING | room N | twin N | mesh VERTICES INDICES [nonopaque]
  buffer   NAME BYTES FILL ...          a storage buffer
  uniform  NAME BYTES FILL ...          a constant buffer
  fill     NAME FILL ...                new contents for a buffer
  image    NAME WIDTH HEIGHT FORMAT FILL ...
  sampler  NAME
  set      NAME SLOT=RESOURCE ...       the resources of a shader; SLOT=push is the push constants
  push     HEX ...                      push constants of the commands that follow, as 32-bit words
  dispatch PATH[:ENTRY] SET GX GY GZ    runs a shader once
  copy     TO FROM                      copies a buffer
  dump     NAME FILE                    writes a buffer to a file
  time     LABEL SET GX GY GZ [restore=A,B] [skip=C] NAME=PATH[@32|@64] ...
           measures the versions in turn; the first one is the reference. restore names the buffers to put back
           before each dispatch, skip the buffers not to compare, @32 and @64 ask for a subgroup size (Vulkan)
  check    the same arguments as time, but runs each version once and only compares the outputs

  FILL     zero | iota | mod N | hash N | floats A B ... | uints A B ... | rand LOW HIGH | frand4 LOW HIGH W
           | rays EXTENT | dirs | file PATH | verts, normals or indices SCENE N [SPACING]

A line of the result has the median, the smallest time, the ratio to the reference with its range, and whether the
outputs are equal. The exit code is 1 if an output differs.
)";

}

int main(int argc, char** argv) {
  using namespace yiri::lab;
  try {
    const std::vector<std::string> a(argv + 1, argv + argc);
    std::vector<std::string> files;
    std::string cmd, isa, adapter;
    bool validate = false, dx12 = false, help = false;
    Options opt;
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i] == "--isa" && i + 1 < a.size()) isa = a[++i];
      else if (a[i] == "--adapter" && i + 1 < a.size()) adapter = a[++i];
      else if (a[i] == "--budget" && i + 1 < a.size()) opt.budget_ms = std::stod(a[++i]);
      else if (a[i] == "--validate") validate = true;
      else if (a[i] == "--dx12") dx12 = true;
      else if (a[i] == "--help" || a[i] == "-h") help = true;
      else if (cmd.empty()) cmd = a[i];
      else if (std::filesystem::path(a[i]).extension() == ".lst") {
        std::ifstream in(a[i]);
        for (std::string l; std::getline(in, l);) {
          while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
          if (!l.empty()) files.push_back(l);
        }
      } else files.push_back(a[i]);
    }
    if (help) {
      std::printf("%s%s", USAGE, HELP);
      return 0;
    }
    if ((cmd != "stats" && cmd != "run") || files.empty()) {
      std::fprintf(stderr, "%syiri_shader_lab --help explains the scripts\n", USAGE);
      return 2;
    }
    if (cmd == "stats") return vulkan_stats(adapter, files, isa);
    std::unique_ptr<Backend> gpu;
#ifdef _WIN32
    if (dx12) gpu = open_dx12(adapter, validate);
#else
    if (dx12) die("--dx12 needs Windows");
#endif
    if (!gpu) gpu = open_vulkan(adapter, validate);
    std::printf("device: %s\n", gpu->describe().c_str());
    for (const auto& f : files) run_script(*gpu, opt, f);
    if (gpu->errors()) {
      std::fprintf(stderr, "yiri_shader_lab: %d validation error(s)\n", gpu->errors());
      return 3;
    }
    return opt.any_diff ? 1 : 0;
  } catch (const std::exception& e) {
    std::fflush(stdout);
    std::fprintf(stderr, "yiri_shader_lab: %s\n", e.what());
    return 2;
  }
}
