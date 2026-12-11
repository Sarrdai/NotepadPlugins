// Pixel data of a decoded image and the contrast mapping of the image panel (platform independent).
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace imaging {

struct Image {
    int width = 0;
    int height = 0;
    bool gray = true;              // gray: 16 bit values in `gray16`; otherwise 8 bit BGRA in `bgra`
    int sourceBitsPerPixel = 0;    // of the file, e.g. 8, 12 (stored as 16), 16, 24, 32
    int frameCount = 1;            // pages in the file; the first one is shown
    std::vector<uint16_t> gray16;  // width * height
    std::vector<uint8_t> bgra;     // width * height * 4

    size_t bytes() const { return gray16.size() * 2 + bgra.size(); }
    int maxValue() const { return gray ? 65535 : 255; }
    // 8-bit gray sources were widened to 16 bit; values are shown in the source range.
    int valueScale() const { return gray && sourceBitsPerPixel <= 8 ? 257 : 1; }
    int value(size_t pixel) const;  // gray value or BGRA luma (0..255)
};

struct Stats {
    std::vector<uint32_t> histogram;  // maxValue + 1 bins
    int min = 0;
    int max = 0;
    int axisMin = 0;  // histogram axis without extreme outliers
    int axisMax = 0;
};

Stats computeStats(const Image& image);

// Values below/above which `clipPercent` % of the samples lie.
std::pair<int, int> percentiles(const uint32_t* bins, size_t count, uint64_t total, double clipPercent);
std::pair<int, int> percentiles(const std::vector<uint64_t>& bins, uint64_t total, double clipPercent);

// Auto contrast from a rectangle of the image (sampled to about one million pixels).
std::pair<int, int> regionWindow(const Image& image, int x, int y, int width, int height, double clipPercent);

// Adds (sub-sampled) values of the image to 65536 bins; returns the sample count. Used for the contrast of a stack.
uint64_t accumulate(const Image& image, std::vector<uint64_t>& bins);

struct Window {
    int lo = 0;
    int hi = 65535;
    double gamma = 1.0;
    bool invert = false;
};

std::vector<uint8_t> buildLut(size_t size, const Window& window);

// Maps the image to 32-bit BGRA (opaque) with the window; `out` has width * height entries.
void render(const Image& image, const Window& window, uint32_t* out);
void render(const Image& image, const Window& window, std::vector<uint32_t>& out);

}  // namespace imaging
