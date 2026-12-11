// Small Win32 helpers shared by the windows of Tiff++.
#pragma once

#include <windows.h>

#include <string>

namespace win {

std::wstring fromUtf8(const std::string& text);
std::string toUtf8(const std::wstring& text);

// Colors of the custom drawn controls, following the Notepad++ dark mode.
struct Theme {
    bool dark = false;
    COLORREF background = RGB(255, 255, 255);
    COLORREF panel = RGB(240, 240, 240);
    COLORREF text = RGB(0, 0, 0);
    COLORREF muted = RGB(110, 110, 110);
    COLORREF border = RGB(204, 204, 204);
    COLORREF grid = RGB(220, 220, 220);
    COLORREF accent = RGB(55, 148, 255);
};
Theme theme();

COLORREF blend(COLORREF a, COLORREF b, double t);  // a * (1 - t) + b * t
void fill(HDC dc, const RECT& rect, COLORREF color);

int dpiOf(HWND hwnd);
inline int scale(int value, int dpi) {
    return MulDiv(value, dpi, 96);
}
HFONT createUiFont(int dpi, bool bold = false);

// Minimal COM pointer.
template <typename T>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** put() {
        reset();
        return &p_;
    }
    void reset() {
        if (p_) p_->Release();
        p_ = nullptr;
    }

private:
    T* p_ = nullptr;
};

// Save file dialog; returns an empty string when cancelled.
std::wstring saveFileDialog(HWND owner, const wchar_t* filter, const wchar_t* defaultExtension,
                            const std::wstring& fileName);

}  // namespace win
