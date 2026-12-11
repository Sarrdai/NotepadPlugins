#include "image_panel.h"

#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

#include "win_util.h"

namespace {

constexpr UINT WM_APP_DECODED = WM_APP + 1;
constexpr UINT WM_APP_STACKWINDOW = WM_APP + 2;
constexpr UINT WM_APP_EDITENTER = WM_APP + 3;
constexpr UINT_PTR kPlayTimer = 1;
constexpr int kAutoStackSamples = 12;
constexpr COLORREF kCanvasBackground = RGB(30, 30, 30);
constexpr COLORREF kCanvasText = RGB(138, 138, 138);
constexpr wchar_t kCanvasClass[] = L"TiffPlusPlusCanvas";
constexpr wchar_t kHistogramClass[] = L"TiffPlusPlusHistogram";
constexpr wchar_t kStatusClass[] = L"TiffPlusPlusStatus";

enum Id {
    IdFit = 1001,
    IdOne,
    IdZoomOut,
    IdZoomIn,
    IdToggleContrast,
    IdInvert,
    IdLock,
    IdSave,
    IdCopy,
    IdHelp,
    IdPin,
    IdFirst,
    IdPrev,
    IdSlice,
    IdNext,
    IdLast,
    IdSliceLabel,
    IdPlay,
    IdFps,
    IdAutoPerSlice,
    IdAutoStack,
    IdLoLabel,
    IdLoTrack,
    IdLoEdit,
    IdHiLabel,
    IdHiTrack,
    IdHiEdit,
    IdGammaLabel,
    IdGammaTrack,
    IdGammaEdit,
    IdContrastLabel,
    IdAuto,
    IdAutoView,
    IdClipLabel,
    IdClip,
    IdFullRange,
    IdCanvas,
    IdHistogram,
    IdStatus,
};

constexpr int kGap = -1;     // layout: separator gap
constexpr int kSpacer = -2;  // layout: flexible space

const int kStackIds[] = {IdFirst,      IdPrev, IdSlice, IdNext,         IdLast,
                         IdSliceLabel, IdPlay, IdFps,   IdAutoPerSlice, IdAutoStack};
const int kContrastIds[] = {IdHistogram, IdLoLabel,    IdLoTrack,    IdLoEdit,    IdHiLabel,       IdHiTrack,
                            IdHiEdit,    IdGammaLabel, IdGammaTrack, IdGammaEdit, IdContrastLabel, IdAuto,
                            IdAutoView,  IdClipLabel,  IdClip,       IdFullRange};
const wchar_t* const kClipValues[] = {L"0", L"0.1", L"0.5", L"1", L"2", L"5"};
const double kClipNumbers[] = {0, 0.1, 0.5, 1, 2, 5};
const int kFpsValues[] = {2, 5, 10, 20};

const wchar_t kHelpText[] =
    L"Mouse\n"
    L"Left drag: zoom into box\n"
    L"Wheel: zoom at cursor\n"
    L"Middle drag / Shift+drag / Space+drag: pan\n"
    L"Right drag: window (↔ width, ↕ level)\n"
    L"Double click: reset zoom\n"
    L"\n"
    L"Stack\n"
    L"Slider, PgUp/PgDn, Home/End, P play\n"
    L"\n"
    L"Keys\n"
    L"F/Esc reset, 1 1:1, +/- zoom, A auto, V auto view, I invert, C contrast panel, Ctrl+C copy image";

std::wstring fixed2(double value) {
    const long long hundredths = std::llround(value * 100);
    const long long whole = hundredths / 100, fraction = std::llabs(hundredths % 100);
    return std::to_wstring(whole) + L"." + (fraction < 10 ? L"0" : L"") + std::to_wstring(fraction);
}

std::wstring fileName(const std::filesystem::path& path) {
    return path.filename().wstring();
}

bool hasExtension(const std::wstring& path) {
    const wchar_t* ext = PathFindExtensionW(path.c_str());
    return ext && ext[0] == L'.' && ext[1] != L'\0';
}

bool sameKey(const std::wstring& a, const std::wstring& b) {
    return view::cacheKey(a) == view::cacheKey(b);
}

// Data folders of the .NET version: the WebView2 profile and the extracted loader. Removed once in the background.
void removeLegacyFolders() {
    const std::wstring config = configDirectory();
    wchar_t localAppData[MAX_PATH] = {0};
    const bool haveLocal = SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData));
    std::thread([config, local = haveLocal ? std::wstring(localAppData) : std::wstring()] {
        std::error_code ec;
        if (!config.empty()) {
            std::filesystem::remove_all(std::filesystem::path(config + L"\\TiffPlusPlus\\WebView2"), ec);
            std::filesystem::remove(std::filesystem::path(config + L"\\TiffPlusPlus"), ec);  // only if empty
        }
        if (!local.empty()) {
            std::filesystem::remove_all(std::filesystem::path(local + L"\\TiffPlusPlus\\loader"), ec);
            std::filesystem::remove(std::filesystem::path(local + L"\\TiffPlusPlus"), ec);
        }
    }).detach();
}

void registerClasses(WNDPROC canvas, WNDPROC histogram, WNDPROC status) {
    static bool registered = false;
    if (registered) return;
    registered = true;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = g_module;
    wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = canvas;
    wc.lpszClassName = kCanvasClass;
    RegisterClassExW(&wc);
    wc.style = 0;
    wc.hCursor = LoadCursor(nullptr, IDC_SIZEWE);
    wc.lpfnWndProc = histogram;
    wc.lpszClassName = kHistogramClass;
    RegisterClassExW(&wc);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpfnWndProc = status;
    wc.lpszClassName = kStatusClass;
    RegisterClassExW(&wc);
}

}  // namespace

struct ImagePanel::DecodeResult {
    int sequence = 0;
    bool prefetch = false;
    std::wstring path;
    std::shared_ptr<const imaging::Image> image;
    std::wstring error;
};

struct ImagePanel::StackWindowResult {
    int lo = 0, hi = 0, samples = 0;
    std::wstring error;
};

ImagePanel& ImagePanel::instance() {
    static ImagePanel panel;
    return panel;
}

// =================================================================================================================
// host: docking, visibility, pin
// =================================================================================================================

void ImagePanel::toggle() {
    if (!hwnd_) {
        if (!create()) return;
        registerDocking();
        setVisible(true);
        return;
    }
    autoClosed_ = false;
    setVisible(!active_);
}

void ImagePanel::showForRestore() {
    if (!active_) toggle();
}

void ImagePanel::togglePinFromMenu() {
    if (!pinned_ && !active_) toggle();
    togglePin();
}

void ImagePanel::onDocumentActivated() {
    if (!hwnd_ || pinned_) {
        refresh();
        return;
    }
    const bool hasImage = currentImageContext().has_value();
    const std::wstring path = currentDocumentPath();
    if (active_ && !hasImage && hasExtension(path)) {
        setVisible(false);
        autoClosed_ = true;
    } else if (!active_ && hasImage && autoClosed_) {
        setVisible(true);
    } else {
        refresh();
    }
}

void ImagePanel::refresh() {
    if (active_) showImage(effectiveContext());
}

