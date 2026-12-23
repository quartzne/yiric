#include "yiri/runtime_vk.hpp"

#include "features.hpp"
#include "submit.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <unordered_map>

namespace yiri::vk {
namespace {

std::string vk_err(VkResult r, const char* what) {
  return std::string(what) + ": " + vk_result_name(r);
}

VkDescriptorType descriptor_type(const Binding& b) {
  switch (b.kind) {
    case Binding::Kind::Accel:
      return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    case Binding::Kind::Storage:
      return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case Binding::Kind::Uniform:
      return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case Binding::Kind::StorageImage:
      return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case Binding::Kind::SampledImage:
      return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case Binding::Kind::Sampler:
      return VK_DESCRIPTOR_TYPE_SAMPLER;
  }
  return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
}

VkDescriptorBufferInfo buffer_info(const Gpu& gpu, const Buffer& buf) {
  const bool empty = buf.size == 0 && buf.memory != VK_NULL_HANDLE;
  VkDescriptorBufferInfo info{};
  info.buffer = empty && gpu.null_descriptor_enabled ? VK_NULL_HANDLE : buf.buffer;
  info.offset = 0;
  info.range = VK_WHOLE_SIZE;
  return info;
}

}

void Pipeline::steal(Pipeline& o) {
  device_ = o.device_;
  layout_ = o.layout_;
  pipeline_ = o.pipeline_;
  set_layout_ = o.set_layout_;
  pool_ = o.pool_;
  set_ = o.set_;
  module_ = o.module_;
  push_bytes_ = o.push_bytes_;
  dispatch_base_ = o.dispatch_base_;
  layout_desc_ = std::move(o.layout_desc_);
  extra_pools_ = std::move(o.extra_pools_);
  extra_sets_ = std::move(o.extra_sets_);
  o.push_bytes_ = 0;
  o.layout_desc_.clear();
  o.extra_pools_.clear();
  o.extra_sets_.clear();
  o.device_ = VK_NULL_HANDLE;
  o.layout_ = VK_NULL_HANDLE;
  o.pipeline_ = VK_NULL_HANDLE;
  o.set_layout_ = VK_NULL_HANDLE;
  o.pool_ = VK_NULL_HANDLE;
  o.set_ = VK_NULL_HANDLE;
  o.module_ = VK_NULL_HANDLE;
}

Pipeline::Pipeline(Pipeline&& o) noexcept { steal(o); }

Pipeline& Pipeline::operator=(Pipeline&& o) noexcept {
  if (this != &o) {
    destroy();
    steal(o);
  }
  return *this;
}

Pipeline::~Pipeline() { destroy(); }

void Pipeline::destroy() {
  if (!device_) return;
  if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
  if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
  if (module_) vkDestroyShaderModule(device_, module_, nullptr);
  if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
  for (VkDescriptorPool p : extra_pools_) vkDestroyDescriptorPool(device_, p, nullptr);
  extra_pools_.clear();
  extra_sets_.clear();
  if (set_layout_) vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
  pipeline_ = VK_NULL_HANDLE;
  layout_ = VK_NULL_HANDLE;
  module_ = VK_NULL_HANDLE;
  pool_ = VK_NULL_HANDLE;
  set_layout_ = VK_NULL_HANDLE;
  set_ = VK_NULL_HANDLE;
  device_ = VK_NULL_HANDLE;
}

Result<Pipeline> Pipeline::create(const Gpu& gpu, std::span<const uint32_t> spirv,
                                  const std::string& entry, const std::vector<Binding>& bindings) {
  return create(gpu, spirv, entry, bindings, 0);
}

Result<Pipeline> Pipeline::create(const Gpu& gpu, std::span<const uint32_t> spirv,
                                  const std::string& entry, const std::vector<Binding>& bindings,
                                  uint32_t push_bytes) {
  return create(gpu, spirv, entry, bindings, push_bytes, false);
}

Result<Pipeline> Pipeline::create(const Gpu& gpu, std::span<const uint32_t> spirv,
                                  const std::string& entry, const std::vector<Binding>& bindings,
                                  uint32_t push_bytes, bool dispatch_base) {
  if (push_bytes % 4 != 0 || push_bytes > MAX_PUSH_BYTES ||
      push_bytes > gpu.limits.maxPushConstantsSize) {
    return Result<Pipeline>::err("push constant range of " + std::to_string(push_bytes) +
                                 " bytes is not a multiple of 4 within " +
                                 std::to_string(MAX_PUSH_BYTES) + " (device limit " +
                                 std::to_string(gpu.limits.maxPushConstantsSize) + ")");
  }
  if (std::string missing = detail::missing_support(spirv, gpu.shader_support, gpu.device_name); !missing.empty()) {
    return Result<Pipeline>::err(std::move(missing));
  }
  if (std::string big = detail::group_problem(spirv, gpu.limits, gpu.device_name); !big.empty()) {
    return Result<Pipeline>::err(std::move(big));
  }
  auto slot_of = [&bindings](uint32_t i) {
    return bindings[i].slot == ~0u ? i : bindings[i].slot;
  };

  std::vector<VkDescriptorSetLayoutBinding> layout_bindings;
  layout_bindings.reserve(bindings.size());
  for (uint32_t i = 0; i < bindings.size(); ++i) {
    VkDescriptorSetLayoutBinding lb{};
    lb.binding = slot_of(i);
    lb.descriptorType = descriptor_type(bindings[i]);
    lb.descriptorCount = 1;
    lb.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    layout_bindings.push_back(lb);
  }

  VkDescriptorSetLayoutCreateInfo slci{};
  slci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  slci.bindingCount = static_cast<uint32_t>(layout_bindings.size());
  slci.pBindings = layout_bindings.empty() ? nullptr : layout_bindings.data();
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkResult r = vkCreateDescriptorSetLayout(gpu.device, &slci, nullptr, &set_layout);
  if (r != VK_SUCCESS) return Result<Pipeline>::err(vk_err(r, "cannot create descriptor set layout"));

  std::vector<std::pair<VkDescriptorType, uint32_t>> counts;
  for (const auto& b : bindings) {
    const auto ty = descriptor_type(b);
    bool found = false;
    for (auto& c : counts) {
      if (c.first == ty) {
        c.second += 1;
        found = true;
        break;
      }
    }
    if (!found) counts.push_back({ty, 1});
  }
  std::vector<VkDescriptorPoolSize> pool_sizes;
  if (counts.empty()) {
    VkDescriptorPoolSize ps{};
    ps.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    ps.descriptorCount = 1;
    pool_sizes.push_back(ps);
  } else {
    for (auto [ty, n] : counts) {
      VkDescriptorPoolSize ps{};
      ps.type = ty;
      ps.descriptorCount = n;
      pool_sizes.push_back(ps);
    }
  }

  VkDescriptorPoolCreateInfo pci{};
  pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pci.maxSets = 1;
  pci.poolSizeCount = static_cast<uint32_t>(pool_sizes.size());
  pci.pPoolSizes = pool_sizes.data();
  VkDescriptorPool pool = VK_NULL_HANDLE;
  r = vkCreateDescriptorPool(gpu.device, &pci, nullptr, &pool);
  if (r != VK_SUCCESS) {
    vkDestroyDescriptorSetLayout(gpu.device, set_layout, nullptr);
    return Result<Pipeline>::err(vk_err(r, "cannot create descriptor pool"));
  }

  VkDescriptorSetAllocateInfo dsai{};
  dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  dsai.descriptorPool = pool;
  dsai.descriptorSetCount = 1;
  dsai.pSetLayouts = &set_layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  r = vkAllocateDescriptorSets(gpu.device, &dsai, &set);
  if (r != VK_SUCCESS) {
    vkDestroyDescriptorPool(gpu.device, pool, nullptr);
    vkDestroyDescriptorSetLayout(gpu.device, set_layout, nullptr);
    return Result<Pipeline>::err(vk_err(r, "cannot allocate descriptor set"));
  }

  std::vector<VkAccelerationStructureKHR> accel_handles;
  std::vector<VkDescriptorBufferInfo> storage_infos;
  std::vector<VkDescriptorBufferInfo> uniform_infos;
  std::vector<VkDescriptorImageInfo> storage_image_infos;
  std::vector<VkDescriptorImageInfo> sampled_image_infos;
  std::vector<VkDescriptorImageInfo> sampler_infos;
  std::vector<uint32_t> accel_slots, storage_slots, uniform_slots, store_img_slots, sampled_slots,
      sampler_slots;
  for (uint32_t i = 0; i < bindings.size(); ++i) {
    const auto& b = bindings[i];
    switch (b.kind) {
      case Binding::Kind::Accel:
        accel_handles.push_back(b.accel);
        accel_slots.push_back(slot_of(i));
        break;
      case Binding::Kind::Storage:
        storage_infos.push_back(buffer_info(gpu, *b.buffer));
        storage_slots.push_back(slot_of(i));
        break;
      case Binding::Kind::Uniform:
        uniform_infos.push_back(buffer_info(gpu, *b.buffer));
        uniform_slots.push_back(slot_of(i));
        break;
      case Binding::Kind::StorageImage: {
        VkDescriptorImageInfo info{};
        info.imageView = b.image->view;
        info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        storage_image_infos.push_back(info);
        store_img_slots.push_back(slot_of(i));
        break;
      }
      case Binding::Kind::SampledImage: {
        VkDescriptorImageInfo info{};
        info.imageView = b.image->view;
        info.imageLayout = b.image->layout;
        sampled_image_infos.push_back(info);
        sampled_slots.push_back(slot_of(i));
        break;
      }
      case Binding::Kind::Sampler: {
        VkDescriptorImageInfo info{};
        info.sampler = b.sampler->sampler;
        sampler_infos.push_back(info);
        sampler_slots.push_back(slot_of(i));
        break;
      }
    }
  }

  std::vector<VkWriteDescriptorSetAccelerationStructureKHR> accel_writes;
  accel_writes.reserve(accel_handles.size());
  for (auto& handle : accel_handles) {
    VkWriteDescriptorSetAccelerationStructureKHR w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    w.accelerationStructureCount = 1;
    w.pAccelerationStructures = &handle;
    accel_writes.push_back(w);
  }

  std::vector<VkWriteDescriptorSet> writes;
  for (size_t i = 0; i < accel_writes.size(); ++i) {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.pNext = &accel_writes[i];
    w.dstSet = set;
    w.dstBinding = accel_slots[i];
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    writes.push_back(w);
  }
  for (size_t i = 0; i < storage_infos.size(); ++i) {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = storage_slots[i];
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &storage_infos[i];
    writes.push_back(w);
  }
  for (size_t i = 0; i < uniform_infos.size(); ++i) {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = uniform_slots[i];
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w.pBufferInfo = &uniform_infos[i];
    writes.push_back(w);
  }
  for (size_t i = 0; i < storage_image_infos.size(); ++i) {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = store_img_slots[i];
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w.pImageInfo = &storage_image_infos[i];
    writes.push_back(w);
  }
  for (size_t i = 0; i < sampled_image_infos.size(); ++i) {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = sampled_slots[i];
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    w.pImageInfo = &sampled_image_infos[i];
    writes.push_back(w);
  }
  for (size_t i = 0; i < sampler_infos.size(); ++i) {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = sampler_slots[i];
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    w.pImageInfo = &sampler_infos[i];
    writes.push_back(w);
  }
  if (!writes.empty()) vkUpdateDescriptorSets(gpu.device, static_cast<uint32_t>(writes.size()),
                                              writes.data(), 0, nullptr);

  VkShaderModuleCreateInfo smci{};
  smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  smci.codeSize = spirv.size() * sizeof(uint32_t);
  smci.pCode = spirv.data();
  VkShaderModule module = VK_NULL_HANDLE;
  r = vkCreateShaderModule(gpu.device, &smci, nullptr, &module);
  if (r != VK_SUCCESS) {
    vkDestroyDescriptorPool(gpu.device, pool, nullptr);
    vkDestroyDescriptorSetLayout(gpu.device, set_layout, nullptr);
    return Result<Pipeline>::err(vk_err(r, "cannot create shader module"));
  }

  VkPipelineLayoutCreateInfo plci{};
  plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  plci.setLayoutCount = 1;
  plci.pSetLayouts = &set_layout;
  VkPushConstantRange push_range{};
  push_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  push_range.offset = 0;
  push_range.size = push_bytes;
  if (push_bytes > 0) {
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &push_range;
  }
  VkPipelineLayout layout = VK_NULL_HANDLE;
  r = vkCreatePipelineLayout(gpu.device, &plci, nullptr, &layout);
  if (r != VK_SUCCESS) {
    vkDestroyShaderModule(gpu.device, module, nullptr);
    vkDestroyDescriptorPool(gpu.device, pool, nullptr);
    vkDestroyDescriptorSetLayout(gpu.device, set_layout, nullptr);
    return Result<Pipeline>::err(vk_err(r, "cannot create pipeline layout"));
  }

  VkPipelineShaderStageCreateInfo stage{};
  stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  stage.module = module;
  stage.pName = entry.c_str();
  VkComputePipelineCreateInfo cpci{};
  cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  cpci.stage = stage;
  cpci.layout = layout;
  if (dispatch_base) cpci.flags |= VK_PIPELINE_CREATE_DISPATCH_BASE_BIT;
  VkPipeline pipeline = VK_NULL_HANDLE;
  r = vkCreateComputePipelines(gpu.device, gpu.pipeline_cache(), 1, &cpci, nullptr, &pipeline);
  if (r != VK_SUCCESS) {
    vkDestroyPipelineLayout(gpu.device, layout, nullptr);
    vkDestroyShaderModule(gpu.device, module, nullptr);
    vkDestroyDescriptorPool(gpu.device, pool, nullptr);
    vkDestroyDescriptorSetLayout(gpu.device, set_layout, nullptr);
    return Result<Pipeline>::err(vk_err(r, "cannot create compute pipeline"));
  }

  Pipeline out;
  out.device_ = gpu.device;
  out.layout_ = layout;
  out.pipeline_ = pipeline;
  out.set_layout_ = set_layout;
  out.pool_ = pool;
  out.set_ = set;
  out.module_ = module;
  out.push_bytes_ = push_bytes;
  out.dispatch_base_ = dispatch_base;
  for (const auto& lb : layout_bindings) out.layout_desc_.push_back({lb.descriptorType, lb.binding});
  return Result<Pipeline>::ok(std::move(out));
}

void Pipeline::record(const Gpu& gpu, VkCommandBuffer cmd, uint32_t groups, uint32_t groups_y,
                      const Buffer* indirect) const {
  record(gpu, cmd, groups, groups_y, indirect, 0, nullptr);
}

void Pipeline::record(const Gpu& gpu, VkCommandBuffer cmd, uint32_t groups, uint32_t groups_y,
                      const Buffer* indirect, uint32_t binding_set, const std::byte* push) const {
  if (!indirect) {
    record_from(gpu, cmd, 0, groups, groups_y, binding_set, push);
    return;
  }
  if (!bind(cmd, binding_set, push)) return;
  vkCmdDispatchIndirect(cmd, indirect->buffer, 0);
}

void Pipeline::record_from(const Gpu& gpu, VkCommandBuffer cmd, uint32_t base_x, uint32_t groups,
                           uint32_t groups_y, uint32_t binding_set, const std::byte* push) const {
  if (!bind(cmd, binding_set, push)) return;
  const uint32_t y = groups_y < 1 ? 1 : groups_y;
  if (base_x == 0) {
    vkCmdDispatch(cmd, groups, y, 1);
  } else {
    vkCmdDispatchBase(cmd, base_x, 0, 0, groups, y, 1);
  }
  (void)gpu;
}

bool Pipeline::bind(VkCommandBuffer cmd, uint32_t binding_set, const std::byte* push) const {
  if (binding_set > extra_sets_.size()) return false;
  const VkDescriptorSet set = binding_set == 0 ? set_ : extra_sets_[binding_set - 1];
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set, 0, nullptr);
  if (push_bytes_ > 0) {
    static const std::array<std::byte, MAX_PUSH_BYTES> zeros{};
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes_,
                       push ? static_cast<const void*>(push) : static_cast<const void*>(zeros.data()));
  }
  return true;
}

