#include "image.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"

#include "util.hpp"

namespace qqm {

bool decodePngToRgba(const std::vector<unsigned char> &data, std::vector<uint8_t> &rgba, int &dim) {
    rgba.clear();
    dim = 0;
    if (data.empty()) return false;

    int w = 0, h = 0, comp = 0;
    unsigned char *pixels =
        stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &comp, 4);
    if (!pixels) {
        logf("[img] decode failed: %s", stbi_failure_reason());
        return false;
    }
    rgba.assign(pixels, pixels + (size_t)w * (size_t)h * 4);
    stbi_image_free(pixels);
    dim = w > h ? w : h;
    logf("[img] decoded %dx%d", w, h);
    return true;
}

} // namespace qqm
