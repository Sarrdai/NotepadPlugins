#include "shell_actions.h"

#include <shellapi.h>

#include <cstring>
#include <vector>

namespace shell {

namespace {

// Quotes a path; a trailing backslash ("C:\") would escape the closing quote.
std::wstring quote(const std::wstring& path) {
    return L"\"" + (!path.empty() && path.back() == L'\\' ? path + L"." : path) + L"\"";
}

bool shellStart(const wchar_t* file, const std::wstring& parameters, const std::wstring& directory = {}) {
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(g_npp.nppHandle, L"open", file, parameters.empty() ? nullptr : parameters.c_str(),
                      directory.empty() ? nullptr : directory.c_str(), SW_SHOWNORMAL));
    return result > 32;
}

// Windows Terminal if installed (an app execution alias), otherwise cmd.
void openTerminal(const std::wstring& folder) {
    if (!shellStart(L"wt.exe", L"-d " + quote(folder))) shellStart(L"cmd.exe", {}, folder);
}

// Notepad++ forwards the command line of a second start to the running instance, so the folder opens in its
// "Folder as Workspace" panel without a new window.
void openWorkspace(const std::wstring& folder) {
    wchar_t exe[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring commandLine = quote(exe) + L" -openFoldersAsWorkspace " + quote(folder);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (CreateProcessW(exe, &commandLine[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

}  // namespace

void openFolder(const std::wstring& folder, FolderAction action) {
    switch (action) {
        case FolderAction::Terminal:
            openTerminal(folder);
            break;
        case FolderAction::Workspace:
            openWorkspace(folder);
            break;
        default:
            shellStart(L"explorer.exe", quote(folder));
            break;
    }
}

void showInExplorer(const std::wstring& file) {
    shellStart(L"explorer.exe", L"/select," + quote(file));
}

bool fileExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool directoryExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring existingFolder(const std::wstring& folder) {
    for (std::wstring current = folder; !current.empty(); current = trail::path::parent(current)) {
        if (directoryExists(current)) return current;
    }
    return {};
}

void copyToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* target = GlobalLock(memory)) {
            std::memcpy(target, text.c_str(), bytes);
            GlobalUnlock(memory);
            if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

}  // namespace shell
