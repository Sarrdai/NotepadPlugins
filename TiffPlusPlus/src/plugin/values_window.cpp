#include "values_window.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

#include "../core/tiff.h"
#include "plugin.h"
#include "win_util.h"

namespace {

constexpr wchar_t kWindowClass[] = L"TiffPlusPlusValues";
constexpr wchar_t kChartClass[] = L"TiffPlusPlusChart";
constexpr UINT WM_APP_SERIES = WM_APP + 1;
constexpr int kExportId = 1;
constexpr int kClearId = 2;
constexpr int kFixedColumns = 2;  // Slice, File
constexpr COLORREF kLineColor = RGB(55, 120, 220);
constexpr COLORREF kCurrentColor = RGB(255, 69, 0);  // OrangeRed

double niceStep(double raw) {
    if (!(raw > 0)) return 1;
    const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    const double fraction = raw / magnitude;
    const double nice = fraction <= 1 ? 1 : fraction <= 2 ? 2 : fraction <= 5 ? 5 : 10;
    return nice * magnitude;
}

void drawText(HDC dc, const std::wstring& text, RECT rect, UINT format, COLORREF color) {
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format | DT_NOPREFIX);
}

}  // namespace

struct ValuesWindow::Result {
    tiff::ValuePath path;
    std::vector<std::optional<std::string>> values;
};

ValuesWindow* ValuesWindow::create(std::shared_ptr<tiff::Stack> stack, std::function<void(int)> goToSlice,
                                   std::function<void()> closed) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = windowProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kWindowClass;
        wc.hIcon = createPluginIcon(32, false);
        RegisterClassExW(&wc);
        WNDCLASSEXW chart = {};
        chart.cbSize = sizeof(chart);
        chart.lpfnWndProc = chartProc;
        chart.hInstance = g_module;
        chart.hCursor = LoadCursor(nullptr, IDC_HAND);
        chart.lpszClassName = kChartClass;
        RegisterClassExW(&chart);
        registered = true;
    }

    auto* self = new ValuesWindow();
    self->stack_ = std::move(stack);
    self->goToSlice_ = std::move(goToSlice);
    self->closed_ = std::move(closed);

    RECT owner = {};
    GetWindowRect(g_npp.nppHandle, &owner);
    const int dpi = win::dpiOf(g_npp.nppHandle);
    const int width = win::scale(900, dpi), height = win::scale(650, dpi);
    const int x = owner.left + std::max(0L, (owner.right - owner.left - width) / 2);
    const int y = owner.top + std::max(0L, (owner.bottom - owner.top - height) / 2);
    const std::wstring title = std::wstring(kPluginName) + L" values - " + win::fromUtf8(self->stack_->name());
    const HWND hwnd = CreateWindowExW(0, kWindowClass, title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y,
                                      width, height, g_npp.nppHandle, nullptr, g_module, self);
    if (!hwnd) {
        delete self;
        return nullptr;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    return self;
}

void ValuesWindow::activate() {
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
}

void ValuesWindow::close() {
    DestroyWindow(hwnd_);
}

void ValuesWindow::onThemeChanged() {
    SendMessageW(g_npp.nppHandle, NPPM_DARKMODESUBCLASSANDTHEME, kDarkModeHandleChange,
                 reinterpret_cast<LPARAM>(hwnd_));
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

LRESULT CALLBACK ValuesWindow::windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* self = static_cast<ValuesWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<ValuesWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (self->closed_) self->closed_();
        if (self->font_) DeleteObject(self->font_);
        if (self->boldFont_) DeleteObject(self->boldFont_);
        delete self;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return self->handle(message, wParam, lParam);
}

