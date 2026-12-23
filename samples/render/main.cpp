#include "image.hpp"
#include "renderer.hpp"
#include "scene.hpp"
#include "take.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace {

constexpr const char* kUsage =
    "usage: yiri_render [options]\n"
    "  --scene NAME     pool (default) or europa\n"
    "  --size WxH       size of the picture, at most 8192x8192; default 1280x720\n"
    "  --samples N      paths per pixel, at most 1048576; default 256\n"
    "  --schedule NAME  megakernel (default), wavefront, or both to compare them\n"
    "  --furnace        render the shapes in a white world, as a check\n"
    "  -o FILE          name of the PNG file; default render.png\n"
    "  --help           print this text\n";

struct Options {
  uint32_t width = 1280, height = 720, samples = 256;
  std::string scene = "pool";
  std::string schedule = "megakernel";
  std::string output = "render.png";
  bool furnace = false;
  bool help = false;
};

bool parse_number(std::string_view text, uint32_t limit, uint32_t& out) {
  uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + static_cast<uint64_t>(c - '0');
    if (value > limit) return false;
  }
  out = static_cast<uint32_t>(value);
  return value > 0;
}

Options parse_options(int argc, char** argv) {
  Options o;
  const auto want = [](bool good, std::string_view name, const char* wanted, std::string_view value) {
    if (!good) throw std::invalid_argument(std::string(name) + " needs " + wanted + ", not '" + std::string(value) + "'");
  };
  for (int i = 1; i < argc; ++i) {
    const std::string_view name = argv[i];
    if (name == "--furnace") {
      o.furnace = true;
      continue;
    }
    if (name == "--help" || name == "-h") {
      o.help = true;
      continue;
    }
    if (name != "--scene" && name != "--size" && name != "--samples" && name != "--schedule" && name != "-o") {
      throw std::invalid_argument("unknown option '" + std::string(name) + "'");
    }
    if (i + 1 == argc) throw std::invalid_argument(std::string(name) + " needs a value");
    const std::string_view value = argv[++i];
    if (name == "--scene") {
      want(value == "pool" || value == "europa", name, "pool or europa", value);
      o.scene = value;
    } else if (name == "--size") {
      const size_t x = value.find('x');
      want(x != std::string_view::npos && parse_number(value.substr(0, x), 8192, o.width) &&
               parse_number(value.substr(x + 1), 8192, o.height),
           name, "two numbers from 1 to 8192 like 1280x720", value);
    } else if (name == "--samples") {
      want(parse_number(value, 1u << 20, o.samples), name, "a number from 1 to 1048576", value);
    } else if (name == "--schedule") {
      want(value == "megakernel" || value == "wavefront" || value == "both", name, "megakernel, wavefront or both", value);
      o.schedule = value;
    } else {
      o.output = value;
    }
  }
  return o;
}

void require_vulkan_loader() {
#ifdef _WIN32
  if (!LoadLibraryA("vulkan-1.dll")) {
    throw std::runtime_error("no Vulkan driver was found (vulkan-1.dll is missing); install the driver of the graphics card");
  }
#endif
}

void require_writable(const std::string& path) {
  const bool existed = std::filesystem::exists(path);
  if (!std::ofstream(path, std::ios::binary | std::ios::app)) throw std::runtime_error("cannot write " + path + "; does the folder exist?");
  if (!existed) std::filesystem::remove(path);
}

struct Mean {
  double light = 0, cut_off = 0;
  size_t broken = 0;
};

Mean mean_of(const Rendering& r) {
  Mean mean;
  for (const auto& p : r.sum) {
    if (!std::isfinite(p[0] + p[1] + p[2] + p[3])) ++mean.broken;
    mean.light += (static_cast<double>(p[0]) + p[1] + p[2]) / 3;
    mean.cut_off += p[3];
  }
  const double count = static_cast<double>(r.sum.size()) * r.samples;
  mean.light /= count;
  mean.cut_off /= count;
  return mean;
}

size_t differing_pixels(const Rendering& a, const Rendering& b) {
  size_t count = 0;
  for (size_t i = 0; i < a.sum.size(); ++i) count += std::memcmp(&a.sum[i], &b.sum[i], sizeof(a.sum[i])) != 0;
  return count;
}

int run(const Options& o) {
  require_writable(o.output);
  require_vulkan_loader();
  const yiri::vk::Gpu gpu = take(yiri::vk::Gpu::create());

  const bool europa = o.scene == "europa";
  Scene scene = europa ? europa_scene(o.width, o.height) : pool_scene(o.width, o.height);
  if (o.furnace) europa ? turn_europa_into_furnace(scene) : turn_into_furnace(scene);
  std::printf("picture     %ux%u, %u samples per pixel, %zu triangles\n", o.width, o.height, o.samples,
              scene.mesh.triangle_material.size());

  const Renderer renderer(gpu, scene);
  const auto render = [&](const char* schedule) {
    Rendering r = renderer.render(YIRI_RENDER_KERNELS "/" + o.scene, schedule, o.samples);
    std::printf("%-11s %.3f ms per sample\n", schedule, r.median_ms);
    return r;
  };

  const Rendering picture = render(o.schedule == "wavefront" ? "wavefront" : "megakernel");
  bool good = true;
  if (o.schedule == "both") {
    const size_t different = differing_pixels(picture, render("wavefront"));
    if (different) std::printf("comparison  %zu of %zu pixels differ\n", different, picture.sum.size());
    else std::printf("comparison  both pictures are equal bit for bit\n");
    good = different == 0;
  }

  const Mean mean = mean_of(picture);
  std::printf("light       %.4f on average; the bounce limit cut off %.4f of the path weight\n", mean.light, mean.cut_off);
  if (mean.broken) {
    std::printf("error       %zu pixels are not a number\n", mean.broken);
    good = false;
  }

  write_png(o.output, o.width, o.height, develop(picture.sum, picture.samples, scene.exposure));
  std::printf("file        %s\n", o.output.c_str());
  return good ? 0 : 1;
}

}

int main(int argc, char** argv) {
  try {
    const Options options = parse_options(argc, argv);
    if (options.help) {
      std::fputs(kUsage, stdout);
      return 0;
    }
    return run(options);
  } catch (const std::invalid_argument& e) {
    std::fprintf(stderr, "yiri_render: %s\n%s", e.what(), kUsage);
    return 2;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "yiri_render: %s\n", e.what());
    return 1;
  }
}
