// Shared plugin state and helpers of PathTrail.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

#include "../core/trail_core.h"
#include "npp_api.h"

constexpr wchar_t kPluginName[] = L"PathTrail";
constexpr wchar_t kPluginVersion[] = L"2.0.0";

extern NppData g_npp;
extern HINSTANCE g_module;

// What a click on a folder segment does.
enum class FolderAction { Explorer, Terminal, Workspace };

const wchar_t* folderActionName(FolderAction action);  // "explorer", "terminal", "workspace"
bool parseFolderAction(const std::wstring& text, FolderAction& action);

// PathTrail.ini in the Notepad++ plugin config folder.
struct Settings {
    FolderAction folderClick = FolderAction::Explorer;
    int retentionDays = 30;  // events older than this are removed when the trail is loaded
    int halfLifeHours = 24;  // half-life of the hotspot and search weighting
    bool imported = false;   // the Notepad++ recent file list was imported once

    void load();
    void save() const;
};

Settings& settings();
trail::TrailLog& trailLog();  // the file is read on first use only
int64_t nowUtc();
int64_t toLocalTime(int64_t utc);

// Loads the trail on first use (drops expired events).
const std::vector<trail::TrailEvent>& trailEvents();

std::wstring configDirectory();  // Notepad++ plugin config folder
std::wstring currentFilePath();
bool nppReady();
bool isDarkMode();
void setPanelChecked(bool checked);
HICON createPluginIcon(int size, bool forDarkBackground);
void showMessage(const std::wstring& text, UINT icon = MB_ICONINFORMATION);
