/**
 * @file ClipWatch.cpp
 * @brief Defines the entry point for the ClipWatch application.
 *
 * ClipWatch is a small Windows desktop utility that monitors the system
 * clipboard and displays its current content in the main window: text,
 * images and copied files. Text and image files show their content, other
 * files a description of their format.
 */

#include "pch.h"
#include "framework.h"
#include "ClipWatch.h"
#include "ClipboardImage.h"
#include "ContentView.h"
#include "FileInspector.h"
#include "Log.h"
#include "WindowState.h"
#include "Version.h"
#include <commctrl.h>
#include <objbase.h>
#include <algorithm>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#pragma comment(lib, "Comctl32.lib")

#define MAX_LOADSTRING 100

/// Distance between the client edge and the text, in pixels.
constexpr int kTextMargin = 10;

/// Timer that retries reading a clipboard another application keeps open.
constexpr UINT_PTR kClipboardRetryTimer = 1;

/// Delay between two attempts to open the clipboard, in milliseconds.
constexpr UINT kClipboardRetryDelay = 50;

/// Attempts before giving up on one clipboard change (2 seconds in total).
constexpr int kClipboardRetryLimit = 40;

/// Posted by the file inspection thread; @c lParam owns an InspectionResult.
constexpr UINT WM_APP_FILES_INSPECTED = WM_APP + 1;

/**
 * @brief Outcome of a file inspection, handed from the worker to the window.
 */
struct InspectionResult
{
    unsigned                  generation = 0;  ///< Clipboard change it belongs to.
    std::vector<ContentBlock> blocks;          ///< Description of the files.
};

// Global Variables:
HINSTANCE hInst;                                ///< Current instance handle.
WCHAR szTitle[MAX_LOADSTRING];                  ///< The title bar text.
WCHAR szWindowClass[MAX_LOADSTRING];            ///< The main window class name.
std::wstring g_clipboardText;                   ///< Current clipboard text content.
ContentView g_view;                             ///< Lays out and paints the content.
std::size_t g_fileBlocksStart = 0;              ///< Index of the first file block in g_view.
std::stop_source g_inspectionStop;              ///< Cancels the running file inspection.
unsigned g_inspectionGeneration = 0;            ///< Identifies the latest file inspection.
int g_scrollPosition = 0;                       ///< Topmost visible pixel of the content.
int g_contentHeight = 0;                        ///< Height of all content in pixels.
int g_lineHeight = 16;                          ///< Height of one line, for line scrolling.
int g_clipboardRetries = 0;                     ///< Failed attempts to open the clipboard.

