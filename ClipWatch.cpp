/**
 * @file ClipWatch.cpp
 * @brief Defines the entry point for the ClipWatch application.
 *
 * ClipWatch is a small Windows desktop utility that monitors the system
 * clipboard and displays its current content: text, images and copied
 * files. Text and image files show their content, other files a description
 * of their format. Any number of windows can be open; each can stop
 * following the clipboard, and copying a selection opens a new window that
 * shows the copied part, see MainWindow.
 *
 * With "Allow only one instance" on, a second start shows the windows of
 * the running instance and ends, see SingleInstance.h. With "Start in
 * tray" on, the first window starts hidden and only the tray icon shows.
 * A global hotkey (Win+Shift+V by default, see GlobalHotkey.h) shows or
 * hides the windows from anywhere. While all windows are in the tray, a
 * balloon reports clipboard changes; a click on it shows them.
 *
 * A newer build in the update source of this machine (Updater.h) is
 * reported the same way and can replace the running one.
 */

#include "pch.h"
#include "framework.h"
#include "ClipWatch.h"
#include "Clipboard.h"
#include "CodeWindow.h"
#include "ContentWindow.h"
#include "DockPane.h"
#include "ExplorerWindow.h"
#include "FilterWindow.h"
#include "GlobalHotkey.h"
#include "Log.h"
#include "MainWindow.h"
#include "SingleInstance.h"
#include "Theme.h"
#include "TrayIcon.h"
#include "Updater.h"
#include "TranslationWindow.h"
#include "WindowState.h"
#include "Version.h"
#include "XPathEngine.h"
#include "ZipArchive.h"
#include <commctrl.h>
#include <objbase.h>
#include <string>
#include <utility>
#include <vector>

HINSTANCE hInst;  ///< Current instance handle.

// Forward declarations of functions included in this code module:
HWND CreateControlTooltip(HWND hDlg, int controlId, LPCWSTR text);
void FillShortcutList(HWND list);

namespace
{
    /**
     * @brief @c true for a key an edit control needs for itself.
     *
     * Ctrl+A, Ctrl+C and Ctrl+Insert are window commands, but in the search
     * field they select and copy its text; the same holds for the other
     * clipboard and undo keys.
     */
    bool IsEditingKey(const MSG& msg)
    {
        if (msg.message != WM_KEYDOWN || GetKeyState(VK_CONTROL) >= 0)
        {
            return false;
        }

        wchar_t className[16]{};
        GetClassNameW(msg.hwnd, className, ARRAYSIZE(className));
        if (_wcsicmp(className, WC_EDITW) != 0)
        {
            return false;
        }

        switch (msg.wParam)
        {
        case 'A': case 'C': case 'V': case 'X': case 'Y': case 'Z': case VK_INSERT:
            return true;
        default:
            return false;
        }
    }
}

/**
 * @brief Application entry point.
 *
 * Registers the window classes, opens the first window with the geometry
 * persisted by the previous run, and runs the message loop until the last
 * window is closed.
 *
 * @param hInstance     Handle to the current instance of the application.
 * @param hPrevInstance Always @c nullptr for Win32 applications (unused).
 * @param lpCmdLine     Command line arguments; only @c --updated, see Updater::HandleStartup.
 * @param nCmdShow      Controls how the window is to be shown.
 * @return The exit code taken from the @c WM_QUIT message's @c wParam.
 */
