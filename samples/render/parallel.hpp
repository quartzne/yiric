#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

template <class Work>
void in_parallel(uint32_t count, const Work& work) {
  std::atomic<uint32_t> next = 0;
  std::vector<std::thread> threads;
  for (uint32_t t = std::clamp(std::thread::hardware_concurrency(), 1u, 12u); t > 0; --t) {
    threads.emplace_back([&] {
      for (uint32_t i = next++; i < count; i = next++) work(i);
    });
  }
  for (std::thread& t : threads) t.join();
}