void ImagePanel::onThemeChanged() {
    if (!hwnd_) return;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void ImagePanel::shutdown() {
    if (hwnd_) KillTimer(hwnd_, kPlayTimer);
    ++loadSequence_;
    cache_.clear();
    image_.reset();
}

bool ImagePanel::create() {
    alignas(DWORD) BYTE buffer[sizeof(DLGTEMPLATE) + 4 * sizeof(WORD)] = {};
    auto* dialog = reinterpret_cast<DLGTEMPLATE*>(buffer);
    dialog->style = WS_CHILD | WS_CLIPCHILDREN;
    dialog->cx = 220;
    dialog->cy = 300;
    hwnd_ = CreateDialogIndirectParamW(g_module, dialog, g_npp.nppHandle, dialogProc, 0);
    if (!hwnd_) return false;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // no-op when Notepad++ already did it (PNG export, clipboard)
    removeLegacyFolders();
    return true;
}

void ImagePanel::registerDocking() {
    if (registered_) return;
    static DockedWidgetData data;
    static wchar_t moduleName[MAX_PATH] = {0};
    wchar_t modulePath[MAX_PATH] = {0};
    GetModuleFileNameW(g_module, modulePath, MAX_PATH);
    wcsncpy_s(moduleName, PathFindFileNameW(modulePath), _TRUNCATE);
    tabIcon_ = createPluginIcon(16, SendMessageW(g_npp.nppHandle, NPPM_ISDARKMODEENABLED, 0, 0) != 0);
    data.hClient = hwnd_;
    data.pszName = kPluginName;
    data.dlgID = 0;  // index of "Toggle Image Panel": Notepad++ calls it to restore the panel at startup
    data.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
    data.hIconTab = tabIcon_;
    data.pszModuleName = moduleName;
    // Notepad++ keeps the pointer: static storage.
    SendMessageW(g_npp.nppHandle, NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
    registered_ = true;
}

void ImagePanel::setVisible(bool visible) {
    SendMessageW(g_npp.nppHandle, visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(hwnd_));
    setActive(visible);
}

void ImagePanel::setActive(bool active) {
    active_ = active;
    if (active)
        autoClosed_ = false;
    else
        setPinned(std::nullopt);  // a pin only lives as long as the panel is open
    setPanelChecked(active);
    if (active)
        showImage(effectiveContext());
    else
        unload();  // free pixel memory while the panel is hidden
}

std::optional<ImageContext> ImagePanel::effectiveContext() {
    std::optional<ImageContext> current = currentImageContext();
    if (!pinned_) return current;
    // A pinned stack follows its slice changes.
    if (current && sameKey(current->stackKey, pinned_->stackKey) &&
        (current->isStack() || sameKey(current->imagePath.wstring(), pinned_->imagePath.wstring())))
        pinned_ = current;
    return pinned_;
}

void ImagePanel::togglePin() {
    if (pinned_) {
        setPinned(std::nullopt);
        onDocumentActivated();  // unpinned: the active tab decides again
        return;
    }
    setPinned(active_ ? currentImageContext() : std::nullopt);
}

void ImagePanel::setPinned(const std::optional<ImageContext>& context) {
    pinned_ = context;
    std::wstring name;
    if (context) name = fileName(context->isStack() ? context->imagePath.parent_path() : context->imagePath);
    if (hwnd_) setPinnedState(context.has_value(), name);
    setPinChecked(context.has_value());
}

// =================================================================================================================
// window procedures
// =================================================================================================================

INT_PTR CALLBACK ImagePanel::dialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    ImagePanel& self = instance();
    if (message == WM_INITDIALOG) {
        self.hwnd_ = hwnd;
        self.createControls();
        return TRUE;
    }
    if (!self.hwnd_) return FALSE;
    return self.handleDialog(message, wParam, lParam);
}

INT_PTR ImagePanel::handleDialog(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_SIZE:
            layout();
            return TRUE;
        case WM_COMMAND:
            onCommand(LOWORD(wParam), HIWORD(wParam));
            return TRUE;
        case WM_HSCROLL:
            onScroll(reinterpret_cast<HWND>(lParam), LOWORD(wParam));
            return TRUE;
        case WM_APP_EDITENTER:
            applyEdit(static_cast<int>(wParam));
            return TRUE;
        case WM_TIMER:
            if (wParam == kPlayTimer) {
                KillTimer(hwnd_, kPlayTimer);
                if (playing_ && stack_) requestSlice((stack_->index + 1) % stack_->count);
            }
            return TRUE;
        case WM_APP_DECODED:
            onDecoded(reinterpret_cast<DecodeResult*>(lParam));
            return TRUE;
        case WM_APP_STACKWINDOW: {
            std::unique_ptr<StackWindowResult> result(reinterpret_cast<StackWindowResult*>(lParam));
            if (!result->error.empty()) {
                statusName_ = L"Stack contrast failed: " + result->error;
            } else if (image_) {
                statusName_ = L"Stack contrast from " + std::to_wstring(result->samples) + L" slices";
                setWindow(result->lo, result->hi);
            }
            InvalidateRect(status_, nullptr, FALSE);
            return TRUE;
        }
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header && LOWORD(header->code) == DMN_CLOSE) {
                // closed with the "x" of the docking container
                autoClosed_ = false;
                setActive(false);
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

LRESULT CALLBACK ImagePanel::canvasProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    ImagePanel& self = instance();
    if (self.canvas_ != hwnd) return DefWindowProcW(hwnd, message, wParam, lParam);
    return self.handleCanvas(message, wParam, lParam);
}

LRESULT CALLBACK ImagePanel::histogramProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    ImagePanel& self = instance();
    if (self.histogram_ != hwnd) return DefWindowProcW(hwnd, message, wParam, lParam);
    return self.handleHistogram(message, wParam, lParam);
}

LRESULT CALLBACK ImagePanel::statusProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps;
        const HDC dc = BeginPaint(hwnd, &ps);
        RECT client;
        GetClientRect(hwnd, &client);
        const HDC memory = CreateCompatibleDC(dc);
        const HBITMAP bitmap = CreateCompatibleBitmap(dc, std::max(1L, client.right), std::max(1L, client.bottom));
        const HGDIOBJ old = SelectObject(memory, bitmap);
        instance().paintStatus(memory, client);
        BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, old);
        DeleteObject(bitmap);
        DeleteDC(memory);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// Number fields: Enter applies the value (like leaving the field).
LRESULT CALLBACK ImagePanel::editProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR) {
    if (message == WM_GETDLGCODE && wParam == VK_RETURN) return DLGC_WANTALLKEYS;
    if (message == WM_KEYDOWN && wParam == VK_RETURN) {
        PostMessageW(GetParent(hwnd), WM_APP_EDITENTER, id, 0);
        return 0;
    }
    if (message == WM_CHAR && (wParam == L'\r' || wParam == L'\n')) return 0;  // no beep
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, editProc, id);
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// =================================================================================================================
// controls and layout
// =================================================================================================================

HWND ImagePanel::control(int id) const {
    return GetDlgItem(hwnd_, id);
}

