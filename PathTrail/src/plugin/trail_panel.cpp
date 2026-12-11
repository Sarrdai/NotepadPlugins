#include "trail_panel.h"

#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

#include <WebView2.h>

#include "../core/panel_model.h"
#include "../core/text.h"
#include "plugin.h"
#include "resource.h"
#include "shell_actions.h"

namespace {

constexpr wchar_t kOrigin[] = L"https://pathtrail.local/";
constexpr wchar_t kPageUrl[] = L"https://pathtrail.local/trail.html";
constexpr wchar_t kRuntimeHint[] =
    L"The PathTrail panel needs the Microsoft Edge WebView2 Runtime.\n\n"
    L"It is part of Windows 11 and of up-to-date Windows 10 systems. If it is missing, install the "
    L"\"Evergreen Runtime\" from\nhttps://developer.microsoft.com/microsoft-edge/webview2/";

constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT kRefreshDelayMs = 400;
constexpr UINT WM_APP_WEBMESSAGE = WM_APP + 1;
constexpr UINT WM_APP_EXISTS = WM_APP + 2;
constexpr int64_t kExistsCacheSeconds = 60;

// Interface ids (WebView2.h only declares them via __uuidof, which is not portable).
const IID kIID_EnvironmentCompleted = {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
const IID kIID_ControllerCompleted = {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
const IID kIID_WebMessageReceived = {0x57213f19, 0x00e6, 0x49fa, {0x8e, 0x07, 0x89, 0x8e, 0xa0, 0x1e, 0xcb, 0xd2}};
const IID kIID_NavigationStarting = {0x9adbe429, 0xf36d, 0x432b, {0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3}};
const IID kIID_NewWindowRequested = {0xd4c185fe, 0xc81c, 0x4989, {0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51}};
const IID kIID_WebResourceRequested = {0xab00b74c, 0x15f1, 0x4646, {0x80, 0xe8, 0xe7, 0x63, 0x41, 0xd2, 0x5d, 0x71}};
const IID kIID_Controller2 = {0xc979903e, 0xd4ca, 0x4228, {0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab}};

// Generic COM callback object wrapping a std::function.
template <typename Interface, typename... Args>
class Handler final : public Interface {
public:
    using Function = std::function<HRESULT(Args...)>;

    Handler(const IID& iid, Function fn) : iid_(iid), fn_(std::move(fn)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, iid_)) {
            *object = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --refs_;
        if (refs == 0) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override { return fn_(args...); }

private:
    ~Handler() = default;

    IID iid_;
    Function fn_;
    std::atomic<ULONG> refs_{1};
};

using EnvironmentCompleted =
    Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>;
using ControllerCompleted =
    Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>;
using WebMessageReceived =
    Handler<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>;
using NavigationStarting =
    Handler<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>;
using NewWindowRequested =
    Handler<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>;
using WebResourceRequested =
    Handler<ICoreWebView2WebResourceRequestedEventHandler, ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs*>;

template <typename T>
void safeRelease(T*& pointer) {
    if (pointer) {
        pointer->Release();
        pointer = nullptr;
    }
}

// Takes ownership of a CoTaskMem string returned by WebView2.
std::wstring takeString(LPWSTR value) {
    std::wstring result = value ? value : L"";
    CoTaskMemFree(value);
    return result;
}

bool startsWith(const std::wstring& text, const wchar_t* prefix) {
    const size_t n = wcslen(prefix);
    return text.size() >= n && _wcsnicmp(text.c_str(), prefix, n) == 0;
}

std::deque<std::wstring> g_webMessages;  // messages from the page, handled outside the WebView2 callback

DockedWidgetData g_dockData;
wchar_t g_dockModuleName[MAX_PATH];

// Data folders of the .NET version: the WebView2 profile now lives in the shared folder and the loader is
// linked into the plugin. Removed once in the background.
void removeLegacyFolders() {
    const std::wstring config = configDirectory();
    wchar_t localAppData[MAX_PATH] = {0};
    const bool haveLocal = SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData));
    std::thread([config, local = haveLocal ? std::wstring(localAppData) : std::wstring()] {
        std::error_code ec;
        if (!config.empty()) std::filesystem::remove_all(std::filesystem::path(config + L"\\PathTrail\\WebView2"), ec);
        if (!local.empty()) {
            std::filesystem::remove_all(std::filesystem::path(local + L"\\PathTrail\\loader"), ec);
            std::filesystem::remove(std::filesystem::path(local + L"\\PathTrail"), ec);  // only if empty
        }
    }).detach();
}

// Multi-selection file dialog starting in `folder`.
std::vector<std::wstring> openFilesDialog(HWND owner, const std::wstring& folder) {
    std::vector<wchar_t> buffer(32768, L'\0');
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"All files\0*.*\0";
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrInitialDir = folder.c_str();
    ofn.lpstrTitle = L"Open";
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    std::vector<std::wstring> files;
    if (!GetOpenFileNameW(&ofn)) return files;
    const std::wstring first = buffer.data();
    const wchar_t* next = buffer.data() + first.size() + 1;
    if (!*next) {
        files.push_back(first);  // a single file: full path
        return files;
    }
    for (; *next; next += wcslen(next) + 1) files.push_back(first + L"\\" + next);
    return files;
}

}  // namespace

