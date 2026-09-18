/**
 * @file ClipWatch.cpp
 * @brief Defines the entry point for the ClipWatch application.
 *
 * ClipWatch is a small Windows desktop utility that monitors the system
 * clipboard and displays its current text content in the main window.
 */

#include "pch.h"
#include "framework.h"
#include "ClipWatch.h"
#include "Log.h"
#include "WindowState.h"
#include "Version.h"
#include <commctrl.h>
#include <algorithm>
#include <string>
#include <string_view>

#pragma comment(lib, "Comctl32.lib")

#define MAX_LOADSTRING 100

/// Distance between the client edge and the text, in pixels.
constexpr int kTextMargin = 10;

// Global Variables:
HINSTANCE hInst;                                ///< Current instance handle.
WCHAR szTitle[MAX_LOADSTRING];                  ///< The title bar text.
WCHAR szWindowClass[MAX_LOADSTRING];            ///< The main window class name.
std::wstring g_clipboardText;                   ///< Current clipboard text content.
int g_scrollPosition = 0;                       ///< Topmost visible pixel of the text.
int g_contentHeight = 0;                        ///< Height of the wrapped text in pixels.
int g_lineHeight = 16;                          ///< Height of one line, for line scrolling.

// Forward declarations of functions included in this code module:
ATOM                MyRegisterClass(HINSTANCE hInstance);
BOOL                InitInstance(HINSTANCE, int);
LRESULT CALLBACK    WndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK    About(HWND, UINT, WPARAM, LPARAM);
std::wstring        GetClipboardTextContent(HWND hWnd);
bool                SetClipboardTextContent(HWND hWnd, std::wstring_view text);
HWND                CreateControlTooltip(HWND hDlg, int controlId, LPCWSTR text);
RECT                GetTextArea(HWND hWnd);
void                UpdateScrollInfo(HWND hWnd);
void                ScrollTo(HWND hWnd, int position);
int                 MaximumScrollPosition(HWND hWnd);

/**
 * @brief Application entry point.
 *
 * Initializes global strings, registers the window class, creates and
 * shows the main window, and runs the main message loop.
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

    // Registers the tooltip window class used by the about dialog.
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC  = ICC_BAR_CLASSES;
    InitCommonControlsEx(&controls);

    Log::NameCurrentThread(L"MainThread");
    Log::Start();
    LOG_DETAILED_MESSAGE(Info, L"ClipWatch started", VER_WIDEN(VER_FILEVERSION_STR));

    // Initialize global strings
    LoadStringW(hInstance, IDS_APP_TITLE, szTitle, MAX_LOADSTRING);
    LoadStringW(hInstance, IDC_CLIPWATCH, szWindowClass, MAX_LOADSTRING);
    MyRegisterClass(hInstance);

    // Perform application initialization:
    if (!InitInstance (hInstance, nCmdShow))
    {
        LOG_MESSAGE(Error, L"Initialization failed");
        Log::Stop();
        return FALSE;
    }

    HACCEL hAccelTable = LoadAccelerators(hInstance, MAKEINTRESOURCE(IDC_CLIPWATCH));

    MSG msg;

    // Main message loop:
    while (GetMessage(&msg, nullptr, 0, 0))
    {
        if (!TranslateAccelerator(msg.hwnd, hAccelTable, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

    LOG_MESSAGE(Info, L"ClipWatch stopped");
    Log::Stop();

    return (int) msg.wParam;
}



/**
 * @brief Registers the main window class.
 *
 * @param hInstance Handle to the current instance of the application.
 * @return The atom that uniquely identifies the registered window class.
 */
ATOM MyRegisterClass(HINSTANCE hInstance)
{
    WNDCLASSEXW wcex;

    wcex.cbSize = sizeof(WNDCLASSEX);

    wcex.style          = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc    = WndProc;
    wcex.cbClsExtra     = 0;
    wcex.cbWndExtra     = 0;
    wcex.hInstance      = hInstance;
    wcex.hIcon          = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_CLIPWATCH));
    wcex.hCursor        = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground  = (HBRUSH)(COLOR_WINDOW+1);
    wcex.lpszMenuName   = MAKEINTRESOURCEW(IDC_CLIPWATCH);
    wcex.lpszClassName  = szWindowClass;
    wcex.hIconSm        = LoadIcon(wcex.hInstance, MAKEINTRESOURCE(IDI_CLIPWATCH));

    return RegisterClassExW(&wcex);
}