// Forward declarations of functions included in this code module:
ATOM                MyRegisterClass(HINSTANCE hInstance);
BOOL                InitInstance(HINSTANCE, int);
LRESULT CALLBACK    WndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK    About(HWND, UINT, WPARAM, LPARAM);
std::wstring        GetClipboardTextContent();
bool                SetClipboardTextContent(HWND hWnd, std::wstring_view text);
bool                ReadClipboardContent(HWND hWnd);
void                RefreshFromClipboard(HWND hWnd, bool resetScroll);
std::wstring        ListClipboardFormats();
std::wstring        DescribeClipboardBlocker();
void                StartFileInspection(HWND hWnd, ClipboardFiles files);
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

    // WIC decodes the clipboard's PNG format on this thread.
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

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
        if (SUCCEEDED(comResult))
        {
            CoUninitialize();
        }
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

    if (SUCCEEDED(comResult))
    {
        CoUninitialize();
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
   g_view.UpdateFonts();
   if (!ReadClipboardContent(hWnd))
   {
      SetTimer(hWnd, kClipboardRetryTimer, kClipboardRetryDelay, nullptr);
   }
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
 * @brief Recomputes the content height and updates the scroll bar.
 *
 * Lets the view measure all blocks at the current window width, then hands
 * range, page size and position to the scroll bar. The position is clamped,
 * so shrinking content cannot leave the view scrolled past its end.
 *
 * @param hWnd Handle to the main window.
 */
void UpdateScrollInfo(HWND hWnd)
{
    RECT area = GetTextArea(hWnd);

    if (HDC hdc = GetDC(hWnd))
    {
        g_view.Layout(hdc, area.right - area.left);
        ReleaseDC(hWnd, hdc);
    }

    g_lineHeight = g_view.LineHeight();
    g_contentHeight = g_view.Height();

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
 * @brief Retrieves the text content of the clipboard, which must be open.
 *
 * @return The @c CF_UNICODETEXT data, or an empty string if unavailable.
 */
std::wstring GetClipboardTextContent()
{
    std::wstring text;

    if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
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

    return text;
}

/**
 * @brief Names of all formats on the clipboard, which must be open.
 *
 * Only for the log: when an application's content is not shown, this tells
 * what it actually put there. Does not render delayed formats.
 *
 * @return Comma separated list, e.g. "PNG (49xxx), CF_BITMAP (2)".
 */
std::wstring ListClipboardFormats()
{
    static constexpr std::pair<UINT, const wchar_t*> kStandard[] = {
        { CF_TEXT, L"CF_TEXT" }, { CF_BITMAP, L"CF_BITMAP" }, { CF_METAFILEPICT, L"CF_METAFILEPICT" },
        { CF_SYLK, L"CF_SYLK" }, { CF_DIF, L"CF_DIF" }, { CF_TIFF, L"CF_TIFF" },
        { CF_OEMTEXT, L"CF_OEMTEXT" }, { CF_DIB, L"CF_DIB" }, { CF_PALETTE, L"CF_PALETTE" },
        { CF_PENDATA, L"CF_PENDATA" }, { CF_RIFF, L"CF_RIFF" }, { CF_WAVE, L"CF_WAVE" },
        { CF_UNICODETEXT, L"CF_UNICODETEXT" }, { CF_ENHMETAFILE, L"CF_ENHMETAFILE" },
        { CF_HDROP, L"CF_HDROP" }, { CF_LOCALE, L"CF_LOCALE" }, { CF_DIBV5, L"CF_DIBV5" },
    };

    std::wstring list;
    for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format))
    {
        std::wstring name;
        for (const auto& [id, standard] : kStandard)
        {
            if (id == format)
            {
                name = standard;
            }
        }
        if (name.empty())
        {
            wchar_t buffer[128]{};
            name = GetClipboardFormatNameW(format, buffer, ARRAYSIZE(buffer)) > 0 ? buffer : L"?";
        }

        if (!list.empty())
        {
            list += L", ";
        }
        list += name + L" (" + std::to_wstring(format) + L")";
    }
    return list.empty() ? L"(empty)" : list;
}

/**
 * @brief Names the process that currently keeps the clipboard open.
 *
 * @return E.g. "ShareX.exe (PID 1234)", or a note that nobody holds it.
 */
std::wstring DescribeClipboardBlocker()
{
    HWND holder = GetOpenClipboardWindow();
    if (holder == nullptr)
    {
        return L"no window holds the clipboard";
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(holder, &processId);

    std::wstring name = L"unknown process";
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId))
    {
        wchar_t path[MAX_PATH]{};
        DWORD length = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(process, 0, path, &length))
        {
            name = path;
            if (const auto slash = name.find_last_of(L'\\'); slash != std::wstring::npos)
            {
                name.erase(0, slash + 1);
            }
        }
        CloseHandle(process);
    }
    return name + L" (PID " + std::to_wstring(processId) + L")";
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
 * @brief Rebuilds the displayed content from the clipboard.
 *
 * Text, image and file list are all read, because many applications place
 * several formats at once (an office suite puts the text and a picture of
 * copied cells); everything found is shown in that order. Transparent image
 * areas are blended with the window background.
 *
 * The clipboard is opened once for all of it, so the formats belong to the
 * same content. Opening fails while another application keeps it open; a
 * screenshot tool writing through the OLE clipboard does so right after the
 * change notification, while it renders its formats. The caller retries.
 *
 * Files are only listed as pending here; reading them may take a while (large
 * files, network shares, slow shell property handlers), so that happens on a
 * worker thread, see StartFileInspection.
 *
 * @param hWnd Handle to the main window.
 * @return @c false if the clipboard could not be opened; the displayed
 *         content is unchanged then.
 */
