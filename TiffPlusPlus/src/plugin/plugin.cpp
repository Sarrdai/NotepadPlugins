// Notepad++ entry points, menu, notifications and drag & drop handling of Tiff++.
//
// Startup cost is kept minimal: setInfo fills the menu (reading TiffPlusPlus.ini for one check mark) and hooks
// WM_DROPFILES of the main window. Nothing else is touched until a TIFF is opened or the image panel is shown.
#include "plugin.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#include "../core/tiff.h"
#include "image_panel.h"
#include "stack_controller.h"
#include "win_util.h"

NppData g_npp;
HINSTANCE g_module = nullptr;

namespace {

enum MenuIndex {
    MenuPanel = 0,  // also the docking dialog id: keep at index 0
    MenuPin,
    MenuSep1,
    MenuOpen,
    MenuOpenStack,
    MenuSep2,
    MenuNext,
    MenuPrevious,
    MenuValues,
    MenuSep3,
    MenuHighlight,
    MenuSep4,
    MenuAbout,
    MenuCount
};

FuncItem g_menu[MenuCount];
ShortcutKey g_nextKey{false, true, false, VK_RIGHT};
ShortcutKey g_previousKey{false, true, false, VK_LEFT};
ShortcutKey g_valuesKey{true, true, false, 'V'};
bool g_menuInitialized = false;
bool g_ready = false;  // NPPN_READY received; commands run before only restore docked panels
Settings g_settings;
std::unique_ptr<tiff::ViewFiles> g_views;
std::once_flag g_cleanup;
ToolbarIconsWithDarkMode g_toolbarIcons;
HWND g_taskWindow = nullptr;
std::deque<std::function<void()>> g_tasks;
constexpr UINT WM_APP_TASKS = WM_APP + 1;

std::wstring iniPath() {
    return configDirectory() + L"\\TiffPlusPlus.ini";
}

template <void (*Fn)()>
void safeCommand() {
    try {
        Fn();
    } catch (const std::exception& ex) {
        showMessage(win::fromUtf8(ex.what()), MB_ICONERROR);
    }
}

std::wstring folderName(const std::wstring& folder) {
    std::wstring trimmed = folder;
    while (trimmed.size() > 3 && (trimmed.back() == L'\\' || trimmed.back() == L'/')) trimmed.pop_back();
    const std::wstring name = std::filesystem::path(trimmed).filename().wstring();
    return name.empty() ? trimmed : name;
}

void openStackFromFolder(const std::wstring& folder) {
    StackController::instance().open(win::toUtf8(folderName(folder)), tiff::Stack::filesInFolder(folder));
}

void openFiles(const std::vector<std::filesystem::path>& files) {
    if (files.size() == 1)
        openTiff(files[0]);
    else if (files.size() > 1)
        StackController::instance().open(tiff::Stack::nameForFiles(files), files);
}

void closeBuffer(uintptr_t bufferId) {
    const LRESULT pos = SendMessageW(g_npp.nppHandle, NPPM_GETPOSFROMBUFFERID, bufferId, 0);
    if (pos == -1) return;
    const int view = static_cast<int>((pos >> 30) & 0x3);
    const int index = static_cast<int>(pos & 0x3FFFFFFF);
    SendMessageW(g_npp.nppHandle, NPPM_ACTIVATEDOC, static_cast<WPARAM>(view), static_cast<LPARAM>(index));
    SendMessageW(g_npp.nppHandle, NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE);
}

// ---- menu commands --------------------------------------------------------------------------------------------------

void togglePanel() {
    // Before NPPN_READY, Notepad++ restores the docked panel: show it, never toggle it off.
    if (!g_ready)
        ImagePanel::instance().showForRestore();
    else
        ImagePanel::instance().toggle();
}

void pinPanel() {
    // Older versions registered the panel with id 1 (this command): restore the panel instead.
    if (!g_ready)
        ImagePanel::instance().showForRestore();
    else
        ImagePanel::instance().togglePinFromMenu();
}

void openTiffFromDialog() {
    std::vector<wchar_t> buffer(65536, L'\0');
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_npp.nppHandle;
    ofn.lpstrFilter = L"TIFF images (*.tiff;*.tif)\0*.tiff;*.tif\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrTitle = L"Open TIFF XML";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    // Single selection: the full path; multiple: the folder followed by the file names.
    std::vector<std::wstring> parts;
    for (const wchar_t* p = buffer.data(); *p; p += wcslen(p) + 1) parts.emplace_back(p);
    std::vector<std::filesystem::path> files;
    if (parts.size() == 1) {
        files.emplace_back(parts[0]);
    } else {
        for (size_t i = 1; i < parts.size(); ++i) files.push_back(std::filesystem::path(parts[0]) / parts[i]);
    }
    openFiles(files);
}

void openStackFromFolderDialog() {
    if (!g_ready) return;  // never show the dialog while Notepad++ restores its window layout
    win::Com<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                reinterpret_cast<void**>(dialog.put()))))
        return;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"Folder with TIFF images (top level only)");
    if (FAILED(dialog->Show(g_npp.nppHandle))) return;
    win::Com<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return;
    wchar_t* path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return;
    const std::wstring folder = path;
    CoTaskMemFree(path);
    openStackFromFolder(folder);
}

