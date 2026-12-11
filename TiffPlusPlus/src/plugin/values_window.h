// Values of selected XML elements across all slices of a stack: one chart per element plus a table. Clicking a point
// or a row jumps to that slice.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../core/stack.h"

class ValuesWindow {
public:
    static ValuesWindow* create(std::shared_ptr<tiff::Stack> stack, std::function<void(int)> goToSlice,
                                std::function<void()> closed);

    void addSeries(const tiff::ValuePath& path);
    void setCurrentSlice(int index);
    void activate();
    void close();
    void onThemeChanged();

private:
    struct Series {
        tiff::ValuePath path;
        std::vector<std::optional<std::string>> values;
        std::vector<double> numbers;  // NaN for missing or non-numeric values
        int numeric = 0;
        double min = 0;
        double max = 0;
    };
    struct Result;

    HWND hwnd_ = nullptr;
    HWND chart_ = nullptr;
    HWND list_ = nullptr;
    HWND status_ = nullptr;
    HWND exportButton_ = nullptr;
    HWND clearButton_ = nullptr;
    HWND hint_ = nullptr;
    HFONT font_ = nullptr;
    HFONT boldFont_ = nullptr;
    int dpi_ = 96;
    std::shared_ptr<tiff::Stack> stack_;
    std::function<void(int)> goToSlice_;
    std::function<void()> closed_;
    std::vector<Series> series_;
    std::vector<std::string> pending_;  // full names being read in the background
    std::wstring cellText_;             // buffer for list view texts
    int current_ = 0;
    int hoverSeries_ = -1;
    int hoverSlice_ = -1;
    bool syncing_ = false;

    ValuesWindow() = default;
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK chartProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleChart(UINT message, WPARAM wParam, LPARAM lParam);
    void createChildren();
    void layout();
    void setStatus(const std::wstring& text);
    void onResult(Result* result);
    void rebuildColumns();
    void clearSeries();
    void exportCsv();
    void paintChart(HDC dc, const RECT& client);
    bool hitChart(int x, int y, int& series, int& slice) const;
    RECT areaRect(int series, const RECT& client) const;
    RECT plotRect(const RECT& area) const;
};