int APIENTRY wWinMain(_In_ HINSTANCE hInstance,
                     _In_opt_ HINSTANCE hPrevInstance,
                     _In_ LPWSTR    lpCmdLine,
                     _In_ int       nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);

    hInst = hInstance;

    // Toolbar, the tooltip window class used by the about dialog, the hotkey dialog's field.
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC  = ICC_BAR_CLASSES | ICC_HOTKEY_CLASS | ICC_LINK_CLASS;
    InitCommonControlsEx(&controls);

    // WIC decodes the clipboard's PNG format on this thread.
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    Log::NameCurrentThread(L"MainThread");
    Log::Start();
    LOG_DETAILED_MESSAGE(Info, L"ClipWatch started", VER_WIDEN(VER_FILEVERSION_STR));

    // Started by an update: wait for the old process, which still holds the instance mutex.
    if (!Updater::HandleStartup(lpCmdLine))
    {
        Log::Stop();
        if (SUCCEEDED(comResult))
        {
            CoUninitialize();
        }
        return 0;
    }

    // Registered in any case, so a later start with the option on finds this one.
    const bool firstInstance = SingleInstance::Register();

    // Read early: they decide whether this start goes on at all.
    const ViewSettings viewSettings = LoadViewSettings();
    if (!firstInstance && viewSettings.singleInstance)
    {
        if (SingleInstance::ActivateRunning())
        {
            LOG_MESSAGE(Info, L"ClipWatch is already running, its windows are shown instead");
            SingleInstance::Unregister();
            Log::Stop();
            if (SUCCEEDED(comResult))
            {
                CoUninitialize();
            }
            return 0;
        }
        LOG_MESSAGE(Warning, L"ClipWatch is already running but does not answer, starting anyway");
    }

    auto shutDown = [&]
    {
        Updater::Stop();
        XPathEngine::Shutdown();
        TrayIcon::Destroy();
        CodeWindow::Unregister();
        SingleInstance::Unregister();
        Log::Stop();
        if (SUCCEEDED(comResult))
        {
            CoUninitialize();
        }
    };

    // Without Scintilla the windows still work, showing text the old way.
    if (!CodeWindow::Register(hInstance))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Scintilla could not be registered",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
    }

    if (!ContentWindow::Register(hInstance) || !MainWindow::Register(hInstance) ||
        !FilterWindow::Register(hInstance) || !DockPane::Register(hInstance) || !ExplorerWindow::Register(hInstance) ||
        !TranslationWindow::Register(hInstance))
    {
        LOG_DETAILED_MESSAGE(Error, L"Window classes could not be registered",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        shutDown();
        return FALSE;
    }

    // Files the explorer unpacked from archives in earlier sessions. Not at
    // exit: what was put on the clipboard must still be there to be pasted.
    Zip::RemoveTempFiles(false);

    // Restore the geometry of the previous session. Missing or unusable
    // settings simply fall back to the system defaults.
    WindowState state;
    bool haveState = false;
    {
        LOG_DURATION_DETAILED(Debug, L"LoadWindowState", GetSettingsFilePath().wstring());
        haveState = LoadWindowState(state);
    }
    if (haveState)
    {
        ClampToVisibleArea(state);
        haveState = state.HasGeometry();
    }
    else
    {
        LOG_MESSAGE(Info, L"No usable window state, falling back to the system defaults");
    }

    // The theme first: windows and menus take their colours from it.
    Theme::Initialize(viewSettings.theme);
    MainWindow::SetViewSettings(viewSettings);
    CodeWindow::SetMiniMapWidth(viewSettings.miniMapWidth);  // shared by all code windows

    // Start in tray: hidden until the icon is clicked; overrides a shortcut's show command.
    const bool startInTray = viewSettings.startInTray;
    if (MainWindow::Create(haveState ? &state : nullptr, startInTray ? SW_HIDE : nCmdShow) == nullptr)
    {
        LOG_MESSAGE(Error, L"Initialization failed");
        shutDown();
        return FALSE;
    }

    // A click on the icon shows or hides the windows; without it they work as before.
    TrayIcon::SetNotifications(viewSettings.trayNotifications);
    if (!TrayIcon::Create(hInstance))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Tray icon window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));

        // No icon to click: a hidden window would be lost.
        if (startInTray)
        {
            MainWindow::ShowAll();
        }
    }
    else
    {
        if (startInTray)
        {
            LOG_MESSAGE(Info, L"Started in the tray");
        }

        // A conflict is no reason not to start: the menu then says "not available".
        if (const Hotkey& hotkey = viewSettings.hotkey; hotkey.enabled && hotkey.HasKey())
        {
            if (GlobalHotkey::Apply(TrayIcon::Window(), hotkey))
            {
                LOG_DETAILED_MESSAGE(Info, L"Global hotkey registered", GlobalHotkey::Format(hotkey));
            }
            else
            {
                LOG_DETAILED_MESSAGE(Warning, L"Global hotkey could not be registered",
                                     GlobalHotkey::Format(hotkey) + L", GetLastError: " +
                                         std::to_wstring(GetLastError()));
            }
        }
    }

    // Looks for a newer build in the update source of this machine, see Updater.h.
    Updater::SetAutomatic(viewSettings.checkForUpdates);
    Updater::Start(hInstance);

    HACCEL hAccelTable = LoadAccelerators(hInstance, MAKEINTRESOURCE(IDC_CLIPWATCH));

    MSG msg;

    // Main message loop. Accelerators go to the top level window, so that
    // they also work while a child such as the toolbar has the focus; but
    // an edit field (the search text) keeps its own editing keys.
    while (GetMessage(&msg, nullptr, 0, 0))
    {
        HWND root = msg.hwnd != nullptr ? GetAncestor(msg.hwnd, GA_ROOT) : nullptr;
        if (root == nullptr || IsEditingKey(msg) || !TranslateAccelerator(root, hAccelTable, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

    LOG_MESSAGE(Info, L"ClipWatch stopped");
    shutDown();

    return (int) msg.wParam;
}

/**
 * @brief Attaches a tooltip to a single dialog control.
 *
 * The tool is registered with @c TTF_SUBCLASS, so the tooltip subclasses the
 * control and no message relaying is needed in the dialog procedure. The
 * control needs @c SS_NOTIFY (statics) or must otherwise receive mouse
 * messages for this to work.
 *
 * @param hDlg      Handle to the dialog owning the control.
 * @param controlId Identifier of the control.
 * @param text      Tooltip text; the tooltip keeps the pointer, so it must
 *                  stay valid for the lifetime of the dialog.
 * @return The tooltip window, or @c nullptr on failure.
 */
HWND CreateControlTooltip(HWND hDlg, int controlId, LPCWSTR text)
{
    HWND hControl = GetDlgItem(hDlg, controlId);
    if (hControl == nullptr)
    {
        return nullptr;
    }

    HWND hTooltip = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr,
                                    WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                    hDlg, nullptr, hInst, nullptr);
    if (hTooltip == nullptr)
    {
        return nullptr;
    }

    TTTOOLINFOW info{};
#ifdef TTTOOLINFOW_V2_SIZE
    // The V2 size is understood by both the v5 and the v6 common controls.
    info.cbSize = TTTOOLINFOW_V2_SIZE;
#else
    info.cbSize = sizeof(info);
#endif
    info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    info.hwnd   = hDlg;
    info.uId    = reinterpret_cast<UINT_PTR>(hControl);
    info.lpszText = const_cast<LPWSTR>(text);

    if (SendMessageW(hTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info)) == FALSE)
    {
        DestroyWindow(hTooltip);
        return nullptr;
    }

    return hTooltip;
}

