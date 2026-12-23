#if defined(__SANITIZE_ADDRESS__) || defined(__MINGW32__) || defined(__APPLE__)
#define YIRI_POOL_OFF 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define YIRI_POOL_OFF 1
#endif
#endif

#ifndef YIRI_POOL_OFF

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace {

constexpr size_t kMax = 1000;
constexpr size_t kClasses = kMax / 16 + 1;
constexpr uint64_t kLarge = kClasses;
constexpr size_t kFirst = 8 * 1024;
constexpr size_t kChunk = 256 * 1024;

struct Node {
  Node* next;
};

struct Pool {
  Node* free_[kClasses];
  char* cur;
  char* end;
  size_t chunk;
};

thread_local Pool pool;

uint64_t& kind_of(void* p) { return static_cast<uint64_t*>(p)[-1]; }

void* get(size_t n) {
  for (;;) {
    if (void* p = std::malloc(n)) return p;
    std::new_handler h = std::get_new_handler();
    if (!h) throw std::bad_alloc();
    h();
  }
}

void* carve(size_t k) {
  const size_t n = 16 * k + 16;
  if (static_cast<size_t>(pool.end - pool.cur) < n) {
    pool.chunk = pool.chunk == 0 ? kFirst : pool.chunk < kChunk ? pool.chunk * 2 : kChunk;
    pool.cur = static_cast<char*>(get(pool.chunk)) + 8;
    pool.end = pool.cur + (pool.chunk - 8);
  }
  void* p = pool.cur + 8;
  pool.cur += n;
  kind_of(p) = k;
  return p;
}

}

void* operator new(size_t n) {
  if (n <= kMax) {
    const size_t k = (n + 7) / 16;
    if (Node* f = pool.free_[k]) {
      pool.free_[k] = f->next;
      return f;
    }
    return carve(k);
  }
  if (n > SIZE_MAX - 16) throw std::bad_alloc();
  void* p = static_cast<char*>(get(n + 16)) + 16;
  kind_of(p) = kLarge;
  return p;
}

void operator delete(void* p) noexcept {
  if (!p) return;
  const uint64_t k = kind_of(p);
  if (k == kLarge) {
    std::free(static_cast<char*>(p) - 16);
    return;
  }
  Node* f = static_cast<Node*>(p);
  f->next = pool.free_[k];
  pool.free_[k] = f;
}

void operator delete(void* p, size_t) noexcept { operator delete(p); }

#endif
