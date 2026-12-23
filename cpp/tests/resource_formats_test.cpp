#include <yiri/runtime_vk.hpp>
#include <yiri/runtime_dx12.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

using Pixel = std::array<float, 4>;
template<class R> auto unwrap(R r) {
    if (!r.ok()) throw std::runtime_error(r.error);
    return std::move(r.value);
}
constexpr VkFormat vk_formats[] = {
#define YIRI_IMAGE_FORMAT(name, vk, dx) VK_FORMAT_##vk,
#include <yiri/image_formats.inc>
#undef YIRI_IMAGE_FORMAT
};
constexpr DXGI_FORMAT dx_formats[] = {
#define YIRI_IMAGE_FORMAT(name, vk, dx) DXGI_FORMAT_##dx,
#include <yiri/image_formats.inc>
#undef YIRI_IMAGE_FORMAT
};
constexpr const char* names[] = {
#define YIRI_IMAGE_FORMAT(name, vk, dx) #name,
#include <yiri/image_formats.inc>
#undef YIRI_IMAGE_FORMAT
};
constexpr size_t count = std::size(names);

std::vector<Pixel> run_vk(const std::filesystem::path& dir) {
    auto gpu = unwrap(yiri::vk::Gpu::create());
    std::array<yiri::vk::Image, count> images;
    for (size_t i = 0; i != count; ++i) images[i] = unwrap(gpu.create_rw_image(16, 16, vk_formats[i]));
    auto output = unwrap(gpu.create_buffer(count*256*sizeof(Pixel), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
    yiri::vk::HostResources host;
    host.ray_count = 256;
    host.named["output"] = &output;
    for (size_t i = 0; i != count; ++i) host.images["tex"+std::to_string(i)] = &images[i];
    for (auto mode : {"write", "read"}) {
        const std::string prefix = std::string("formats_")+mode;
        auto kernel = unwrap(yiri::vk::StagedKernel::build(gpu, (dir/(prefix+".yiri.json")).string(), dir.string(), prefix, host));
        unwrap(yiri::vk::run_sequence(gpu, unwrap(kernel.frame_sequence())));
    }
    host.images["tex0"] = &images[12];
    if (yiri::vk::StagedKernel::build(gpu, (dir/"formats_write.yiri.json").string(), dir.string(), "formats_write", host).ok())
        throw std::runtime_error("Vulkan accepted mismatched storage format");
    const auto result = unwrap(gpu.read_buffer_float4(output, count*256));
    gpu.destroy_buffer(output);
    for (auto& im : images) gpu.destroy_image(im);
    return result;
}
void transition_all(yiri::dx12::Queue& queue, const yiri::dx12::Device& device,
                    std::array<yiri::dx12::Image, count>& images,
                    D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, const char* what) {
    const auto s = queue.submit(device, [&](ID3D12GraphicsCommandList* cmd) {
        for (auto& im : images) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = im.resource.Get();
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = from;
            b.Transition.StateAfter = to;
            cmd->ResourceBarrier(1, &b);
        }
    });
    if (!s.ok()) throw std::runtime_error(std::string("D3D12 transition ") + what + ": " + s.error);
}
std::vector<Pixel> run_dx(const std::filesystem::path& dir) {
    auto device = unwrap(yiri::dx12::Device::create());
    auto queue = unwrap(yiri::dx12::Queue::create(device));
    std::array<yiri::dx12::Image, count> images;
    for (size_t i = 0; i != count; ++i) images[i] = unwrap(device.create_texture_2d(16, 16, dx_formats[i], true));
    auto output = unwrap(device.create_buffer(count*256*sizeof(Pixel), sizeof(Pixel)));
    yiri::dx12::HostResources host;
    host.ray_count = 256;
    host.named["output"] = &output;
    for (size_t i = 0; i != count; ++i) host.images["tex"+std::to_string(i)] = &images[i];
    for (auto mode : {"write", "read"}) {
        const std::string prefix = std::string("formats_")+mode;
        auto kernel = unwrap(yiri::dx12::StagedKernel::build(device, (dir/(prefix+".yiri.json")).string(), dir.string(), prefix, host));
        const bool reading = std::string(mode) == "read";
        if (reading) {
            transition_all(queue, device, images, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, "UAV->SRV");
        }
        unwrap(queue.run_sequence(device, unwrap(kernel.frame_sequence())));
        if (reading) {
            transition_all(queue, device, images, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "SRV->UAV");
        }
    }
    host.images["tex0"] = &images[12];
    if (yiri::dx12::StagedKernel::build(device, (dir/"formats_write.yiri.json").string(), dir.string(), "formats_write", host).ok())
        throw std::runtime_error("D3D12 accepted mismatched storage format");
    const auto raw = unwrap(yiri::dx12::read_buffer(device, queue, output, count*256*sizeof(Pixel)));
    std::vector<Pixel> result(count*256);
    std::memcpy(result.data(), raw.data(), raw.size());
    return result;
}
void check(const std::vector<Pixel>& result, const char* backend) {
    for (size_t f = 0; f != count; ++f) for (unsigned i = 0; i != 256; ++i) {
        const std::string name = names[f];
        Pixel want = {float(i)/256, float(255-i)/256, float(i%31)/32, float(i%7)/8};
        const unsigned channels = name.starts_with("rgba") || name.starts_with("rgb10") ? 4 : name.starts_with("rg") ? 2 : 1;
        for (unsigned c = 0; c != 4; ++c) {
            double x = want[c];
            if (name.ends_with("_uint")) x = name == "r8_uint" ? i : name == "r16_uint" ? i*251u : i*65537u;
            else if (name.ends_with("norm")) {
                const double top = name == "rgb10a2_unorm" ? (c == 3 ? 3 : 1023) : name.find("16") != std::string::npos ? (name.ends_with("snorm") ? 32767 : 65535) : name.ends_with("snorm") ? 127 : 255;
                x = std::nearbyint(x * top) / top;
            }
            if (c >= channels) x = 0;
            if (!std::isfinite(result[f*256+i][c]) || std::abs(result[f*256+i][c]-x) > 1e-6)
                throw std::runtime_error(std::string(backend)+" "+name+" sample "+std::to_string(i)+" channel "+std::to_string(c)+" got "+std::to_string(result[f*256+i][c])+" expected "+std::to_string(x));
        }
    }
    std::cout << backend << ": " << count << " typed formats, 256 texels each, quantization and binding validation passed\n";
}
int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("usage: yiri_resource_formats_test SHADER_DIRECTORY");
        check(run_vk(argv[1]), "Vulkan");
        check(run_dx(argv[1]), "D3D12");
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