/**
 * @brief Message handler for the About dialog box.
 *
 * Shows the version and, the way GitKraken does it, the abbreviated commit
 * the binary was built from. Hovering the hash reveals the full one, and
 * both the @c Copy button and a click on the hash itself put the full hash
 * on the clipboard; the button confirms this for a moment. A build made
 * from a working tree with uncommitted changes is called out in red,
 * because its commit hash does not describe the binary exactly.
 *
 * @param hDlg    Handle to the dialog box.
 * @param message The message code.
 * @param wParam  Additional message-specific information.
 * @param lParam  Additional message-specific information.
 * @return @c TRUE if the message was handled; otherwise @c FALSE.
 */
INT_PTR CALLBACK About(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    /// Colour of the warning about uncommitted changes.
    static constexpr COLORREF kDirtyTextColor = RGB(176, 0, 0);

    /// Timer that restores the copy button's caption.
    static constexpr UINT_PTR kCopyFeedbackTimer = 1;

    /// How long the copy confirmation stays on the button, in milliseconds.
    static constexpr UINT kCopyFeedbackDelay = 1200;

    /// Default caption of the copy button.
    static constexpr LPCWSTR kCopyCaption = L"&Copy";

    switch (message)
    {
    case WM_INITDIALOG:
        SetDlgItemTextW(hDlg, IDC_ABOUT_VERSION,
                        L"ClipWatch  " VER_WIDEN(VER_VERSION_STR));
        SetDlgItemTextW(hDlg, IDC_ABOUT_COMMIT, VER_WIDEN(VER_COMMIT_SHORT));

        // The full hash would dominate the dialog, so it lives in a tooltip
        // and on the clipboard.
        CreateControlTooltip(hDlg, IDC_ABOUT_COMMIT, VER_WIDEN(VER_COMMIT_FULL));

        // When this build was linked, from the PE header, as the update check compares it.
        SetDlgItemTextW(hDlg, IDC_ABOUT_BUILT,
                        (L"Built " + Updater::FormatLinkTime(Updater::Running().linkTime)).c_str());

#if VER_DIRTY
        SetDlgItemTextW(hDlg, IDC_ABOUT_DIRTY,
                        L"Uncommitted changes - binary differs from "
                        VER_WIDEN(VER_COMMIT_SHORT) L".");
#endif

        if (Updater::IsUpdateAvailable())
        {
            SetDlgItemTextW(hDlg, IDC_ABOUT_UPDATES,
                            (L"&Update to " + Updater::Available().version + L"...").c_str());
        }

        FillShortcutList(GetDlgItem(hDlg, IDC_ABOUT_SHORTCUTS));
        Theme::ApplyToDialog(hDlg);

        // Focus the OK button; the dialog manager would otherwise focus the
        // copy button.
        SetFocus(GetDlgItem(hDlg, IDOK));
        return (INT_PTR)FALSE;

    case WM_NOTIFY:
        // Readable group headings in the shortcut list in dark mode.
        if (LRESULT result = 0; Theme::HandleListViewCustomDraw(lParam, result))
        {
            SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, result);
            return (INT_PTR)TRUE;
        }
        break;

    case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == IDC_ABOUT_DIRTY)
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            const Palette& colours = Theme::Colors();
            SetTextColor(hdc, Theme::IsDark() ? colours.error : kDirtyTextColor);
            SetBkColor(hdc, colours.face);
            return reinterpret_cast<INT_PTR>(Theme::Brush(colours.face));
        }
        [[fallthrough]];
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        if (LRESULT brush = 0; Theme::HandleCtlColor(message, wParam, brush))
        {
            return static_cast<INT_PTR>(brush);
        }
        break;

    case WM_TIMER:
        if (wParam == kCopyFeedbackTimer)
        {
            KillTimer(hDlg, kCopyFeedbackTimer);
            SetDlgItemTextW(hDlg, IDC_ABOUT_COPY, kCopyCaption);
            return (INT_PTR)TRUE;
        }
        break;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_ABOUT_COMMIT:
            // SS_NOTIFY: clicking the hash copies it, too.
            if (HIWORD(wParam) != STN_CLICKED)
            {
                break;
            }
            [[fallthrough]];

        case IDC_ABOUT_COPY:
            if (SetClipboardTextContent(hDlg, VER_WIDEN(VER_COMMIT_FULL)))
            {
                SetDlgItemTextW(hDlg, IDC_ABOUT_COPY, L"Copied");
                SetTimer(hDlg, kCopyFeedbackTimer, kCopyFeedbackDelay, nullptr);
            }
            return (INT_PTR)TRUE;

        case IDC_ABOUT_UPDATES:
            // The caller opens the update dialog once this one is closed:
            // an update and restart closes all windows.
        case IDOK:
        case IDCANCEL:
            EndDialog(hDlg, LOWORD(wParam));
            return (INT_PTR)TRUE;

        default:
            break;
        }
        break;

    default:
        break;
    }

    return (INT_PTR)FALSE;
}

