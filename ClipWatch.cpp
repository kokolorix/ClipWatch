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
 */

#include "pch.h"
#include "framework.h"
#include "ClipWatch.h"
#include "Clipboard.h"
#include "ContentWindow.h"
#include "Log.h"
#include "MainWindow.h"
#include "WindowState.h"
#include "Version.h"
#include <commctrl.h>
#include <objbase.h>
#include <string>

HINSTANCE hInst;  ///< Current instance handle.

// Forward declarations of functions included in this code module:
HWND CreateControlTooltip(HWND hDlg, int controlId, LPCWSTR text);

/**
 * @brief Application entry point.
 *
 * Registers the window classes, opens the first window with the geometry
 * persisted by the previous run, and runs the message loop until the last
 * window is closed.
 *
 * @param hInstance     Handle to the current instance of the application.
 * @param hPrevInstance Always @c nullptr for Win32 applications (unused).
 * @param lpCmdLine     Command line arguments as a wide string (unused).
 * @param nCmdShow      Controls how the window is to be shown.
 * @return The exit code taken from the @c WM_QUIT message's @c wParam.
 */
int APIENTRY wWinMain(_In_ HINSTANCE hInstance,
                     _In_opt_ HINSTANCE hPrevInstance,
                     _In_ LPWSTR    lpCmdLine,
                     _In_ int       nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

    hInst = hInstance;

    // Toolbar and the tooltip window class used by the about dialog.
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC  = ICC_BAR_CLASSES;
    InitCommonControlsEx(&controls);

    // WIC decodes the clipboard's PNG format on this thread.
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    Log::NameCurrentThread(L"MainThread");
    Log::Start();
    LOG_DETAILED_MESSAGE(Info, L"ClipWatch started", VER_WIDEN(VER_FILEVERSION_STR));

    auto shutDown = [&]
    {
        Log::Stop();
        if (SUCCEEDED(comResult))
        {
            CoUninitialize();
        }
    };

    if (!ContentWindow::Register(hInstance) || !MainWindow::Register(hInstance))
    {
        LOG_DETAILED_MESSAGE(Error, L"Window classes could not be registered",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        shutDown();
        return FALSE;
    }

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

    MainWindow::SetViewSettings(LoadViewSettings());

    if (MainWindow::Create(haveState ? &state : nullptr, nCmdShow) == nullptr)
    {
        LOG_MESSAGE(Error, L"Initialization failed");
        shutDown();
        return FALSE;
    }

    HACCEL hAccelTable = LoadAccelerators(hInstance, MAKEINTRESOURCE(IDC_CLIPWATCH));

    MSG msg;

    // Main message loop. Accelerators go to the top level window, so that
    // they also work while a child such as the toolbar has the focus.
    while (GetMessage(&msg, nullptr, 0, 0))
    {
        HWND root = msg.hwnd != nullptr ? GetAncestor(msg.hwnd, GA_ROOT) : nullptr;
        if (root == nullptr || !TranslateAccelerator(root, hAccelTable, &msg))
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

#if VER_DIRTY
        SetDlgItemTextW(hDlg, IDC_ABOUT_DIRTY,
                        L"Uncommitted changes - binary differs from "
                        VER_WIDEN(VER_COMMIT_SHORT) L".");
#endif

        // Focus the OK button; the dialog manager would otherwise focus the
        // copy button.
        SetFocus(GetDlgItem(hDlg, IDOK));
        return (INT_PTR)FALSE;

    case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == IDC_ABOUT_DIRTY)
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, kDirtyTextColor);
            SetBkColor(hdc, GetSysColor(COLOR_3DFACE));
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_3DFACE));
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
