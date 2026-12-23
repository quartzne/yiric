#include "yiri/bench.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace {

int g_failed = 0;

#define CHECK(expr)                                                       \
  do {                                                                    \
    if (!(expr)) {                                                        \
      std::printf("fail: %s (%s:%d)\n", #expr, __FILE__, __LINE__);       \
      ++g_failed;                                                         \
    }                                                                     \
  } while (0)

float noise(std::uint32_t i) {
  std::uint32_t s = i * 747796405u + 2891336453u;
  std::uint32_t w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
  w = (w >> 22u) ^ w;
  return static_cast<float>(w & 0x00FFFFFFu) / 16777216.0f - 0.5f;
}

constexpr std::size_t N = 1u << 20;

void identical_means_agree() {
  std::vector<float> a(N);
  std::vector<float> b(N);
  for (std::size_t i = 0; i < N; ++i) {
    const float base = 0.5f + 0.25f * noise(static_cast<std::uint32_t>(i));
    a[i] = base + 0.30f * noise(static_cast<std::uint32_t>(i) + 1000000u);
    b[i] = base + 0.30f * noise(static_cast<std::uint32_t>(i) + 2000000u);
  }
  const auto e = yiri::bench::compare_outputs(a.data(), b.data(), N);
  CHECK(e.over_tolerance > N / 2);
  CHECK(e.max_diff > 0.1f);
  CHECK(e.agrees_in_mean());
}

void dropped_tail_disagrees() {
  std::vector<float> a(N);
  std::vector<float> b(N);
  for (std::size_t i = 0; i < N; ++i) {
    const float base = 0.5f + 0.25f * noise(static_cast<std::uint32_t>(i));
    a[i] = base + 0.30f * noise(static_cast<std::uint32_t>(i) + 1000000u);
    b[i] = (i < (N * 4) / 5) ? base + 0.30f * noise(static_cast<std::uint32_t>(i) + 2000000u)
                             : 0.0f;
  }
  const auto e = yiri::bench::compare_outputs(a.data(), b.data(), N);
  CHECK(!e.agrees_in_mean());
}

void mean_test_sensitivity() {
  std::vector<float> a(N, 0.5f);

  std::vector<float> one(N, 0.5f);
  one[N / 2] = 0.0f;
  const auto e1 = yiri::bench::compare_outputs(a.data(), one.data(), N);
  CHECK(e1.over_tolerance == 1);
  CHECK(e1.agrees_in_mean());

  std::vector<float> hundred(N, 0.5f);
  for (std::size_t i = 0; i < 100; ++i) hundred[i * 977] = 0.0f;
  const auto e100 = yiri::bench::compare_outputs(a.data(), hundred.data(), N);
  CHECK(e100.over_tolerance == 100);
  CHECK(!e100.agrees_in_mean());
}

void byte_identical_agrees() {
  std::vector<float> a(N);
  for (std::size_t i = 0; i < N; ++i) a[i] = 0.25f * noise(static_cast<std::uint32_t>(i));
  const auto e = yiri::bench::compare_outputs(a.data(), a.data(), N);
  CHECK(e.over_tolerance == 0);
  CHECK(e.max_diff == 0.0f);
  CHECK(e.mean_diff == 0.0);
  CHECK(e.agrees_in_mean());
}

void empty_is_not_a_crash() {
  const auto e = yiri::bench::compare_outputs(nullptr, nullptr, 0);
  CHECK(e.count == 0);
  CHECK(e.agrees_in_mean());
}

void one_sided_nan_is_over_tolerance() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  std::vector<float> a(N, 0.5f);

  std::vector<float> b = a;
  b[N / 3] = nan;
  const auto eb = yiri::bench::compare_outputs(a.data(), b.data(), N);
  CHECK(eb.over_tolerance == 1);
  CHECK(eb.not_bit_identical == 1);
  CHECK(eb.max_diff == inf);

  const auto ea = yiri::bench::compare_outputs(b.data(), a.data(), N);
  CHECK(ea.over_tolerance == 1);

  std::vector<float> c = a;
  c[N / 3] = inf;
  const auto ec = yiri::bench::compare_outputs(b.data(), c.data(), N);
  CHECK(ec.over_tolerance == 1);

  CHECK(!eb.agrees_stochastically());
}

void both_nan_is_not_a_disagreement() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  std::vector<float> a(N, 0.5f);
  a[7] = nan;
  const auto same = yiri::bench::compare_outputs(a.data(), a.data(), N);
  CHECK(same.over_tolerance == 0);
  CHECK(same.not_bit_identical == 0);

  std::vector<float> b = a;
  std::uint32_t bits = 0;
  std::memcpy(&bits, &nan, sizeof(bits));
  bits |= 0x80000000u;
  std::memcpy(&b[7], &bits, sizeof(bits));
  CHECK(std::isnan(b[7]));
  const auto e = yiri::bench::compare_outputs(a.data(), b.data(), N);
  CHECK(e.over_tolerance == 0);
  CHECK(e.not_bit_identical == 1);
}

void permutation_is_caught() {
  std::vector<float> a(N);
  for (std::size_t i = 0; i < N; ++i) {
    const float across = static_cast<float>(i) / static_cast<float>(N);
    a[i] = 0.1f + 0.8f * across + 0.05f * noise(static_cast<std::uint32_t>(i));
  }
  std::vector<float> b(N);
  for (std::size_t i = 0; i < N; ++i) b[i] = a[(i + N / 2) % N];

  const auto e = yiri::bench::compare_outputs(a.data(), b.data(), N);
  CHECK(e.agrees_in_mean());
  CHECK(!e.agrees_stochastically());
  CHECK(e.worst_tile_bias > 1.0);
}

void tiles_accept_noise() {
  std::vector<float> a(N);
  std::vector<float> b(N);
  for (std::size_t i = 0; i < N; ++i) {
    const float base = 0.5f + 0.25f * noise(static_cast<std::uint32_t>(i));
    a[i] = base + 0.30f * noise(static_cast<std::uint32_t>(i) + 1000000u);
    b[i] = base + 0.30f * noise(static_cast<std::uint32_t>(i) + 2000000u);
  }
  const auto e = yiri::bench::compare_outputs(a.data(), b.data(), N);
  CHECK(e.agrees_stochastically());
}

void group_counts_do_not_wrap() {
  using yiri::bench::div_ceil_u32;
  CHECK(div_ceil_u32(0, 64) == 0);
  CHECK(div_ceil_u32(65, 64) == 2);
  CHECK(div_ceil_u32(5, 0) == 0);
  CHECK(div_ceil_u32(UINT32_MAX, 64) == 0x4000000u);
  CHECK(div_ceil_u32(UINT32_MAX - 63, 64) == 0x3FFFFFFu);
}

}

int main() {
  identical_means_agree();
  dropped_tail_disagrees();
  mean_test_sensitivity();
  permutation_is_caught();
  tiles_accept_noise();
  byte_identical_agrees();
  empty_is_not_a_crash();
  one_sided_nan_is_over_tolerance();
  both_nan_is_not_a_disagreement();
  group_counts_do_not_wrap();
  if (g_failed) {
    std::printf("%d check(s) failed\n", g_failed);
    return 1;
  }
  std::printf("equivalence: all checks passed\n");
  return 0;
}