LRESULT ValuesWindow::handle(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            createChildren();
            return 0;
        case WM_SIZE:
            layout();
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == kExportId) exportCsv();
            if (LOWORD(wParam) == kClearId) clearSeries();
            return 0;
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header->hwndFrom != list_) break;
            if (header->code == LVN_GETDISPINFOW) {
                auto* info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                if (!(info->item.mask & LVIF_TEXT)) return 0;
                const int row = info->item.iItem, column = info->item.iSubItem;
                if (column == 0) {
                    cellText_ = std::to_wstring(row + 1);
                } else if (column == 1) {
                    cellText_ = stack_->files()[static_cast<size_t>(row)].filename().wstring();
                } else {
                    const size_t s = static_cast<size_t>(column - kFixedColumns);
                    const auto& value = s < series_.size() ? series_[s].values[static_cast<size_t>(row)] : std::nullopt;
                    cellText_ = value ? win::fromUtf8(*value) : std::wstring();
                }
                info->item.pszText = &cellText_[0];
                return 0;
            }
            if (header->code == LVN_ITEMCHANGED) {
                const auto* change = reinterpret_cast<const NMLISTVIEW*>(lParam);
                if (!syncing_ && change->iItem >= 0 && (change->uNewState & LVIS_SELECTED) &&
                    !(change->uOldState & LVIS_SELECTED)) {
                    goToSlice_(change->iItem);
                }
                return 0;
            }
            break;
        }
        case WM_APP_SERIES:
            onResult(reinterpret_cast<Result*>(lParam));
            return 0;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            if (font_) DeleteObject(font_);
            if (boldFont_) DeleteObject(boldFont_);
            font_ = win::createUiFont(dpi_);
            boldFont_ = win::createUiFont(dpi_, true);
            for (HWND child : {exportButton_, clearButton_, hint_, list_, status_})
                SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
            const auto* rect = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd_, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_DESTROY:
            SendMessageW(g_npp.nppHandle, NPPM_MODELESSDIALOG, MODELESSDIALOGREMOVE, reinterpret_cast<LPARAM>(hwnd_));
            return 0;
    }
    return DefWindowProcW(hwnd_, message, wParam, lParam);
}

