// Minimal subset of the Notepad++ plugin interface used by PathTrail. Values match the official headers
// (Notepad_plus_msgs.h, PluginInterface.h, Docking.h) of Notepad++ 8.x.
#pragma once

#include <windows.h>

#include <cstdint>

struct NppData {
    HWND nppHandle = nullptr;
    HWND scintillaMainHandle = nullptr;
    HWND scintillaSecondHandle = nullptr;
};

struct ShortcutKey {
    bool isCtrl = false;
    bool isAlt = false;
    bool isShift = false;
    UCHAR key = 0;
};

typedef void(__cdecl* PFUNCPLUGINCMD)();

constexpr int kMenuItemSize = 64;

struct FuncItem {
    wchar_t itemName[kMenuItemSize] = {0};
    PFUNCPLUGINCMD pFunc = nullptr;
    int cmdID = 0;
    bool init2Check = false;
    ShortcutKey* pShKey = nullptr;
};

struct ToolbarIconsWithDarkMode {
    HBITMAP hToolbarBmp = nullptr;
    HICON hToolbarIcon = nullptr;
    HICON hToolbarIconDarkMode = nullptr;
};

struct NppNotifyHeader {
    void* hwndFrom;
    uintptr_t idFrom;
    unsigned int code;
};

// Only the header is used; Notepad++ passes a full SCNotification.
struct SCNotification {
    NppNotifyHeader nmhdr;
};

constexpr UINT NPPMSG = WM_USER + 1000;
constexpr UINT NPPM_DMMSHOW = NPPMSG + 30;
constexpr UINT NPPM_DMMHIDE = NPPMSG + 31;
constexpr UINT NPPM_DMMREGASDCKDLG = NPPMSG + 33;
constexpr UINT NPPM_SWITCHTOFILE = NPPMSG + 37;
constexpr UINT NPPM_SETMENUITEMCHECK = NPPMSG + 40;
constexpr UINT NPPM_GETPLUGINSCONFIGDIR = NPPMSG + 46;
constexpr UINT NPPM_GETFULLPATHFROMBUFFERID = NPPMSG + 58;
constexpr UINT NPPM_GETCURRENTBUFFERID = NPPMSG + 60;
constexpr UINT NPPM_DOOPEN = NPPMSG + 77;
constexpr UINT NPPM_ADDTOOLBARICON_FORDARKMODE = NPPMSG + 101;
constexpr UINT NPPM_ISDARKMODEENABLED = NPPMSG + 107;

constexpr UINT NPPN_FIRST = 1000;
constexpr UINT NPPN_READY = NPPN_FIRST + 1;
constexpr UINT NPPN_TBMODIFICATION = NPPN_FIRST + 2;
constexpr UINT NPPN_FILEBEFORECLOSE = NPPN_FIRST + 3;
constexpr UINT NPPN_FILEOPENED = NPPN_FIRST + 4;
constexpr UINT NPPN_FILESAVED = NPPN_FIRST + 8;
constexpr UINT NPPN_SHUTDOWN = NPPN_FIRST + 9;
constexpr UINT NPPN_BUFFERACTIVATED = NPPN_FIRST + 10;
constexpr UINT NPPN_BEFORESHUTDOWN = NPPN_FIRST + 19;
constexpr UINT NPPN_CANCELSHUTDOWN = NPPN_FIRST + 20;
constexpr UINT NPPN_DARKMODECHANGED = NPPN_FIRST + 27;

constexpr UINT DWS_ICONTAB = 0x00000001;
constexpr UINT DWS_DF_CONT_RIGHT = 1u << 28;

constexpr UINT DMN_FIRST = 1050;
constexpr UINT DMN_CLOSE = DMN_FIRST + 1;

struct DockedWidgetData {
    HWND hClient = nullptr;
    const wchar_t* pszName = nullptr;
    int dlgID = 0;
    UINT uMask = 0;
    HICON hIconTab = nullptr;
    const wchar_t* pszAddInfo = nullptr;
    RECT rcFloat = {};
    int iPrevCont = 0;
    const wchar_t* pszModuleName = nullptr;
};