struct TrailPanel::ExistsCache {
    struct Entry {
        std::wstring path;
        bool exists = true;
        int64_t checkedUtc = 0;
    };
    std::mutex mutex;
    std::unordered_map<std::wstring, Entry> entries;  // by case-folded path
};

TrailPanel& TrailPanel::instance() {
    static TrailPanel panel;
    return panel;
}

// =================================================================================================
// window
// =================================================================================================

bool TrailPanel::createWindow() {
    // In-memory dialog template: an empty child dialog (no menu, class or title).
    alignas(DWORD) BYTE buffer[sizeof(DLGTEMPLATE) + 4 * sizeof(WORD)] = {};
    auto* dialog = reinterpret_cast<DLGTEMPLATE*>(buffer);
    dialog->style = WS_CHILD | WS_CLIPCHILDREN;
    dialog->cx = 220;
    dialog->cy = 300;
    hwnd_ = CreateDialogIndirectParamW(g_module, dialog, g_npp.nppHandle, dialogProc, 0);
    if (hwnd_ && !exists_) exists_ = std::make_shared<ExistsCache>();
    return hwnd_ != nullptr;
}

INT_PTR CALLBACK TrailPanel::dialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    TrailPanel& self = instance();
    switch (message) {
        case WM_SIZE:
            self.resizeWebView();
            InvalidateRect(hwnd, nullptr, TRUE);
            return TRUE;

        case WM_MOVE:
            if (self.controller_) self.controller_->NotifyParentWindowPositionChanged();
            return FALSE;

        case WM_SHOWWINDOW:
            if (self.controller_) self.controller_->put_IsVisible(wParam ? TRUE : FALSE);
            return FALSE;

        case WM_SETFOCUS:
            if (self.controller_) self.controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            return TRUE;

        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
            self.paint();
            return TRUE;

        case WM_TIMER:
            if (wParam == kRefreshTimer) {
                KillTimer(hwnd, kRefreshTimer);
                self.postData();
            }
            return TRUE;

        case WM_APP_WEBMESSAGE:
            while (!g_webMessages.empty()) {
                const std::wstring text = std::move(g_webMessages.front());
                g_webMessages.pop_front();
                self.onWebMessage(text);
            }
            return TRUE;

        case WM_APP_EXISTS:
            self.postMissing();
            return TRUE;

        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header && header->hwndFrom == g_npp.nppHandle && LOWORD(header->code) == DMN_CLOSE) {
                // closed with the "x" of the docking container
                self.visible_ = false;
                setPanelChecked(false);
            }
            return FALSE;
        }
    }
    return FALSE;
}

