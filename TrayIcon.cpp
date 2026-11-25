/**
 * @file TrayIcon.cpp
 * @brief Implementation of the tray icon.
 */

#include "pch.h"
#include "TrayIcon.h"
#include "FileInspector.h"
#include "GlobalHotkey.h"
#include "Log.h"
#include "MainWindow.h"
#include "Updater.h"
#include "Resource.h"
#include "SingleInstance.h"
#include <shellapi.h>
#include <string>

namespace
{
    /// Callback message of the icon.
    constexpr UINT WM_TRAY_ICON = WM_APP + 30;

    /// Identifier of the icon, together with the window.
    constexpr UINT kIconId = 1;

    /// Merges a burst of clipboard updates (many programs write in several steps).
    constexpr UINT_PTR kClipboardTimer = 1;
    constexpr UINT kClipboardDelayMs = 300;

    /// Commands of the icon's menu.
    enum : UINT
    {
        kCommandToggle = 1,
        kCommandExit = 2,
        kCommandNewGuid = 3,
        kCommandUpdate = 4,
    };

    /// The small application icon for the current DPI; the caller destroys it.
    HICON LoadSmallIcon(HINSTANCE instance)
    {
        const UINT dpi = GetDpiForSystem();
        return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH), IMAGE_ICON,
                                             GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                                             GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_DEFAULTCOLOR));
    }

    /// The large application icon for the balloon; the caller destroys it.
    HICON LoadLargeIcon(HINSTANCE instance)
    {
        const UINT dpi = GetDpiForSystem();
        return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH), IMAGE_ICON,
                                             GetSystemMetricsForDpi(SM_CXICON, dpi),
                                             GetSystemMetricsForDpi(SM_CYICON, dpi), LR_DEFAULTCOLOR));
    }

    /// @return @c true if this process put the content on the clipboard (Copy, Save).
    bool OwnClipboardContent()
    {
        DWORD processId = 0;
        if (HWND owner = GetClipboardOwner())
        {
            GetWindowThreadProcessId(owner, &processId);
        }
        return processId == GetCurrentProcessId();
    }

    /// @brief "1 file", "1 folder" or "n files and folders"; opens the clipboard briefly.
    ///
    /// Reads the list the way the windows do (GetClipboardFiles), so Visual
    /// Studio's and VS Code's file formats count as files, too.
    std::wstring DescribeFiles(HWND hwnd)
    {
        ClipboardFiles files;
        if (OpenClipboard(hwnd))
        {
            files = GetClipboardFiles();
            CloseClipboard();
        }

        const std::size_t count = files.paths.size() + files.unresolved.size();
        if (count == 0)
        {
            return L"Files";  // the clipboard was busy: at least the kind
        }
        std::wstring text;
        if (count == 1 && !files.paths.empty())
        {
            const DWORD attributes = GetFileAttributesW(files.paths.front().c_str());
            const bool folder = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            text = folder ? L"1 folder" : L"1 file";
        }
        else
        {
            text = count == 1 ? L"1 item" : std::to_wstring(count) + L" files and folders";
        }
        return files.cut ? text + L" (cut)" : text;
    }

    /// @brief Why Windows may hold a notification back, for the log; @c nullptr if it shows them.
    const wchar_t* NotificationBlocker()
    {
        QUERY_USER_NOTIFICATION_STATE state{};
        if (FAILED(SHQueryUserNotificationState(&state)))
        {
            return L"state unknown";
        }
        switch (state)
        {
        case QUNS_ACCEPTS_NOTIFICATIONS: return nullptr;
        case QUNS_NOT_PRESENT:           return L"user not present (locked, screen saver)";
        case QUNS_BUSY:                  return L"full screen application";
        case QUNS_RUNNING_D3D_FULL_SCREEN: return L"Direct3D full screen";
        case QUNS_PRESENTATION_MODE:     return L"presentation mode";
        case QUNS_QUIET_TIME:            return L"quiet time / do not disturb";
        case QUNS_APP:                   return L"a Windows Store app is in front";
        default:                         return L"unknown state";
        }
    }

    /// @brief Kind of the clipboard content, e.g. "Text" or "Image"; empty for an empty clipboard.
    std::wstring DescribeClipboard(HWND hwnd)
    {
        if (CountClipboardFormats() == 0)
        {
            return {};
        }
        if (ClipboardHasFiles())
        {
            return DescribeFiles(hwnd);
        }

        static const UINT png = RegisterClipboardFormatW(L"PNG");
        const bool image = IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5) ||
                           IsClipboardFormatAvailable(CF_BITMAP) || (png != 0 && IsClipboardFormatAvailable(png));
        const bool text = IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE;
        if (text && image)
        {
            return L"Text and image";  // e.g. cells from Excel
        }
        if (image)
        {
            return L"Image";
        }
        if (text)
        {
            return L"Text";
        }
        return L"Other content";
    }
}

