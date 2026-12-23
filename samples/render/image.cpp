#include "image.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>

namespace {

float film_curve(float x) {
  x = std::max(x, 0.0f);
  return std::clamp(x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

uint8_t to_srgb(float x) {
  const float encoded = x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f;
  return static_cast<uint8_t>(std::lround(encoded * 255));
}

class BitWriter {
 public:
  std::vector<uint8_t> bytes;

  void bits(uint32_t value, int count) {
    pending_ |= static_cast<uint64_t>(value) << filled_;
    for (filled_ += count; filled_ >= 8; filled_ -= 8, pending_ >>= 8) bytes.push_back(static_cast<uint8_t>(pending_));
  }
  void flush() {
    if (filled_ > 0) bits(0, 8 - filled_);
  }

 private:
  uint64_t pending_ = 0;
  int filled_ = 0;
};

class HuffmanCode {
 public:
  std::vector<int> length;

  HuffmanCode(std::vector<uint32_t> frequency, int longest) : length(frequency.size()), code_(frequency.size()) {
    while (!assign_lengths(frequency, longest)) {
      for (uint32_t& f : frequency) f = f ? f / 2 + 1 : 0;
    }
    uint32_t next = 0;
    for (int bits = 1; bits <= longest; ++bits, next <<= 1) {
      for (size_t i = 0; i < length.size(); ++i) {
        if (length[i] == bits) code_[i] = reversed(next++, bits);
      }
    }
  }

  void write(BitWriter& out, size_t symbol) const { out.bits(code_[symbol], length[symbol]); }

 private:
  std::vector<uint32_t> code_;

  static uint32_t reversed(uint32_t code, int bits) {
    uint32_t r = 0;
    for (int i = 0; i < bits; ++i) r |= (code >> i & 1) << (bits - 1 - i);
    return r;
  }

  bool assign_lengths(const std::vector<uint32_t>& frequency, int longest) {
    using Item = std::pair<uint64_t, size_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    std::vector<size_t> parent(frequency.size());
    for (size_t i = 0; i < frequency.size(); ++i) {
      if (frequency[i]) open.push({frequency[i], i});
    }
    while (open.size() > 1) {
      const Item a = open.top();
      open.pop();
      const Item b = open.top();
      open.pop();
      parent[a.second] = parent[b.second] = parent.size();
      open.push({a.first + b.first, parent.size()});
      parent.push_back(0);
    }
    const size_t root = open.empty() ? 0 : open.top().second;
    std::vector<int> depth(parent.size());
    for (size_t i = parent.size(); i-- > 0;) {
      if (i != root && parent[i]) depth[i] = depth[parent[i]] + 1;
    }
    for (size_t i = 0; i < frequency.size(); ++i) length[i] = frequency[i] ? std::max(depth[i], 1) : 0;
    return *std::max_element(length.begin(), length.end()) <= longest;
  }
};

struct Token {
  uint16_t length = 0;
  uint16_t value = 0;
};

struct Range {
  int symbol = 0, extra_bits = 0;
  uint32_t extra = 0;
};

Range length_range(int length) {
  if (length == 258) return {285, 0, 0};
  const int n = length - 3;
  int bits = 0;
  while (n >> bits >= 8) ++bits;
  return {257 + 4 * bits + (n >> bits), bits, static_cast<uint32_t>(n & ((1 << bits) - 1))};
}

Range distance_range(int distance) {
  const int n = distance - 1;
  int bits = 0;
  while (n >> bits >= 4) ++bits;
  return {2 * bits + (n >> bits), bits, static_cast<uint32_t>(n & ((1 << bits) - 1))};
}

std::vector<Token> find_repeats(const std::vector<uint8_t>& data) {
  constexpr int kWindow = 32768, kTries = 24, kShortest = 4, kLongest = 258;
  const int size = static_cast<int>(data.size());
  std::vector<int> newest(1 << 15, -1), older(data.size(), -1);
  const auto slot = [&](int i) {
    return (data[i] * 506832829u + data[i + 1] * 2654435761u + data[i + 2] * 40503u + data[i + 3] * 69069u) >> 17;
  };
  std::vector<Token> tokens;
  for (int i = 0; i < size;) {
    int best = 0, from = 0;
    if (i + kShortest <= size) {
      const int limit = std::min(kLongest, size - i);
      int tries = kTries;
      for (int j = newest[slot(i)]; j >= 0 && i - j <= kWindow - 1 && tries-- > 0; j = older[j]) {
        int n = 0;
        while (n < limit && data[i + n] == data[j + n]) ++n;
        if (n > best) best = n, from = j;
      }
    }
    if (best < kShortest) best = 0;
    tokens.push_back(best ? Token{static_cast<uint16_t>(best), static_cast<uint16_t>(i - from)} : Token{0, data[i]});
    for (const int end = i + std::max(best, 1); i < end; ++i) {
      if (i + kShortest > size) continue;
      older[i] = newest[slot(i)];
      newest[slot(i)] = i;
    }
  }
  return tokens;
}

void write_block(BitWriter& out, const Token* tokens, size_t count, bool last) {
  constexpr size_t kLiterals = 286, kDistances = 30, kEnd = 256;
  static constexpr int kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  std::vector<uint32_t> literals(kLiterals), distances(kDistances), lengths(19);
  literals[kEnd] = 1;
  distances[0] = 1;
  for (size_t i = 0; i < count; ++i) {
    ++literals[tokens[i].length ? length_range(tokens[i].length).symbol : tokens[i].value];
    if (tokens[i].length) ++distances[distance_range(tokens[i].value).symbol];
  }
  const HuffmanCode literal_code(literals, 15), distance_code(distances, 15);
  std::vector<int> all = literal_code.length;
  all.insert(all.end(), distance_code.length.begin(), distance_code.length.end());
  for (const int n : all) ++lengths[n];
  const HuffmanCode length_code(lengths, 7);

  out.bits(last ? 1 : 0, 1);
  out.bits(2, 2);
  out.bits(kLiterals - 257, 5);
  out.bits(kDistances - 1, 5);
  out.bits(19 - 4, 4);
  for (const int i : kOrder) out.bits(length_code.length[i], 3);
  for (const int n : all) length_code.write(out, n);
  for (size_t i = 0; i < count; ++i) {
    if (!tokens[i].length) {
      literal_code.write(out, tokens[i].value);
      continue;
    }
    const Range length = length_range(tokens[i].length), distance = distance_range(tokens[i].value);
    literal_code.write(out, length.symbol);
    out.bits(length.extra, length.extra_bits);
    distance_code.write(out, distance.symbol);
    out.bits(distance.extra, distance.extra_bits);
  }
  literal_code.write(out, kEnd);
}

uint32_t adler32(const std::vector<uint8_t>& data) {
  uint32_t a = 1, b = 0;
  for (const uint8_t byte : data) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}

uint32_t crc32(const uint8_t* data, size_t size) {
  uint32_t crc = ~0u;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
  }
  return ~crc;
}

void put_u32(std::vector<uint8_t>& out, uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(v >> shift));
}

void put_chunk(std::vector<uint8_t>& file, const char (&name)[5], const std::vector<uint8_t>& data) {
  put_u32(file, static_cast<uint32_t>(data.size()));
  const size_t start = file.size();
  file.insert(file.end(), name, name + 4);
  file.insert(file.end(), data.begin(), data.end());
  put_u32(file, crc32(file.data() + start, file.size() - start));
}

int paeth(int left, int up, int corner) {
  const int p = left + up - corner, a = std::abs(p - left), b = std::abs(p - up), c = std::abs(p - corner);
  return a <= b && a <= c ? left : b <= c ? up : corner;
}

std::vector<uint8_t> filter_rows(uint32_t width, uint32_t height, const std::vector<uint8_t>& rgb) {
  const size_t stride = size_t{width} * 3;
  std::vector<uint8_t> out;
  out.reserve((stride + 1) * height);
  for (size_t y = 0; y < height; ++y) {
    std::array<std::vector<uint8_t>, 5> rows;
    std::array<uint64_t, 5> cost{};
    for (size_t x = 0; x < stride; ++x) {
      const uint8_t* at = &rgb[y * stride + x];
      const int left = x >= 3 ? at[-3] : 0, up = y ? at[-static_cast<ptrdiff_t>(stride)] : 0;
      const int corner = x >= 3 && y ? at[-static_cast<ptrdiff_t>(stride) - 3] : 0;
      const int guess[5] = {0, left, up, (left + up) / 2, paeth(left, up, corner)};
      for (size_t f = 0; f < 5; ++f) {
        rows[f].push_back(static_cast<uint8_t>(*at - guess[f]));
        cost[f] += std::abs(static_cast<int8_t>(rows[f].back()));
      }
    }
    const size_t best = static_cast<size_t>(std::min_element(cost.begin(), cost.end()) - cost.begin());
    out.push_back(static_cast<uint8_t>(best));
    out.insert(out.end(), rows[best].begin(), rows[best].end());
  }
  return out;
}

}