namespace {
void write_set(const Gpu& gpu, VkDescriptorSet set, const std::vector<Binding>& bindings) {
  const size_t n = bindings.size();
  std::vector<VkAccelerationStructureKHR> handles(n, VK_NULL_HANDLE);
  std::vector<VkWriteDescriptorSetAccelerationStructureKHR> accel(n);
  std::vector<VkDescriptorBufferInfo> bufs(n);
  std::vector<VkDescriptorImageInfo> imgs(n);
  std::vector<VkWriteDescriptorSet> writes;
  writes.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    const auto& b = bindings[i];
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = b.slot == ~0u ? static_cast<uint32_t>(i) : b.slot;
    w.descriptorCount = 1;
    w.descriptorType = descriptor_type(b);
    switch (b.kind) {
      case Binding::Kind::Accel:
        handles[i] = b.accel;
        accel[i] = {};
        accel[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
        accel[i].accelerationStructureCount = 1;
        accel[i].pAccelerationStructures = &handles[i];
        w.pNext = &accel[i];
        break;
      case Binding::Kind::Storage:
      case Binding::Kind::Uniform:
        bufs[i] = buffer_info(gpu, *b.buffer);
        w.pBufferInfo = &bufs[i];
        break;
      case Binding::Kind::StorageImage:
        imgs[i].imageView = b.image->view;
        imgs[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        w.pImageInfo = &imgs[i];
        break;
      case Binding::Kind::SampledImage:
        imgs[i].imageView = b.image->view;
        imgs[i].imageLayout = b.image->layout;
        w.pImageInfo = &imgs[i];
        break;
      case Binding::Kind::Sampler:
        imgs[i].sampler = b.sampler->sampler;
        w.pImageInfo = &imgs[i];
        break;
    }
    writes.push_back(w);
  }
  if (!writes.empty()) {
    vkUpdateDescriptorSets(gpu.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
  }
}

}

Result<uint32_t> Pipeline::add_binding_set(const Gpu& gpu, const std::vector<Binding>& bindings) {
  using R = Result<uint32_t>;
  if (!device_) return R::err("add_binding_set on an empty pipeline");
  if (bindings.size() != layout_desc_.size()) {
    return R::err("binding set has " + std::to_string(bindings.size()) + " bindings; the layout has " +
                  std::to_string(layout_desc_.size()));
  }
  for (size_t i = 0; i < bindings.size(); ++i) {
    const uint32_t slot = bindings[i].slot == ~0u ? static_cast<uint32_t>(i) : bindings[i].slot;
    if (descriptor_type(bindings[i]) != layout_desc_[i].first || slot != layout_desc_[i].second) {
      return R::err("binding set entry " + std::to_string(i) + " (slot " + std::to_string(slot) +
                    ") differs in kind or slot from the pipeline's layout");
    }
    const auto& b = bindings[i];
    const bool missing =
        ((b.kind == Binding::Kind::Storage || b.kind == Binding::Kind::Uniform) && !b.buffer) ||
        ((b.kind == Binding::Kind::StorageImage || b.kind == Binding::Kind::SampledImage) && !b.image) ||
        (b.kind == Binding::Kind::Sampler && !b.sampler);
    if (missing) return R::err("binding set entry " + std::to_string(i) + " has no resource");
  }
  std::vector<std::pair<VkDescriptorType, uint32_t>> counts;
  for (const auto& [ty, slot] : layout_desc_) {
    (void)slot;
    bool found = false;
    for (auto& c : counts) {
      if (c.first == ty) {
        c.second += 1;
        found = true;
      }
    }
    if (!found) counts.push_back({ty, 1});
  }
  std::vector<VkDescriptorPoolSize> sizes;
  for (auto [ty, n] : counts) sizes.push_back({ty, n});
  if (sizes.empty()) sizes.push_back({VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1});
  VkDescriptorPoolCreateInfo pci{};
  pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pci.maxSets = 1;
  pci.poolSizeCount = static_cast<uint32_t>(sizes.size());
  pci.pPoolSizes = sizes.data();
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkResult r = vkCreateDescriptorPool(gpu.device, &pci, nullptr, &pool);
  if (r != VK_SUCCESS) return R::err(vk_err(r, "cannot create binding-set descriptor pool"));
  VkDescriptorSetAllocateInfo dsai{};
  dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  dsai.descriptorPool = pool;
  dsai.descriptorSetCount = 1;
  dsai.pSetLayouts = &set_layout_;
  VkDescriptorSet set = VK_NULL_HANDLE;
  r = vkAllocateDescriptorSets(gpu.device, &dsai, &set);
  if (r != VK_SUCCESS) {
    vkDestroyDescriptorPool(gpu.device, pool, nullptr);
    return R::err(vk_err(r, "cannot allocate binding-set descriptor set"));
  }
  write_set(gpu, set, bindings);
  extra_pools_.push_back(pool);
  extra_sets_.push_back(set);
  return R::ok(static_cast<uint32_t>(extra_sets_.size()));
}

void Pipeline::drop_last_binding_set() {
  if (!device_ || extra_sets_.empty()) return;
  vkDestroyDescriptorPool(device_, extra_pools_.back(), nullptr);
  extra_pools_.pop_back();
  extra_sets_.pop_back();
}

namespace {
Status check_base(const Step& step) {
  if (step.base_x == 0) return Status::success();
  if (step.indirect != nullptr) return Status::fail("step starts at group " + std::to_string(step.base_x) + ", but its dispatch is indirect");
  if (!step.pipeline->dispatch_base()) {
    return Status::fail("step starts at group " + std::to_string(step.base_x) + ", but its pipeline was not made for that (Pipeline::create, dispatch_base)");
  }
  return Status::success();
}

uint32_t last_group(const Step& step) {
  const uint64_t n = uint64_t{step.base_x} + step.groups;
  return n > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(n);
}

}

Status validate_step(const Step& step) {
  if (!step.pipeline) return Status::fail("step has no pipeline");
  if (step.binding_set >= step.pipeline->binding_sets()) {
    return Status::fail("step uses binding set " + std::to_string(step.binding_set) +
                        "; the pipeline has " + std::to_string(step.pipeline->binding_sets()));
  }
  if (step.push_size != step.pipeline->push_bytes()) {
    return Status::fail("step carries " + std::to_string(step.push_size) +
                        " push bytes; the pipeline's push range is " +
                        std::to_string(step.pipeline->push_bytes()));
  }
  return check_base(step);
}

Result<double> Pipeline::dispatch_timed(const Gpu& gpu, uint32_t groups) const {
  if (auto ok = guard_dispatch(gpu, groups, 1, 1); !ok.ok()) {
    return Result<double>::err(std::move(ok.error));
  }
  VkQueryPoolCreateInfo qci{};
  qci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qci.queryCount = 2;
  VkQueryPool query_pool = VK_NULL_HANDLE;
  VkResult r = vkCreateQueryPool(gpu.device, &qci, nullptr, &query_pool);
  if (r != VK_SUCCESS) return Result<double>::err(vk_err(r, "cannot create query pool"));

  bool pending = false;
  auto st = detail::submit_sync(gpu, "dispatch_timed", [&](VkCommandBuffer cmd) {
    vkCmdResetQueryPool(cmd, query_pool, 0, 2);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set_, 0, nullptr);
    if (push_bytes_ > 0) {
      static const std::array<std::byte, MAX_PUSH_BYTES> zeros{};
      vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes_, zeros.data());
    }
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool, 0);
    vkCmdDispatch(cmd, groups, 1, 1);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool, 1);
  }, pending);
  if (!st.ok()) {
    if (!pending) vkDestroyQueryPool(gpu.device, query_pool, nullptr);
    return Result<double>::err(std::move(st.error));
  }

  uint64_t ts[2] = {0, 0};
  r = vkGetQueryPoolResults(gpu.device, query_pool, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
                            VK_QUERY_RESULT_64_BIT);
  vkDestroyQueryPool(gpu.device, query_pool, nullptr);
  if (r != VK_SUCCESS) return Result<double>::err(vk_err(r, "cannot read timestamps"));
  const double ticks = static_cast<double>(ts[1] > ts[0] ? ts[1] - ts[0] : 0);
  return Result<double>::ok(ticks * static_cast<double>(gpu.timestamp_period) / 1'000'000.0);
}

