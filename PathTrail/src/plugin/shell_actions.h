// Starts Explorer, a terminal or Notepad++ "Folder as Workspace" for a folder.
#pragma once

#include <string>

#include "plugin.h"

namespace shell {

void openFolder(const std::wstring& folder, FolderAction action);
// Opens Explorer on the folder of the file with the file selected.
void showInExplorer(const std::wstring& file);
// The folder itself or its nearest existing parent (moved or deleted folders), empty if none exists.
std::wstring existingFolder(const std::wstring& folder);
bool fileExists(const std::wstring& path);
bool directoryExists(const std::wstring& path);
void copyToClipboard(HWND owner, const std::wstring& text);

}  // namespace shell