bool ReadClipboardContent(HWND hWnd)
{
    if (!OpenClipboard(hWnd))
    {
        LOG_DETAILED_MESSAGE(Debug, L"OpenClipboard failed",
                             L"attempt " + std::to_wstring(g_clipboardRetries + 1) + L", " +
                             DescribeClipboardBlocker());
        return false;
    }

    LOG_DETAILED_MESSAGE(Debug, L"Clipboard formats", ListClipboardFormats());

    std::vector<ContentBlock> blocks;

    g_clipboardText = GetClipboardTextContent();
    if (!g_clipboardText.empty())
    {
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Text, g_clipboardText));
    }

    std::wstring imageSource;
    if (ClipboardImage image = ClipboardImage::FromClipboard(GetSysColor(COLOR_WINDOW), &imageSource);
        !image.Empty())
    {
        LOG_DETAILED_MESSAGE(Info, L"Clipboard image",
                             std::to_wstring(image.Size().cx) + L" x " +
                             std::to_wstring(image.Size().cy) + L" pixels from " + imageSource);
        blocks.push_back(ContentBlock::MakeImage(std::move(image)));
    }

    ClipboardFiles files = GetClipboardFiles();

    CloseClipboard();

    g_fileBlocksStart = blocks.size();
    if (files.Empty())
    {
        // Results of an inspection still running would belong to old content.
        g_inspectionStop.request_stop();
        ++g_inspectionGeneration;
    }
    else
    {
        LOG_DETAILED_MESSAGE(Info, L"Clipboard files",
                             std::to_wstring(files.paths.size()) + L" item(s), first: " +
                             files.paths.front().wstring());
        blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note,
            L"Reading " + std::to_wstring(files.paths.size()) +
            (files.paths.size() == 1 ? L" file..." : L" files...")));
        StartFileInspection(hWnd, std::move(files));
    }

    g_view.Replace(0, std::move(blocks));
    return true;
}

/**
 * @brief Reads the clipboard and repaints, retrying while it is in use.
 *
 * A failed attempt arms a timer instead of blocking the window; after
 * kClipboardRetryLimit attempts this clipboard change is given up on.
 *
 * @param hWnd        Handle to the main window.
 * @param resetScroll @c true to show new content from the top.
 */