void nextSlice() {
    StackController::instance().step(+1);
}

void previousSlice() {
    StackController::instance().step(-1);
}

void valuesAtCaret() {
    StackController::instance().showValuesAtCaret();
}

void toggleHighlight() {
    const bool enabled = !StackController::instance().highlightChanges;
    StackController::instance().setHighlightChanges(enabled);
    SendMessageW(g_npp.nppHandle, NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_menu[MenuHighlight].cmdID), enabled);
    g_settings.highlightChanges = enabled;
    g_settings.save();
}

void about() {
    showMessage(
        L"Shows the XML embedded in TIFF images (*.tiff, *.tif) with XML highlighting.\r\n"
        L"Only the TIFF header and directory are read, never the pixel data.\r\n\r\n"
        L"Plugins > Tiff++ > Toggle Image Panel (or the toolbar button) opens a viewer\r\n"
        L"for the image of the active tab.\r\n\r\n"
        L"Stacks: drop a folder or several TIFF files. Alt+Left/Right switches slices,\r\n"
        L"changed lines are highlighted, Ctrl+Alt+V charts the value at the caret across all slices.");
}

void addItem(MenuIndex index, const wchar_t* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr,
             bool checked = false) {
    wcsncpy_s(g_menu[index].itemName, name, _TRUNCATE);
    g_menu[index].pFunc = fn;
    g_menu[index].pShKey = key;
    g_menu[index].init2Check = checked;
}

void initMenu() {
    if (g_menuInitialized) return;
    g_menuInitialized = true;
    g_settings.load();
    StackController::instance().highlightChanges = g_settings.highlightChanges;
    // Same layout as the other plugins: panel, pin, commands, options, About.
    addItem(MenuPanel, L"Toggle Image Panel", safeCommand<togglePanel>);
    addItem(MenuPin, L"Pin Image Panel to Current Image", safeCommand<pinPanel>);
    addItem(MenuSep1, L"-", nullptr);
    addItem(MenuOpen, L"Open TIFF...", safeCommand<openTiffFromDialog>);
    addItem(MenuOpenStack, L"Open TIFF Stack (Folder)...", safeCommand<openStackFromFolderDialog>);
    addItem(MenuSep2, L"-", nullptr);
    addItem(MenuNext, L"Next Slice", safeCommand<nextSlice>, &g_nextKey);
    addItem(MenuPrevious, L"Previous Slice", safeCommand<previousSlice>, &g_previousKey);
    addItem(MenuValues, L"Values Across Stack (Element at Caret)", safeCommand<valuesAtCaret>, &g_valuesKey);
    addItem(MenuSep3, L"-", nullptr);
    addItem(MenuHighlight, L"Highlight Changes to Previous Slice", safeCommand<toggleHighlight>, nullptr,
            g_settings.highlightChanges);
    addItem(MenuSep4, L"-", nullptr);
    addItem(MenuAbout, L"About", safeCommand<about>);
}

// ---- drag & drop ----------------------------------------------------------------------------------------------------