void ValuesWindow::createChildren() {
    dpi_ = win::dpiOf(hwnd_);
    font_ = win::createUiFont(dpi_);
    boldFont_ = win::createUiFont(dpi_, true);
    const auto child = [this](const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
        const HWND hwnd = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd_,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
        return hwnd;
    };
    exportButton_ = child(L"BUTTON", L"Export CSV...", BS_PUSHBUTTON | WS_TABSTOP, kExportId);
    clearButton_ = child(L"BUTTON", L"Clear", BS_PUSHBUTTON | WS_TABSTOP, kClearId);
    hint_ =
        child(L"STATIC", L"Add more: caret on a value line, then Plugins > Tiff++ > Values Across Stack (Ctrl+Alt+V)",
              SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_CENTERIMAGE, 0);
    chart_ = CreateWindowExW(0, kChartClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd_, nullptr, g_module, this);
    SetWindowLongPtrW(chart_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    list_ = child(WC_LISTVIEWW, L"",
                  LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDATA | WS_TABSTOP | WS_BORDER, 0);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    status_ = child(L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_CENTERIMAGE, 0);

    LVCOLUMNW column = {};
    column.mask = LVCF_TEXT | LVCF_WIDTH;
    column.cx = win::scale(60, dpi_);
    column.pszText = const_cast<wchar_t*>(L"Slice");
    ListView_InsertColumn(list_, 0, &column);
    column.cx = win::scale(220, dpi_);
    column.pszText = const_cast<wchar_t*>(L"File");
    ListView_InsertColumn(list_, 1, &column);
    ListView_SetItemCountEx(list_, stack_->count(), LVSICF_NOINVALIDATEALL);

    // Notepad++ themes the controls in dark mode and lets Tab move between them.
    SendMessageW(g_npp.nppHandle, NPPM_DARKMODESUBCLASSANDTHEME, kDarkModeInit, reinterpret_cast<LPARAM>(hwnd_));
    SendMessageW(g_npp.nppHandle, NPPM_MODELESSDIALOG, MODELESSDIALOGADD, reinterpret_cast<LPARAM>(hwnd_));
    layout();
}

void ValuesWindow::layout() {
    if (!list_) return;
    RECT client;
    GetClientRect(hwnd_, &client);
    const int pad = win::scale(6, dpi_), bar = win::scale(26, dpi_), statusHeight = win::scale(22, dpi_);
    const int buttonWidth = win::scale(96, dpi_), smallButton = win::scale(64, dpi_);
    int x = pad;
    MoveWindow(exportButton_, x, pad, buttonWidth, bar - 2, TRUE);
    x += buttonWidth + pad;
    MoveWindow(clearButton_, x, pad, smallButton, bar - 2, TRUE);
    x += smallButton + 2 * pad;
    MoveWindow(hint_, x, pad, std::max(0, static_cast<int>(client.right) - x - pad), bar - 2, TRUE);

    const int top = pad + bar + pad;
    const int bottom = client.bottom - statusHeight;
    const int available = std::max(0, bottom - top - pad);
    const int chartHeight = available * 6 / 10;
    MoveWindow(chart_, pad, top, std::max(0, static_cast<int>(client.right) - 2 * pad), chartHeight, TRUE);
    MoveWindow(list_, pad, top + chartHeight + pad, std::max(0, static_cast<int>(client.right) - 2 * pad),
               std::max(0, available - chartHeight - pad), TRUE);
    MoveWindow(status_, pad, bottom, std::max(0, static_cast<int>(client.right) - 2 * pad), statusHeight, TRUE);
}

void ValuesWindow::setStatus(const std::wstring& text) {
    SetWindowTextW(status_, text.c_str());
}

void ValuesWindow::addSeries(const tiff::ValuePath& path) {
    const std::string fullName = path.fullName();
    const bool shown =
        std::any_of(series_.begin(), series_.end(), [&](const Series& s) { return s.path.fullName() == fullName; }) ||
        std::find(pending_.begin(), pending_.end(), fullName) != pending_.end();
    if (shown) {
        setStatus(win::fromUtf8(fullName) + L" is already shown.");
        return;
    }
    pending_.push_back(fullName);
    setStatus(L"Reading " + win::fromUtf8(fullName) + L" from " + std::to_wstring(stack_->count()) + L" slices...");

    const HWND hwnd = hwnd_;
    std::thread([hwnd, path, stack = stack_] {
        auto* result = new Result{path, {}};
        result->values.reserve(static_cast<size_t>(stack->count()));
        for (int i = 0; i < stack->count(); ++i) result->values.push_back(path.evaluate(stack->sliceText(i)));
        if (!PostMessageW(hwnd, WM_APP_SERIES, 0, reinterpret_cast<LPARAM>(result))) delete result;
    }).detach();
}

void ValuesWindow::onResult(Result* raw) {
    std::unique_ptr<Result> result(raw);
    const std::string fullName = result->path.fullName();
    const auto pending = std::find(pending_.begin(), pending_.end(), fullName);
    if (pending == pending_.end()) return;  // cleared meanwhile
    pending_.erase(pending);

    Series series{result->path, std::move(result->values), {}, 0, 0, 0};
    std::set<std::string> distinct;
    int missing = 0;
    for (const auto& value : series.values) {
        double number = std::nan("");
        if (value) {
            distinct.insert(*value);
            double parsed = 0;
            if (tiff::parseNumber(*value, parsed) && std::isfinite(parsed)) number = parsed;
        } else {
            ++missing;
        }
        if (!std::isnan(number)) {
            series.min = series.numeric == 0 ? number : std::min(series.min, number);
            series.max = series.numeric == 0 ? number : std::max(series.max, number);
            ++series.numeric;
        }
        series.numbers.push_back(number);
    }
    const int numeric = series.numeric;
    series_.push_back(std::move(series));
    rebuildColumns();

    std::wstring status = win::fromUtf8(fullName) + L": " + std::to_wstring(distinct.size()) + L" distinct value(s)";
    if (numeric == 0) status += L", non-numeric (see table)";
    if (missing > 0) status += L", missing in " + std::to_wstring(missing) + L" slice(s)";
    setStatus(status);
    setCurrentSlice(stack_->index());
}

void ValuesWindow::rebuildColumns() {
    while (ListView_DeleteColumn(list_, kFixedColumns)) {
    }
    for (size_t i = 0; i < series_.size(); ++i) {
        std::wstring title = win::fromUtf8(series_[i].path.shortName());
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.cx = win::scale(120, dpi_);
        column.pszText = &title[0];
        ListView_InsertColumn(list_, static_cast<int>(i) + kFixedColumns, &column);
    }
    InvalidateRect(list_, nullptr, TRUE);
    InvalidateRect(chart_, nullptr, FALSE);
}

void ValuesWindow::clearSeries() {
    series_.clear();
    pending_.clear();
    hoverSeries_ = hoverSlice_ = -1;
    rebuildColumns();
    setStatus(L"");
}

void ValuesWindow::setCurrentSlice(int index) {
    current_ = index;
    InvalidateRect(chart_, nullptr, FALSE);
    if (index < 0 || index >= stack_->count()) return;
    syncing_ = true;
    ListView_SetItemState(list_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(list_, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(list_, index, FALSE);
    syncing_ = false;
}

void ValuesWindow::exportCsv() {
    if (series_.empty()) return;
    const std::wstring file = win::saveFileDialog(
        hwnd_, L"CSV (*.csv)\0*.csv\0", L"csv", win::fromUtf8(tiff::sanitizeFileName(stack_->name())) + L" values.csv");
    if (file.empty()) return;
    // Semicolon separated (Excel default for German locales), UTF-8 with BOM, values as stored in the XML.
    std::string csv = "Slice;File";
    for (const Series& s : series_) csv += ";" + tiff::csvField(s.path.fullName());
    csv += "\r\n";
    for (int i = 0; i < stack_->count(); ++i) {
        csv += std::to_string(i + 1) + ";" + tiff::csvField(tiff::pathText(stack_->files()[static_cast<size_t>(i)]));
        for (const Series& s : series_) {
            const auto& value = s.values[static_cast<size_t>(i)];
            csv += ";" + tiff::csvField(value ? *value : std::string());
        }
        csv += "\r\n";
    }
    if (tiff::writeTextFile(std::filesystem::path(file), csv, true))
        setStatus(L"Exported to " + file);
    else
        setStatus(L"Export failed: " + file + L" cannot be written.");
}

// --- chart ----------------------------------------------------------------------------------------------------------

LRESULT CALLBACK ValuesWindow::chartProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ValuesWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handleChart(message, wParam, lParam);
}

LRESULT ValuesWindow::handleChart(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            const HDC dc = BeginPaint(chart_, &ps);
            RECT client;
            GetClientRect(chart_, &client);
            const HDC memory = CreateCompatibleDC(dc);
            const HBITMAP bitmap = CreateCompatibleBitmap(dc, std::max(1L, client.right), std::max(1L, client.bottom));
            const HGDIOBJ old = SelectObject(memory, bitmap);
            paintChart(memory, client);
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteObject(bitmap);
            DeleteDC(memory);
            EndPaint(chart_, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            int series = -1, slice = -1;
            if (!hitChart(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), series, slice))
                series = slice = -1;
            if (series != hoverSeries_ || slice != hoverSlice_) {
                hoverSeries_ = series;
                hoverSlice_ = slice;
                InvalidateRect(chart_, nullptr, FALSE);
            }
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, chart_, 0};
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE:
            hoverSeries_ = hoverSlice_ = -1;
            InvalidateRect(chart_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN: {
            int series = -1, slice = -1;
            if (hitChart(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), series, slice))
                goToSlice_(slice);
            return 0;
        }
    }
    return DefWindowProcW(chart_, message, wParam, lParam);
}