namespace {
std::string with_trail(std::string error, const Breadcrumbs& crumbs) {
  if (!crumbs.active()) return error;
  return error + "\n  how far it got:\n" + crumbs.trail();
}

void record_step(const Gpu& gpu, VkCommandBuffer cmd, const Step& step) {
  if (step.indirect != nullptr) {
    step.pipeline->record(gpu, cmd, step.groups, step.groups_y, step.indirect, step.binding_set, step.push.data());
  } else {
    step.pipeline->record_from(gpu, cmd, step.base_x, step.groups, step.groups_y, step.binding_set, step.push.data());
  }
}

std::string step_name(const Step& step, size_t i) {
  return step.label.empty() ? ("step " + std::to_string(i)) : step.label;
}

}

void record_sequence(const Gpu& gpu, VkCommandBuffer cmd, const std::vector<Step>& stages) {
  Breadcrumbs none;
  record_sequence(gpu, cmd, stages, none);
}

Status guard_steps(const Gpu& gpu, const std::vector<Step>& stages) {
  for (size_t i = 0; i < stages.size(); ++i) {
    const auto& step = stages[i];
    if (auto ok = validate_step(step); !ok.ok()) {
      return Status::fail("in '" + step_name(step, i) + "': " + ok.error);
    }
    if (step.indirect != nullptr) continue;
    if (auto ok = guard_dispatch(gpu, step.groups == 0 ? 0 : last_group(step), step.groups_y, 1); !ok.ok()) {
      return Status::fail("in '" + step_name(step, i) + "': " + ok.error);
    }
  }
  return Status::success();
}

