// Minimal subset of the Notepad++ plugin interface and Scintilla messages used by Tiff++. Values match the official
// headers (Notepad_plus_msgs.h, PluginInterface.h, Docking.h, menuCmdID.h, Scintilla.h) of Notepad++ 8.x.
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

// NppDarkMode::Colors
struct NppDarkModeColors {
    COLORREF background = 0;
    COLORREF softerBackground = 0;
    COLORREF hotBackground = 0;
    COLORREF pureBackground = 0;
    COLORREF errorBackground = 0;
    COLORREF text = 0;
    COLORREF darkerText = 0;
    COLORREF disabledText = 0;
    COLORREF linkText = 0;
    COLORREF edge = 0;
    COLORREF hotEdge = 0;
    COLORREF disabledEdge = 0;
};

constexpr UINT NPPMSG = WM_USER + 1000;
constexpr UINT NPPM_GETCURRENTSCINTILLA = NPPMSG + 4;
constexpr UINT NPPM_MODELESSDIALOG = NPPMSG + 12;
constexpr WPARAM MODELESSDIALOGADD = 0;
constexpr WPARAM MODELESSDIALOGREMOVE = 1;
constexpr UINT NPPM_ACTIVATEDOC = NPPMSG + 28;
constexpr UINT NPPM_DMMSHOW = NPPMSG + 30;
constexpr UINT NPPM_DMMHIDE = NPPMSG + 31;
constexpr UINT NPPM_DMMREGASDCKDLG = NPPMSG + 33;
constexpr UINT NPPM_SWITCHTOFILE = NPPMSG + 37;
constexpr UINT NPPM_SETMENUITEMCHECK = NPPMSG + 40;
constexpr UINT NPPM_GETPLUGINSCONFIGDIR = NPPMSG + 46;
constexpr UINT NPPM_MENUCOMMAND = NPPMSG + 48;
constexpr UINT NPPM_GETPOSFROMBUFFERID = NPPMSG + 57;
constexpr UINT NPPM_GETFULLPATHFROMBUFFERID = NPPMSG + 58;
constexpr UINT NPPM_GETCURRENTBUFFERID = NPPMSG + 60;
constexpr UINT NPPM_SETBUFFERLANGTYPE = NPPMSG + 65;
constexpr UINT NPPM_DOOPEN = NPPMSG + 77;
constexpr UINT NPPM_ALLOCATEMARKER = NPPMSG + 82;
constexpr UINT NPPM_ADDTOOLBARICON_FORDARKMODE = NPPMSG + 101;
constexpr UINT NPPM_ISDARKMODEENABLED = NPPMSG + 107;
constexpr UINT NPPM_GETDARKMODECOLORS = NPPMSG + 108;
constexpr UINT NPPM_DARKMODESUBCLASSANDTHEME = NPPMSG + 112;
constexpr WPARAM kDarkModeInit = 0x0B;          // NppDarkMode::dmfInit
constexpr WPARAM kDarkModeHandleChange = 0x0C;  // NppDarkMode::dmfHandleChange

constexpr UINT NPPN_FIRST = 1000;
constexpr UINT NPPN_READY = NPPN_FIRST + 1;
constexpr UINT NPPN_TBMODIFICATION = NPPN_FIRST + 2;
constexpr UINT NPPN_FILEOPENED = NPPN_FIRST + 4;
constexpr UINT NPPN_SHUTDOWN = NPPN_FIRST + 9;
constexpr UINT NPPN_BUFFERACTIVATED = NPPN_FIRST + 10;
constexpr UINT NPPN_DARKMODECHANGED = NPPN_FIRST + 27;

constexpr int IDM_FILE_CLOSE = 41000 + 3;
constexpr int L_XML = 9;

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

// Scintilla
constexpr UINT SCI_GETCURRENTPOS = 2008;
constexpr UINT SCI_SETSAVEPOINT = 2014;
constexpr UINT SCI_GOTOPOS = 2025;
constexpr UINT SCI_MARKERDEFINE = 2040;
constexpr UINT SCI_MARKERSETBACK = 2042;
constexpr UINT SCI_MARKERADD = 2043;
constexpr UINT SCI_MARKERDELETEALL = 2045;
constexpr UINT SCI_GETFIRSTVISIBLELINE = 2152;
constexpr UINT SCI_LINEFROMPOSITION = 2166;
constexpr UINT SCI_SETREADONLY = 2171;
constexpr UINT SCI_EMPTYUNDOBUFFER = 2175;
constexpr UINT SCI_SETTEXT = 2181;
constexpr UINT SCI_GETTEXTLENGTH = 2183;
constexpr UINT SCI_SETFIRSTVISIBLELINE = 2613;
constexpr int SC_MARK_BACKGROUND = 22;