/**
 * @brief Saves the instance handle and creates the main window.
 *
 * Stores the instance handle in the global @c hInst variable, restores the
 * window position, size and state persisted by the previous run, creates and
 * displays the main program window, loads the initial clipboard content,
 * and registers the window as a clipboard format listener.
 *
 * @param hInstance Handle to the current instance of the application.
 * @param nCmdShow  Controls how the window is to be shown.
 * @return @c TRUE if the window was created successfully; otherwise @c FALSE.
 */
BOOL InitInstance(HINSTANCE hInstance, int nCmdShow)
{
   hInst = hInstance; // Store instance handle in our global variable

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

   const int x  = haveState ? state.x      : CW_USEDEFAULT;
   const int y  = haveState ? state.y      : 0;
   const int cx = haveState ? state.width  : CW_USEDEFAULT;
   const int cy = haveState ? state.height : 0;

   HWND hWnd = CreateWindowW(szWindowClass, szTitle, WS_OVERLAPPEDWINDOW | WS_VSCROLL,
      x, y, cx, cy, nullptr, nullptr, hInstance, nullptr);

   if (!hWnd)
   {
      LOG_DETAILED_MESSAGE(Error, L"CreateWindowW failed",
                           L"GetLastError: " + std::to_wstring(GetLastError()));
      return FALSE;
   }
   g_clipboardText = GetClipboardTextContent(hWnd);
   UpdateScrollInfo(hWnd);

   // A show command explicitly requested by the shell (e.g. "Run minimized"
   // in a shortcut) takes precedence over the persisted state.
   if (haveState && state.maximized && nCmdShow == SW_SHOWNORMAL)
   {
      nCmdShow = SW_SHOWMAXIMIZED;
   }

   ShowWindow(hWnd, nCmdShow);
   UpdateWindow(hWnd);

   AddClipboardFormatListener(hWnd);

   return TRUE;
}

/**
 * @brief Returns the client rectangle reduced by the text margin.
 *
 * @param hWnd Handle to the main window.
 * @return The area the clipboard text is laid out in, never inverted.
 */
RECT GetTextArea(HWND hWnd)
{
    RECT area{};
    GetClientRect(hWnd, &area);

    area.left   += kTextMargin;
    area.top    += kTextMargin;
    area.right  -= kTextMargin;
    area.bottom -= kTextMargin;

    area.right  = std::max(area.right, area.left);
    area.bottom = std::max(area.bottom, area.top);
    return area;
}

/**
 * @brief Largest scroll position that still shows content.
 *
 * @param hWnd Handle to the main window.
 * @return The position, or 0 when everything fits.
 */
int MaximumScrollPosition(HWND hWnd)
{
    RECT client{};
    GetClientRect(hWnd, &client);

    const int total = g_contentHeight + 2 * kTextMargin;
    return std::max(0, total - static_cast<int>(client.bottom - client.top));
}

/**
 * @brief Recomputes the text height and updates the scroll bar.
 *
 * Measures how tall the word wrapped text is at the current window width
 * using @c DT_CALCRECT, then hands range, page size and position to the
 * scroll bar. The position is clamped, so shrinking content cannot leave the
 * view scrolled past its end.
 *
 * @param hWnd Handle to the main window.
 */
void UpdateScrollInfo(HWND hWnd)
{
    RECT area = GetTextArea(hWnd);

    if (HDC hdc = GetDC(hWnd))
    {
        TEXTMETRICW metrics{};
        if (GetTextMetricsW(hdc, &metrics))
        {
            g_lineHeight = std::max(1L, metrics.tmHeight + metrics.tmExternalLeading);
        }

        g_contentHeight = 0;
        if (!g_clipboardText.empty())
        {
            RECT calculated = area;
            calculated.top = 0;
            calculated.bottom = 0;
            DrawTextW(hdc, g_clipboardText.c_str(), -1, &calculated,
                      DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
            g_contentHeight = calculated.bottom - calculated.top;
        }

        ReleaseDC(hWnd, hdc);
    }

    RECT client{};
    GetClientRect(hWnd, &client);

    g_scrollPosition = std::clamp(g_scrollPosition, 0, MaximumScrollPosition(hWnd));

    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin   = 0;
    info.nMax   = std::max(0, g_contentHeight + 2 * kTextMargin - 1);
    info.nPage  = static_cast<UINT>(std::max(0L, client.bottom - client.top));
    info.nPos   = g_scrollPosition;

    SetScrollInfo(hWnd, SB_VERT, &info, TRUE);
}

/**
 * @brief Scrolls the view to an absolute position.
 *
 * Moves the existing pixels with @c ScrollWindowEx and repaints only the
 * newly exposed strip, which keeps scrolling free of flicker.
 *
 * @param hWnd     Handle to the main window.
 * @param position Desired topmost pixel; clamped to the valid range.
 */
void ScrollTo(HWND hWnd, int position)
{
    position = std::clamp(position, 0, MaximumScrollPosition(hWnd));
    if (position == g_scrollPosition)
    {
        return;
    }

    const int delta = g_scrollPosition - position;
    g_scrollPosition = position;

    ScrollWindowEx(hWnd, 0, delta, nullptr, nullptr, nullptr, nullptr, SW_INVALIDATE | SW_ERASE);
    SetScrollPos(hWnd, SB_VERT, g_scrollPosition, TRUE);
    UpdateWindow(hWnd);
}

/**
 * @brief Retrieves the current text content of the clipboard, if any.
 *
 * Opens the clipboard, reads the @c CF_UNICODETEXT data if present, and
 * closes the clipboard again.
 *
 * @param hWnd Handle to the window requesting clipboard access.
 * @return The clipboard text, or an empty string if unavailable.
 */
std::wstring GetClipboardTextContent(HWND hWnd)
{
    std::wstring text;

    if (!OpenClipboard(hWnd))
    {
        return text;
    }

    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData != nullptr)
    {
        LPCWSTR pszText = static_cast<LPCWSTR>(GlobalLock(hData));
        if (pszText != nullptr)
        {
            text = pszText;
            GlobalUnlock(hData);
        }
    }

    CloseClipboard();
    return text;
}