namespace {
Status guard_run_steps(const Gpu& gpu, const std::vector<Step>& stages) {
  for (size_t i = 0; i < stages.size(); ++i) {
    const auto& step = stages[i];
    if (!step.pipeline || step.binding_set >= step.pipeline->binding_sets()) {
      return Status::fail("in '" + step_name(step, i) + "': " + validate_step(step).error);
    }
    if (auto ok = check_base(step); !ok.ok()) {
      return Status::fail("in '" + step_name(step, i) + "': " + ok.error);
    }
    if (step.indirect != nullptr) continue;
    const uint32_t x = step.groups == 0 ? 1 : last_group(step);
    const uint32_t y = step.groups_y < 1 ? 1 : step.groups_y;
    if (auto ok = guard_dispatch(gpu, x, y, 1); !ok.ok()) {
      return Status::fail("in '" + step_name(step, i) + "': " + ok.error);
    }
  }
  return Status::success();
}

}

void record_sequence(const Gpu& gpu, VkCommandBuffer cmd, const std::vector<Step>& stages,
                     Breadcrumbs& crumbs) {
  for (size_t i = 0; i < stages.size(); ++i) {
    const auto& step = stages[i];
    const std::string name =
        step.label.empty() ? ("step " + std::to_string(i)) : step.label;
    crumbs.started(cmd, name);
    record_step(gpu, cmd, step);
    crumbs.finished(cmd, name);
    if (i + 1 < stages.size()) {
      VkMemoryBarrier barrier{};
      barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                              VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                           0, 1, &barrier, 0, nullptr, 0, nullptr);
    }
  }
}