namespace
{
    /// @brief Name of a key as the menus write it (Ctrl, Alt, Shift), e.g. "Alt+Shift+0" or "F3".
    std::wstring ShortcutText(const ACCEL& accel)
    {
        std::wstring text;
        if (accel.fVirt & FCONTROL)
        {
            text += L"Ctrl+";
        }
        if (accel.fVirt & FALT)
        {
            text += L"Alt+";
        }
        if (accel.fVirt & FSHIFT)
        {
            text += L"Shift+";
        }

        const WORD key = accel.key;
        if (!(accel.fVirt & FVIRTKEY))
        {
            text += static_cast<wchar_t>(key);  // an ASCII accelerator such as "?"
        }
        else if ((key >= L'A' && key <= L'Z') || (key >= L'0' && key <= L'9'))
        {
            text += static_cast<wchar_t>(key);
        }
        else if (key >= VK_F1 && key <= VK_F24)
        {
            text += L"F" + std::to_wstring(key - VK_F1 + 1);
        }
        else
        {
            switch (key)
            {
            case VK_INSERT: text += L"Ins"; break;
            case VK_DELETE: text += L"Del"; break;
            case VK_RETURN: text += L"Enter"; break;
            case VK_ESCAPE: text += L"Esc"; break;
            case VK_TAB:    text += L"Tab"; break;
            case VK_SPACE:  text += L"Space"; break;
            case VK_LEFT:   text += L"Left"; break;
            case VK_RIGHT:  text += L"Right"; break;
            case VK_OEM_PLUS:  text += L"+"; break;
            case VK_OEM_MINUS: text += L"-"; break;
            case VK_OEM_COMMA: text += L","; break;
            case VK_ADD:       text += L"Num +"; break;
            case VK_SUBTRACT:  text += L"Num -"; break;
            case VK_NUMPAD0:   text += L"Num 0"; break;
            default:        text += L"#" + std::to_wstring(key); break;
            }
        }
        return text;
    }