// Opens dropped TIFFs as XML before Notepad++ reads the whole binary file.
bool handleDrop(HDROP drop) {
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::wstring> files;
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring file(length, L'\0');
        DragQueryFileW(drop, i, &file[0], length + 1);
        files.push_back(file);
    }
    std::vector<std::filesystem::path> tiffs;
    std::vector<std::wstring> tiffFolders, others;
    for (const std::wstring& file : files) {
        std::error_code ec;
        if (tiff::isTiffPath(file)) {
            tiffs.emplace_back(file);
        } else if (std::filesystem::is_directory(file, ec)) {
            if (!tiff::Stack::filesInFolder(file).empty()) tiffFolders.push_back(file);
        } else {
            others.push_back(file);
        }
    }
    // Let Notepad++ handle drops without TIFFs (including folder-as-workspace drops).
    if (tiffs.empty() && tiffFolders.empty()) return false;

    DragFinish(drop);
    for (const std::wstring& file : others) openFile(file);
    for (const std::wstring& folder : tiffFolders) openStackFromFolder(folder);
    openFiles(tiffs);
    return true;
}

LRESULT CALLBACK mainWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_DROPFILES) {
        try {
            if (handleDrop(reinterpret_cast<HDROP>(wParam))) return 0;
        } catch (const std::exception& ex) {
            showMessage(win::fromUtf8(ex.what()), MB_ICONERROR);
            return 0;
        }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// ---- deferred tasks -------------------------------------------------------------------------------------------------

LRESULT CALLBACK taskWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_APP_TASKS) {
        while (!g_tasks.empty()) {
            std::function<void()> task = std::move(g_tasks.front());
            g_tasks.pop_front();
            try {
                task();
            } catch (const std::exception& ex) {
                showMessage(win::fromUtf8(ex.what()), MB_ICONERROR);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// ---- toolbar icon ---------------------------------------------------------------------------------------------------

// Picture frame with mountain and sun, rasterized with 4x4 supersampling.
HBITMAP createIconBitmap(int size, COLORREF stroke, bool transparent, COLORREF background) {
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

    const double u = size / 16.0, half = 0.6 * u;
    const double fx0 = 1.5 * u, fy0 = 2.5 * u, fx1 = 14.5 * u, fy1 = 13.5 * u;
    const double mountain[5][2] = {{2.5, 12.5}, {6.5, 7}, {9, 10}, {10.5, 8.5}, {13.5, 12.5}};
    const double sunX = 11.3 * u, sunY = 5.3 * u, sunR = 1.3 * u;
    const auto inPolygon = [&](double x, double y) {
        bool inside = false;
        for (int i = 0, j = 4; i < 5; j = i++) {
            const double xi = mountain[i][0] * u, yi = mountain[i][1] * u, xj = mountain[j][0] * u,
                         yj = mountain[j][1] * u;
            if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) inside = !inside;
        }
        return inside;
    };
    const COLORREF sun = RGB(55, 148, 255);
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            int strokeHits = 0, sunHits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                for (int sx = 0; sx < 4; ++sx) {
                    const double x = px + (sx + 0.5) / 4, y = py + (sy + 0.5) / 4;
                    const bool frame = x >= fx0 - half && x <= fx1 + half && y >= fy0 - half && y <= fy1 + half &&
                                       !(x > fx0 + half && x < fx1 - half && y > fy0 + half && y < fy1 - half);
                    if (frame || inPolygon(x, y))
                        ++strokeHits;
                    else if ((x - sunX) * (x - sunX) + (y - sunY) * (y - sunY) <= sunR * sunR)
                        ++sunHits;
                }
            }
            const int hits = strokeHits + sunHits;
            const COLORREF color = sunHits > strokeHits ? sun : stroke;
            DWORD value;
            if (transparent) {
                const DWORD alpha = static_cast<DWORD>(hits * 255 / 16);
                value = (alpha << 24) | (static_cast<DWORD>(GetRValue(color)) << 16) |
                        (static_cast<DWORD>(GetGValue(color)) << 8) | GetBValue(color);
            } else {
                const COLORREF c = hits >= 8 ? color : background;
                value = 0xFF000000u | (static_cast<DWORD>(GetRValue(c)) << 16) |
                        (static_cast<DWORD>(GetGValue(c)) << 8) | GetBValue(c);
            }
            pixels[py * size + px] = value;
        }
    }
    return bitmap;
}

