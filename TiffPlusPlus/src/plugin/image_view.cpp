#include "image_view.h"

#include <objidl.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cstring>
#include <vector>

#include "win_util.h"

namespace view {

namespace {

std::wstring hresultText(HRESULT hr) {
    wchar_t* buffer = nullptr;
    const DWORD length =
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring text = length && buffer ? std::wstring(buffer, length) : std::wstring();
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ')) text.pop_back();
    wchar_t code[16];
    swprintf(code, 16, L"0x%08X", static_cast<unsigned>(hr));
    return text.empty() ? std::wstring(L"Error ") + code : text + L" (" + code + L")";
}

bool fail(HRESULT hr, std::wstring& error) {
    error = hresultText(hr);
    return false;
}

bool createFactory(win::Com<IWICImagingFactory>& factory, std::wstring& error) {
    const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                        reinterpret_cast<void**>(factory.put()));
    return SUCCEEDED(hr) || fail(hr, error);
}

bool isGray(const WICPixelFormatGUID& format) {
    static const WICPixelFormatGUID kGray[] = {
        GUID_WICPixelFormatBlackWhite,    GUID_WICPixelFormat2bppGray,       GUID_WICPixelFormat4bppGray,
        GUID_WICPixelFormat8bppGray,      GUID_WICPixelFormat16bppGray,      GUID_WICPixelFormat16bppGrayFixedPoint,
        GUID_WICPixelFormat16bppGrayHalf, GUID_WICPixelFormat32bppGrayFloat, GUID_WICPixelFormat32bppGrayFixedPoint,
    };
    for (const auto& gray : kGray) {
        if (IsEqualGUID(format, gray)) return true;
    }
    return false;
}

int bitsPerPixel(IWICImagingFactory* factory, const WICPixelFormatGUID& format) {
    win::Com<IWICComponentInfo> info;
    win::Com<IWICPixelFormatInfo> formatInfo;
    UINT bits = 0;
    if (SUCCEEDED(factory->CreateComponentInfo(format, info.put())) &&
        SUCCEEDED(info->QueryInterface(IID_IWICPixelFormatInfo, reinterpret_cast<void**>(formatInfo.put())))) {
        formatInfo->GetBitsPerPixel(&bits);
    }
    return static_cast<int>(bits);
}

// Encodes the pixels as PNG into `stream`.
bool encodePng(IWICImagingFactory* factory, IStream* stream, int width, int height, const uint32_t* bgra,
               std::wstring& error) {
    win::Com<IWICBitmapEncoder> encoder;
    win::Com<IWICBitmapFrameEncode> frame;
    HRESULT hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put());
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(frame.put(), nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && !IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    const UINT stride = static_cast<UINT>(width) * 4;
    if (SUCCEEDED(hr)) {
        hr = frame->WritePixels(static_cast<UINT>(height), stride, stride * static_cast<UINT>(height),
                                reinterpret_cast<BYTE*>(const_cast<uint32_t*>(bgra)));
    }
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    return SUCCEEDED(hr) || fail(hr, error);
}

}  // namespace

std::shared_ptr<imaging::Image> decode(const std::wstring& path, std::wstring& error) {
    win::Com<IWICImagingFactory> factory;
    if (!createFactory(factory, error)) return nullptr;

    // Shared read access: the file may be open (or being written) elsewhere.
    win::Com<IStream> stream;
    HRESULT hr = SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE,
                                        nullptr, stream.put());
    if (FAILED(hr)) return fail(hr, error), nullptr;
    win::Com<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put());
    if (FAILED(hr)) return fail(hr, error), nullptr;
    UINT frames = 0;
    decoder->GetFrameCount(&frames);
    win::Com<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr)) return fail(hr, error), nullptr;

    UINT width = 0, height = 0;
    WICPixelFormatGUID format = {};
    frame->GetSize(&width, &height);
    frame->GetPixelFormat(&format);
    const bool gray = isGray(format);
    const uint64_t bytes = static_cast<uint64_t>(width) * height * (gray ? 2 : 4);
    if (width == 0 || height == 0 || bytes > 0x7FFFFFFFull) {
        error = L"The image is too large to display (" + std::to_wstring(width) + L" x " + std::to_wstring(height) +
                L" pixels).";
        return nullptr;
    }

    IWICBitmapSource* source = frame.get();
    win::Com<IWICFormatConverter> converter;
    const WICPixelFormatGUID target = gray ? GUID_WICPixelFormat16bppGray : GUID_WICPixelFormat32bppBGRA;
    if (!IsEqualGUID(format, target)) {
        hr = factory->CreateFormatConverter(converter.put());
        if (SUCCEEDED(hr))
            hr = converter->Initialize(frame.get(), target, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) return fail(hr, error), nullptr;
        source = converter.get();
    }

    auto image = std::make_shared<imaging::Image>();
    image->width = static_cast<int>(width);
    image->height = static_cast<int>(height);
    image->gray = gray;
    image->frameCount = static_cast<int>(frames);
    image->sourceBitsPerPixel = bitsPerPixel(factory.get(), format);
    BYTE* data = nullptr;
    UINT stride = 0;
    try {
        if (gray) {
            image->gray16.resize(static_cast<size_t>(width) * height);
            data = reinterpret_cast<BYTE*>(image->gray16.data());
            stride = width * 2;
        } else {
            image->bgra.resize(static_cast<size_t>(width) * height * 4);
            data = image->bgra.data();
            stride = width * 4;
        }
    } catch (const std::bad_alloc&) {
        error = L"Not enough memory to decode the image.";
        return nullptr;
    }
    hr = source->CopyPixels(nullptr, stride, static_cast<UINT>(bytes), data);
    if (FAILED(hr)) return fail(hr, error), nullptr;
    return image;
}