Result<std::vector<double>> run_sequence_timed(const Gpu& gpu, const std::vector<Step>& stages) {
  using R = Result<std::vector<double>>;
  if (stages.empty()) return R::ok({});
  if (auto ok = guard_steps(gpu, stages); !ok.ok()) return R::err(std::move(ok.error));
  const uint32_t n = static_cast<uint32_t>(stages.size()) + 1;

  VkQueryPoolCreateInfo qci{};
  qci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qci.queryCount = n;
  VkQueryPool query_pool = VK_NULL_HANDLE;
  VkResult r = vkCreateQueryPool(gpu.device, &qci, nullptr, &query_pool);
  if (r != VK_SUCCESS) return R::err(vk_err(r, "cannot create query pool"));

  auto crumbs_owner = std::make_unique<Breadcrumbs>();
  Breadcrumbs& crumbs = *crumbs_owner;
  (void)crumbs.begin(gpu, static_cast<uint32_t>(stages.size()) * 2 + 2);
  bool pending = false;
  auto st = detail::submit_sync(gpu, "run_sequence_timed", [&](VkCommandBuffer cmd) {
    vkCmdResetQueryPool(cmd, query_pool, 0, n);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool, 0);
    for (size_t i = 0; i < stages.size(); ++i) {
      const auto& step = stages[i];
      const std::string name =
          step.label.empty() ? ("step " + std::to_string(i)) : step.label;
      crumbs.started(cmd, name);
      record_step(gpu, cmd, step);
      crumbs.finished(cmd, name);
      if (i + 1 < stages.size()) {
        VkMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                 VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
      }
      vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool,
                          static_cast<uint32_t>(i) + 1);
    }
  }, pending);
  if (!st.ok()) {
    std::string error = with_trail(std::move(st.error), crumbs);
    if (!pending) {
      vkDestroyQueryPool(gpu.device, query_pool, nullptr);
    } else if (crumbs.active()) {
      (void)crumbs_owner.release();
    }
    return R::err(std::move(error));
  }

  std::vector<uint64_t> ts(n, 0);
  r = vkGetQueryPoolResults(gpu.device, query_pool, 0, n, ts.size() * sizeof(uint64_t), ts.data(),
                            sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
  vkDestroyQueryPool(gpu.device, query_pool, nullptr);
  if (r != VK_SUCCESS) return R::err(vk_err(r, "cannot read timestamps"));

  std::vector<double> out;
  out.reserve(stages.size());
  for (size_t i = 0; i < stages.size(); ++i) {
    const double ticks = static_cast<double>(ts[i + 1] > ts[i] ? ts[i + 1] - ts[i] : 0);
    out.push_back(ticks * static_cast<double>(gpu.timestamp_period) / 1e6);
  }
  return R::ok(std::move(out));
}