/**
 * @brief Places Unicode text on the clipboard.
 *
 * Ownership of the allocated block passes to the clipboard on success, so it
 * must not be freed here in that case.
 *
 * @param hWnd Handle to the window requesting clipboard access.
 * @param text The text to place on the clipboard.
 * @return @c true on success; otherwise @c false.
 */
bool SetClipboardTextContent(HWND hWnd, std::wstring_view text)
{
    if (!OpenClipboard(hWnd))
    {
        return false;
    }

    bool succeeded = false;

    if (EmptyClipboard())
    {
        const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);

        if (hMem != nullptr)
        {
            if (auto* buffer = static_cast<wchar_t*>(GlobalLock(hMem)))
            {
                if (!text.empty())
                {
                    memcpy(buffer, text.data(), text.size() * sizeof(wchar_t));
                }
                buffer[text.size()] = L'\0';
                GlobalUnlock(hMem);

                // The clipboard takes ownership of hMem once this succeeds.
                succeeded = SetClipboardData(CF_UNICODETEXT, hMem) != nullptr;
            }

            if (!succeeded)
            {
                GlobalFree(hMem);
            }
        }
    }

    CloseClipboard();
    return succeeded;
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
 * @brief Processes messages for the main window.
 *
 * Handles the following messages:
 * - @c WM_COMMAND: processes the application menu (About, Exit, log commands).
 * - @c WM_PAINT: paints the current clipboard text, shifted by the scroll
 *   position.
 * - @c WM_SIZE: recomputes the wrapped text height and the scroll bar.
 * - @c WM_VSCROLL, @c WM_MOUSEWHEEL, @c WM_KEYDOWN: scroll the view.
 * - @c WM_CLIPBOARDUPDATE: refreshes the cached clipboard text and repaints.
 * - @c WM_DESTROY: persists the window geometry, unregisters the clipboard
 *   format listener and quits.
 *
 * @param hWnd    Handle to the window.
 * @param message The message code.
 * @param wParam  Additional message-specific information.
 * @param lParam  Additional message-specific information.
 * @return The result of message processing, depending on the message sent.
 */
LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_COMMAND:
        {
            int wmId = LOWORD(wParam);
            // Parse the menu selections:
            switch (wmId)
            {
            case IDM_ABOUT:
                DialogBox(hInst, MAKEINTRESOURCE(IDD_ABOUTBOX), hWnd, About);
                break;
            case IDM_LOG_FOLDER:
                LOG_MESSAGE(Debug, L"Help: open log folder");
                Log::OpenFolder(hWnd);
                break;
            case IDM_LOG_OPEN:
                LOG_DETAILED_MESSAGE(Debug, L"Help: open log", Log::FilePath().wstring());
                Log::OpenLog(hWnd);
                break;
            case IDM_LOG_HTML:
                LOG_MESSAGE(Debug, L"Help: open HTML view");
                Log::OpenHtmlView(hWnd);
                break;
            case IDM_EXIT:
                DestroyWindow(hWnd);
                break;
            default:
                return DefWindowProc(hWnd, message, wParam, lParam);
            }
        }
        break;
    case WM_SIZE:
        // The wrapped height depends on the width, so both the content height
        // and the scroll bar have to be recomputed on every resize.
        UpdateScrollInfo(hWnd);
        InvalidateRect(hWnd, nullptr, TRUE);
        break;
    case WM_VSCROLL:
        {
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask  = SIF_TRACKPOS;
            GetScrollInfo(hWnd, SB_VERT, &info);

            RECT client{};
            GetClientRect(hWnd, &client);
            const int page = std::max(g_lineHeight, static_cast<int>(client.bottom - client.top) - g_lineHeight);

            int position = g_scrollPosition;
            switch (LOWORD(wParam))
            {
            case SB_TOP:           position = 0;                       break;
            case SB_BOTTOM:        position = MaximumScrollPosition(hWnd); break;
            case SB_LINEUP:        position -= g_lineHeight;           break;
            case SB_LINEDOWN:      position += g_lineHeight;           break;
            case SB_PAGEUP:        position -= page;                   break;
            case SB_PAGEDOWN:      position += page;                   break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: position = info.nTrackPos;          break;
            default:                                                   break;
            }

            ScrollTo(hWnd, position);
        }
        break;
    case WM_MOUSEWHEEL:
        {
            // Keep the remainder of high resolution wheels, so slow turning
            // does not get swallowed.
            static int accumulated = 0;
            accumulated += GET_WHEEL_DELTA_WPARAM(wParam);

            UINT linesPerNotch = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &linesPerNotch, 0);

            RECT client{};
            GetClientRect(hWnd, &client);
            const int step = (linesPerNotch == WHEEL_PAGESCROLL)
                ? std::max(g_lineHeight, static_cast<int>(client.bottom - client.top) - g_lineHeight)
                : static_cast<int>(linesPerNotch) * g_lineHeight;

            const int notches = accumulated / WHEEL_DELTA;
            if (notches != 0)
            {
                accumulated -= notches * WHEEL_DELTA;
                ScrollTo(hWnd, g_scrollPosition - notches * step);
            }
        }
        break;
    case WM_KEYDOWN:
        {
            RECT client{};
            GetClientRect(hWnd, &client);
            const int page = std::max(g_lineHeight, static_cast<int>(client.bottom - client.top) - g_lineHeight);

            switch (wParam)
            {
            case VK_UP:    ScrollTo(hWnd, g_scrollPosition - g_lineHeight); break;
            case VK_DOWN:  ScrollTo(hWnd, g_scrollPosition + g_lineHeight); break;
            case VK_PRIOR: ScrollTo(hWnd, g_scrollPosition - page);         break;
            case VK_NEXT:  ScrollTo(hWnd, g_scrollPosition + page);         break;
            case VK_HOME:  ScrollTo(hWnd, 0);                               break;
            case VK_END:   ScrollTo(hWnd, MaximumScrollPosition(hWnd));     break;
            default:       return DefWindowProc(hWnd, message, wParam, lParam);
            }
        }
        break;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);

            RECT rect = GetTextArea(hWnd);
            rect.top -= g_scrollPosition;
            rect.bottom = rect.top + g_contentHeight;

            DrawTextW(hdc, g_clipboardText.c_str(), -1, &rect,
                      DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            EndPaint(hWnd, &ps);
        }
        break;
    case WM_CLIPBOARDUPDATE:
        {
            LOG_DURATION(Debug, L"WM_CLIPBOARDUPDATE");
            g_clipboardText = GetClipboardTextContent(hWnd);

            // New content starts at the top.
            g_scrollPosition = 0;
            UpdateScrollInfo(hWnd);
            InvalidateRect(hWnd, nullptr, TRUE);

            // Long clipboard content would bloat the log, so it is cut off.
            constexpr size_t kMaxLoggedLength = 200;
            std::wstring preview = g_clipboardText.substr(0, kMaxLoggedLength);
            if (g_clipboardText.size() > kMaxLoggedLength)
            {
                preview += L" [...]";
            }
            LOG_DETAILED_MESSAGE(Info,
                                 L"Clipboard changed, " + std::to_wstring(g_clipboardText.size()) +
                                 L" characters",
                                 preview);
        }
        break;
    case WM_DESTROY:
        {
            LOG_DURATION(Debug, L"SaveWindowState");

            // The window handle is still valid here, so the placement can be
            // queried before the window goes away.
            WindowState state;
            if (CaptureWindowState(hWnd, state))
            {
                if (!SaveWindowState(state))
                {
                    LOG_DETAILED_MESSAGE(Warning, L"Window state could not be saved",
                                         GetSettingsFilePath().wstring());
                }
            }
        }
        RemoveClipboardFormatListener(hWnd);
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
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
