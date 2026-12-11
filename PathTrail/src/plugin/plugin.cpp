// Notepad++ plugin entry points, menu and notification handling of PathTrail.
//
// Startup cost is kept minimal: setInfo only fills the menu. Settings are read at NPPN_READY, the trail log
// is read when the panel is shown for the first time and the WebView2 is created only then.
#include "plugin.h"

#include <algorithm>
#include <ctime>
#include <exception>
#include <memory>
#include <vector>

#include "../core/text.h"
#include "trail_panel.h"

NppData g_npp;
HINSTANCE g_module = nullptr;

namespace {

enum MenuIndex {
    MenuTogglePanel = 0,  // also the docking dialog id: keep at index 0
    MenuSep1,
    MenuSearch,
    MenuClear,
    MenuSep2,
    MenuAbout,
    MenuCount
};

FuncItem g_menu[MenuCount];
bool g_menuInitialized = false;
bool g_ready = false;  // NPPN_READY received; files opened before belong to the restored session
Settings g_settings;
std::unique_ptr<trail::TrailLog> g_log;
std::unique_ptr<trail::Tracker> g_tracker;
ToolbarIconsWithDarkMode g_toolbarIcons;

std::wstring iniPath() {
    return configDirectory() + L"\\PathTrail.ini";
}

std::wstring bufferPath(uintptr_t bufferId) {
    const LRESULT length = SendMessageW(g_npp.nppHandle, NPPM_GETFULLPATHFROMBUFFERID, bufferId, 0);
    if (length <= 0) return {};
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
    SendMessageW(g_npp.nppHandle, NPPM_GETFULLPATHFROMBUFFERID, bufferId, reinterpret_cast<LPARAM>(buffer.data()));
    return buffer.data();
}

trail::Tracker& tracker() {
    if (!g_tracker) {
        g_tracker = std::make_unique<trail::Tracker>(trailLog(), nowUtc);
        g_tracker->changed = [] { TrailPanel::instance().invalidate(); };
    }
    return *g_tracker;
}

template <void (*Fn)()>
void safeCommand() {
    try {
        Fn();
    } catch (const std::exception& ex) {
        showMessage(text::fromUtf8(ex.what()), MB_ICONERROR);
    }
}

// ---- menu commands ------------------------------------------------------------------------------

void togglePanel() {
    // Before NPPN_READY, Notepad++ restores the docked panel: show it, never toggle it off.
    if (!g_ready)
        TrailPanel::instance().showForRestore();
    else
        TrailPanel::instance().toggle();
}

void searchTrail() {
    TrailPanel::instance().focusSearch();
}

void clearTrail() {
    if (!g_ready) return;
    if (MessageBoxW(g_npp.nppHandle, L"Delete the whole trail (all recorded files)?", kPluginName,
                    MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
        return;
    tracker().endActivation();
    trailLog().clear();
    tracker().activated(currentFilePath());
    TrailPanel::instance().invalidate();
}

void about() {
    showMessage(std::wstring(kPluginName) + L" " + kPluginVersion +
                L"\n\nRecords the files you open in Notepad++ and lets you jump back to them and their folders.\n\n"
                L"History: every file per day. Click a folder in the path to open it (Explorer, terminal or\n"
                L"workspace, see 'Folder click'), click the file name to open the file. Right click shows all "
                L"actions.\n"
                L"Hotspots: folders you are currently working in, e.g. an experiment with several active "
                L"subfolders.\n\n"
                L"The trail keeps " +
                std::to_wstring(g_settings.retentionDays) +
                L" days (RetentionDays in PathTrail.ini) and is stored in\n" + configDirectory() + L"\\PathTrail");
}

void addItem(MenuIndex index, const wchar_t* name, PFUNCPLUGINCMD fn) {
    wcsncpy(g_menu[index].itemName, name, kMenuItemSize - 1);
    g_menu[index].pFunc = fn;
}

void initMenu() {
    if (g_menuInitialized) return;
    g_menuInitialized = true;
    // Same layout as the other plugins: panel, commands, About (no pin: the trail is not bound to a document).
    addItem(MenuTogglePanel, L"Toggle PathTrail Panel", safeCommand<togglePanel>);
    addItem(MenuSearch, L"Search Trail", safeCommand<searchTrail>);
    addItem(MenuClear, L"Clear Trail...", safeCommand<clearTrail>);
    addItem(MenuAbout, L"About", safeCommand<about>);
    // entries without a function (MenuSep*) are rendered as separators
}

// ---- startup ------------------------------------------------------------------------------------

// Seeds the trail once with the Notepad++ recent file list and session (config.xml lives two levels above
// plugins\config).
void importNppHistory() {
    std::wstring settingsDir = configDirectory();
    while (!settingsDir.empty() && settingsDir.back() == L'\\') settingsDir.pop_back();
    for (int i = 0; i < 2; ++i) {
        const size_t slash = settingsDir.find_last_of(L'\\');
        if (slash == std::wstring::npos) return;
        settingsDir.erase(slash);
    }
    const auto paths = trail::readNppHistory(settingsDir + L"\\config.xml", settingsDir + L"\\session.xml");
    const auto events = trail::importEvents(paths, nowUtc());
    for (auto it = events.rbegin(); it != events.rend(); ++it) trailLog().append(*it);
}

void onReady() {
    g_settings.load();
    if (!g_settings.imported) {
        importNppHistory();
        g_settings.imported = true;
    }
    g_settings.save();  // writes the defaults, so they can be found and edited in PathTrail.ini
    g_ready = true;
    tracker().activated(currentFilePath());
    TrailPanel::instance().onNppReady();
    TrailPanel::instance().invalidate();
}

// ---- toolbar icon ---------------------------------------------------------------------------------

// 16x16 glyph: a folder at the top right and a trail of footsteps leading to it ('o' = accent color).
const char* const kIconRows[16] = {
    "................", "........###.....", "........#..####.", "........#.....#.",
    "........#.....#.", "........#.....#.", "........#.....#.", "........#######.",
    "................", "....##..........", "...####.........", "....##...ooo....",
    ".........ooo....", ".##......ooo....", "####............", ".##.............",
};

HBITMAP createGlyphBitmap(int size, COLORREF color, bool transparent, COLORREF background) {
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    DWORD* pixels = nullptr;
    const HBITMAP bitmap =
        CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    if (!bitmap || !pixels) return bitmap;
    const auto argb = [](COLORREF c, DWORD alpha) {
        return (alpha << 24) | (static_cast<DWORD>(GetRValue(c)) << 16) | (static_cast<DWORD>(GetGValue(c)) << 8) |
               GetBValue(c);
    };
    const COLORREF accent = RGB(55, 148, 255);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const char cell = kIconRows[y * 16 / size][x * 16 / size];
            pixels[y * size + x] = cell == '#'   ? argb(color, 255)
                                   : cell == 'o' ? argb(accent, 255)
                                   : transparent ? 0
                                                 : argb(background, 255);
        }
    }
    return bitmap;
}

void addToolbarIcon() {
    g_toolbarIcons.hToolbarBmp = createGlyphBitmap(16, RGB(64, 64, 64), false, RGB(192, 192, 192));
    g_toolbarIcons.hToolbarIcon = createPluginIcon(32, false);
    g_toolbarIcons.hToolbarIconDarkMode = createPluginIcon(32, true);
    SendMessageW(g_npp.nppHandle, NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_menu[MenuTogglePanel].cmdID),
                 reinterpret_cast<LPARAM>(&g_toolbarIcons));
}

}  // namespace

