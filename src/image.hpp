#pragma once

#include <cstdint>
#include <vector>

namespace qqm {

// 把 PNG/JPEG 字节解成 RGBA8888（stb_image 实现）
bool decodePngToRgba(const std::vector<unsigned char> &data, std::vector<uint8_t> &rgba, int &dim);

} // namespace qqm
