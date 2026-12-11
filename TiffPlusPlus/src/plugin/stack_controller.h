// Owns the open TIFF stacks. A stack is shown in a single read-only tab; switching slices replaces the tab text in
// place (no file is rewritten, so Notepad++ shows no reload prompts).
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../core/stack.h"

class ValuesWindow;

class StackController {
public:
    static StackController& instance();

    bool highlightChanges = true;
    std::function<void()> sliceChanged;  // the active stack switched to another slice

    void open(const std::string& name, const std::vector<std::filesystem::path>& files);
    // The stack shown in the active tab (rebuilt from its sidecar after a session restore).
    bool active(std::shared_ptr<tiff::Stack>& stack, std::wstring& viewPath);
    void step(int delta);
    void goTo(const std::wstring& viewPath, int index);
    void setHighlightChanges(bool enabled);
    void showValuesAtCaret();  // collects the value under the caret from every slice
    void onThemeChanged();
    void closeAll();

private:
    std::map<std::wstring, std::shared_ptr<tiff::Stack>> stacks_;  // key: upper case view path
    std::map<std::wstring, ValuesWindow*> windows_;
    int marker_ = -1;

    void render(const tiff::Stack& stack);
    void applyHighlight(const tiff::Stack& stack);
};
