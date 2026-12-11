// Shared plugin state and helpers of Tiff++.
#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "../core/stack.h"
#include "npp_api.h"

constexpr wchar_t kPluginName[] = L"Tiff++";

extern NppData g_npp;
extern HINSTANCE g_module;

// TiffPlusPlus.ini in the Notepad++ plugin config folder.
struct Settings {
    bool highlightChanges = true;  // highlight lines that changed against the previous slice
    bool showContrast = true;      // contrast controls of the image panel expanded
    std::wstring clip = L"0.5";    // auto contrast clip percentage (invariant culture)

    void load();
    void save() const;
};
Settings& settings();

// What the image panel shows for the active document: a single image or a slice of a stack.
struct ImageContext {
    std::filesystem::path imagePath;
    std::wstring stackKey;  // view file of the stack; empty for a single image
    int index = 0;
    std::shared_ptr<tiff::Stack> stack;
    bool isStack() const { return !stackKey.empty(); }
};
std::optional<ImageContext> currentImageContext();

const tiff::ViewFiles& viewFiles();                            // %TEMP%\TiffPlusPlus
std::wstring openTiff(const std::filesystem::path& tiffPath);  // shows the XML view; returns its path

std::wstring configDirectory();  // Notepad++ plugin config folder
std::wstring bufferPath(uintptr_t bufferId);
uintptr_t currentBufferId();
std::wstring currentDocumentPath();
bool switchToFile(const std::wstring& path);
bool openFile(const std::wstring& path);
void setCurrentBufferXml();
HWND currentScintilla();
bool nppReady();

void setPanelChecked(bool checked);
void setPinChecked(bool checked);
void goToSlice(const std::wstring& stackKey, int index);

// Runs `task` from the Notepad++ message loop after the current notification has been handled.
void postTask(std::function<void()> task);

void showMessage(const std::wstring& text, UINT icon = MB_ICONINFORMATION);
HICON createPluginIcon(int size, bool forDarkBackground);
