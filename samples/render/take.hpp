#pragma once

#include <yiri/runtime_vk.hpp>

#include <stdexcept>
#include <utility>

template <class T>
T take(yiri::vk::Result<T> result) {
  if (!result.ok()) throw std::runtime_error(result.error);
  return std::move(result.value);
}
