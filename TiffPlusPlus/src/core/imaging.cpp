#include "imaging.h"

#include <algorithm>
#include <cmath>

namespace imaging {

namespace {

constexpr uint64_t kMaxSamplesPerImage = 2000000;

int luma(const uint8_t* bgra) {
    return (bgra[0] * 29 + bgra[1] * 150 + bgra[2] * 77) >> 8;
}

template <typename Bins>
std::pair<int, int> percentilesOf(const Bins* bins, size_t count, uint64_t total, double clipPercent) {
    const double clip = static_cast<double>(total) * clipPercent / 100.0;
    int lo = 0, hi = static_cast<int>(count) - 1;
    uint64_t acc = 0;
    for (size_t v = 0; v < count; ++v) {
        acc += bins[v];
        if (static_cast<double>(acc) > clip) {
            lo = static_cast<int>(v);
            break;
        }
    }
    acc = 0;
    for (size_t v = count; v-- > 0;) {
        acc += bins[v];
        if (static_cast<double>(acc) > clip) {
            hi = static_cast<int>(v);
            break;
        }
    }
    if (hi > lo) return {lo, hi};
    return {lo, std::min(lo + 1, static_cast<int>(count) - 1)};
}

}  // namespace

int Image::value(size_t pixel) const {
    return gray ? gray16[pixel] : luma(&bgra[pixel * 4]);
}

Stats computeStats(const Image& image) {
    Stats stats;
    stats.histogram.assign(static_cast<size_t>(image.maxValue()) + 1, 0);
    const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
    if (image.gray) {
        for (size_t i = 0; i < pixels; ++i) ++stats.histogram[image.gray16[i]];
    } else {
        for (size_t i = 0; i < pixels; ++i) ++stats.histogram[static_cast<size_t>(luma(&image.bgra[i * 4]))];
    }
    int min = 0, max = image.maxValue();
    while (min < max && stats.histogram[static_cast<size_t>(min)] == 0) ++min;
    while (max > min && stats.histogram[static_cast<size_t>(max)] == 0) --max;
    // Histogram axis: ignore extreme outliers so the relevant gray range is not squeezed.
    const auto range = percentiles(stats.histogram.data(), stats.histogram.size(), pixels, 0.05);
    const int margin = static_cast<int>(std::lround((range.second - range.first) * 0.1));
    stats.min = min;
    stats.max = max;
    stats.axisMin = std::max(min, range.first - margin);
    stats.axisMax = std::min(max, range.second + margin);
    return stats;
}

std::pair<int, int> percentiles(const uint32_t* bins, size_t count, uint64_t total, double clipPercent) {
    return percentilesOf(bins, count, total, clipPercent);
}

std::pair<int, int> percentiles(const std::vector<uint64_t>& bins, uint64_t total, double clipPercent) {
    return percentilesOf(bins.data(), bins.size(), total, clipPercent);
}

std::pair<int, int> regionWindow(const Image& image, int x, int y, int width, int height, double clipPercent) {
    x = std::max(0, x);
    y = std::max(0, y);
    width = std::min(width, image.width - x);
    height = std::min(height, image.height - y);
    std::vector<uint32_t> bins(static_cast<size_t>(image.maxValue()) + 1, 0);
    if (width <= 0 || height <= 0) return percentiles(bins.data(), bins.size(), 0, clipPercent);
    // Sample at most about one million pixels.
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(width) * height / 1e6)));
    uint64_t n = 0;
    for (int row = y; row < y + height; row += step) {
        for (int column = x; column < x + width; column += step) {
            ++bins[static_cast<size_t>(image.value(static_cast<size_t>(row) * image.width + column))];
            ++n;
        }
    }
    return percentiles(bins.data(), bins.size(), n, clipPercent);
}

uint64_t accumulate(const Image& image, std::vector<uint64_t>& bins) {
    if (bins.size() < 65536) bins.resize(65536, 0);
    const uint64_t pixels = static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height);
    const uint64_t step = std::max<uint64_t>(1, pixels / kMaxSamplesPerImage);
    uint64_t n = 0;
    for (uint64_t p = 0; p < pixels; p += step, ++n) ++bins[static_cast<size_t>(image.value(static_cast<size_t>(p)))];
    return n;
}

std::vector<uint8_t> buildLut(size_t size, const Window& window) {
    std::vector<uint8_t> lut(size);
    const double range = std::max(1, window.hi - window.lo);
    const double invGamma = 1.0 / (window.gamma > 0 ? window.gamma : 1.0);
    for (size_t v = 0; v < size; ++v) {
        double t = (static_cast<double>(v) - window.lo) / range;
        t = t <= 0 ? 0 : t >= 1 ? 1 : std::pow(t, invGamma);
        if (window.invert) t = 1 - t;
        lut[v] = static_cast<uint8_t>(std::lround(t * 255));
    }
    return lut;
}

void render(const Image& image, const Window& window, std::vector<uint32_t>& out) {
    out.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height));
    render(image, window, out.data());
}

void render(const Image& image, const Window& window, uint32_t* out) {
    const size_t pixels = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
    if (image.gray) {
        const std::vector<uint8_t> lut8 = buildLut(65536, window);
        std::vector<uint32_t> lut(65536);
        for (size_t v = 0; v < lut.size(); ++v) {
            const uint32_t g = lut8[v];
            lut[v] = 0xFF000000u | g << 16 | g << 8 | g;
        }
        for (size_t i = 0; i < pixels; ++i) out[i] = lut[image.gray16[i]];
    } else {
        const std::vector<uint8_t> lut = buildLut(256, window);
        for (size_t i = 0; i < pixels; ++i) {
            const uint8_t* p = &image.bgra[i * 4];
            out[i] = 0xFF000000u | static_cast<uint32_t>(lut[p[2]]) << 16 | static_cast<uint32_t>(lut[p[1]]) << 8 |
                     lut[p[0]];
        }
    }
}

}  // namespace imaging