void ImagePanel::addTooltip(HWND hwnd, const wchar_t* text) {
    TOOLINFOW info = {};
    info.cbSize = sizeof(info);
    info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    info.hwnd = hwnd_;
    info.uId = reinterpret_cast<UINT_PTR>(hwnd);
    info.lpszText = const_cast<wchar_t*>(text);
    SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

void ImagePanel::createControls() {
    registerClasses(canvasProc, histogramProc, statusProc);
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    dpi_ = win::dpiOf(g_npp.nppHandle);
    font_ = win::createUiFont(dpi_);
    tooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0,
                               0, 0, hwnd_, nullptr, g_module, nullptr);
    SendMessageW(tooltip_, TTM_SETMAXTIPWIDTH, 0, win::scale(320, dpi_));

    const HDC dc = GetDC(hwnd_);
    const HGDIOBJ oldFont = SelectObject(dc, font_);
    const auto textWidth = [dc](const wchar_t* text) {
        SIZE size = {};
        GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
        return static_cast<int>(size.cx);
    };

    struct Spec {
        int id;
        const wchar_t* cls;
        const wchar_t* text;
        DWORD style;
        int width;  // dip; 0 = from the text
        const wchar_t* tip;
    };
    const DWORD button = BS_PUSHBUTTON | WS_TABSTOP;
    const DWORD check = BS_AUTOCHECKBOX | WS_TABSTOP;
    const DWORD label = SS_LEFT | SS_CENTERIMAGE;
    const DWORD track = TBS_HORZ | TBS_NOTICKS | WS_TABSTOP;
    const DWORD edit = ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP;
    const DWORD combo = CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP;
    const Spec specs[] = {
        {IdFit, L"BUTTON", L"Reset", button, 0, L"Reset zoom / fit to panel (F, Esc, double click)"},
        {IdOne, L"BUTTON", L"1:1", button, 0, L"Actual pixels (1)"},
        {IdZoomOut, L"BUTTON", L"−", button, 0, L"Zoom out (-)"},
        {IdZoomIn, L"BUTTON", L"+", button, 0, L"Zoom in (+)"},
        {IdToggleContrast, L"BUTTON", L"Contrast", button, 0, L"Show/hide manual contrast controls (C)"},
        {IdInvert, L"BUTTON", L"Invert", check, 0, L"Invert gray values (I)"},
        {IdLock, L"BUTTON", L"Lock", check, 0,
         L"Keep contrast when switching between images (the visible section is always kept if possible)"},
        {IdSave, L"BUTTON", L"PNG", button, 0, L"Save the image with the current contrast as PNG"},
        {IdCopy, L"BUTTON", L"Copy", button, 0, L"Copy the image with the current contrast to the clipboard (Ctrl+C)"},
        {IdHelp, L"BUTTON", L"?", button, 0, L"Mouse and keyboard help"},
        {IdPin, L"BUTTON", L"Pin", BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_TABSTOP, 0,
         L"Pin: keep the panel open and on this image when switching to other documents"},
        {IdFirst, L"BUTTON", L"|‹", button, 0, L"First slice (Home)"},
        {IdPrev, L"BUTTON", L"‹", button, 0, L"Previous slice (Page Up)"},
        {IdSlice, TRACKBAR_CLASSW, L"", track, 80, L"Slice"},
        {IdNext, L"BUTTON", L"›", button, 0, L"Next slice (Page Down)"},
        {IdLast, L"BUTTON", L"›|", button, 0, L"Last slice (End)"},
        {IdSliceLabel, L"STATIC", L"", SS_CENTER | SS_CENTERIMAGE, 64, nullptr},
        {IdPlay, L"BUTTON", L"▶", button, 28, L"Play / pause (P)"},
        {IdFps, WC_COMBOBOXW, L"", combo, 48, L"Frames per second"},
        {IdAutoPerSlice, L"BUTTON", L"Auto per slice", check, 0,
         L"Recompute auto contrast for every slice (otherwise contrast is kept while browsing)"},
        {IdAutoStack, L"BUTTON", L"Auto stack", button, 0,
         L"Auto contrast from the histogram of sampled slices of the whole stack"},
        {IdLoLabel, L"STATIC", L"Min", label, 44, nullptr},
        {IdLoTrack, TRACKBAR_CLASSW, L"", track, 80, nullptr},
        {IdLoEdit, L"EDIT", L"", edit, 70, nullptr},
        {IdHiLabel, L"STATIC", L"Max", label, 44, nullptr},
        {IdHiTrack, TRACKBAR_CLASSW, L"", track, 80, nullptr},
        {IdHiEdit, L"EDIT", L"", edit, 70, nullptr},
        {IdGammaLabel, L"STATIC", L"Gamma", label, 44, nullptr},
        {IdGammaTrack, TRACKBAR_CLASSW, L"", track, 80, nullptr},
        {IdGammaEdit, L"EDIT", L"1.00", edit, 70, nullptr},
        {IdContrastLabel, L"STATIC", L"Contrast", label, 0, nullptr},
        {IdAuto, L"BUTTON", L"Full", button, 0, L"Auto contrast on the whole image (A)"},
        {IdAutoView, L"BUTTON", L"View", button, 0, L"Auto contrast on the visible region (V)"},
        {IdClipLabel, L"STATIC", L"Clip", label, 0, nullptr},
        {IdClip, WC_COMBOBOXW, L"", combo, 64, L"Percentage of darkest/brightest pixels ignored by auto contrast"},
        {IdFullRange, L"BUTTON", L"Full range", button, 0,
         L"Use the full data range (min..max of the image), sets clip to 0 %"},
    };
    for (const Spec& spec : specs) {
        const HWND hwnd =
            CreateWindowExW(0, spec.cls, spec.text, WS_CHILD | WS_VISIBLE | spec.style, 0, 0, 10, 10, hwnd_,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(spec.id)), g_module, nullptr);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
        int width = win::scale(spec.width, dpi_);
        if (spec.width == 0) {
            const bool isCheck = (spec.style & 0xF) == BS_AUTOCHECKBOX && !(spec.style & BS_PUSHLIKE) &&
                                 wcscmp(spec.cls, L"BUTTON") == 0;
            const bool isLabel = wcscmp(spec.cls, L"STATIC") == 0;
            width = textWidth(spec.text) + win::scale(isCheck ? 22 : isLabel ? 2 : 14, dpi_);
            if (!isCheck && !isLabel) width = std::max(width, win::scale(26, dpi_));
        }
        widths_[spec.id] = width;
        if (spec.tip) addTooltip(hwnd, spec.tip);
    }
    SelectObject(dc, oldFont);
    ReleaseDC(hwnd_, dc);

    for (const int id : {IdLoEdit, IdHiEdit, IdGammaEdit}) SetWindowSubclass(control(id), editProc, id, 0);
    for (const int fps : kFpsValues)
        SendMessageW(control(IdFps), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::to_wstring(fps).c_str()));
    SendMessageW(control(IdFps), CB_SETCURSEL, 1, 0);  // 5 fps
    for (const wchar_t* clip : kClipValues)
        SendMessageW(control(IdClip), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>((std::wstring(clip) + L" %").c_str()));
    SendMessageW(control(IdGammaTrack), TBM_SETRANGEMIN, FALSE, -200);
    SendMessageW(control(IdGammaTrack), TBM_SETRANGEMAX, FALSE, 200);
    SendMessageW(control(IdGammaTrack), TBM_SETPOS, TRUE, 0);

    canvas_ = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, hwnd_,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdCanvas)), g_module, nullptr);
    histogram_ = CreateWindowExW(0, kHistogramClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdHistogram)), g_module, nullptr);
    status_ = CreateWindowExW(0, kStatusClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd_,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdStatus)), g_module, nullptr);
    addTooltip(histogram_, L"Drag the markers to adjust min/max, drag inside the window to move it");

    // Settings from TiffPlusPlus.ini.
    const Settings& s = settings();
    int clipIndex = 2;
    for (int i = 0; i < static_cast<int>(std::size(kClipValues)); ++i) {
        if (s.clip == kClipValues[i]) clipIndex = i;
    }
    SendMessageW(control(IdClip), CB_SETCURSEL, static_cast<WPARAM>(clipIndex), 0);
    showContrast_ = s.showContrast;

    updateStackBar(std::nullopt);
    showMessage(L"");
    layout();
}

void ImagePanel::layout() {
    if (!canvas_) return;
    RECT client;
    GetClientRect(hwnd_, &client);
    const int width = client.right;
    const int pad = win::scale(4, dpi_), gap = win::scale(4, dpi_), sep = win::scale(8, dpi_);
    const int rowHeight = win::scale(23, dpi_);

    for (const int id : kStackIds) ShowWindow(control(id), stack_ ? SW_SHOW : SW_HIDE);
    for (const int id : kContrastIds) ShowWindow(control(id), showContrast_ ? SW_SHOW : SW_HIDE);

    HDWP defer = BeginDeferWindowPos(48);
    const auto place = [&](HWND hwnd, int x, int y, int w, int h) {
        const bool combo = GetDlgCtrlID(hwnd) == IdFps || GetDlgCtrlID(hwnd) == IdClip;
        defer = DeferWindowPos(defer, hwnd, nullptr, x, y, std::max(0, w), combo ? h * 8 : std::max(0, h),
                               SWP_NOZORDER | SWP_NOACTIVATE);
    };
    // Flow layout: items wrap to the next line; flexible items share the free space of their line.
    struct Item {
        int id;
        int min;
        bool flex;
    };
    const auto flow = [&](const std::vector<int>& ids, std::vector<int> flexIds, int y) {
        std::vector<Item> items;
        for (const int id : ids) {
            const bool flex = id == kSpacer || std::find(flexIds.begin(), flexIds.end(), id) != flexIds.end();
            const int w = id == kGap ? sep : id == kSpacer ? 0 : widths_[id];
            items.push_back({id, w, flex});
        }
        const int available = width - 2 * pad;
        size_t start = 0;
        while (start < items.size()) {
            size_t end = start;
            int used = 0;
            while (end < items.size()) {
                const int w = items[end].min + (end > start ? gap : 0);
                if (end > start && used + w > available) break;
                used += w;
                ++end;
            }
            // Separators at the start or end of a line are dropped.
            int flexCount = 0;
            for (size_t i = start; i < end; ++i) flexCount += items[i].flex ? 1 : 0;
            const int extra = std::max(0, available - used);
            int x = pad;
            for (size_t i = start; i < end; ++i) {
                if (i > start) x += gap;
                int w = items[i].min;
                if (items[i].flex && flexCount > 0) w += extra / flexCount;
                if (items[i].id > 0) place(control(items[i].id), x, y, w, rowHeight);
                x += w;
            }
            y += rowHeight + gap;
            start = end;
        }
        return y;
    };

    int y = pad;
    y = flow({IdFit, IdOne, IdZoomOut, IdZoomIn, kGap, IdToggleContrast, kGap, IdInvert, IdLock, kGap, IdSave, IdCopy,
              IdHelp, kSpacer, IdPin},
             {}, y);
    if (stack_) {
        y = flow(
            {IdFirst, IdPrev, IdSlice, IdNext, IdLast, IdSliceLabel, IdPlay, IdFps, kGap, IdAutoPerSlice, IdAutoStack},
            {IdSlice}, y);
    }
    if (showContrast_) {
        const int histHeight = win::scale(56, dpi_);
        place(histogram_, pad, y, width - 2 * pad, histHeight);
        y += histHeight + gap;
        y = flow({IdLoLabel, IdLoTrack, IdLoEdit}, {IdLoTrack}, y);
        y = flow({IdHiLabel, IdHiTrack, IdHiEdit}, {IdHiTrack}, y);
        y = flow({IdGammaLabel, IdGammaTrack, IdGammaEdit}, {IdGammaTrack}, y);
        y = flow({IdContrastLabel, IdAuto, IdAutoView, kGap, IdClipLabel, IdClip, IdFullRange}, {}, y);
    }
    const int statusHeight = rowHeight;
    const int canvasBottom = std::max(y, static_cast<int>(client.bottom) - statusHeight);
    place(canvas_, 0, y, width, canvasBottom - y);
    place(status_, 0, canvasBottom, width, statusHeight);
    EndDeferWindowPos(defer);
    applyRegion();
    InvalidateRect(histogram_, nullptr, FALSE);
}