RECT ValuesWindow::areaRect(int series, const RECT& client) const {
    const int count = std::max(1, static_cast<int>(series_.size()));
    const int height = (client.bottom - client.top) / count;
    return RECT{client.left, client.top + series * height, client.right, client.top + (series + 1) * height};
}

RECT ValuesWindow::plotRect(const RECT& area) const {
    return RECT{area.left + win::scale(70, dpi_), area.top + win::scale(22, dpi_), area.right - win::scale(14, dpi_),
                area.bottom - win::scale(22, dpi_)};
}

bool ValuesWindow::hitChart(int x, int y, int& series, int& slice) const {
    if (series_.empty()) return false;
    RECT client;
    GetClientRect(chart_, &client);
    for (int i = 0; i < static_cast<int>(series_.size()); ++i) {
        const RECT area = areaRect(i, client);
        if (y < area.top || y >= area.bottom) continue;
        const RECT plot = plotRect(area);
        const int width = plot.right - plot.left;
        if (width <= 0 || x < plot.left - win::scale(6, dpi_) || x > plot.right + win::scale(6, dpi_)) return false;
        const double maxX = std::max(2, stack_->count());
        const double value = 1 + static_cast<double>(x - plot.left) / width * (maxX - 1);
        series = i;
        slice = std::max(0, std::min(stack_->count() - 1, static_cast<int>(std::lround(value)) - 1));
        return true;
    }
    return false;
}

