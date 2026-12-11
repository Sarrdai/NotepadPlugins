#include "win_util.h"

#include <commdlg.h>

#include <algorithm>
#include <vector>

#include "npp_api.h"
#include "plugin.h"

namespace win {

std::wstring fromUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], length);
    return out;
}

std::string toUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], length, nullptr, nullptr);
    return out;
}

Theme theme() {
    Theme t;
    t.dark = SendMessageW(g_npp.nppHandle, NPPM_ISDARKMODEENABLED, 0, 0) != 0;
    if (t.dark) {
        NppDarkModeColors colors;
        if (SendMessageW(g_npp.nppHandle, NPPM_GETDARKMODECOLORS, sizeof(colors), reinterpret_cast<LPARAM>(&colors))) {
            t.background = colors.background;
            t.panel = colors.softerBackground;
            t.text = colors.text;
            t.muted = colors.darkerText;
            t.border = colors.edge;
        } else {
            t.background = RGB(32, 32, 32);
            t.panel = RGB(43, 43, 43);
            t.text = RGB(224, 224, 224);
            t.muted = RGB(160, 160, 160);
            t.border = RGB(100, 100, 100);
        }
        t.grid = blend(t.background, t.text, 0.15);
    } else {
        t.background = GetSysColor(COLOR_WINDOW);
        t.panel = GetSysColor(COLOR_BTNFACE);
        t.text = GetSysColor(COLOR_WINDOWTEXT);
        t.muted = GetSysColor(COLOR_GRAYTEXT);
        t.grid = RGB(220, 220, 220);
    }
    return t;
}

COLORREF blend(COLORREF a, COLORREF b, double t) {
    const auto mix = [t](int x, int y) { return static_cast<int>(x + (y - x) * t + 0.5); };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

void fill(HDC dc, const RECT& rect, COLORREF color) {
    SetBkColor(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rect, nullptr, 0, nullptr);
}

int dpiOf(HWND hwnd) {
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    return dpi ? static_cast<int>(dpi) : 96;
}

HFONT createUiFont(int dpi, bool bold) {
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, static_cast<UINT>(dpi))) {
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    }
    if (bold) metrics.lfMessageFont.lfWeight = FW_BOLD;
    return CreateFontIndirectW(&metrics.lfMessageFont);
}

std::wstring saveFileDialog(HWND owner, const wchar_t* filter, const wchar_t* defaultExtension,
                            const std::wstring& fileName) {
    std::vector<wchar_t> buffer(32768, L'\0');
    fileName.copy(buffer.data(), std::min<size_t>(fileName.size(), buffer.size() - 1));
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrDefExt = defaultExtension;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return {};
    return buffer.data();
}

}  // namespace win