void ImagePanel::onCommand(int id, int code) {
    if (code == EN_KILLFOCUS) {
        applyEdit(id);
        return;
    }
    if (id == IdFps && code == CBN_SELCHANGE) return;  // applies to the next frame
    if (id == IdClip && code == CBN_SELCHANGE) {
        const int index = static_cast<int>(SendMessageW(control(IdClip), CB_GETCURSEL, 0, 0));
        if (index >= 0 && index < static_cast<int>(std::size(kClipValues))) {
            settings().clip = kClipValues[index];
            settings().save();
        }
        autoContrast();
        return;
    }
    if (code != BN_CLICKED) return;
    RECT canvas;
    GetClientRect(canvas_, &canvas);
    switch (id) {
        case IdFit:
            fit();
            break;
        case IdOne:
            actualSize();
            break;
        case IdZoomIn:
            zoomAt(1.25, canvas.right / 2.0, canvas.bottom / 2.0);
            break;
        case IdZoomOut:
            zoomAt(0.8, canvas.right / 2.0, canvas.bottom / 2.0);
            break;
        case IdToggleContrast:
            toggleContrastPanel();
            break;
        case IdInvert:
            setInvert(Button_GetCheck(control(IdInvert)) == BST_CHECKED);
            break;
        case IdLock:
        case IdAutoPerSlice:
            break;
        case IdSave:
            savePng();
            break;
        case IdCopy:
            copyImage();
            break;
        case IdHelp:
            helpVisible_ = !helpVisible_;
            InvalidateRect(canvas_, nullptr, FALSE);
            break;
        case IdPin:
            togglePin();
            break;
        case IdFirst:
            requestSlice(0);
            break;
        case IdPrev:
            if (stack_) requestSlice(stack_->index - 1);
            break;
        case IdNext:
            if (stack_) requestSlice(stack_->index + 1);
            break;
        case IdLast:
            if (stack_) requestSlice(stack_->count - 1);
            break;
        case IdPlay:
            togglePlay();
            break;
        case IdAutoStack:
            autoContrastStack();
            break;
        case IdAuto:
            autoContrast();
            break;
        case IdAutoView:
            autoContrastView();
            break;
        case IdFullRange:
            // Full range == auto contrast without clipping; not saved as default.
            SendMessageW(control(IdClip), CB_SETCURSEL, 0, 0);
            if (image_) setWindow(stats_.min, stats_.max);
            break;
    }
    // Keyboard shortcuts keep working after a click on a button.
    if (id != IdPin) SetFocus(canvas_);
}

void ImagePanel::onScroll(HWND trackbar, int code) {
    const int id = GetDlgCtrlID(trackbar);
    const int pos = static_cast<int>(SendMessageW(trackbar, TBM_GETPOS, 0, 0));
    if (id == IdSlice) {
        sliderActive_ = code != TB_ENDTRACK && code != SB_ENDSCROLL;
        if (code != TB_ENDTRACK) requestSlice(pos - 1);
        return;
    }
    if (!image_ || code == TB_ENDTRACK) return;
    const int s = image_->valueScale();
    if (id == IdLoTrack) setWindow(std::min<double>(pos * s, window_.hi - 1), window_.hi);
    if (id == IdHiTrack) setWindow(window_.lo, std::max<double>(pos * s, window_.lo + 1));
    if (id == IdGammaTrack) setGamma(std::pow(2.0, pos / 100.0));
}

void ImagePanel::applyEdit(int id) {
    if (id != IdLoEdit && id != IdHiEdit && id != IdGammaEdit) return;
    wchar_t text[64] = {0};
    GetWindowTextW(control(id), text, 64);
    double value = 0;
    const bool ok = tiff::parseNumber(win::toUtf8(text), value);
    if (id == IdGammaEdit) {
        setGamma(std::min(10.0, std::max(0.1, ok && value != 0 ? value : 1.0)));
        return;
    }
    if (!image_ || !ok) {
        updateContrastControls();
        return;
    }
    const double scaled = value * image_->valueScale();
    if (id == IdLoEdit) setWindow(scaled, window_.hi);
    if (id == IdHiEdit) setWindow(window_.lo, scaled);
}

// =================================================================================================================
// loading
// =================================================================================================================

void ImagePanel::showImage(const std::optional<ImageContext>& context) {
    context_ = context;
    loadRequestedImage();
}

void ImagePanel::loadRequestedImage() {
    if (!context_) {
        loadedPath_.clear();
        ++loadSequence_;
        clearImage();
        showMessage(L"The active document has no TIFF image.");
        return;
    }
    const ImageContext context = *context_;
    const std::wstring path = context.imagePath.wstring();
    if (sameKey(path, loadedPath_)) return;

    ++loadSequence_;
    loadedPath_ = path;
    if (auto cached = cache_.get(path)) {
        onImageLoaded(context, cached);
        return;
    }
    // Within a stack keep the current slice visible while the next one is decoded.
    if (image_ && stack_ && context.isStack() && sameKey(context.stackKey, stack_->key)) {
        statusName_ = L"Loading " + fileName(context.imagePath) + L" …";
        InvalidateRect(status_, nullptr, FALSE);
    } else {
        clearImage();
        showMessage(L"Loading " + fileName(context.imagePath) + L" …");
    }
    startDecode(path, false);
}

void ImagePanel::startDecode(const std::wstring& path, bool prefetch) {
    const HWND hwnd = hwnd_;
    const int sequence = loadSequence_;
    std::thread([hwnd, path, sequence, prefetch] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* result = new DecodeResult();
        result->sequence = sequence;
        result->prefetch = prefetch;
        result->path = path;
        result->image = view::decode(path, result->error);
        if (!PostMessageW(hwnd, WM_APP_DECODED, 0, reinterpret_cast<LPARAM>(result))) delete result;
        if (SUCCEEDED(com)) CoUninitialize();
    }).detach();
}

void ImagePanel::onDecoded(DecodeResult* raw) {
    std::unique_ptr<DecodeResult> result(raw);
    if (result->prefetch) {
        prefetching_.erase(view::cacheKey(result->path));
        // Errors are reported when the slice is actually shown.
        if (result->image && active_) cache_.add(result->path, result->image);
        return;
    }
    if (result->image && active_) cache_.add(result->path, result->image);
    if (result->sequence != loadSequence_ || !context_) return;  // a newer request superseded this one
    if (!result->image) {
        loadedPath_.clear();
        clearImage();
        showMessage(L"Cannot display " + std::filesystem::path(result->path).filename().wstring() + L"\n" +
                    result->error);
        return;
    }
    onImageLoaded(*context_, result->image);
}