void addToolbarIcon() {
    // Notepad++ treats RGB(192, 192, 192) as transparent in the classic 16x16 toolbar bitmap.
    g_toolbarIcons.hToolbarBmp = createIconBitmap(16, RGB(64, 64, 64), false, RGB(192, 192, 192));
    g_toolbarIcons.hToolbarIcon = createPluginIcon(32, false);
    g_toolbarIcons.hToolbarIconDarkMode = createPluginIcon(32, true);
    // Notepad++ keeps the handles for the process lifetime.
    SendMessageW(g_npp.nppHandle, NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_menu[MenuPanel].cmdID),
                 reinterpret_cast<LPARAM>(&g_toolbarIcons));
}

void onFileOpened(uintptr_t bufferId) {
    // Fallback for File > Open, command line and session restore: Notepad++ already opened the binary, so replace
    // that buffer by the XML view once the current notification has finished.
    const std::wstring path = bufferPath(bufferId);
    if (!tiff::isTiffPath(path)) return;
    postTask([bufferId, path] {
        const std::wstring viewPath = openTiff(path);
        closeBuffer(bufferId);
        switchToFile(viewPath);
    });
}

}  // namespace

// =================================================================================================================
// shared helpers (plugin.h)
// =================================================================================================================

void Settings::load() {
    const std::wstring ini = iniPath();
    highlightChanges = GetPrivateProfileIntW(L"Settings", L"HighlightChanges", 1, ini.c_str()) != 0;
    showContrast = GetPrivateProfileIntW(L"Settings", L"ShowContrast", 1, ini.c_str()) != 0;
    wchar_t value[64] = {0};
    GetPrivateProfileStringW(L"Settings", L"Clip", L"0.5", value, 64, ini.c_str());
    clip = value[0] ? value : L"0.5";
}

void Settings::save() const {
    const std::wstring ini = iniPath();
    CreateDirectoryW(configDirectory().c_str(), nullptr);
    WritePrivateProfileStringW(L"Settings", L"HighlightChanges", highlightChanges ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Settings", L"ShowContrast", showContrast ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Settings", L"Clip", clip.c_str(), ini.c_str());
}

Settings& settings() {
    return g_settings;
}

std::optional<ImageContext> currentImageContext() {
    std::shared_ptr<tiff::Stack> stack;
    std::wstring viewPath;
    if (StackController::instance().active(stack, viewPath)) {
        ImageContext context;
        context.index = stack->index();
        context.imagePath = stack->files()[static_cast<size_t>(context.index)];
        context.stackKey = viewPath;
        context.stack = stack;
        return context;
    }
    const auto path = viewFiles().resolveImagePath(currentDocumentPath());
    if (!path) return std::nullopt;
    ImageContext context;
    context.imagePath = *path;
    return context;
}

const tiff::ViewFiles& viewFiles() {
    if (!g_views) {
        wchar_t temp[MAX_PATH + 1] = {0};
        GetTempPathW(MAX_PATH + 1, temp);
        g_views = std::make_unique<tiff::ViewFiles>(std::filesystem::path(temp) / L"TiffPlusPlus");
    }
    return *g_views;
}

std::wstring openTiff(const std::filesystem::path& tiffPath) {
    const std::wstring viewPath = viewFiles().viewPath(tiffPath).wstring();
    if (switchToFile(viewPath)) return viewPath;

    // View files of earlier sessions are removed after 14 days, in the background.
    std::call_once(g_cleanup,
                   [] { std::thread([root = viewFiles().root()] { tiff::ViewFiles(root).cleanup(14); }).detach(); });
    viewFiles().write(tiffPath, tiff::buildDocument(tiff::read(tiffPath)));
    if (openFile(viewPath)) setCurrentBufferXml();
    return viewPath;
}

