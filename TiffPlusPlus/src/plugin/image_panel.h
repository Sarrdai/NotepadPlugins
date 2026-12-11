// Docked image panel: a native viewer (GDI + WIC) for the image of the active tab or the current slice of a stack.
// Zoom, pan, contrast (histogram, min/max, gamma, auto contrast), invert, stack navigation and export.
#pragma once

#include <windows.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "../core/imaging.h"
#include "image_view.h"
#include "plugin.h"

class ImagePanel {
public:
    static ImagePanel& instance();

    void toggle();
    void showForRestore();  // Notepad++ restores the docked panel at startup: show it, never hide it
    void togglePinFromMenu();
    void onDocumentActivated();  // an unpinned panel closes for other documents and reopens for TIFFs
    void refresh();              // the active slice changed
    void onThemeChanged();
    void shutdown();

private:
    struct RectD {
        double x, y, w, h;
    };
    struct StackInfo {
        std::wstring key;
        int index = 0;
        int count = 0;
    };
    enum class DragMode { None, Box, Pan, Window };
    struct Drag {
        DragMode mode = DragMode::None;
        int x0 = 0, y0 = 0, x = 0, y = 0;
        double ox = 0, oy = 0;
        int lo = 0, hi = 0;
    };
    struct DecodeResult;
    struct StackWindowResult;

    // --- host state ---
    HWND hwnd_ = nullptr;
    bool registered_ = false;
    bool active_ = false;
    bool autoClosed_ = false;             // hidden because a non-TIFF document was activated
    std::optional<ImageContext> pinned_;  // shown regardless of the active tab while set
    HICON tabIcon_ = nullptr;

    // --- controls ---
    int dpi_ = 96;
    HFONT font_ = nullptr;
    HWND tooltip_ = nullptr;
    HWND canvas_ = nullptr;
    HWND histogram_ = nullptr;
    HWND status_ = nullptr;
    std::map<int, int> widths_;  // preferred control widths (pixels)

    // --- image and view ---
    std::shared_ptr<const imaging::Image> image_;
    imaging::Stats stats_;
    imaging::Window window_;
    std::wstring imageName_;
    HBITMAP bitmap_ = nullptr;  // contrast mapped image (top-down BGRA)
    uint32_t* bits_ = nullptr;
    bool lutDirty_ = false;
    double scale_ = 1, ox_ = 0, oy_ = 0;
    std::optional<RectD> region_;  // section the user wants to see (image coordinates); none = whole image
    Drag drag_;
    bool spaceDown_ = false;
    POINT mouse_ = {-1, -1};
    bool mouseInside_ = false;
    std::wstring message_ = L"";
    bool helpVisible_ = false;
    bool showContrast_ = true;
    std::wstring statusName_, statusSize_, statusPixel_, statusZoom_, statusWindow_;

    // --- stack ---
    std::optional<StackInfo> stack_;
    bool sliderActive_ = false;
    bool playing_ = false;

    // --- loading ---
    std::optional<ImageContext> context_;
    std::wstring loadedPath_;
    int loadSequence_ = 0;
    view::PixelCache cache_{sizeof(void*) == 8 ? (768ull << 20) : (192ull << 20)};
    std::set<std::wstring> prefetching_;

    // --- histogram dragging ---
    enum class HistTarget { None, Lo, Hi, Move };
    HistTarget histTarget_ = HistTarget::None;
    int histStartX_ = 0, histStartLo_ = 0, histStartHi_ = 0;

    ImagePanel() = default;

    // host
    bool create();
    void registerDocking();
    void setVisible(bool visible);
    void setActive(bool active);
    std::optional<ImageContext> effectiveContext();
    void togglePin();
    void setPinned(const std::optional<ImageContext>& context);

    // window procedures
    static INT_PTR CALLBACK dialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK canvasProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK histogramProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK statusProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK editProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR);
    INT_PTR handleDialog(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleCanvas(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleHistogram(UINT message, WPARAM wParam, LPARAM lParam);

    // controls and layout
    void createControls();
    HWND control(int id) const;
    void addTooltip(HWND control, const wchar_t* text);
    void layout();
    void onCommand(int id, int code);
    void onScroll(HWND trackbar, int code);
    void applyEdit(int id);

    // loading
    void showImage(const std::optional<ImageContext>& context);
    void loadRequestedImage();
    void startDecode(const std::wstring& path, bool prefetch);
    void onDecoded(DecodeResult* result);
    void onImageLoaded(const ImageContext& context, std::shared_ptr<const imaging::Image> image);
    void prefetch(const ImageContext& context);
    void autoContrastStack();
    void unload();
    void clearImage();
    void showMessage(const std::wstring& text);
    void setPinnedState(bool pinned, const std::wstring& name);

    // contrast
    double clipPercent() const;
    void autoContrast(bool redraw = true);
    void autoContrastView();
    void setWindow(double lo, double hi);
    void updateContrastControls();
    void toggleContrastPanel();
    void setInvert(bool invert);
    void setGamma(double gamma);

    // view
    void invalidateCanvas(bool lut);
    void fit();
    void applyRegion();
    void captureRegion();
    void zoomAt(double factor, double sx, double sy);
    void zoomToBox(int x0, int y0, int x1, int y1);
    void actualSize();
    RECT visibleImageRect() const;
    void updatePixelInfo(int sx, int sy);
    void paintCanvas(HDC dc, const RECT& client);
    void paintHistogram(HDC dc, const RECT& client);
    void paintStatus(HDC dc, const RECT& client);
    std::pair<double, double> histDomain() const;
    void ensureMapped();

    // stack
    void updateStackBar(const std::optional<StackInfo>& info);
    void requestSlice(int index);
    void togglePlay();
    void stopPlay();

    // export
    void savePng();
    void copyImage();
};