void TrailPanel::paint() {
    PAINTSTRUCT ps;
    const HDC dc = BeginPaint(hwnd_, &ps);
    RECT rect;
    GetClientRect(hwnd_, &rect);
    const bool dark = isDarkMode();
    const HBRUSH brush = CreateSolidBrush(dark ? RGB(30, 30, 30) : RGB(255, 255, 255));
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
    if (!status_.empty()) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, dark ? RGB(138, 138, 138) : RGB(110, 110, 110));
        const HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        InflateRect(&rect, -12, -12);
        DrawTextW(dc, status_.c_str(), -1, &rect, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
        SelectObject(dc, oldFont);
    }
    EndPaint(hwnd_, &ps);
}

void TrailPanel::setStatus(const std::wstring& text) {
    status_ = text;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

void TrailPanel::resizeWebView() {
    if (!controller_ || !hwnd_) return;
    RECT bounds;
    GetClientRect(hwnd_, &bounds);
    controller_->put_Bounds(bounds);
}

// =================================================================================================
// show / hide
// =================================================================================================

void TrailPanel::toggle() {
    if (visible_)
        hide();
    else
        show();
}

void TrailPanel::showForRestore() {
    if (!visible_) show();
}

void TrailPanel::show() {
    if (!hwnd_ && !createWindow()) return;

    if (!registered_) {
        wchar_t modulePath[MAX_PATH] = {0};
        GetModuleFileNameW(g_module, modulePath, MAX_PATH);
        wcsncpy(g_dockModuleName, PathFindFileNameW(modulePath), MAX_PATH - 1);
        tabIcon_ = createPluginIcon(16, isDarkMode());

        g_dockData.hClient = hwnd_;
        g_dockData.pszName = kPluginName;
        g_dockData.dlgID = 0;  // index of "Toggle PathTrail Panel": Notepad++ calls it to restore the panel
        g_dockData.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
        g_dockData.hIconTab = tabIcon_;
        g_dockData.pszModuleName = g_dockModuleName;
        SendMessageW(g_npp.nppHandle, NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dockData));
        registered_ = true;
    }

    SendMessageW(g_npp.nppHandle, NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(hwnd_));
    visible_ = true;
    setPanelChecked(true);

    // While Notepad++ restores its layout, the WebView2 is created later (onNppReady).
    if (!nppReady()) {
        setStatus(L"Loading ...");
        return;
    }
    if (!webViewRequested_)
        initWebView();
    else if (pageReady_)
        postData();
}

void TrailPanel::hide() {
    if (!hwnd_ || !visible_) return;
    SendMessageW(g_npp.nppHandle, NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(hwnd_));
    visible_ = false;
    setPanelChecked(false);
}

void TrailPanel::focusSearch() {
    if (!visible_) show();
    if (!pageReady_) {
        focusSearchPending_ = true;
        return;
    }
    if (controller_) controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    post(L"{\"type\":\"focusSearch\"}");
}

void TrailPanel::onNppReady() {
    if (visible_ && !webViewRequested_) initWebView();
}

void TrailPanel::invalidate() {
    if (visible_ && pageReady_ && hwnd_) SetTimer(hwnd_, kRefreshTimer, kRefreshDelayMs, nullptr);
}

void TrailPanel::onThemeChanged() {
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
    postTheme();
}

void TrailPanel::shutdown() {
    if (hwnd_) KillTimer(hwnd_, kRefreshTimer);
    pageReady_ = false;
    if (controller_) controller_->Close();
    safeRelease(webView_);
    safeRelease(controller_);
    safeRelease(environment_);
    if (tabIcon_) {
        DestroyIcon(tabIcon_);
        tabIcon_ = nullptr;
    }
}

// =================================================================================================
// WebView2 setup
// =================================================================================================