void ImagePanel::onImageLoaded(const ImageContext& context, std::shared_ptr<const imaging::Image> image) {
    const std::shared_ptr<const imaging::Image> previous = image_;
    // Contrast mapped copy for display (GDI bitmap).
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = image->width;
    info.bmiHeader.biHeight = -image->height;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) {
        loadedPath_.clear();
        clearImage();
        showMessage(L"Cannot display " + fileName(context.imagePath) + L"\nNot enough memory.");
        return;
    }
    if (bitmap_) DeleteObject(bitmap_);
    bitmap_ = bitmap;
    bits_ = static_cast<uint32_t*>(bits);
    image_ = image;
    imageName_ = fileName(context.imagePath);
    stats_ = imaging::computeStats(*image);

    const bool sameStack = context.isStack() && stack_ && sameKey(context.stackKey, stack_->key);
    const bool lock = Button_GetCheck(control(IdLock)) == BST_CHECKED;
    const bool autoPerSlice = Button_GetCheck(control(IdAutoPerSlice)) == BST_CHECKED;
    const bool keep = previous && previous->gray == image->gray && (lock || (sameStack && !autoPerSlice));
    if (!keep) autoContrast(false);
    window_.lo = std::min(window_.lo, image->maxValue() - 1);
    window_.hi = std::min(window_.hi, image->maxValue());

    // Keep the section when it still lies on the new image, otherwise show the whole image.
    if (region_) {
        const double cx = region_->x + region_->w / 2, cy = region_->y + region_->h / 2;
        if (!(cx >= 0 && cx <= image->width && cy >= 0 && cy <= image->height)) region_.reset();
    }
    std::optional<StackInfo> info2;
    if (context.isStack() && context.stack) info2 = StackInfo{context.stackKey, context.index, context.stack->count()};
    updateStackBar(info2);
    applyRegion();
    updateContrastControls();
    showMessage(L"");
    statusName_ = imageName_;
    statusSize_ = std::to_wstring(image->width) + L" × " + std::to_wstring(image->height) + L", " +
                  std::to_wstring(image->sourceBitsPerPixel) + L" bit" +
                  (image->frameCount > 1 ? L", frame 1/" + std::to_wstring(image->frameCount) : L"");
    invalidateCanvas(true);
    if (context.isStack()) prefetch(context);
}

// Decodes the neighbouring slices in the background, so browsing feels instant.
void ImagePanel::prefetch(const ImageContext& context) {
    if (!context.stack) return;
    for (const int i : {context.index + 1, context.index - 1}) {
        if (i < 0 || i >= context.stack->count()) continue;
        const std::wstring file = context.stack->files()[static_cast<size_t>(i)].wstring();
        if (cache_.get(file) || !prefetching_.insert(view::cacheKey(file)).second) continue;
        startDecode(file, true);
    }
}

// Window from the joint histogram of evenly sampled slices.
void ImagePanel::autoContrastStack() {
    if (!context_ || !context_->isStack() || !context_->stack) return;
    statusName_ = L"Computing stack contrast...";
    InvalidateRect(status_, nullptr, FALSE);
    const auto& files = context_->stack->files();
    const int count = static_cast<int>(files.size());
    const int samples = std::min(kAutoStackSamples, count);
    std::vector<std::wstring> picked;
    for (int i = 0; i < samples; ++i) {
        const std::wstring file =
            files[static_cast<size_t>(static_cast<long long>(i) * (count - 1) / std::max(1, samples - 1))].wstring();
        if (std::find(picked.begin(), picked.end(), file) == picked.end()) picked.push_back(file);
    }
    std::vector<std::shared_ptr<const imaging::Image>> cached;
    for (const std::wstring& file : picked) cached.push_back(cache_.get(file));
    const double clip = clipPercent();
    const HWND hwnd = hwnd_;
    std::thread([hwnd, picked, cached, clip] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* result = new StackWindowResult();
        std::vector<uint64_t> bins(65536, 0);
        uint64_t total = 0;
        for (size_t i = 0; i < picked.size() && result->error.empty(); ++i) {
            std::shared_ptr<const imaging::Image> image = cached[i];
            if (!image) image = view::decode(picked[i], result->error);
            if (image) total += imaging::accumulate(*image, bins);
        }
        const auto window = imaging::percentiles(bins, total, clip);
        result->lo = window.first;
        result->hi = window.second;
        result->samples = static_cast<int>(picked.size());
        if (!PostMessageW(hwnd, WM_APP_STACKWINDOW, 0, reinterpret_cast<LPARAM>(result))) delete result;
        if (SUCCEEDED(com)) CoUninitialize();
    }).detach();
}

void ImagePanel::unload() {
    context_.reset();
    loadedPath_.clear();
    ++loadSequence_;
    cache_.clear();
    prefetching_.clear();
    clearImage();
    showMessage(L"");
}

void ImagePanel::clearImage() {
    image_.reset();
    if (bitmap_) DeleteObject(bitmap_);
    bitmap_ = nullptr;
    bits_ = nullptr;
    updateStackBar(std::nullopt);
    statusName_.clear();
    statusSize_.clear();
    statusPixel_.clear();
    statusZoom_.clear();
    statusWindow_.clear();
    InvalidateRect(status_, nullptr, FALSE);
    InvalidateRect(histogram_, nullptr, FALSE);
    invalidateCanvas(false);
}

void ImagePanel::showMessage(const std::wstring& text) {
    message_ = text;
    if (canvas_) InvalidateRect(canvas_, nullptr, FALSE);
}