    /// @brief Menu text without the mnemonic, the shortcut and a trailing "...".
    std::wstring CommandText(std::wstring text)
    {
        if (const std::size_t tab = text.find(L'\t'); tab != std::wstring::npos)
        {
            text.erase(tab);
        }
        std::erase(text, L'&');
        while (!text.empty() && (text.back() == L'.' || text.back() == L' '))
        {
            text.pop_back();
        }
        return text;
    }

    /// @brief Commands of a menu and its submenus, in menu order.
    void CollectMenuCommands(HMENU menu, std::vector<std::pair<UINT, std::wstring>>& commands)
    {
        const int count = GetMenuItemCount(menu);
        for (int i = 0; i < count; ++i)
        {
            if (HMENU sub = GetSubMenu(menu, i))
            {
                CollectMenuCommands(sub, commands);
                continue;
            }
            wchar_t text[128]{};
            if (GetMenuStringW(menu, static_cast<UINT>(i), text, ARRAYSIZE(text), MF_BYPOSITION) > 0)
            {
                commands.emplace_back(GetMenuItemID(menu, i), CommandText(text));
            }
        }
    }

    /// @brief Adds a group to a list view; ignored without group support.
    void AddGroup(HWND list, int id, const wchar_t* header)
    {
        LVGROUP group{};
        group.cbSize = sizeof(group);
        group.mask = LVGF_HEADER | LVGF_GROUPID;
        group.pszHeader = const_cast<LPWSTR>(header);
        group.iGroupId = id;
        ListView_InsertGroup(list, -1, &group);
    }

    /// @brief Appends a row "keys | command" to a group.
    void AddRow(HWND list, int group, const std::wstring& keys, const std::wstring& command)
    {
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_GROUPID;
        item.iItem = ListView_GetItemCount(list);
        item.iGroupId = group;
        item.pszText = const_cast<LPWSTR>(keys.c_str());
        const int row = ListView_InsertItem(list, &item);
        ListView_SetItemText(list, row, 1, const_cast<LPWSTR>(command.c_str()));
    }
}

