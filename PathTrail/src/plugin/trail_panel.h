// Docked trail panel hosting trail.html in a WebView2 control. The WebView2 is only created when the panel is
// shown for the first time (and not before Notepad++ is ready), so the panel costs nothing at startup.
#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Environment;
struct ICoreWebView2WebResourceRequestedEventArgs;

class TrailPanel {
public:
    static TrailPanel& instance();

    void toggle();
    void showForRestore();  // Notepad++ restores the docked panel at startup: show it, never hide it
    void focusSearch();
    bool visible() const { return visible_; }

    void onNppReady();
    void invalidate();  // the log changed: refresh (debounced) while the panel is visible
    void onThemeChanged();
    void shutdown();

private:
    TrailPanel() = default;

    bool createWindow();
    void show();
    void hide();
    void initWebView();
    void onControllerCreated(ICoreWebView2Controller* controller);
    void serveResource(ICoreWebView2WebResourceRequestedEventArgs* args);
    void resizeWebView();
    void paint();
    void setStatus(const std::wstring& text);

    void post(const std::wstring& json);
    void postTheme();
    void postSettings();
    void postData();
    void postSearch();
    void postMissing();
    void checkExistence(const std::vector<std::wstring>& paths);

    void onWebMessage(const std::wstring& json);
    void openFile(const std::wstring& path);
    void openFolder(const std::wstring& folder, const std::wstring& action);

    static INT_PTR CALLBACK dialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    HICON tabIcon_ = nullptr;
    bool registered_ = false;
    bool visible_ = false;
    bool webViewRequested_ = false;
    bool pageReady_ = false;
    bool focusSearchPending_ = false;
    std::wstring status_;
    std::wstring query_;
    std::wstring range_ = L"week";

    struct ExistsCache;
    std::shared_ptr<ExistsCache> exists_;

    ICoreWebView2Environment* environment_ = nullptr;
    ICoreWebView2Controller* controller_ = nullptr;
    ICoreWebView2* webView_ = nullptr;
};