void ImagePanel::setPinnedState(bool pinned, const std::wstring& name) {
    Button_SetCheck(control(IdPin), pinned ? BST_CHECKED : BST_UNCHECKED);
    static std::wstring tip;
    tip = pinned ? L"Pinned to " + (name.empty() ? std::wstring(L"this image") : name) +
                       L": click to follow the active document again"
                 : L"Pin: keep the panel open and on this image when switching to other documents";
    TOOLINFOW info = {};
    info.cbSize = sizeof(info);
    info.hwnd = hwnd_;
    info.uId = reinterpret_cast<UINT_PTR>(control(IdPin));
    info.lpszText = &tip[0];
    SendMessageW(tooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
}

// =================================================================================================================
// contrast
// =================================================================================================================

double ImagePanel::clipPercent() const {
    const int index = static_cast<int>(SendMessageW(control(IdClip), CB_GETCURSEL, 0, 0));
    return index >= 0 && index < static_cast<int>(std::size(kClipNumbers)) ? kClipNumbers[index] : 0.5;
}

void ImagePanel::autoContrast(bool redraw) {
    if (!image_) return;
    const auto window = imaging::percentiles(stats_.histogram.data(), stats_.histogram.size(),
                                             static_cast<uint64_t>(image_->width) * image_->height, clipPercent());
    window_.lo = window.first;
    window_.hi = window.second;
    window_.gamma = 1;
    if (redraw) {
        updateContrastControls();
        invalidateCanvas(true);
    }
}

// Auto contrast computed only from the currently visible part of the image.
void ImagePanel::autoContrastView() {
    if (!image_) return;
    const RECT r = visibleImageRect();
    if (r.right <= r.left || r.bottom <= r.top) return;
    const auto window =
        imaging::regionWindow(*image_, r.left, r.top, r.right - r.left, r.bottom - r.top, clipPercent());
    window_.lo = window.first;
    window_.hi = window.second;
    updateContrastControls();
    invalidateCanvas(true);
}

void ImagePanel::setWindow(double lo, double hi) {
    const int max = image_ ? image_->maxValue() : 65535;
    const int newLo = static_cast<int>(std::lround(std::max(0.0, std::min(max - 1.0, lo))));
    const int newHi = static_cast<int>(std::lround(std::max(newLo + 1.0, std::min<double>(max, hi))));
    window_.lo = newLo;
    window_.hi = newHi;
    updateContrastControls();
    invalidateCanvas(true);
}

void ImagePanel::setInvert(bool invert) {
    window_.invert = invert;
    updateContrastControls();
    invalidateCanvas(true);
}

void ImagePanel::setGamma(double gamma) {
    window_.gamma = gamma;
    updateContrastControls();
    invalidateCanvas(true);
}

void ImagePanel::updateContrastControls() {
    Button_SetCheck(control(IdInvert), window_.invert ? BST_CHECKED : BST_UNCHECKED);
    if (!image_) return;
    const int s = image_->valueScale();
    const HWND focus = GetFocus();
    const struct {
        int track, edit, value;
    } rows[] = {{IdLoTrack, IdLoEdit, window_.lo}, {IdHiTrack, IdHiEdit, window_.hi}};
    for (const auto& row : rows) {
        const HWND track = control(row.track);
        SendMessageW(track, TBM_SETRANGEMIN, FALSE,
                     static_cast<LPARAM>(std::floor(stats_.min / static_cast<double>(s))));
        SendMessageW(track, TBM_SETRANGEMAX, FALSE,
                     static_cast<LPARAM>(std::ceil(stats_.max / static_cast<double>(s))));
        SendMessageW(track, TBM_SETPOS, TRUE, std::lround(row.value / static_cast<double>(s)));
        if (focus != control(row.edit))
            SetWindowTextW(control(row.edit), std::to_wstring(std::lround(row.value / static_cast<double>(s))).c_str());
    }
    SendMessageW(control(IdGammaTrack), TBM_SETPOS, TRUE, std::lround(std::log2(window_.gamma) * 100));
    if (focus != control(IdGammaEdit)) SetWindowTextW(control(IdGammaEdit), fixed2(window_.gamma).c_str());
    statusWindow_ = L"W " + std::to_wstring(std::lround(window_.lo / static_cast<double>(s))) + L"–" +
                    std::to_wstring(std::lround(window_.hi / static_cast<double>(s))) +
                    (window_.gamma != 1 ? L" γ " + fixed2(window_.gamma) : L"");
    InvalidateRect(status_, nullptr, FALSE);
    InvalidateRect(histogram_, nullptr, FALSE);
}

void ImagePanel::toggleContrastPanel() {
    showContrast_ = !showContrast_;
    settings().showContrast = showContrast_;
    settings().save();
    layout();
}

// =================================================================================================================
// view
// =================================================================================================================

void ImagePanel::invalidateCanvas(bool lut) {
    lutDirty_ = lutDirty_ || lut;
    if (image_) {
        const double percent = scale_ * 100;
        if (scale_ < 0.1)
            statusZoom_ = std::to_wstring(std::lround(percent * 10) / 10) + L"." +
                          std::to_wstring(std::lround(percent * 10) % 10) + L" %";
        else
            statusZoom_ = std::to_wstring(std::lround(percent)) + L" %";
        InvalidateRect(status_, nullptr, FALSE);
    }
    if (canvas_) InvalidateRect(canvas_, nullptr, FALSE);
}

void ImagePanel::fit() {
    region_.reset();
    applyRegion();
}

// Scales and centers the requested section so it is completely visible in the panel.
void ImagePanel::applyRegion() {
    if (!image_ || !canvas_) return;
    RECT client;
    GetClientRect(canvas_, &client);
    const double cw = client.right, ch = client.bottom;
    if (cw <= 0 || ch <= 0) return;
    const RectD r =
        region_ ? *region_ : RectD{0, 0, static_cast<double>(image_->width), static_cast<double>(image_->height)};
    scale_ = std::min({64.0, cw / r.w, ch / r.h});
    ox_ = cw / 2 - (r.x + r.w / 2) * scale_;
    oy_ = ch / 2 - (r.y + r.h / 2) * scale_;
    invalidateCanvas(false);
}

// Remembers the currently visible section after the user zoomed or panned.
void ImagePanel::captureRegion() {
    RECT client;
    GetClientRect(canvas_, &client);
    if (!image_ || client.right <= 0 || client.bottom <= 0) return;
    region_ = RectD{-ox_ / scale_, -oy_ / scale_, client.right / scale_, client.bottom / scale_};
}

void ImagePanel::zoomAt(double factor, double sx, double sy) {
    if (!image_) return;
    const double scale = std::min(64.0, std::max(0.01, scale_ * factor));
    ox_ = sx - (sx - ox_) * scale / scale_;
    oy_ = sy - (sy - oy_) * scale / scale_;
    scale_ = scale;
    captureRegion();
    invalidateCanvas(false);
}

void ImagePanel::zoomToBox(int x0, int y0, int x1, int y1) {
    region_ = RectD{(std::min(x0, x1) - ox_) / scale_, (std::min(y0, y1) - oy_) / scale_, std::abs(x1 - x0) / scale_,
                    std::abs(y1 - y0) / scale_};
    applyRegion();
}

void ImagePanel::actualSize() {
    RECT client;
    GetClientRect(canvas_, &client);
    const double x = mouseInside_ ? mouse_.x : client.right / 2.0;
    const double y = mouseInside_ ? mouse_.y : client.bottom / 2.0;
    zoomAt(1 / scale_, x, y);
}

RECT ImagePanel::visibleImageRect() const {
    RECT client;
    GetClientRect(canvas_, &client);
    RECT r;
    r.left = std::max(0L, static_cast<LONG>(std::floor(-ox_ / scale_)));
    r.top = std::max(0L, static_cast<LONG>(std::floor(-oy_ / scale_)));
    r.right = std::min(static_cast<LONG>(image_->width), static_cast<LONG>(std::ceil((client.right - ox_) / scale_)));
    r.bottom =
        std::min(static_cast<LONG>(image_->height), static_cast<LONG>(std::ceil((client.bottom - oy_) / scale_)));
    return r;
}

void ImagePanel::updatePixelInfo(int sx, int sy) {
    if (!image_) return;
    const int x = static_cast<int>(std::floor((sx - ox_) / scale_)),
              y = static_cast<int>(std::floor((sy - oy_) / scale_));
    std::wstring text;
    if (x >= 0 && y >= 0 && x < image_->width && y < image_->height) {
        const size_t i = static_cast<size_t>(y) * image_->width + x;
        std::wstring value;
        if (image_->gray) {
            value = std::to_wstring(std::lround(image_->gray16[i] / static_cast<double>(image_->valueScale())));
        } else {
            const uint8_t* p = &image_->bgra[i * 4];
            value = L"R" + std::to_wstring(p[2]) + L" G" + std::to_wstring(p[1]) + L" B" + std::to_wstring(p[0]);
        }
        text = L"x " + std::to_wstring(x) + L" y " + std::to_wstring(y) + L" = " + value;
    }
    if (text != statusPixel_) {
        statusPixel_ = text;
        InvalidateRect(status_, nullptr, FALSE);
    }
}

void ImagePanel::ensureMapped() {
    if (lutDirty_ && image_ && bits_) {
        GdiFlush();
        imaging::render(*image_, window_, bits_);
    }
    lutDirty_ = false;
}

LRESULT ImagePanel::handleCanvas(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            const HDC dc = BeginPaint(canvas_, &ps);
            RECT client;
            GetClientRect(canvas_, &client);
            const HDC memory = CreateCompatibleDC(dc);
            const HBITMAP buffer = CreateCompatibleBitmap(dc, std::max(1L, client.right), std::max(1L, client.bottom));
            const HGDIOBJ old = SelectObject(memory, buffer);
            paintCanvas(memory, client);
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteObject(buffer);
            DeleteDC(memory);
            EndPaint(canvas_, &ps);
            return 0;
        }
        case WM_SIZE:
            applyRegion();
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            spaceDown_ = false;
            return 0;
        case WM_CONTEXTMENU:
            return 0;
        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            SetFocus(canvas_);
            if (!image_) return 0;
            const bool shift = (wParam & MK_SHIFT) != 0;
            DragMode mode = DragMode::None;
            if (message == WM_MBUTTONDOWN || (message == WM_LBUTTONDOWN && (shift || spaceDown_)))
                mode = DragMode::Pan;
            else if (message == WM_LBUTTONDOWN)
                mode = DragMode::Box;
            else
                mode = DragMode::Window;
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            drag_ = Drag{mode, x, y, x, y, ox_, oy_, window_.lo, window_.hi};
            SetCapture(canvas_);
            if (mode == DragMode::Pan) SetCursor(LoadCursor(nullptr, IDC_SIZEALL));
            return 0;
        }
        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            mouse_ = {x, y};
            if (!mouseInside_) {
                mouseInside_ = true;
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, canvas_, 0};
                TrackMouseEvent(&track);
            }
            updatePixelInfo(x, y);
            if (drag_.mode == DragMode::None) return 0;
            drag_.x = x;
            drag_.y = y;
            const int dx = x - drag_.x0, dy = y - drag_.y0;
            if (drag_.mode == DragMode::Pan) {
                ox_ = drag_.ox + dx;
                oy_ = drag_.oy + dy;
                captureRegion();
                invalidateCanvas(false);
            } else if (drag_.mode == DragMode::Box) {
                invalidateCanvas(false);
            } else if (drag_.mode == DragMode::Window && image_) {
                RECT client;
                GetClientRect(canvas_, &client);
                const double k = (stats_.max - stats_.min + 1.0) / std::max(200L, client.right);
                const double width = std::max(1.0, (drag_.hi - drag_.lo) + dx * k * 2);
                const double level = (drag_.lo + drag_.hi) / 2.0 - dy * k;
                setWindow(level - width / 2, level + width / 2);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            mouseInside_ = false;
            if (!statusPixel_.empty()) {
                statusPixel_.clear();
                InvalidateRect(status_, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
        case WM_MBUTTONUP:
        case WM_RBUTTONUP: {
            if (drag_.mode == DragMode::None) return 0;
            const Drag d = drag_;
            drag_ = Drag();
            ReleaseCapture();
            if (d.mode == DragMode::Box && std::abs(d.x - d.x0) > 4 && std::abs(d.y - d.y0) > 4)
                zoomToBox(d.x0, d.y0, d.x, d.y);
            else
                invalidateCanvas(false);
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (drag_.mode != DragMode::None && reinterpret_cast<HWND>(lParam) != canvas_) {
                drag_ = Drag();
                invalidateCanvas(false);
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursor(nullptr, drag_.mode == DragMode::Pan || spaceDown_ ? IDC_SIZEALL : IDC_CROSS));
                return TRUE;
            }
            break;
        case WM_MOUSEWHEEL: {
            POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(canvas_, &point);
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (delta != 0) zoomAt(std::pow(1.2, delta > 0 ? 1 : -1), point.x, point.y);
            return 0;
        }
        case WM_LBUTTONDBLCLK:
            fit();
            return 0;
        case WM_COPY:  // Notepad++ sends it for Ctrl+C when a panel has the focus
            copyImage();
            return 0;
        case WM_KEYUP:
            if (wParam == VK_SPACE) spaceDown_ = false;
            return 0;
        case WM_KEYDOWN: {
            RECT client;
            GetClientRect(canvas_, &client);
            const double cx = mouseInside_ ? mouse_.x : client.right / 2.0;
            const double cy = mouseInside_ ? mouse_.y : client.bottom / 2.0;
            const bool ctrl = GetKeyState(VK_CONTROL) < 0;
            switch (wParam) {
                case VK_SPACE:
                    spaceDown_ = true;
                    break;
                case 'F':
                case VK_ESCAPE:
                    fit();
                    break;
                case '1':
                case VK_NUMPAD1:
                    actualSize();
                    break;
                case VK_ADD:
                case VK_OEM_PLUS:
                    zoomAt(1.25, cx, cy);
                    break;
                case VK_SUBTRACT:
                case VK_OEM_MINUS:
                    zoomAt(0.8, cx, cy);
                    break;
                case 'A':
                    autoContrast();
                    break;
                case 'V':
                    autoContrastView();
                    break;
                case 'I':
                    setInvert(!window_.invert);
                    break;
                case 'C':
                    if (ctrl)
                        copyImage();
                    else
                        toggleContrastPanel();
                    break;
                case VK_NEXT:
                    if (stack_) requestSlice(stack_->index + 1);
                    break;
                case VK_PRIOR:
                    if (stack_) requestSlice(stack_->index - 1);
                    break;
                case VK_HOME:
                    requestSlice(0);
                    break;
                case VK_END:
                    if (stack_) requestSlice(stack_->count - 1);
                    break;
                case 'P':
                    togglePlay();
                    break;
            }
            return 0;
        }
        case WM_CHAR:
            return 0;
    }
    return DefWindowProcW(canvas_, message, wParam, lParam);
}

void ImagePanel::paintCanvas(HDC dc, const RECT& client) {
    win::fill(dc, client, kCanvasBackground);
    SetBkMode(dc, TRANSPARENT);
    const HGDIOBJ oldFont = SelectObject(dc, font_);

    if (image_ && bitmap_) {
        ensureMapped();
        const double w = image_->width, h = image_->height;
        const double sx0 = std::max(0.0, std::floor(-ox_ / scale_)), sy0 = std::max(0.0, std::floor(-oy_ / scale_));
        const double sx1 = std::min(w, std::ceil((client.right - ox_) / scale_));
        const double sy1 = std::min(h, std::ceil((client.bottom - oy_) / scale_));
        if (sx1 > sx0 && sy1 > sy0) {
            const int dx0 = static_cast<int>(std::lround(ox_ + sx0 * scale_));
            const int dy0 = static_cast<int>(std::lround(oy_ + sy0 * scale_));
            const int dx1 = static_cast<int>(std::lround(ox_ + sx1 * scale_));
            const int dy1 = static_cast<int>(std::lround(oy_ + sy1 * scale_));
            const HDC source = CreateCompatibleDC(dc);
            const HGDIOBJ oldBitmap = SelectObject(source, bitmap_);
            // Smooth downscaling while idle; nearest neighbour when zoomed in and while dragging.
            const bool smooth = scale_ < 1 && drag_.mode == DragMode::None;
            SetStretchBltMode(dc, smooth ? HALFTONE : COLORONCOLOR);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, dx0, dy0, dx1 - dx0, dy1 - dy0, source, static_cast<int>(sx0), static_cast<int>(sy0),
                       static_cast<int>(sx1 - sx0), static_cast<int>(sy1 - sy0), SRCCOPY);
            SelectObject(source, oldBitmap);
            DeleteDC(source);
        }
        if (drag_.mode == DragMode::Box) {
            const RECT box = {std::min(drag_.x0, drag_.x), std::min(drag_.y0, drag_.y), std::max(drag_.x0, drag_.x) + 1,
                              std::max(drag_.y0, drag_.y) + 1};
            const HBRUSH brush = CreateSolidBrush(RGB(55, 148, 255));
            FrameRect(dc, &box, brush);
            DeleteObject(brush);
        }
    }

    if (!message_.empty()) {
        RECT rect = client;
        InflateRect(&rect, -win::scale(16, dpi_), -win::scale(16, dpi_));
        RECT measure = rect;
        SetTextColor(dc, kCanvasText);
        DrawTextW(dc, message_.c_str(), -1, &measure, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        const int height = measure.bottom - measure.top;
        rect.top = std::max(rect.top, (client.bottom - height) / 2);
        DrawTextW(dc, message_.c_str(), -1, &rect, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    }

    if (helpVisible_) {
        const int margin = win::scale(8, dpi_), padding = win::scale(8, dpi_);
        const int width = std::min(win::scale(290, dpi_), static_cast<int>(client.right) - 2 * margin);
        RECT text = {0, 0, std::max(10, width - 2 * padding), 0};
        DrawTextW(dc, kHelpText, -1, &text, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        RECT box = {client.right - margin - width, margin, client.right - margin,
                    margin + (text.bottom - text.top) + 2 * padding};
        win::fill(dc, box, RGB(37, 37, 38));
        const HBRUSH border = CreateSolidBrush(RGB(60, 60, 60));
        FrameRect(dc, &box, border);
        DeleteObject(border);
        InflateRect(&box, -padding, -padding);
        SetTextColor(dc, RGB(212, 212, 212));
        DrawTextW(dc, kHelpText, -1, &box, DT_WORDBREAK | DT_NOPREFIX);
    }
    SelectObject(dc, oldFont);
}

void ImagePanel::paintStatus(HDC dc, const RECT& client) {
    const win::Theme theme = win::theme();
    win::fill(dc, client, theme.panel);
    const HPEN pen = CreatePen(PS_SOLID, 1, theme.border);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, 0, 0, nullptr);
    LineTo(dc, client.right, 0);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    SetBkMode(dc, TRANSPARENT);
    const HGDIOBJ oldFont = SelectObject(dc, font_);
    int x = win::scale(6, dpi_);
    const int gap = win::scale(12, dpi_);
    bool first = true;
    for (const std::wstring* part : {&statusName_, &statusSize_, &statusPixel_, &statusZoom_, &statusWindow_}) {
        if (part->empty()) continue;
        SIZE size = {};
        GetTextExtentPoint32W(dc, part->c_str(), static_cast<int>(part->size()), &size);
        RECT rect = {x, 0, client.right, client.bottom};
        SetTextColor(dc, first ? theme.text : theme.muted);
        DrawTextW(dc, part->c_str(), -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        x += size.cx + gap;
        first = false;
        if (x >= client.right) break;
    }
    SelectObject(dc, oldFont);
}

// =================================================================================================================
// histogram
// =================================================================================================================

std::pair<double, double> ImagePanel::histDomain() const {
    // Show the relevant data range, extended to include the window markers.
    const double a = std::min(stats_.axisMin, window_.lo), b = std::max(stats_.axisMax, window_.hi);
    return {a, std::max(a + 1, b)};
}

LRESULT ImagePanel::handleHistogram(UINT message, WPARAM wParam, LPARAM lParam) {
    RECT client;
    GetClientRect(histogram_, &client);
    const double width = std::max(1L, client.right);
    const auto valueToX = [&](double v) {
        const auto d = histDomain();
        return (v - d.first) / (d.second - d.first) * width;
    };
    const auto xToValue = [&](double x) {
        const auto d = histDomain();
        return d.first + x / width * (d.second - d.first);
    };
    switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            const HDC dc = BeginPaint(histogram_, &ps);
            const HDC memory = CreateCompatibleDC(dc);
            const HBITMAP buffer = CreateCompatibleBitmap(dc, std::max(1L, client.right), std::max(1L, client.bottom));
            const HGDIOBJ old = SelectObject(memory, buffer);
            paintHistogram(memory, client);
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteObject(buffer);
            DeleteDC(memory);
            EndPaint(histogram_, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!image_) return 0;
            const int x = GET_X_LPARAM(lParam);
            const double xl = valueToX(window_.lo), xh = valueToX(window_.hi);
            const int grip = win::scale(6, dpi_);
            if (std::abs(x - xl) <= grip)
                histTarget_ = HistTarget::Lo;
            else if (std::abs(x - xh) <= grip)
                histTarget_ = HistTarget::Hi;
            else if (x > xl && x < xh)
                histTarget_ = HistTarget::Move;
            else
                histTarget_ = std::abs(x - xl) < std::abs(x - xh) ? HistTarget::Lo : HistTarget::Hi;
            histStartX_ = x;
            histStartLo_ = window_.lo;
            histStartHi_ = window_.hi;
            SetCapture(histogram_);
            if (histTarget_ != HistTarget::Move) handleHistogram(WM_MOUSEMOVE, wParam, lParam);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (histTarget_ == HistTarget::None || !image_) return 0;
            const int x = GET_X_LPARAM(lParam);
            const double value = xToValue(x);
            if (histTarget_ == HistTarget::Lo) {
                setWindow(std::min(value, window_.hi - 1.0), window_.hi);
            } else if (histTarget_ == HistTarget::Hi) {
                setWindow(window_.lo, std::max(value, window_.lo + 1.0));
            } else {
                // Moving keeps the window width; the domain is taken from the start of the drag.
                const double dv =
                    (x - histStartX_) / width *
                    (std::max<double>(stats_.axisMax, histStartHi_) - std::min<double>(stats_.axisMin, histStartLo_));
                setWindow(histStartLo_ + dv, histStartHi_ + dv);
            }
            return 0;
        }
        case WM_LBUTTONUP:
            histTarget_ = HistTarget::None;
            ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            histTarget_ = HistTarget::None;
            return 0;
    }
    return DefWindowProcW(histogram_, message, wParam, lParam);
}

void ImagePanel::paintHistogram(HDC dc, const RECT& client) {
    const win::Theme theme = win::theme();
    const COLORREF background = theme.dark ? win::blend(theme.background, RGB(0, 0, 0), 0.2) : RGB(250, 250, 250);
    const COLORREF bar = theme.dark ? RGB(106, 106, 106) : RGB(160, 160, 160);
    win::fill(dc, client, background);
    if (!image_ || client.right <= 0) return;

    const int w = client.right, h = client.bottom;
    const auto domain = histDomain();
    const int a = static_cast<int>(domain.first), b = static_cast<int>(domain.second);
    std::vector<double> columns(static_cast<size_t>(w), 0);
    const double span = b - a + 1.0;
    for (int v = std::max(0, a); v <= b && v < static_cast<int>(stats_.histogram.size()); ++v) {
        const int column = std::min(w - 1, static_cast<int>((v - a) / span * w));
        columns[static_cast<size_t>(column)] += stats_.histogram[static_cast<size_t>(v)];
    }
    double peak = 0;
    for (double c : columns) peak = std::max(peak, std::log1p(c));

    const auto valueToX = [&](double v) { return (v - domain.first) / (domain.second - domain.first) * w; };
    const int xl = static_cast<int>(std::lround(valueToX(window_.lo)));
    const int xh = static_cast<int>(std::lround(valueToX(window_.hi)));
    const COLORREF windowBackground = win::blend(background, theme.accent, 0.18);
    const COLORREF windowBar = win::blend(bar, theme.accent, 0.18);
    for (int x = 0; x < w; ++x) {
        const bool inside = x >= xl && x < xh;
        if (inside) win::fill(dc, RECT{x, 0, x + 1, h}, windowBackground);
        const int barHeight =
            peak > 0 ? static_cast<int>(std::log1p(columns[static_cast<size_t>(x)]) / peak * (h - 2)) : 0;
        if (barHeight > 0) win::fill(dc, RECT{x, h - barHeight, x + 1, h}, inside ? windowBar : bar);
    }

    const HPEN pen = CreatePen(PS_SOLID, win::scale(2, dpi_), theme.accent);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, xl, 0, nullptr);
    LineTo(dc, xl, h);
    MoveToEx(dc, xh, 0, nullptr);
    LineTo(dc, xh, h);
    // transfer curve
    bool first = true;
    for (int x = std::max(0, xl); x <= std::min(w, xh); x += 2) {
        double t = static_cast<double>(x - xl) / std::max(1, xh - xl);
        t = std::pow(t, 1 / window_.gamma);
        if (window_.invert) t = 1 - t;
        const int y = static_cast<int>(std::lround(h - t * h));
        if (first)
            MoveToEx(dc, x, y, nullptr);
        else
            LineTo(dc, x, y);
        first = false;
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// =================================================================================================================
// stack navigation
// =================================================================================================================

void ImagePanel::updateStackBar(const std::optional<StackInfo>& info) {
    const bool changedStack = !info || !stack_ || !sameKey(info->key, stack_->key);
    const bool visibilityChanged = info.has_value() != stack_.has_value();
    stack_ = info;
    if (!info || changedStack) stopPlay();
    if (visibilityChanged) layout();
    if (!info) return;
    const HWND slider = control(IdSlice);
    SendMessageW(slider, TBM_SETRANGEMIN, FALSE, 1);
    SendMessageW(slider, TBM_SETRANGEMAX, TRUE, info->count);
    if (!sliderActive_) SendMessageW(slider, TBM_SETPOS, TRUE, info->index + 1);
    SetWindowTextW(control(IdSliceLabel),
                   (std::to_wstring(info->index + 1) + L" / " + std::to_wstring(info->count)).c_str());
    if (playing_) {
        const int fpsIndex = static_cast<int>(SendMessageW(control(IdFps), CB_GETCURSEL, 0, 0));
        const int fps = fpsIndex >= 0 && fpsIndex < static_cast<int>(std::size(kFpsValues)) ? kFpsValues[fpsIndex] : 5;
        SetTimer(hwnd_, kPlayTimer, static_cast<UINT>(1000 / fps), nullptr);
    }
}

// Slices are switched by the plugin, so the XML tab and the image always stay in sync.
void ImagePanel::requestSlice(int index) {
    if (!stack_) return;
    index = std::max(0, std::min(stack_->count - 1, index));
    if (index != stack_->index) goToSlice(stack_->key, index);
}

void ImagePanel::togglePlay() {
    if (!stack_) return;
    playing_ = !playing_;
    SetWindowTextW(control(IdPlay), playing_ ? L"❚❚" : L"▶");
    if (playing_) requestSlice((stack_->index + 1) % stack_->count);
}

void ImagePanel::stopPlay() {
    playing_ = false;
    if (hwnd_) {
        KillTimer(hwnd_, kPlayTimer);
        SetWindowTextW(control(IdPlay), L"▶");
    }
}

// =================================================================================================================
// export
// =================================================================================================================

void ImagePanel::savePng() {
    if (!image_ || !bits_) return;
    ensureMapped();
    std::wstring name = imageName_;
    const wchar_t* ext = PathFindExtensionW(name.c_str());
    if (_wcsicmp(ext, L".tif") == 0 || _wcsicmp(ext, L".tiff") == 0) name.resize(name.size() - wcslen(ext));
    const std::wstring file = win::saveFileDialog(hwnd_, L"PNG image (*.png)\0*.png\0", L"png", name + L".png");
    if (file.empty()) return;
    std::wstring error;
    statusName_ =
        view::savePng(file, image_->width, image_->height, bits_, error) ? L"Saved " + file : L"Save failed: " + error;
    InvalidateRect(status_, nullptr, FALSE);
}

void ImagePanel::copyImage() {
    if (!image_ || !bits_) return;
    ensureMapped();
    std::wstring error;
    statusName_ = view::copyToClipboard(hwnd_, image_->width, image_->height, bits_, error)
                      ? L"Image copied to clipboard"
                      : L"Copy failed: " + error;
    InvalidateRect(status_, nullptr, FALSE);
}