bool savePng(const std::wstring& path, int width, int height, const uint32_t* bgra, std::wstring& error) {
    win::Com<IWICImagingFactory> factory;
    if (!createFactory(factory, error)) return false;
    win::Com<IWICStream> stream;
    HRESULT hr = factory->CreateStream(stream.put());
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) return fail(hr, error);
    return encodePng(factory.get(), stream.get(), width, height, bgra, error);
}

bool copyToClipboard(HWND owner, int width, int height, const uint32_t* bgra, std::wstring& error) {
    // CF_DIB (bottom-up, 32 bit) for every application, PNG for those that prefer it.
    const size_t pixelBytes = static_cast<size_t>(width) * height * 4;
    const HGLOBAL dib = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + pixelBytes);
    if (!dib) {
        error = L"Not enough memory.";
        return false;
    }
    auto* header = static_cast<BITMAPINFOHEADER*>(GlobalLock(dib));
    std::memset(header, 0, sizeof(*header));
    header->biSize = sizeof(*header);
    header->biWidth = width;
    header->biHeight = height;
    header->biPlanes = 1;
    header->biBitCount = 32;
    header->biCompression = BI_RGB;
    header->biSizeImage = static_cast<DWORD>(pixelBytes);
    auto* rows = reinterpret_cast<uint32_t*>(header + 1);
    for (int y = 0; y < height; ++y) {
        std::memcpy(rows + static_cast<size_t>(height - 1 - y) * width, bgra + static_cast<size_t>(y) * width,
                    static_cast<size_t>(width) * 4);
    }
    GlobalUnlock(dib);

    HGLOBAL png = nullptr;
    win::Com<IWICImagingFactory> factory;
    std::wstring pngError;
    if (createFactory(factory, pngError)) {
        win::Com<IStream> stream;
        if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, FALSE, stream.put())) &&
            encodePng(factory.get(), stream.get(), width, height, bgra, pngError)) {
            GetHGlobalFromStream(stream.get(), &png);
        }
    }

    if (!OpenClipboard(owner)) {
        GlobalFree(dib);
        if (png) GlobalFree(png);
        error = L"The clipboard is in use by another application.";
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_DIB, dib)) GlobalFree(dib);
    if (png && !SetClipboardData(RegisterClipboardFormatW(L"PNG"), png)) GlobalFree(png);
    CloseClipboard();
    return true;
}

// --- cache ----------------------------------------------------------------------------------------------------------

std::wstring cacheKey(const std::wstring& path) {
    std::wstring key = path;
    if (!key.empty()) CharUpperBuffW(&key[0], static_cast<DWORD>(key.size()));
    return key;
}

std::shared_ptr<const imaging::Image> PixelCache::get(const std::wstring& path) {
    const auto it = map_.find(cacheKey(path));
    if (it == map_.end()) return nullptr;
    lru_.splice(lru_.begin(), lru_, it->second);
    return it->second->second;
}

void PixelCache::add(const std::wstring& path, std::shared_ptr<const imaging::Image> image) {
    const std::wstring key = cacheKey(path);
    const auto existing = map_.find(key);
    if (existing != map_.end()) remove(existing->second);
    bytes_ += image->bytes();
    lru_.emplace_front(key, std::move(image));
    map_[key] = lru_.begin();
    // Always keep the newest entry, even if it alone exceeds the budget.
    while (lru_.size() > 1 && (bytes_ > budget_ || lru_.size() > kMaxEntries)) remove(std::prev(lru_.end()));
}

void PixelCache::clear() {
    lru_.clear();
    map_.clear();
    bytes_ = 0;
}

void PixelCache::remove(std::list<Entry>::iterator it) {
    bytes_ -= it->second->bytes();
    map_.erase(it->first);
    lru_.erase(it);
}

}  // namespace view
