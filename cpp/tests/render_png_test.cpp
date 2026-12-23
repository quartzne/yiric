#include "../../samples/render/image.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

void require(bool ok, const char* what) {
  if (!ok) throw std::runtime_error(what);
}

class Inflater {
 public:
  explicit Inflater(const Bytes& in) : in_(in) {}

  Bytes run() {
    require(in_.size() > 6 && in_[0] == 0x78 && (in_[0] * 256 + in_[1]) % 31 == 0, "zlib header");
    at_ = 16;
    for (bool last = false; !last;) {
      last = bits(1) != 0;
      require(bits(2) == 2, "a block with its own codes");
      block();
    }
    at_ = (at_ + 7) / 8 * 8;
    uint32_t a = 1, b = 0, stored = 0;
    for (const uint8_t byte : out_) a = (a + byte) % 65521, b = (b + a) % 65521;
    for (int i = 0; i < 4; ++i) stored = stored << 8 | bits(8);
    require(stored == (b << 16 | a), "adler32");
    require(at_ == in_.size() * 8, "nothing after the checksum");
    return out_;
  }

 private:
  struct Code {
    std::array<int, 16> count{};
    std::vector<int> symbols;

    explicit Code(const std::vector<int>& lengths) {
      int room = 1;
      for (int n = 1; n < 16; ++n) {
        for (size_t i = 0; i < lengths.size(); ++i) {
          if (lengths[i] == n) symbols.push_back(static_cast<int>(i)), ++count[n];
        }
        room = room * 2 - count[n];
        require(room >= 0, "a code with too many short words");
      }
      require(room == 0 || symbols.size() == 1, "a code with unused words");
    }
  };

  const Bytes& in_;
  Bytes out_;
  size_t at_ = 0;

