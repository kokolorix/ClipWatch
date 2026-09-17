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
#include "WindowState.h"
#include <string>

#define MAX_LOADSTRING 100

// Global Variables:
HINSTANCE hInst;                                ///< Current instance handle.
WCHAR szTitle[MAX_LOADSTRING];                  ///< The title bar text.
WCHAR szWindowClass[MAX_LOADSTRING];            ///< The main window class name.
std::wstring g_clipboardText;                   ///< Current clipboard text content.

// Forward declarations of functions included in this code module:
ATOM                MyRegisterClass(HINSTANCE hInstance);
BOOL                InitInstance(HINSTANCE, int);
LRESULT CALLBACK    WndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK    About(HWND, UINT, WPARAM, LPARAM);
std::wstring        GetClipboardTextContent(HWND hWnd);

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

    // TODO: Place code here.

    // Initialize global strings
    LoadStringW(hInstance, IDS_APP_TITLE, szTitle, MAX_LOADSTRING);
    LoadStringW(hInstance, IDC_CLIPWATCH, szWindowClass, MAX_LOADSTRING);
    MyRegisterClass(hInstance);

    // Perform application initialization:
    if (!InitInstance (hInstance, nCmdShow))
    {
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
   bool haveState = LoadWindowState(state);
   if (haveState)
   {
      ClampToVisibleArea(state);
      haveState = state.HasGeometry();
   }

   const int x  = haveState ? state.x      : CW_USEDEFAULT;
   const int y  = haveState ? state.y      : 0;
   const int cx = haveState ? state.width  : CW_USEDEFAULT;
   const int cy = haveState ? state.height : 0;

   HWND hWnd = CreateWindowW(szWindowClass, szTitle, WS_OVERLAPPEDWINDOW,
      x, y, cx, cy, nullptr, nullptr, hInstance, nullptr);

   if (!hWnd)
   {
      return FALSE;
   }
   g_clipboardText = GetClipboardTextContent(hWnd);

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
 * @brief Processes messages for the main window.
 *
 * Handles the following messages:
 * - @c WM_COMMAND: processes the application menu (About, Exit).
 * - @c WM_PAINT: paints the current clipboard text into the main window.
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
            case IDM_EXIT:
                DestroyWindow(hWnd);
                break;
            default:
                return DefWindowProc(hWnd, message, wParam, lParam);
            }
        }
        break;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rect;
            GetClientRect(hWnd, &rect);
            rect.left += 10;
            rect.top += 10;
            DrawTextW(hdc, g_clipboardText.c_str(), -1, &rect, DT_LEFT | DT_TOP | DT_WORDBREAK);
            EndPaint(hWnd, &ps);
        }
        break;
    case WM_CLIPBOARDUPDATE:
        g_clipboardText = GetClipboardTextContent(hWnd);
        InvalidateRect(hWnd, nullptr, TRUE);
        break;
    case WM_DESTROY:
        {
            // The window handle is still valid here, so the placement can be
            // queried before the window goes away.
            WindowState state;
            if (CaptureWindowState(hWnd, state))
            {
                SaveWindowState(state);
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
 * @param hDlg    Handle to the dialog box.
 * @param message The message code.
 * @param wParam  Additional message-specific information.
 * @param lParam  Additional message-specific information (unused).
 * @return @c TRUE if the message was handled; otherwise @c FALSE.
 */
INT_PTR CALLBACK About(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);
    switch (message)
    {
    case WM_INITDIALOG:
        return (INT_PTR)TRUE;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
        {
            EndDialog(hDlg, LOWORD(wParam));
            return (INT_PTR)TRUE;
        }
        break;
    }
    return (INT_PTR)FALSE;
}