std::vector<uint8_t> develop(const std::vector<std::array<float, 4>>& sum, uint32_t samples, float exposure) {
  std::vector<uint8_t> rgb;
  rgb.reserve(sum.size() * 3);
  for (const auto& pixel : sum) {
    for (int c = 0; c < 3; ++c) rgb.push_back(to_srgb(film_curve(pixel[c] / samples * exposure)));
  }
  return rgb;
}

std::vector<uint8_t> zlib_compress(const std::vector<uint8_t>& data) {
  constexpr size_t kBlock = 60000;
  BitWriter out;
  out.bytes = {0x78, 0x9C};
  const std::vector<Token> tokens = find_repeats(data);
  size_t start = 0;
  do {
    const size_t count = std::min(kBlock, tokens.size() - start);
    write_block(out, tokens.data() + start, count, start + count == tokens.size());
    start += count;
  } while (start < tokens.size());
  out.flush();
  put_u32(out.bytes, adler32(data));
  return std::move(out.bytes);
}

void write_png(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& rgb) {
  std::vector<uint8_t> file{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  std::vector<uint8_t> header;
  put_u32(header, width);
  put_u32(header, height);
  header.insert(header.end(), {8, 2, 0, 0, 0});
  put_chunk(file, "IHDR", header);
  put_chunk(file, "sRGB", {0});
  put_chunk(file, "IDAT", zlib_compress(filter_rows(width, height, rgb)));
  put_chunk(file, "IEND", {});
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
  if (!out.flush()) throw std::runtime_error("cannot write " + path);
}