void TrailPanel::initWebView() {
    webViewRequested_ = true;
    setStatus(L"Loading ...");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // no-op when Notepad++ already did it

    // One profile for all plugins of this collection: their panels share the browser processes.
    // (The default folder would be next to notepad++.exe, which is usually not writable.)
    const std::wstring userData = configDirectory() + L"\\WebView2";
    SHCreateDirectoryExW(nullptr, userData.c_str(), nullptr);
    removeLegacyFolders();

    auto* handler = new EnvironmentCompleted(
        kIID_EnvironmentCompleted, [this](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
            if (FAILED(result) || !environment || !hwnd_) {
                setStatus(kRuntimeHint);
                return S_OK;
            }
            environment_ = environment;
            environment_->AddRef();
            auto* controllerHandler = new ControllerCompleted(
                kIID_ControllerCompleted, [this](HRESULT hr, ICoreWebView2Controller* controller) -> HRESULT {
                    if (FAILED(hr) || !controller || !hwnd_) {
                        setStatus(L"The WebView2 control could not be created.\n\n" + std::wstring(kRuntimeHint));
                        return S_OK;
                    }
                    onControllerCreated(controller);
                    return S_OK;
                });
            const HRESULT hr = environment_->CreateCoreWebView2Controller(hwnd_, controllerHandler);
            controllerHandler->Release();
            if (FAILED(hr)) setStatus(kRuntimeHint);
            return S_OK;
        });
    // The WebView2 loader is linked statically: no WebView2Loader.dll next to the plugin.
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, userData.c_str(), nullptr, handler);
    handler->Release();
    if (FAILED(hr)) setStatus(kRuntimeHint);
}