// =================================================================================================
// shared helpers (plugin.h)
// =================================================================================================

const wchar_t* folderActionName(FolderAction action) {
    switch (action) {
        case FolderAction::Terminal:
            return L"terminal";
        case FolderAction::Workspace:
            return L"workspace";
        default:
            return L"explorer";
    }
}

bool parseFolderAction(const std::wstring& value, FolderAction& action) {
    const std::wstring v = text::folded(value);
    if (v == L"EXPLORER")
        action = FolderAction::Explorer;
    else if (v == L"TERMINAL")
        action = FolderAction::Terminal;
    else if (v == L"WORKSPACE")
        action = FolderAction::Workspace;
    else
        return false;
    return true;
}

void Settings::load() {
    const std::wstring ini = iniPath();
    wchar_t value[64] = {0};
    GetPrivateProfileStringW(L"Settings", L"FolderClick", L"", value, 64, ini.c_str());
    if (!parseFolderAction(value, folderClick)) folderClick = FolderAction::Explorer;
    retentionDays =
        std::max(1, static_cast<int>(GetPrivateProfileIntW(L"Settings", L"RetentionDays", 30, ini.c_str())));
    halfLifeHours =
        std::max(1, static_cast<int>(GetPrivateProfileIntW(L"Settings", L"HalfLifeHours", 24, ini.c_str())));
    imported = GetPrivateProfileIntW(L"Settings", L"Imported", 0, ini.c_str()) != 0;
}