  uint32_t bits(int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i, ++at_) {
      require(at_ < in_.size() * 8, "the data ends too early");
      v |= static_cast<uint32_t>(in_[at_ / 8] >> (at_ % 8) & 1) << i;
    }
    return v;
  }

  int symbol(const Code& code) {
    int word = 0, first = 0, index = 0;
    for (int n = 1; n < 16; ++n) {
      word |= static_cast<int>(bits(1));
      if (word - first < code.count[n]) return code.symbols[index + word - first];
      index += code.count[n];
      first = (first + code.count[n]) * 2;
      word *= 2;
    }
    throw std::runtime_error("an unknown code word");
  }

  void block() {
    static constexpr int kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    static constexpr int kLength[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr int kLengthBits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr int kDistance[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    const size_t literals = bits(5) + 257, distances = bits(5) + 1, given = bits(4) + 4;
    std::vector<int> lengths(19);
    for (size_t i = 0; i < given; ++i) lengths[kOrder[i]] = static_cast<int>(bits(3));
    const Code length_code(lengths);
    std::vector<int> all;
    while (all.size() < literals + distances) {
      const int s = symbol(length_code);
      if (s < 16) all.push_back(s);
      else if (s == 16) { const int last = all.at(all.size() - 1); all.insert(all.end(), bits(2) + 3, last); }
      else all.insert(all.end(), s == 17 ? bits(3) + 3 : bits(7) + 11, 0);
    }
    const Code literal_code({all.begin(), all.begin() + static_cast<std::ptrdiff_t>(literals)});
    const Code distance_code({all.begin() + static_cast<std::ptrdiff_t>(literals), all.end()});
    for (int s; (s = symbol(literal_code)) != 256;) {
      if (s < 256) {
        out_.push_back(static_cast<uint8_t>(s));
        continue;
      }
      require(s <= 285, "a known length");
      const uint32_t length = kLength[s - 257] + bits(kLengthBits[s - 257]);
      const int d = symbol(distance_code);
      require(d < 30, "a known distance");
      const size_t distance = kDistance[d] + bits(d < 4 ? 0 : d / 2 - 1);
      require(distance <= out_.size() && distance <= 32768, "a distance inside the data");
      for (uint32_t i = 0; i < length; ++i) out_.push_back(out_[out_.size() - distance]);
    }
  }
};

uint32_t u32(const Bytes& b, size_t at) {
  return static_cast<uint32_t>(b.at(at)) << 24 | b.at(at + 1) << 16 | b.at(at + 2) << 8 | b.at(at + 3);
}

uint32_t crc_of(const Bytes& b, size_t at, size_t size) {
  uint32_t crc = ~0u;
  for (size_t i = 0; i < size; ++i) {
    crc ^= b.at(at + i);
    for (int k = 0; k < 8; ++k) crc = crc & 1 ? crc >> 1 ^ 0xEDB88320u : crc >> 1;
  }
  return ~crc;
}

int nearest_of(int a, int b, int c) {
  const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  return pb <= pc ? b : c;
}

Bytes read_png(const std::string& path, uint32_t width, uint32_t height) {
  std::ifstream in(path, std::ios::binary);
  const Bytes file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  require(file.size() > 8 && file[0] == 0x89 && std::string(file.begin() + 1, file.begin() + 4) == "PNG", "signature");
  Bytes data;
  std::string names;
  for (size_t at = 8; at < file.size();) {
    const size_t size = u32(file, at);
    const std::string name(file.begin() + static_cast<std::ptrdiff_t>(at) + 4, file.begin() + static_cast<std::ptrdiff_t>(at) + 8);
    require(crc_of(file, at + 4, size + 4) == u32(file, at + 8 + size), "crc32");
    if (name == "IHDR") {
      require(size == 13 && u32(file, at + 8) == width && u32(file, at + 12) == height, "size of the picture");
      require(file[at + 16] == 8 && file[at + 17] == 2 && file[at + 20] == 0, "8-bit RGB");
    }
    if (name == "IDAT") data.insert(data.end(), file.begin() + static_cast<std::ptrdiff_t>(at) + 8, file.begin() + static_cast<std::ptrdiff_t>(at + 8 + size));
    names += name + " ";
    at += size + 12;
  }
  require(names == "IHDR sRGB IDAT IEND ", "order of the chunks");

  const Bytes rows = Inflater(data).run();
  const size_t stride = size_t{width} * 3;
  require(rows.size() == (stride + 1) * height, "size of the rows");
  Bytes rgb(stride * height);
  for (size_t y = 0; y < height; ++y) {
    const uint8_t filter = rows[y * (stride + 1)];
    require(filter < 5, "a known filter");
    for (size_t x = 0; x < stride; ++x) {
      const int a = x >= 3 ? rgb[y * stride + x - 3] : 0, b = y ? rgb[(y - 1) * stride + x] : 0;
      const int c = x >= 3 && y ? rgb[(y - 1) * stride + x - 3] : 0;
      const int guess[5] = {0, a, b, (a + b) / 2, nearest_of(a, b, c)};
      rgb[y * stride + x] = static_cast<uint8_t>(rows[y * (stride + 1) + 1 + x] + guess[filter]);
    }
  }
  return rgb;
}

template <class Pixel>
void round_trip(const char* what, uint32_t width, uint32_t height, Pixel pixel) {
  Bytes rgb;
  for (uint32_t i = 0; i < width * height * 3; ++i) rgb.push_back(static_cast<uint8_t>(pixel(i)));
  const std::string path = std::string("render_png_test_") + what + ".png";
  write_png(path, width, height, rgb);
  const bool same = read_png(path, width, height) == rgb;
  std::remove(path.c_str());
  require(same, what);
}

}

int main() {
  try {
    uint32_t noise = 1;
    const auto random = [&](uint32_t) { return (noise = noise * 1664525 + 1013904223) >> 24; };
    round_trip("one_pixel", 1, 1, [](uint32_t) { return 200; });
    round_trip("one_color", 640, 200, [](uint32_t i) { return i % 3 * 90; });
    round_trip("gradient", 211, 97, [](uint32_t i) { return i / 211 + i % 3; });
    round_trip("noise", 256, 256, random);
    round_trip("mixed", 333, 120, [&](uint32_t i) { return i % 1000 < 700 ? i / 999 : random(i) & 15; });

    Bytes steep;
    for (uint32_t symbol = 0, a = 1, b = 1; symbol < 24; ++symbol, b += a, a = b - a) steep.insert(steep.end(), a, static_cast<uint8_t>(symbol));
    for (size_t i = steep.size(); i-- > 1;) std::swap(steep[i], steep[(random(0) << 16 | random(0) << 8 | random(0)) % (i + 1)]);
    require(Inflater(zlib_compress(steep)).run() == steep, "long code words");

    const auto rgb = develop({{0, 0, 0, 0}, {4e6f, 4e6f, 4e6f, 0}, {-1, 0, 2, 0}}, 2, 1);
    require(rgb.size() == 9 && rgb[0] == 0 && rgb[3] == 255 && rgb[6] == 0, "develop");
  } catch (const std::exception& e) {
    std::fprintf(stderr, "render_png_test: %s\n", e.what());
    return 1;
  }
  std::puts("render_png_test: ok");
  return 0;
}
