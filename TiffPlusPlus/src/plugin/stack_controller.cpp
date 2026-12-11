#include "stack_controller.h"

#include <windows.h>

#include <algorithm>

#include "plugin.h"
#include "values_window.h"
#include "win_util.h"

namespace {

constexpr int kFallbackMarker = 20;

std::wstring key(const std::wstring& path) {
    std::wstring out = path;
    CharUpperBuffW(&out[0], static_cast<DWORD>(out.size()));
    return out;
}

LRESULT sci(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
    return SendMessageW(currentScintilla(), message, wParam, lParam);
}

}  // namespace

StackController& StackController::instance() {
    static StackController controller;
    return controller;
}

void StackController::open(const std::string& name, const std::vector<std::filesystem::path>& files) {
    const auto stack = tiff::Stack::create(name, files);
    if (stack->count() == 0) {
        showMessage(L"No TIFF files (*.tif, *.tiff) found.");
        return;
    }
    if (stack->count() == 1) {
        openTiff(stack->files()[0]);
        return;
    }
    const std::wstring viewPath = viewFiles().stackViewPath(*stack).wstring();
    if (switchToFile(viewPath)) return;  // already open: keep its current slice

    viewFiles().writeStack(*stack, stack->displayText(stack->index()));
    stacks_[key(viewPath)] = stack;
    if (openFile(viewPath)) {
        setCurrentBufferXml();
        applyHighlight(*stack);
    }
}

bool StackController::active(std::shared_ptr<tiff::Stack>& stack, std::wstring& viewPath) {
    stack.reset();
    viewPath = currentDocumentPath();
    if (viewPath.empty()) return false;
    const auto it = stacks_.find(key(viewPath));
    if (it != stacks_.end()) {
        stack = it->second;
        return true;
    }
    if (!viewFiles().isStackView(viewPath)) return false;
    stack = viewFiles().loadStack(viewPath);
    if (!stack || stack->count() == 0) return false;
    stacks_[key(viewPath)] = stack;
    applyHighlight(*stack);
    return true;
}

void StackController::step(int delta) {
    std::shared_ptr<tiff::Stack> stack;
    std::wstring viewPath;
    if (active(stack, viewPath)) goTo(viewPath, stack->index() + delta);
}

void StackController::goTo(const std::wstring& viewPath, int index) {
    const auto it = stacks_.find(key(viewPath));
    if (it == stacks_.end()) return;
    const std::shared_ptr<tiff::Stack> stack = it->second;
    if (key(currentDocumentPath()) != key(viewPath) && !switchToFile(viewPath)) return;

    const int previous = stack->index();
    stack->setIndex(index);
    if (stack->index() == previous) return;

    render(*stack);
    const auto window = windows_.find(key(viewPath));
    if (window != windows_.end()) window->second->setCurrentSlice(stack->index());
    if (sliceChanged) sliceChanged();
}

void StackController::setHighlightChanges(bool enabled) {
    highlightChanges = enabled;
    std::shared_ptr<tiff::Stack> stack;
    std::wstring viewPath;
    if (active(stack, viewPath)) applyHighlight(*stack);
}

void StackController::showValuesAtCaret() {
    std::shared_ptr<tiff::Stack> stack;
    std::wstring viewPath;
    if (!active(stack, viewPath)) {
        showMessage(L"Open a TIFF stack first (drop a folder or several TIFF files).");
        return;
    }
    const LRESULT pos = sci(SCI_GETCURRENTPOS);
    const int line =
        static_cast<int>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos))) - tiff::Stack::kHeaderLineCount;
    const auto path = tiff::ValuePath::fromLine(stack->sliceText(stack->index()), line);
    if (!path) {
        showMessage(L"Place the caret on a line with a value, e.g. <Voltage>120</Voltage>.");
        return;
    }

    const std::wstring windowKey = key(viewPath);
    auto it = windows_.find(windowKey);
    ValuesWindow* window = it != windows_.end() ? it->second : nullptr;
    if (!window) {
        window = ValuesWindow::create(
            stack, [viewPath](int index) { StackController::instance().goTo(viewPath, index); },
            [windowKey] { StackController::instance().windows_.erase(windowKey); });
        if (!window) return;
        windows_[windowKey] = window;
    }
    window->activate();
    window->addSeries(*path);
    window->setCurrentSlice(stack->index());
}

void StackController::onThemeChanged() {
    for (auto& entry : windows_) entry.second->onThemeChanged();
    std::shared_ptr<tiff::Stack> stack;
    std::wstring viewPath;
    if (active(stack, viewPath)) applyHighlight(*stack);
}

void StackController::closeAll() {
    const auto windows = windows_;  // closing removes the entry
    for (auto& entry : windows) entry.second->close();
    windows_.clear();
}

void StackController::render(const tiff::Stack& stack) {
    const LRESULT firstLine = sci(SCI_GETFIRSTVISIBLELINE);
    const LRESULT caret = sci(SCI_GETCURRENTPOS);

    const std::string text = stack.displayText(stack.index());
    sci(SCI_SETREADONLY, 0);
    sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
    sci(SCI_SETSAVEPOINT);
    sci(SCI_EMPTYUNDOBUFFER);
    sci(SCI_SETREADONLY, 1);

    // Keep caret and scroll position, so the same XML element stays in view while browsing.
    const LRESULT length = sci(SCI_GETTEXTLENGTH);
    sci(SCI_GOTOPOS, static_cast<WPARAM>(std::min(caret, length)));
    sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(firstLine));
    applyHighlight(stack);
}

void StackController::applyHighlight(const tiff::Stack& stack) {
    if (marker_ < 0) {
        int start = 0;
        marker_ = SendMessageW(g_npp.nppHandle, NPPM_ALLOCATEMARKER, 1, reinterpret_cast<LPARAM>(&start))
                      ? start
                      : kFallbackMarker;
    }
    const WPARAM marker = static_cast<WPARAM>(marker_);
    sci(SCI_MARKERDELETEALL, marker);
    if (!highlightChanges) return;

    const bool dark = SendMessageW(g_npp.nppHandle, NPPM_ISDARKMODEENABLED, 0, 0) != 0;
    sci(SCI_MARKERDEFINE, marker, SC_MARK_BACKGROUND);
    sci(SCI_MARKERSETBACK, marker, dark ? RGB(84, 66, 18) : RGB(255, 236, 150));

    const std::vector<bool> changed = stack.changedLinesComparedToPrevious(stack.index());
    for (size_t i = 0; i < changed.size(); ++i) {
        if (changed[i]) sci(SCI_MARKERADD, i + tiff::Stack::kHeaderLineCount, static_cast<LPARAM>(marker));
    }
}