Result<double> run_sequence(const Gpu& gpu, const std::vector<Step>& stages) {
  if (auto ok = guard_run_steps(gpu, stages); !ok.ok()) {
    return Result<double>::err(std::move(ok.error));
  }
  VkQueryPoolCreateInfo qci{};
  qci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qci.queryCount = 2;
  VkQueryPool query_pool = VK_NULL_HANDLE;
  VkResult r = vkCreateQueryPool(gpu.device, &qci, nullptr, &query_pool);
  if (r != VK_SUCCESS) return Result<double>::err(vk_err(r, "cannot create query pool"));

  auto crumbs_owner = std::make_unique<Breadcrumbs>();
  Breadcrumbs& crumbs = *crumbs_owner;
  (void)crumbs.begin(gpu, static_cast<uint32_t>(stages.size()) * 2 + 2);
  bool pending = false;
  auto st = detail::submit_sync(gpu, "run_sequence", [&](VkCommandBuffer cmd) {
    vkCmdResetQueryPool(cmd, query_pool, 0, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool, 0);
    record_sequence(gpu, cmd, stages, crumbs);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool, 1);
  }, pending);
  if (!st.ok()) {
    std::string error = with_trail(std::move(st.error), crumbs);
    if (!pending) {
      vkDestroyQueryPool(gpu.device, query_pool, nullptr);
    } else if (crumbs.active()) {
      (void)crumbs_owner.release();
    }
    return Result<double>::err(std::move(error));
  }

  uint64_t ts[2] = {0, 0};
  r = vkGetQueryPoolResults(gpu.device, query_pool, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
                            VK_QUERY_RESULT_64_BIT);
  vkDestroyQueryPool(gpu.device, query_pool, nullptr);
  if (r != VK_SUCCESS) return Result<double>::err(vk_err(r, "cannot read timestamps"));
  const double ticks = static_cast<double>(ts[1] > ts[0] ? ts[1] - ts[0] : 0);
  return Result<double>::ok(ticks * static_cast<double>(gpu.timestamp_period) / 1'000'000.0);
}

Result<std::vector<uint32_t>> load_spirv(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return Result<std::vector<uint32_t>>::err("cannot read " + path);
  const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (f.bad()) return Result<std::vector<uint32_t>>::err("cannot read " + path);
  const size_t n = bytes.size();
  if (n < 20 || n % 4 != 0 || bytes.compare(0, 4, "\x03\x02\x23\x07", 4) != 0) {
    return Result<std::vector<uint32_t>>::err(path + " is not a SPIR-V module, or was not written to its end; compile the kernel again");
  }
  std::vector<uint32_t> words(n / 4);
  for (size_t i = 0; i < words.size(); ++i) {
    const auto byte = [&bytes](size_t at) { return static_cast<uint32_t>(static_cast<unsigned char>(bytes[at])); };
    words[i] = byte(i * 4) | (byte(i * 4 + 1) << 8) | (byte(i * 4 + 2) << 16) | (byte(i * 4 + 3) << 24);
  }
  return Result<std::vector<uint32_t>>::ok(std::move(words));
}

}