std::wstring configDirectory() {
    wchar_t path[MAX_PATH] = {0};
    SendMessageW(g_npp.nppHandle, NPPM_GETPLUGINSCONFIGDIR, MAX_PATH, reinterpret_cast<LPARAM>(path));
    return path;
}

std::wstring bufferPath(uintptr_t bufferId) {
    const LRESULT length = SendMessageW(g_npp.nppHandle, NPPM_GETFULLPATHFROMBUFFERID, bufferId, 0);
    if (length <= 0) return {};
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
    SendMessageW(g_npp.nppHandle, NPPM_GETFULLPATHFROMBUFFERID, bufferId, reinterpret_cast<LPARAM>(buffer.data()));
    return buffer.data();
}

uintptr_t currentBufferId() {
    return static_cast<uintptr_t>(SendMessageW(g_npp.nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0));
}

std::wstring currentDocumentPath() {
    return bufferPath(currentBufferId());
}

bool switchToFile(const std::wstring& path) {
    return SendMessageW(g_npp.nppHandle, NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(path.c_str())) != 0;
}

bool openFile(const std::wstring& path) {
    return SendMessageW(g_npp.nppHandle, NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.c_str())) != 0;
}

void setCurrentBufferXml() {
    SendMessageW(g_npp.nppHandle, NPPM_SETBUFFERLANGTYPE, currentBufferId(), L_XML);
}

HWND currentScintilla() {
    int which = 0;
    SendMessageW(g_npp.nppHandle, NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
    return which == 1 ? g_npp.scintillaSecondHandle : g_npp.scintillaMainHandle;
}

bool nppReady() {
    return g_ready;
}

void setPanelChecked(bool checked) {
    SendMessageW(g_npp.nppHandle, NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_menu[MenuPanel].cmdID), checked);
}

void setPinChecked(bool checked) {
    SendMessageW(g_npp.nppHandle, NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_menu[MenuPin].cmdID), checked);
}

void goToSlice(const std::wstring& stackKey, int index) {
    StackController::instance().goTo(stackKey, index);
}

void postTask(std::function<void()> task) {
    if (!g_taskWindow) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = taskWindowProc;
        wc.hInstance = g_module;
        wc.lpszClassName = L"TiffPlusPlusTasks";
        RegisterClassExW(&wc);
        g_taskWindow =
            CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_module, nullptr);
    }
    g_tasks.push_back(std::move(task));
    PostMessageW(g_taskWindow, WM_APP_TASKS, 0, 0);
}

void showMessage(const std::wstring& text, UINT icon) {
    MessageBoxW(g_npp.nppHandle, text.c_str(), kPluginName, MB_OK | icon);
}

HICON createPluginIcon(int size, bool forDarkBackground) {
    const HBITMAP color = createIconBitmap(size, forDarkBackground ? RGB(224, 224, 224) : RGB(64, 64, 64), true, 0);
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

// =================================================================================================================
// exported plugin interface
// =================================================================================================================

extern "C" {

__declspec(dllexport) void setInfo(NppData data) {
    g_npp = data;
    initMenu();
    StackController::instance().sliceChanged = [] { ImagePanel::instance().refresh(); };
    SetWindowSubclass(g_npp.nppHandle, mainWindowProc, 1, 0);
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
                g_ready = true;
                ImagePanel::instance().onDocumentActivated();  // a restored panel closes if no TIFF is active
                break;
            case NPPN_FILEOPENED:
                onFileOpened(bufferId);
                break;
            case NPPN_BUFFERACTIVATED: {
                std::shared_ptr<tiff::Stack> stack;
                std::wstring viewPath;
                StackController::instance().active(stack, viewPath);  // rebuilds restored stacks and their highlighting
                if (g_ready)
                    ImagePanel::instance().onDocumentActivated();
                else
                    ImagePanel::instance().refresh();
                break;
            }
            case NPPN_DARKMODECHANGED:
                ImagePanel::instance().onThemeChanged();
                StackController::instance().onThemeChanged();
                break;
            case NPPN_SHUTDOWN:
                g_ready = false;
                RemoveWindowSubclass(g_npp.nppHandle, mainWindowProc, 1);
                StackController::instance().closeAll();
                ImagePanel::instance().shutdown();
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