void RefreshFromClipboard(HWND hWnd, bool resetScroll)
{
    KillTimer(hWnd, kClipboardRetryTimer);

    if (!ReadClipboardContent(hWnd))
    {
        if (++g_clipboardRetries < kClipboardRetryLimit)
        {
            SetTimer(hWnd, kClipboardRetryTimer, kClipboardRetryDelay, nullptr);
        }
        else
        {
            LOG_DETAILED_MESSAGE(Warning, L"Clipboard stayed locked, change not shown",
                                 DescribeClipboardBlocker());
            g_clipboardRetries = 0;
        }
        return;
    }

    if (g_clipboardRetries > 0)
    {
        LOG_DETAILED_MESSAGE(Debug, L"Clipboard opened after retrying",
                             std::to_wstring(g_clipboardRetries) + L" failed attempt(s)");
    }
    g_clipboardRetries = 0;

    if (resetScroll)
    {
        g_scrollPosition = 0;
    }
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

/**
 * @brief Inspects files on a worker thread.
 *
 * The thread posts @c WM_APP_FILES_INSPECTED with the result. A newer
 * clipboard change cancels it through its stop token, and the generation
 * number lets the window drop a result that arrives late anyway. The thread
 * is detached: a file on a hanging network share must not block the window,
 * neither now nor on exit. Should the window be gone by then, posting fails
 * and the thread frees the result itself.
 *
 * @param hWnd  Window to notify.
 * @param files Files to inspect.
 */
void StartFileInspection(HWND hWnd, ClipboardFiles files)
{
    g_inspectionStop.request_stop();
    g_inspectionStop = std::stop_source();

    const unsigned generation = ++g_inspectionGeneration;
    const COLORREF background = GetSysColor(COLOR_WINDOW);

    std::thread([hWnd, generation, background, files = std::move(files),
                 stop = g_inspectionStop.get_token()]
    {
        Log::NameCurrentThread(L"FileInspector");

        // Apartment threaded: some shell property handlers require it.
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        {
            auto result = std::make_unique<InspectionResult>();
            result->generation = generation;
            {
                LOG_DURATION_DETAILED(Debug, L"InspectFiles",
                                      std::to_wstring(files.paths.size()) + L" item(s)");
                result->blocks = InspectFiles(files, background, stop);
            }

            if (!stop.stop_requested())
            {
                InspectionResult* raw = result.release();
                if (!PostMessageW(hWnd, WM_APP_FILES_INSPECTED, 0, reinterpret_cast<LPARAM>(raw)))
                {
                    delete raw;
                }
            }
        }
        if (SUCCEEDED(hr))
        {
            CoUninitialize();
        }
    }).detach();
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
 * - @c WM_PAINT: paints the content blocks, shifted by the scroll position.
 * - @c WM_SIZE: recomputes the content height and the scroll bar.
 * - @c WM_VSCROLL, @c WM_MOUSEWHEEL, @c WM_KEYDOWN: scroll the view.
 * - @c WM_CLIPBOARDUPDATE: refreshes the cached clipboard content and repaints.
 * - @c WM_TIMER: retries reading a clipboard that another application kept
 *   open.
 * - @c WM_APP_FILES_INSPECTED: shows the result of the file inspection.
 * - @c WM_SYSCOLORCHANGE: re-reads the content, whose transparent image areas
 *   are blended with the window colour.
 * - @c WM_SETTINGCHANGE: recreates the fonts when the system font changed.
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

            const RECT area = GetTextArea(hWnd);
            g_view.Paint(hdc, POINT{ area.left, area.top - g_scrollPosition }, ps.rcPaint);

            EndPaint(hWnd, &ps);
        }
        break;
    case WM_CLIPBOARDUPDATE:
        {
            LOG_DURATION(Debug, L"WM_CLIPBOARDUPDATE");

            // A new change starts a new series of attempts; new content
            // starts at the top.
            g_clipboardRetries = 0;
            RefreshFromClipboard(hWnd, true);
        }
        break;
    case WM_TIMER:
        if (wParam == kClipboardRetryTimer)
        {
            RefreshFromClipboard(hWnd, true);
        }
        break;
    case WM_APP_FILES_INSPECTED:
        {
            std::unique_ptr<InspectionResult> result(reinterpret_cast<InspectionResult*>(lParam));
            if (result && result->generation == g_inspectionGeneration)
            {
                // Keeps the scroll position: the user may already be reading
                // the clipboard text above the files.
                g_view.Replace(g_fileBlocksStart, std::move(result->blocks));
                UpdateScrollInfo(hWnd);
                InvalidateRect(hWnd, nullptr, TRUE);
            }
        }
        break;
    case WM_SYSCOLORCHANGE:
        g_clipboardRetries = 0;
        RefreshFromClipboard(hWnd, false);
        break;
    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETNONCLIENTMETRICS)
        {
            g_view.UpdateFonts();
            UpdateScrollInfo(hWnd);
            InvalidateRect(hWnd, nullptr, TRUE);
        }
        return DefWindowProc(hWnd, message, wParam, lParam);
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
        g_inspectionStop.request_stop();
        KillTimer(hWnd, kClipboardRetryTimer);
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