HWND      TrayIcon::s_hwnd = nullptr;
HINSTANCE TrayIcon::s_instance = nullptr;
UINT      TrayIcon::s_taskbarCreated = 0;
bool      TrayIcon::s_notifications = true;
bool      TrayIcon::s_balloonShown = false;
bool      TrayIcon::s_updateBalloon = false;
HICON     TrayIcon::s_balloonIcon = nullptr;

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

    // Also from a second start of a lower integrity level (this one elevated).
    if (const UINT activate = SingleInstance::ActivateMessage(); activate != 0)
    {
        ChangeWindowMessageFilterEx(s_hwnd, activate, MSGFLT_ALLOW, nullptr);
    }

    // Its own listener: one balloon however many windows there are.
    if (!AddClipboardFormatListener(s_hwnd))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Tray icon does not get clipboard changes, no balloons",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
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
    RemoveClipboardFormatListener(s_hwnd);
    KillTimer(s_hwnd, kClipboardTimer);
    GlobalHotkey::Unregister(s_hwnd);
    DestroyWindow(s_hwnd);
    s_hwnd = nullptr;
    if (s_balloonIcon != nullptr)
    {
        DestroyIcon(s_balloonIcon);
        s_balloonIcon = nullptr;
    }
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

void TrayIcon::ShowBalloon(const std::wstring& title, const std::wstring& text)
{
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = s_hwnd;
    data.uID = kIconId;
    data.uFlags = NIF_INFO;
    wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(data.szInfo, text.c_str(), _TRUNCATE);
    // Silent, as clipboard changes are frequent. Do not disturb still applies:
    // Windows decides that itself (see NotificationBlocker).
    data.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND;
    // Not destroyed after the call: Windows 10/11 turn the balloon into a toast
    // asynchronously and read the icon only then. Destroyed right away, the
    // notification is dropped without an error (it appears only when a
    // debugger slows this down).
    if (s_balloonIcon == nullptr)
    {
        s_balloonIcon = LoadLargeIcon(s_instance);
    }
    data.hBalloonIcon = s_balloonIcon;
    if (data.hBalloonIcon == nullptr)
    {
        data.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    }

    // Replaces a balloon still on the screen.
    if (Shell_NotifyIconW(NIM_MODIFY, &data))
    {
        s_balloonShown = true;
        s_updateBalloon = false;
        // Accepted by the shell, but it may still not appear: say why, if Windows tells.
        if (const wchar_t* blocker = NotificationBlocker())
        {
            LOG_DETAILED_MESSAGE(Info, L"Balloon passed to Windows, which holds notifications back", blocker);
        }
    }
    else
    {
        LOG_DETAILED_MESSAGE(Debug, L"Balloon could not be shown", L"GetLastError: " + std::to_wstring(GetLastError()));
    }
}

void TrayIcon::ShowUpdateBalloon(const std::wstring& title, const std::wstring& text)
{
    if (s_hwnd == nullptr)
    {
        return;
    }
    ShowBalloon(title, text);
    s_updateBalloon = s_balloonShown;
    LOG_DETAILED_MESSAGE(Info, L"Update reported in the tray", title);
}