void ValuesWindow::paintChart(HDC dc, const RECT& client) {
    const win::Theme theme = win::theme();
    const COLORREF background = theme.dark ? theme.background : RGB(255, 255, 255);
    const COLORREF text = theme.dark ? theme.text : RGB(105, 105, 105);
    const COLORREF grid = theme.dark ? theme.grid : RGB(220, 220, 220);
    win::fill(dc, client, background);
    SetBkMode(dc, TRANSPARENT);
    const HGDIOBJ oldFont = SelectObject(dc, font_);

    if (series_.empty()) {
        drawText(dc,
                 pending_.empty() ? L"Place the caret on a value line of the stack tab and use Values Across Stack."
                                  : L"Reading values ...",
                 client, DT_CENTER | DT_VCENTER | DT_SINGLELINE, theme.muted);
        SelectObject(dc, oldFont);
        return;
    }

    const double maxX = std::max(2, stack_->count());
    const HPEN gridPen = CreatePen(PS_SOLID, 1, grid);
    const HPEN linePen = CreatePen(PS_SOLID, std::max(1, win::scale(2, dpi_) / 2 + 1), kLineColor);
    const HPEN currentPen = CreatePen(PS_SOLID, win::scale(2, dpi_), kCurrentColor);
    const HBRUSH markerBrush = CreateSolidBrush(kLineColor);
    const int markerRadius = stack_->count() > 300 ? 0 : win::scale(3, dpi_);

    for (int i = 0; i < static_cast<int>(series_.size()); ++i) {
        const Series& s = series_[static_cast<size_t>(i)];
        const RECT area = areaRect(i, client);
        const RECT plot = plotRect(area);
        if (plot.right <= plot.left || plot.bottom <= plot.top) continue;
        const int width = plot.right - plot.left, height = plot.bottom - plot.top;
        const auto px = [&](double x) {
            return plot.left + static_cast<int>(std::lround((x - 1) / (maxX - 1) * width));
        };

        // title
        SelectObject(dc, boldFont_);
        drawText(dc, win::fromUtf8(s.path.shortName()),
                 RECT{plot.left, area.top + win::scale(3, dpi_), plot.right, plot.top},
                 DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS, text);
        SelectObject(dc, font_);

        // x axis: slice numbers
        const double xStep = std::max(1.0, niceStep((maxX - 1) / 6));
        SelectObject(dc, gridPen);
        for (double x = 1; x <= maxX + 0.001; x += xStep) {
            const int sx = px(x);
            MoveToEx(dc, sx, plot.top, nullptr);
            LineTo(dc, sx, plot.bottom);
            drawText(dc, std::to_wstring(static_cast<int>(x)),
                     RECT{sx - win::scale(30, dpi_), plot.bottom + 2, sx + win::scale(30, dpi_), area.bottom},
                     DT_CENTER | DT_TOP | DT_SINGLELINE, text);
        }

        if (s.numeric == 0) {
            drawText(dc, L"non-numeric (see table)", plot, DT_CENTER | DT_VCENTER | DT_SINGLELINE, theme.muted);
        } else {
            double lo = s.min, hi = s.max;
            if (hi - lo < 1e-12) {
                const double pad = std::abs(lo) > 0 ? std::abs(lo) * 0.1 : 1;
                lo -= pad;
                hi += pad;
            }
            const double yStep = niceStep((hi - lo) / 4);
            lo = std::floor(lo / yStep) * yStep;
            hi = std::ceil(hi / yStep) * yStep;
            const auto py = [&](double y) {
                return plot.bottom - static_cast<int>(std::lround((y - lo) / (hi - lo) * height));
            };
            SelectObject(dc, gridPen);
            for (double y = lo; y <= hi + yStep * 0.001; y += yStep) {
                const int sy = py(y);
                MoveToEx(dc, plot.left, sy, nullptr);
                LineTo(dc, plot.right, sy);
                drawText(dc, win::fromUtf8(tiff::formatNumber(std::abs(y) < yStep * 1e-9 ? 0 : y)),
                         RECT{area.left, sy - win::scale(8, dpi_), plot.left - win::scale(4, dpi_),
                              sy + win::scale(8, dpi_)},
                         DT_RIGHT | DT_VCENTER | DT_SINGLELINE, text);
            }

            // series line and markers
            SelectObject(dc, linePen);
            bool first = true;
            for (size_t k = 0; k < s.numbers.size(); ++k) {
                if (std::isnan(s.numbers[k])) continue;
                const int sx = px(static_cast<double>(k + 1)), sy = py(s.numbers[k]);
                if (first)
                    MoveToEx(dc, sx, sy, nullptr);
                else
                    LineTo(dc, sx, sy);
                first = false;
            }
            if (markerRadius > 0) {
                SelectObject(dc, markerBrush);
                SelectObject(dc, GetStockObject(NULL_PEN));
                for (size_t k = 0; k < s.numbers.size(); ++k) {
                    if (std::isnan(s.numbers[k])) continue;
                    const int sx = px(static_cast<double>(k + 1)), sy = py(s.numbers[k]);
                    Ellipse(dc, sx - markerRadius, sy - markerRadius, sx + markerRadius + 1, sy + markerRadius + 1);
                }
            }
        }

        // current slice
        if (current_ >= 0 && current_ < stack_->count()) {
            SelectObject(dc, currentPen);
            const int sx = px(current_ + 1.0);
            MoveToEx(dc, sx, plot.top, nullptr);
            LineTo(dc, sx, plot.bottom);
        }

        // value under the mouse
        if (hoverSeries_ == i && hoverSlice_ >= 0 && hoverSlice_ < stack_->count()) {
            const auto& value = s.values[static_cast<size_t>(hoverSlice_)];
            const std::wstring info = L"Slice " + std::to_wstring(hoverSlice_ + 1) + L": " +
                                      (value ? win::fromUtf8(*value) : std::wstring(L"(missing)"));
            drawText(dc, info, RECT{plot.left, area.top + win::scale(3, dpi_), plot.right, plot.top},
                     DT_RIGHT | DT_SINGLELINE | DT_END_ELLIPSIS, theme.dark ? theme.text : RGB(0, 0, 0));
        }
    }

    SelectObject(dc, oldFont);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    DeleteObject(gridPen);
    DeleteObject(linePen);
    DeleteObject(currentPen);
    DeleteObject(markerBrush);
}
