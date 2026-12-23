#pragma once

#include <cstdint>

namespace yiri::detail {
inline uint32_t div_ceil(uint32_t n, uint32_t group) {
  if (group == 0) return 0;
  return n / group + (n % group != 0 ? 1u : 0u);
}

}
