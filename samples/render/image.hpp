#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

std::vector<uint8_t> develop(const std::vector<std::array<float, 4>>& sum, uint32_t samples, float exposure);

void write_png(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& rgb);

std::vector<uint8_t> zlib_compress(const std::vector<uint8_t>& data);