void TrailPanel::onControllerCreated(ICoreWebView2Controller* controller) {
    controller_ = controller;
    controller_->AddRef();
    if (FAILED(controller_->get_CoreWebView2(&webView_)) || !webView_) {
        setStatus(L"The WebView2 control could not be created.");
        return;
    }

    ICoreWebView2Settings* settings = nullptr;
    if (SUCCEEDED(webView_->get_Settings(&settings)) && settings) {
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        settings->Release();
    }

    EventRegistrationToken token = {};

    auto* messageHandler = new WebMessageReceived(
        kIID_WebMessageReceived, [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            LPWSTR source = nullptr;
            if (FAILED(args->get_Source(&source))) return S_OK;
            if (!startsWith(takeString(source), kOrigin)) return S_OK;  // only our own page may talk to us
            LPWSTR json = nullptr;
            if (FAILED(args->get_WebMessageAsJson(&json))) return S_OK;
            // Handled asynchronously: actions may open dialogs, which must not happen inside this callback.
            g_webMessages.push_back(takeString(json));
            PostMessageW(hwnd_, WM_APP_WEBMESSAGE, 0, 0);
            return S_OK;
        });
    webView_->add_WebMessageReceived(messageHandler, &token);
    messageHandler->Release();

    auto* navigationHandler = new NavigationStarting(
        kIID_NavigationStarting, [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            LPWSTR raw = nullptr;
            if (SUCCEEDED(args->get_Uri(&raw)) && !startsWith(takeString(raw), kOrigin)) args->put_Cancel(TRUE);
            return S_OK;
        });
    webView_->add_NavigationStarting(navigationHandler, &token);
    navigationHandler->Release();

    auto* newWindowHandler = new NewWindowRequested(
        kIID_NewWindowRequested, [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            args->put_Handled(TRUE);
            return S_OK;
        });
    webView_->add_NewWindowRequested(newWindowHandler, &token);
    newWindowHandler->Release();

    webView_->AddWebResourceRequestedFilter((std::wstring(kOrigin) + L"*").c_str(),
                                            COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    auto* resourceHandler = new WebResourceRequested(
        kIID_WebResourceRequested, [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            serveResource(args);
            return S_OK;
        });
    webView_->add_WebResourceRequested(resourceHandler, &token);
    resourceHandler->Release();

    postTheme();
    resizeWebView();
    controller_->put_IsVisible(IsWindowVisible(hwnd_) ? TRUE : FALSE);
    setStatus(L"");
    if (FAILED(webView_->Navigate(kPageUrl))) setStatus(L"The trail page could not be loaded.");
}

// The page is embedded in the plugin DLL (RCDATA), so the plugin is a single file.
void TrailPanel::serveResource(ICoreWebView2WebResourceRequestedEventArgs* args) {
    if (!environment_) return;
    std::wstring uri;
    ICoreWebView2WebResourceRequest* request = nullptr;
    if (SUCCEEDED(args->get_Request(&request)) && request) {
        LPWSTR raw = nullptr;
        if (SUCCEEDED(request->get_Uri(&raw))) uri = takeString(raw);
        request->Release();
    }

    ICoreWebView2WebResourceResponse* response = nullptr;
    IStream* stream = nullptr;
    if (startsWith(uri, kPageUrl)) {
        const HRSRC resource = FindResourceW(g_module, MAKEINTRESOURCEW(IDR_TRAIL_HTML), MAKEINTRESOURCEW(10));
        const HGLOBAL loaded = resource ? LoadResource(g_module, resource) : nullptr;
        const void* data = loaded ? LockResource(loaded) : nullptr;
        if (data) stream = SHCreateMemStream(static_cast<const BYTE*>(data), SizeofResource(g_module, resource));
    }
    if (stream) {
        environment_->CreateWebResourceResponse(
            stream, 200, L"OK", L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store", &response);
        stream->Release();
    } else {
        environment_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    }
    if (response) {
        args->put_Response(response);
        response->Release();
    }
}

// =================================================================================================
// host -> page
// =================================================================================================

void TrailPanel::post(const std::wstring& json) {
    if (webView_ && pageReady_) webView_->PostWebMessageAsJson(json.c_str());
}

void TrailPanel::postTheme() {
    const bool dark = isDarkMode();
    if (controller_) {
        ICoreWebView2Controller2* controller2 = nullptr;
        if (SUCCEEDED(controller_->QueryInterface(kIID_Controller2, reinterpret_cast<void**>(&controller2))) &&
            controller2) {
            const COREWEBVIEW2_COLOR color =
                dark ? COREWEBVIEW2_COLOR{255, 30, 30, 30} : COREWEBVIEW2_COLOR{255, 255, 255, 255};
            controller2->put_DefaultBackgroundColor(color);
            controller2->Release();
        }
    }
    post(dark ? L"{\"type\":\"theme\",\"dark\":true}" : L"{\"type\":\"theme\",\"dark\":false}");
}

void TrailPanel::postSettings() {
    post(std::wstring(L"{\"type\":\"settings\",\"folderClick\":\"") + folderActionName(settings().folderClick) +
         L"\"}");
}

namespace {

trail::PanelQuery panelQuery(const std::wstring& range) {
    trail::PanelQuery query;
    query.range = range;
    query.halfLifeHours = settings().halfLifeHours;
    query.nowUtc = nowUtc();
    query.toLocal = toLocalTime;
    return query;
}

}  // namespace

void TrailPanel::postData() {
    if (!pageReady_) return;
    std::vector<std::wstring> shown;
    post(trail::dataMessage(trailEvents(), panelQuery(range_), &shown));
    if (!query_.empty()) postSearch();
    checkExistence(shown);
}

void TrailPanel::postSearch() {
    std::vector<std::wstring> shown;
    post(trail::searchMessage(trailEvents(), query_, panelQuery(range_), &shown));
    checkExistence(shown);
}

void TrailPanel::postMissing() {
    std::vector<std::wstring> missing;
    {
        std::lock_guard<std::mutex> lock(exists_->mutex);
        for (const auto& entry : exists_->entries) {
            if (!entry.second.exists) missing.push_back(entry.second.path);
        }
    }
    post(trail::missingMessage(missing));
}

// Marks files that no longer exist. Runs in the background (network drives can block for seconds), checks each
// root once and caches results for a minute.
void TrailPanel::checkExistence(const std::vector<std::wstring>& paths) {
    const int64_t now = nowUtc();
    std::vector<std::wstring> pending;
    {
        std::lock_guard<std::mutex> lock(exists_->mutex);
        std::unordered_map<std::wstring, bool> seen;
        for (const auto& p : paths) {
            const std::wstring key = trail::path::key(p);
            if (!seen.emplace(key, true).second) continue;
            const auto it = exists_->entries.find(key);
            if (it == exists_->entries.end() || now - it->second.checkedUtc > kExistsCacheSeconds) pending.push_back(p);
        }
    }
    if (pending.empty()) {
        postMissing();
        return;
    }
    std::thread([cache = exists_, pending = std::move(pending), hwnd = hwnd_] {
        std::map<std::wstring, bool> roots;
        for (const auto& p : pending) {
            const auto segments = trail::path::split(p);
            const std::wstring root = segments.empty() ? p : segments[0].fullPath;
            auto it = roots.find(trail::path::key(root));
            if (it == roots.end()) it = roots.emplace(trail::path::key(root), shell::directoryExists(root)).first;
            const bool exists = it->second && shell::fileExists(p);
            std::lock_guard<std::mutex> lock(cache->mutex);
            cache->entries[trail::path::key(p)] = ExistsCache::Entry{p, exists, nowUtc()};
        }
        PostMessageW(hwnd, WM_APP_EXISTS, 0, 0);
    }).detach();
}

// =================================================================================================
// page -> host
// =================================================================================================

void TrailPanel::onWebMessage(const std::wstring& json) {
    std::map<std::wstring, std::wstring> message;
    if (!text::parseFlatJsonObject(json, message)) return;
    const std::wstring type = message[L"type"];
    const std::wstring path = message[L"path"];

    if (type == L"ready") {
        pageReady_ = true;
        postTheme();
        postSettings();
        postData();
        if (focusSearchPending_) {
            focusSearchPending_ = false;
            focusSearch();
        }
    } else if (type == L"openFile") {
        openFile(path);
    } else if (type == L"folder") {
        openFolder(path, message[L"action"]);
    } else if (type == L"showInExplorer") {
        if (shell::fileExists(path))
            shell::showInExplorer(path);
        else
            openFolder(trail::path::parent(path), L"explorer");
    } else if (type == L"copy") {
        shell::copyToClipboard(hwnd_, path);
    } else if (type == L"search") {
        query_ = message[L"query"];
        postSearch();
    } else if (type == L"range") {
        range_ = message[L"value"].empty() ? L"week" : message[L"value"];
        postData();
    } else if (type == L"folderClick") {
        FolderAction action;
        if (parseFolderAction(message[L"value"], action)) {
            settings().folderClick = action;
            settings().save();
        }
    }
}

void TrailPanel::openFile(const std::wstring& path) {
    if (shell::fileExists(path)) {
        if (!SendMessageW(g_npp.nppHandle, NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(path.c_str())))
            SendMessageW(g_npp.nppHandle, NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.c_str()));
        return;
    }
    {
        std::lock_guard<std::mutex> lock(exists_->mutex);
        exists_->entries[trail::path::key(path)] = ExistsCache::Entry{path, false, nowUtc()};
    }
    postMissing();
    const std::wstring folder = shell::existingFolder(trail::path::parent(path));
    std::wstring text = L"The file no longer exists:\n" + path;
    if (!folder.empty()) text += L"\n\nOpen the nearest existing folder?\n" + folder;
    const int answer = MessageBoxW(g_npp.nppHandle, text.c_str(), kPluginName,
                                   (folder.empty() ? MB_OK : MB_YESNO) | MB_ICONINFORMATION);
    if (answer == IDYES) shell::openFolder(folder, settings().folderClick);
}

// Runs the folder action; "open" shows a file dialog starting in the folder.
void TrailPanel::openFolder(const std::wstring& folder, const std::wstring& action) {
    const std::wstring existing = shell::existingFolder(folder);
    if (existing.empty()) {
        showMessage(L"The folder is not available:\n" + folder);
        return;
    }
    if (action == L"open") {
        for (const auto& file : openFilesDialog(g_npp.nppHandle, existing))
            SendMessageW(g_npp.nppHandle, NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(file.c_str()));
        return;
    }
    FolderAction folderAction;
    if (!parseFolderAction(action, folderAction)) folderAction = settings().folderClick;
    shell::openFolder(existing, folderAction);
}
