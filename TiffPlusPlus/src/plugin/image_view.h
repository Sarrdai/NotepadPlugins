// Image decoding and export through the Windows Imaging Component, and the cache of decoded slices.
#pragma once

#include <windows.h>

#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <string>

#include "../core/imaging.h"

namespace view {

// Decodes the first frame (uncompressed, LZW, Deflate, PackBits, JPEG, ...): gray formats as 16 bit, everything
// else as BGRA. Call from a thread with COM initialized.
std::shared_ptr<imaging::Image> decode(const std::wstring& path, std::wstring& error);

bool savePng(const std::wstring& path, int width, int height, const uint32_t* bgra, std::wstring& error);
bool copyToClipboard(HWND owner, int width, int height, const uint32_t* bgra, std::wstring& error);

// LRU cache of decoded slices with a memory budget (virtual stack: never the whole stack in RAM).
class PixelCache {
public:
    explicit PixelCache(size_t budgetBytes) : budget_(budgetBytes) {}
    std::shared_ptr<const imaging::Image> get(const std::wstring& path);
    void add(const std::wstring& path, std::shared_ptr<const imaging::Image> image);
    void clear();

private:
    static constexpr size_t kMaxEntries = 32;
    using Entry = std::pair<std::wstring, std::shared_ptr<const imaging::Image>>;
    size_t budget_;
    size_t bytes_ = 0;
    std::list<Entry> lru_;  // most recent first
    std::map<std::wstring, std::list<Entry>::iterator> map_;
    void remove(std::list<Entry>::iterator it);
};

std::wstring cacheKey(const std::wstring& path);  // case insensitive

}  // namespace view
