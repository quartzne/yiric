#include "yiri/bench.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace yiri::bench {
namespace {

constexpr std::uint32_t WIDTH = 1024;
constexpr std::uint32_t HEIGHT = 576;
constexpr const char* SPONZA_URL =
    "https://github.com/jimmiebergmann/Sponza/raw/master/sponza.obj";

std::string sanitize_stem(const std::filesystem::path& path) {
  std::string stem = path.stem().string();
  for (char& c : stem) {
    if (c == '-') c = '_';
  }
  return stem;
}

std::array<float, 3> sub3(std::array<float, 3> a, std::array<float, 3> b) {
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
std::array<float, 3> cross3(std::array<float, 3> a, std::array<float, 3> b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
std::array<float, 3> norm3(std::array<float, 3> a) {
  const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
  const float d = std::max(l, 1e-8f);
  return {a[0] / d, a[1] / d, a[2] / d};
}

std::pair<std::array<float, 3>, std::array<float, 3>> aabb(const Scene& mesh) {
  std::array<float, 3> mn{1e30f, 1e30f, 1e30f};
  std::array<float, 3> mx{-1e30f, -1e30f, -1e30f};
  for (const auto& v : mesh.vertices) {
    for (int i = 0; i < 3; ++i) {
      mn[i] = std::min(mn[i], v[i]);
      mx[i] = std::max(mx[i], v[i]);
    }
  }
  return {mn, mx};
}

std::tuple<std::array<float, 3>, std::array<float, 3>, std::array<float, 3>, std::array<float, 3>,
           float>
camera_basis(const Scene& mesh) {
  const auto [mn, mx] = aabb(mesh);
  const std::array<float, 3> center{(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f,
                                    (mn[2] + mx[2]) * 0.5f};
  const std::array<float, 3> ext{mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]};
  const bool along_x = ext[0] >= ext[2];
  const std::array<float, 3> eye{center[0] - (along_x ? ext[0] * 0.08f : 0.0f),
                                 mn[1] + ext[1] * 0.22f,
                                 center[2] - (along_x ? 0.0f : ext[2] * 0.08f)};
  const std::array<float, 3> target{center[0] + (along_x ? ext[0] * 0.18f : 0.0f),
                                    mn[1] + ext[1] * 0.18f,
                                    center[2] + (along_x ? 0.0f : ext[2] * 0.18f)};
  const auto forward = norm3(sub3(target, eye));
  auto right = norm3(cross3(forward, {0.0f, 1.0f, 0.0f}));
  if (std::abs(right[0]) < 1e-4f && std::abs(right[1]) < 1e-4f && std::abs(right[2]) < 1e-4f) {
    right = {1.0f, 0.0f, 0.0f};
  }
  const auto up = norm3(cross3(right, forward));
  const float tan_half = std::tan(55.0f * 0.01745329252f * 0.5f);
  return {eye, forward, right, up, tan_half};
}

std::vector<std::array<float, 4>> camera_buffer(const Scene& mesh, std::uint32_t w,
                                                std::uint32_t h) {
  const auto [eye, forward, right, up, tan_half] = camera_basis(mesh);
  std::vector<std::array<float, 4>> cam(16, {0, 0, 0, 0});
  cam[0] = {eye[0], eye[1], eye[2], 0};
  cam[1] = {forward[0], forward[1], forward[2], 0};
  cam[2] = {right[0], right[1], right[2], 0};
  cam[3] = {up[0], up[1], up[2], 0};
  cam[4] = {static_cast<float>(w), static_cast<float>(h), tan_half, 0};
  return cam;
}

std::uint8_t to_byte(float c) {
  const float s = std::pow(std::clamp(c, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f + 0.5f;
  return static_cast<std::uint8_t>(s);
}

void write_bmp(const std::filesystem::path& path, std::uint32_t w, std::uint32_t h,
               const std::vector<std::array<float, 4>>& pixels) {
  const std::uint32_t row_stride = ((w * 3 + 3) / 4) * 4;
  const std::uint32_t pixel_bytes = row_stride * h;
  const std::uint32_t file_size = 14 + 40 + pixel_bytes;
  std::vector<std::uint8_t> out;
  out.reserve(file_size);
  auto put16 = [&](std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
  };
  auto put32 = [&](std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v >> 16));
    out.push_back(static_cast<std::uint8_t>(v >> 24));
  };
  out.push_back('B');
  out.push_back('M');
  put32(file_size);
  put16(0);
  put16(0);
  put32(54);
  put32(40);
  put32(w);
  put32(h);
  put16(1);
  put16(24);
  put32(0);
  put32(pixel_bytes);
  put32(0);
  put32(0);
  put32(0);
  put32(0);

  std::vector<std::uint8_t> row(row_stride, 0);
  for (std::uint32_t y = 0; y < h; ++y) {
    const std::uint32_t src_y = h - 1 - y;
    for (std::uint32_t x = 0; x < w; ++x) {
      const auto& p = pixels[src_y * w + x];
      const std::size_t i = static_cast<std::size_t>(x) * 3;
      row[i] = to_byte(p[2]);
      row[i + 1] = to_byte(p[1]);
      row[i + 2] = to_byte(p[0]);
    }
    out.insert(out.end(), row.begin(), row.end());
  }
  std::ofstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("cannot write " + path.string());
  f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
  f.close();
  if (!f) throw std::runtime_error("write failed: " + path.string());
}

std::filesystem::path ensure_sponza(const std::filesystem::path& dir) {
  std::filesystem::create_directories(dir);
  const auto obj = dir / "sponza.obj";
  if (std::filesystem::exists(obj)) {
    if (std::filesystem::file_size(obj) > 1000000) return obj;
  }
  std::cerr << "downloading Crytek Sponza OBJ (CC BY 3.0, Frank Meinl)…\n  " << SPONZA_URL << "\n";
  const auto part = dir / "sponza.obj.part";
  std::error_code ec;
  std::filesystem::remove(part, ec);
  const auto st = run_process("curl", {"-L", "--fail", "-o", part.string(), SPONZA_URL});
  if (st.exit_code != 0) {
    std::filesystem::remove(part, ec);
    throw std::runtime_error(
        "download failed. put an .obj on disk and pass --view path.obj");
  }
  std::filesystem::remove(obj, ec);
  std::filesystem::rename(part, obj);
  return obj;
}

#if YIRI_HAS_VULKAN
bool run_view_gpu(const char* kernel_arg, const char* obj_arg) {
  const auto root = repo_root();
  const auto out_dir = root / "build" / "bench";
  std::filesystem::create_directories(out_dir);

  std::cerr << "[devices]\n";
  auto gpu = open_gpu();
  std::cout << "device: " << gpu.device_name << "\n";

  const auto obj_path = obj_arg ? std::filesystem::path(obj_arg) : ensure_sponza(out_dir / "scenes");
  std::cout << "mesh: " << obj_path.string() << "\n";

  const auto mesh = load_obj(obj_path);
  const auto tri_count = mesh.indices.size() / 3;
  std::cout << "scene: " << mesh.vertices.size() << " vertices, " << tri_count << " triangles\n";

  const auto [aabb_min, aabb_max] = aabb(mesh);
  std::cout << "aabb: (" << aabb_min[0] << "," << aabb_min[1] << "," << aabb_min[2] << ") .. ("
            << aabb_max[0] << "," << aabb_max[1] << "," << aabb_max[2] << ")\n";

  auto accel = Accel::build(gpu, mesh.vertices, mesh.indices);
  const auto cam = camera_buffer(mesh, WIDTH, HEIGHT);
  const std::uint32_t ray_count = WIDTH * HEIGHT;
  auto camera_buf = must_upload(gpu, cam, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  const auto mat_ids = material_ids(tri_count, 8);
  auto material_buf = must_upload(gpu, mat_ids, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  auto radiance =
      unwrap(gpu.create_storage_image(WIDTH, HEIGHT, VK_FORMAT_R32G32B32A32_SFLOAT), "radiance");

  const auto src = kernel_arg ? std::filesystem::path(kernel_arg)
                              : (root / "examples" / "view-primary.yiri");
  if (!std::filesystem::exists(src)) {
    throw std::runtime_error("kernel not found: " + src.string());
  }
  const auto build_name = sanitize_stem(src);
  const auto prefix = out_dir / build_name;
  std::cout << "kernel: " << src.string() << "\n";
  compile_yiri(root, src, prefix, Schedule::Auto);

  yiri::vk::HostResources host{};
  host.tlas = accel.tlas;
  host.named["camera"] = &camera_buf;
  host.named["material_ids"] = &material_buf;
  host.images["radiance"] = &radiance;
  host.ray_count = ray_count;
  host.extent = std::pair<std::uint32_t, std::uint32_t>{WIDTH, HEIGHT};

  const auto manifest = out_dir / (build_name + ".yiri.json");
  auto staged = unwrap(yiri::vk::StagedKernel::build(gpu, manifest.string(), out_dir.string(),
                                                     build_name, host),
                       "StagedKernel::build");
  const auto steps = unwrap(staged.frame_sequence(), "frame_sequence");
  const double ms = unwrap(yiri::vk::run_sequence(gpu, steps), "run_sequence");
  std::cout << "trace: " << ms << " ms  " << WIDTH << "x" << HEIGHT << "  " << ray_count
            << " rays\n";

  const auto pixels = unwrap(gpu.read_image_float4(radiance, WIDTH, HEIGHT), "read_image");
  std::uint32_t hits = 0;
  for (const auto& p : pixels) {
    if (p[3] > 0.5f) ++hits;
  }
  const double hit_pct = 100.0 * static_cast<double>(hits) / static_cast<double>(ray_count);
  std::cout << "hits: " << hits << "/" << ray_count << " (" << hit_pct << "%)\n";

  const auto bmp = out_dir / (build_name + ".bmp");
  write_bmp(bmp, WIDTH, HEIGHT, pixels);
  std::cout << "wrote " << bmp.string() << "\n";

  staged.destroy(gpu);
  gpu.destroy_image(radiance);
  gpu.destroy_buffer(material_buf);
  gpu.destroy_buffer(camera_buf);
  accel.destroy(gpu);
  return hits > 0;
}
#endif

}

bool run_view(const char* kernel_path, const char* obj_path) {
#if YIRI_HAS_VULKAN
  return run_view_gpu(kernel_path, obj_path);
#else
  (void)kernel_path;
  (void)obj_path;
  throw std::runtime_error("Vulkan runtime was not built (YIRI_HAS_VULKAN)");
#endif
}

}
