/**
 * @file TrayIcon.cpp
 * @brief Implementation of the tray icon.
 */

#include "pch.h"
#include "TrayIcon.h"
#include "Log.h"
#include "MainWindow.h"
#include "Resource.h"
#include <shellapi.h>
#include <string>

namespace
{
    /// Window class of the hidden window that owns the icon.
    constexpr wchar_t kClassName[] = L"CLIPWATCH_TRAY";

    /// Callback message of the icon.
    constexpr UINT WM_TRAY_ICON = WM_APP + 30;

    /// Identifier of the icon, together with the window.
    constexpr UINT kIconId = 1;

    /// Commands of the icon's menu.
    enum : UINT
    {
        kCommandToggle = 1,
        kCommandExit = 2,
    };

    /// The small application icon for the current DPI; the caller destroys it.
    HICON LoadSmallIcon(HINSTANCE instance)
    {
        const UINT dpi = GetDpiForSystem();
        return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH), IMAGE_ICON,
                                             GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                                             GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_DEFAULTCOLOR));
    }
}

HWND      TrayIcon::s_hwnd = nullptr;
HINSTANCE TrayIcon::s_instance = nullptr;
UINT      TrayIcon::s_taskbarCreated = 0;

bool TrayIcon::Create(HINSTANCE instance)
{
    s_instance = instance;
    s_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.lpszClassName = kClassName;
    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }

    // Top level, never shown: only so it gets "TaskbarCreated".
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"ClipWatch", WS_POPUP, 0, 0, 0, 0,
                             nullptr, nullptr, instance, nullptr);
    if (s_hwnd == nullptr)
    {
        return false;
    }

    if (!AddIcon())
    {
        LOG_DETAILED_MESSAGE(Warning, L"Tray icon could not be added, waiting for the taskbar",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
    }
    return true;
}

void TrayIcon::Destroy() noexcept
{
    if (s_hwnd == nullptr)
    {
        return;
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = s_hwnd;
    data.uID = kIconId;
    Shell_NotifyIconW(NIM_DELETE, &data);
    DestroyWindow(s_hwnd);
    s_hwnd = nullptr;
}

bool TrayIcon::AddIcon()
{
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = s_hwnd;
    data.uID = kIconId;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = WM_TRAY_ICON;
    data.hIcon = LoadSmallIcon(s_instance);
    wcscpy_s(data.szTip, L"ClipWatch");

    bool added = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    if (added)
    {
        // Version 4: NIN_SELECT for clicks and keyboard, WM_CONTEXTMENU with coordinates.
        data.uVersion = NOTIFYICON_VERSION_4;
        added = Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
    }
    if (data.hIcon != nullptr)
    {
        DestroyIcon(data.hIcon);  // the shell keeps its own copy
    }
    return added;
}

void TrayIcon::ToggleWindows()
{
    if (MainWindow::AnyWindowShown())
    {
        MainWindow::HideAll();
        LOG_MESSAGE(Debug, L"Windows hidden from the tray");
    }
    else
    {
        MainWindow::ShowAll();
        LOG_MESSAGE(Debug, L"Windows shown from the tray");
    }
}

void TrayIcon::ShowMenu(POINT screen)
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    AppendMenuW(menu, MF_STRING, kCommandToggle,
                MainWindow::AnyWindowShown() ? L"&Hide ClipWatch" : L"&Show ClipWatch");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCommandExit, L"E&xit");
    SetMenuDefaultItem(menu, kCommandToggle, FALSE);  // bold: what a click does

    // Without this the menu does not close when clicking elsewhere (KB135788).
    SetForegroundWindow(s_hwnd);
    const UINT command = static_cast<UINT>(TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON |
                  (GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0 ? TPM_RIGHTALIGN : TPM_LEFTALIGN),
        screen.x, screen.y, s_hwnd, nullptr));
    PostMessageW(s_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (command)
    {
    case kCommandToggle:
        ToggleWindows();
        break;
    case kCommandExit:
        LOG_MESSAGE(Info, L"Exit from the tray");
        MainWindow::CloseAll();
        break;
    default:
        break;
    }
}

LRESULT CALLBACK TrayIcon::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_TRAY_ICON)
    {
        // Version 4: the event in the low word of lParam, the anchor point in wParam.
        switch (LOWORD(lParam))
        {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            ToggleWindows();
            break;
        case WM_CONTEXTMENU:
            ShowMenu({ static_cast<short>(LOWORD(wParam)), static_cast<short>(HIWORD(wParam)) });
            break;
        default:
            break;
        }
        return 0;
    }

    if (message == s_taskbarCreated && s_taskbarCreated != 0)
    {
        // Explorer was (re)started: the icon is gone, add it again.
        if (!AddIcon())
        {
            LOG_DETAILED_MESSAGE(Warning, L"Tray icon could not be added again",
                                 L"GetLastError: " + std::to_wstring(GetLastError()));
        }
        return 0;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}
