#pragma once

#include "yiri/runtime_vk.hpp"

#include <functional>
#include <string>

namespace yiri::vk::detail {
Status submit_sync(const Gpu& gpu, const char* label,
                   const std::function<void(VkCommandBuffer)>& record, bool& pending);

std::string trace_hint(const Gpu& gpu);

}