void TrayIcon::DismissBalloon() noexcept
{
    if (s_hwnd == nullptr || !s_balloonShown)
    {
        return;
    }
    // An empty text removes the balloon.
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = s_hwnd;
    data.uID = kIconId;
    data.uFlags = NIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &data);
    s_balloonShown = false;
    s_updateBalloon = false;
}

void TrayIcon::OnClipboardChanged()
{
    // Only "in the tray": no window to look at, but one that follows the clipboard.
    if (!s_notifications || MainWindow::AnyWindowVisible() || !MainWindow::AnyWindowMonitoring() ||
        OwnClipboardContent())
    {
        return;
    }

    const std::wstring kind = DescribeClipboard(s_hwnd);
    if (kind.empty())
    {
        return;
    }

    std::wstring text = L"Click here";
    if (GlobalHotkey::IsRegistered())
    {
        text += L" or press " + GlobalHotkey::Format(GlobalHotkey::Current());
    }
    text += L" to show ClipWatch.";
    ShowBalloon(L"Clipboard: " + kind, text);
    LOG_DETAILED_MESSAGE(Debug, L"Clipboard change reported in the tray", kind);
}

void TrayIcon::OnHotkey()
{
    // Hide only what the user is looking at; windows behind others come to the front.
    if (MainWindow::AnyWindowShown() && MainWindow::IsOwnWindow(GetForegroundWindow()))
    {
        MainWindow::HideAll();
        LOG_MESSAGE(Debug, L"Windows hidden by the global hotkey");
    }
    else
    {
        // WM_HOTKEY allows this process to take the foreground.
        MainWindow::ShowAll();
        LOG_MESSAGE(Debug, L"Windows shown by the global hotkey");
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
    AppendMenuW(menu, MF_STRING, kCommandNewGuid, L"Copy new &GUID");
    if (Updater::IsUpdateAvailable())
    {
        const std::wstring update = L"&Update to " + Updater::Available().version + L"...";
        AppendMenuW(menu, MF_STRING, kCommandUpdate, update.c_str());
    }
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
    case kCommandNewGuid:
        // Formatted as set in Edit > New GUID.
        MainWindow::CopyNewGuid(s_hwnd);
        break;
    case kCommandUpdate:
        Updater::ShowDialog(nullptr);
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
        case NIN_BALLOONUSERCLICK:
            s_balloonShown = false;
            if (s_updateBalloon)
            {
                s_updateBalloon = false;
                LOG_MESSAGE(Debug, L"Update dialog opened from the balloon");
                Updater::ShowDialog(nullptr);
                break;
            }
            MainWindow::ShowAll();
            LOG_MESSAGE(Debug, L"Windows shown from the balloon");
            break;
        case NIN_BALLOONTIMEOUT:
        case NIN_BALLOONHIDE:
            s_balloonShown = false;
            s_updateBalloon = false;
            break;
        case WM_CONTEXTMENU:
            ShowMenu({ static_cast<short>(LOWORD(wParam)), static_cast<short>(HIWORD(wParam)) });
            break;
        default:
            break;
        }
        return 0;
    }

    if (message == WM_CLIPBOARDUPDATE)
    {
        // Restarted by every update; the balloon comes once the burst is over.
        SetTimer(hwnd, kClipboardTimer, kClipboardDelayMs, nullptr);
        return 0;
    }

    if (message == WM_TIMER && wParam == kClipboardTimer)
    {
        KillTimer(hwnd, kClipboardTimer);
        OnClipboardChanged();
        return 0;
    }

    if (message == WM_HOTKEY && wParam == GlobalHotkey::kId)
    {
        OnHotkey();
        return 0;
    }

    if (message == SingleInstance::ActivateMessage() && message != 0)
    {
        LOG_MESSAGE(Info, L"Activated by another start of ClipWatch");
        MainWindow::ShowAll();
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
