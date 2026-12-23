#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#endif

void operator delete(void* p, size_t n) noexcept;

namespace {

int g_fail = 0;

void check(bool ok, const char* what) {
  std::cout << (ok ? "ok   " : "FAIL ") << what << "\n";
  if (!ok) g_fail++;
}

struct Block {
  unsigned char* p;
  size_t n;
  unsigned char mark;
};

bool whole(const Block& b) {
  for (size_t i = 0; i < b.n; i++)
    if (b.p[i] != b.mark) return false;
  return true;
}

bool churn(uint32_t seed, int rounds) {
  std::vector<Block> live;
  bool ok = true;
  uint32_t r = seed;
  auto next = [&r] { return r = r * 1664525u + 1013904223u, r >> 8; };
  for (int i = 0; i < rounds; i++) {
    if (live.size() < 200 || next() % 2 == 0) {
      const size_t n = next() % 8 == 0 ? next() % 9000 : next() % 1100;
      Block b{static_cast<unsigned char*>(::operator new(n)), n, static_cast<unsigned char>(next())};
      ok = ok && reinterpret_cast<uintptr_t>(b.p) % 16 == 0;
      std::memset(b.p, b.mark, n);
      live.push_back(b);
    } else {
      const size_t k = next() % live.size();
      ok = ok && whole(live[k]);
      if (next() % 2 == 0) {
        ::operator delete(live[k].p);
      } else {
        ::operator delete(live[k].p, live[k].n);
      }
      live[k] = live.back();
      live.pop_back();
    }
  }
  for (const Block& b : live) {
    ok = ok && whole(b);
    ::operator delete(b.p);
  }
  return ok;
}

}

int main() {
  check(churn(1, 200000), "blocks are 16-byte aligned and never overlap");
  {
    void* a = ::operator new(0);
    void* b = ::operator new(0);
    check(a && b && a != b, "new(0) gives distinct blocks");
    ::operator delete(a);
    ::operator delete(b);
    ::operator delete(nullptr);
  }
  {
    bool ok[4] = {};
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; i++) ts.emplace_back([&ok, i] { ok[i] = churn(100u + i, 50000); });
    for (auto& t : ts) t.join();
    check(ok[0] && ok[1] && ok[2] && ok[3], "four threads at once");
  }
  {
    std::vector<std::unique_ptr<std::string>> made;
    std::thread([&made] {
      for (int i = 0; i < 5000; i++) made.push_back(std::make_unique<std::string>(40 + i % 300, static_cast<char>('a' + i % 26)));
    }).join();
    bool ok = true;
    for (int i = 0; i < 5000; i++) ok = ok && *made[i] == std::string(40 + i % 300, static_cast<char>('a' + i % 26));
    std::thread([&made] {
      for (size_t i = 0; i < made.size(); i += 2) made[i].reset();
      for (size_t i = 0; i < made.size(); i += 2) made[i] = std::make_unique<std::string>(60, 'z');
    }).join();
    for (int i = 0; i < 5000; i++) ok = ok && *made[i] == (i % 2 ? std::string(40 + i % 300, static_cast<char>('a' + i % 26)) : std::string(60, 'z'));
    check(ok, "memory that crosses threads");
  }
#if defined(_WIN32) && !defined(YIRI_ASAN)
  {
    auto committed = [] {
      PROCESS_MEMORY_COUNTERS m{};
      GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m);
      return m.PagefileUsage;
    };
    static volatile char sink;
    const size_t before = committed();
    for (int i = 0; i < 400; i++) {
      std::thread([] {
        const std::string line(100, 'x');
        sink = line.back();
      }).join();
    }
    check(sink == 'x' && committed() < before + 30 * 1024 * 1024, "400 threads that read a line each leave less than 30 MB");
  }
#endif
  {
    bool ok = true;
    for (int i = 1; i < 60; i++) {
      const std::string line(static_cast<size_t>(i) * 90, 'g');
      std::istringstream in(line + "\nrest");
      std::string got;
      std::getline(in, got);
      std::ostringstream out;
      out << got << i;
      ok = ok && got == line && out.str() == line + std::to_string(i);
    }
    check(ok, "strings that the standard library made");
  }
  {
    struct alignas(64) Wide {
      char c[64];
    };
    std::vector<std::unique_ptr<Wide>> ws;
    bool ok = true;
    for (int i = 0; i < 50; i++) {
      ws.push_back(std::make_unique<Wide>());
      ok = ok && reinterpret_cast<uintptr_t>(ws.back().get()) % 64 == 0;
    }
    check(ok, "types with a larger alignment");
  }
#ifndef YIRI_ASAN
  {
    bool threw = false;
    volatile size_t huge = SIZE_MAX - 8;
    try {
      ::operator delete(::operator new(huge));
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    volatile size_t big = SIZE_MAX / 2;
    check(threw && ::operator new(big, std::nothrow) == nullptr, "a size that nobody has: bad_alloc, and null for nothrow");
  }
#endif
  std::cout << (g_fail ? "pool_alloc_test: FAILED" : "pool_alloc_test: all passed") << "\n";
  return g_fail ? 1 : 0;
}