/**
 * @brief Fills the About dialog's list with all keyboard shortcuts.
 *
 * The window commands come from the accelerator table, named after their
 * menu items and in menu order, so the list cannot fall behind the menus.
 * Keys that are not accelerators (search bar, selection, scrolling) are
 * listed explicitly below them.
 *
 * @param list Report-style list view with two columns to be created here.
 */
void FillShortcutList(HWND list)
{
    if (list == nullptr)
    {
        return;
    }

    // The list styles are set here, so the resource script needs no commctrl.h.
    SetWindowLongPtrW(list, GWL_STYLE, GetWindowLongPtrW(list, GWL_STYLE) | LVS_REPORT | LVS_SINGLESEL |
                                           LVS_NOSORTHEADER | LVS_SHOWSELALWAYS);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW column{};
    column.mask = LVCF_TEXT | LVCF_WIDTH;
    column.pszText = const_cast<LPWSTR>(L"Keys");
    column.cx = 100;
    ListView_InsertColumn(list, 0, &column);
    column.pszText = const_cast<LPWSTR>(L"Command");
    ListView_InsertColumn(list, 1, &column);
    ListView_EnableGroupView(list, TRUE);

    enum Group { kWindow = 1, kSearch, kText, kContent };
    AddGroup(list, kWindow, L"Window and menus");
    AddGroup(list, kSearch, L"Search bar");
    AddGroup(list, kText, L"Text view");
    AddGroup(list, kContent, L"Other content");

    // Accelerators, grouped by command: Ctrl+C and Ctrl+Ins are one row.
    std::vector<ACCEL> accelerators;
    if (HACCEL table = LoadAcceleratorsW(hInst, MAKEINTRESOURCEW(IDC_CLIPWATCH)))
    {
        accelerators.resize(static_cast<std::size_t>(CopyAcceleratorTableW(table, nullptr, 0)));
        CopyAcceleratorTableW(table, accelerators.data(), static_cast<int>(accelerators.size()));
        DestroyAcceleratorTable(table);
    }

    std::vector<std::pair<UINT, std::wstring>> commands;
    if (HMENU menu = LoadMenuW(hInst, MAKEINTRESOURCEW(IDC_CLIPWATCH)))
    {
        CollectMenuCommands(menu, commands);
        DestroyMenu(menu);
    }

    for (const auto& [id, name] : commands)
    {
        std::wstring keys;
        for (const ACCEL& accel : accelerators)
        {
            if (accel.cmd == id)
            {
                keys += (keys.empty() ? L"" : L", ") + ShortcutText(accel);
            }
        }
        if (!keys.empty())
        {
            AddRow(list, kWindow, keys, name);
        }
    }

    static const std::pair<int, std::pair<const wchar_t*, const wchar_t*>> kOtherKeys[] = {
        { kSearch, { L"Enter, F3", L"Next match" } },
        { kSearch, { L"Shift+Enter, Shift+F3", L"Previous match" } },
        { kSearch, { L"Alt+C", L"Match case" } },
        { kSearch, { L"Alt+W", L"Whole word" } },
        { kSearch, { L"Alt+R", L"Regular expression" } },
        { kSearch, { L"Alt+L", L"Show only the lines with matches" } },
        { kSearch, { L"Double-click", L"Filtered: whole text and back" } },
        { kSearch, { L"Esc", L"Close the search bar" } },
        { kText, { L"Alt+Drag", L"Rectangular selection" } },
        { kText, { L"Ctrl+Click", L"Add a selection" } },
        { kText, { L"Ctrl+Wheel", L"Zoom" } },
        { kText, { L"Shift+F10", L"Context menu" } },
        { kContent, { L"Shift+Click", L"Extend the selection" } },
        { kContent, { L"Double-click", L"Select a word" } },
        { kContent, { L"Esc", L"Clear the selection" } },
        { kContent, { L"Shift+Wheel, Left, Right", L"Scroll sideways (Wrap off)" } },
    };
    for (const auto& [group, row] : kOtherKeys)
    {
        AddRow(list, group, row.first, row.second);
    }

    ListView_SetColumnWidth(list, 0, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(list, 1, LVSCW_AUTOSIZE_USEHEADER);
}