void Settings::save() const {
    const std::wstring ini = iniPath();
    // Same spelling as the .NET version (enum names).
    const wchar_t* folder = folderClick == FolderAction::Terminal    ? L"Terminal"
                            : folderClick == FolderAction::Workspace ? L"Workspace"
                                                                     : L"Explorer";
    WritePrivateProfileStringW(L"Settings", L"FolderClick", folder, ini.c_str());
    WritePrivateProfileStringW(L"Settings", L"RetentionDays", std::to_wstring(retentionDays).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Settings", L"HalfLifeHours", std::to_wstring(halfLifeHours).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Settings", L"Imported", imported ? L"1" : L"0", ini.c_str());
}

Settings& settings() {
    return g_settings;
}

trail::TrailLog& trailLog() {
    if (!g_log) g_log = std::make_unique<trail::TrailLog>(configDirectory() + L"\\PathTrail\\PathTrail.log");
    return *g_log;
}

const std::vector<trail::TrailEvent>& trailEvents() {
    trailLog().ensureLoaded(nowUtc(), g_settings.retentionDays);
    return trailLog().events();
}

int64_t nowUtc() {
    return static_cast<int64_t>(std::time(nullptr));
}

int64_t toLocalTime(int64_t utc) {
    const std::time_t t = static_cast<std::time_t>(utc);
    std::tm local = {};
    if (localtime_s(&local, &t) != 0) return utc;
    return static_cast<int64_t>(_mkgmtime(&local));
}

std::wstring configDirectory() {
    wchar_t path[MAX_PATH] = {0};
    SendMessageW(g_npp.nppHandle, NPPM_GETPLUGINSCONFIGDIR, MAX_PATH, reinterpret_cast<LPARAM>(path));
    return path;
}

std::wstring currentFilePath() {
    return bufferPath(static_cast<uintptr_t>(SendMessageW(g_npp.nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0)));
}

bool nppReady() {
    return g_ready;
}

bool isDarkMode() {
    return SendMessageW(g_npp.nppHandle, NPPM_ISDARKMODEENABLED, 0, 0) != 0;
}

void setPanelChecked(bool checked) {
    SendMessageW(g_npp.nppHandle, NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_menu[MenuTogglePanel].cmdID),
                 checked ? TRUE : FALSE);
}

HICON createPluginIcon(int size, bool forDarkBackground) {
    const HBITMAP color = createGlyphBitmap(size, forDarkBackground ? RGB(224, 224, 224) : RGB(64, 64, 64), true, 0);
    const HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO info = {};
    info.fIcon = TRUE;
    info.hbmColor = color;
    info.hbmMask = mask;
    const HICON icon = CreateIconIndirect(&info);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

void showMessage(const std::wstring& message, UINT icon) {
    MessageBoxW(g_npp.nppHandle, message.c_str(), kPluginName, MB_OK | icon);
}

// =================================================================================================
// exported plugin interface
// =================================================================================================

extern "C" {

__declspec(dllexport) void setInfo(NppData data) {
    g_npp = data;
    initMenu();
}

__declspec(dllexport) const wchar_t* getName() {
    return kPluginName;
}

__declspec(dllexport) FuncItem* getFuncsArray(int* count) {
    initMenu();
    *count = MenuCount;
    return g_menu;
}

__declspec(dllexport) void beNotified(SCNotification* notification) {
    if (!notification || notification->nmhdr.hwndFrom != g_npp.nppHandle) return;
    const uintptr_t bufferId = notification->nmhdr.idFrom;
    try {
        switch (notification->nmhdr.code) {
            case NPPN_TBMODIFICATION:
                addToolbarIcon();
                break;
            case NPPN_READY:
                onReady();
                break;
            case NPPN_FILEOPENED:
                if (g_ready) tracker().opened(bufferPath(bufferId));
                break;
            case NPPN_BUFFERACTIVATED:
                if (g_ready) tracker().activated(bufferPath(bufferId));
                break;
            case NPPN_FILESAVED:
                if (g_ready) tracker().saved(bufferPath(bufferId));
                break;
            case NPPN_FILEBEFORECLOSE:
                if (g_ready) tracker().closing(bufferPath(bufferId));
                break;
            case NPPN_DARKMODECHANGED:
                TrailPanel::instance().onThemeChanged();
                break;
            case NPPN_BEFORESHUTDOWN:
                if (g_ready) tracker().endActivation();
                g_ready = false;  // closing the session at exit is no user action
                break;
            case NPPN_CANCELSHUTDOWN:
                g_ready = true;
                tracker().activated(currentFilePath());
                break;
            case NPPN_SHUTDOWN:
                if (g_ready) tracker().endActivation();
                g_ready = false;
                TrailPanel::instance().shutdown();
                break;
        }
    } catch (const std::exception&) {
        // A failing notification must never disturb Notepad++.
    }
}

__declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM) {
    return TRUE;
}

__declspec(dllexport) BOOL isUnicode() {
    return TRUE;
}

}  // extern "C"

BOOL APIENTRY DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
