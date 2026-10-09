/**
 * @file MainWindow.cpp
 * @brief Implementation of MainWindow.
 */

#include "pch.h"
#include "MainWindow.h"
#include "ClipWatch.h"
#include "Clipboard.h"
#include "ContentWindow.h"
#include "Log.h"
#include "SyntaxHighlighter.h"
#include <objbase.h>
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <thread>
#include <utility>

#pragma comment(lib, "Comctl32.lib")

// Common Controls 6: themed controls and toolbar images with alpha channel.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

std::vector<MainWindow*> MainWindow::s_windows;
int MainWindow::s_nextNumber = 1;
ViewSettings MainWindow::s_settings;

namespace
{
    /// Window class name of the main window.
    constexpr wchar_t kClassName[] = L"CLIPWATCH";

    /// Timer that retries reading a clipboard another application keeps open.
    constexpr UINT_PTR kClipboardRetryTimer = 1;

    /// Delay between two attempts to open the clipboard, in milliseconds.
    constexpr UINT kClipboardRetryDelay = 50;

    /// Attempts before giving up on one clipboard change (2 seconds in total).
    constexpr int kClipboardRetryLimit = 40;

    /// Posted by the file inspection thread; @c lParam owns an InspectionResult.
    constexpr UINT WM_APP_FILES_INSPECTED = WM_APP + 1;

    /// Toolbar image indices, in the order CreateGlyphImages adds them.
    enum ToolbarImage : int
    {
        kImageMonitor = 0,
        kImageNewWindow = 1,
        kImageCopy = 2,
        kImageFormat = 3,
        kImageWrap = 4
    };

    /**
     * @brief Outcome of a file inspection, handed from the worker to the window.
     */
    struct InspectionResult
    {
        unsigned                  generation = 0;  ///< Clipboard change it belongs to.
        std::vector<ContentBlock> blocks;          ///< Description of the files.
    };

    /**
     * @brief Renders the toolbar glyphs from the system icon font.
     *
     * Segoe Fluent Icons (Windows 11) or Segoe MDL2 Assets (Windows 10)
     * provide crisp glyphs at any DPI. Each glyph is drawn white on black,
     * and the grey levels become the alpha channel of a solid colour.
     *
     * @param dpi    DPI of the window.
     * @param colour Colour of the glyphs.
     * @return The image list, or @c nullptr if neither font is installed.
     */
    HIMAGELIST CreateGlyphImages(UINT dpi, COLORREF colour)
    {
        static constexpr const wchar_t* kFaces[] = { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" };
        static constexpr wchar_t kGlyphs[] = {
            L'\xE890',  // View: monitor clipboard
            L'\xE78B',  // NewWindow
            L'\xE8C8',  // Copy
            L'\xE943',  // Code: format
            L'\xE751',  // ReturnKey: word wrap
        };

        const int size = MulDiv(16, static_cast<int>(dpi), 96);

        HDC dc = CreateCompatibleDC(nullptr);
        if (dc == nullptr)
        {
            return nullptr;
        }

        // Font mapping silently substitutes missing fonts, so check the name.
        HFONT font = nullptr;
        for (const wchar_t* face : kFaces)
        {
            LOGFONTW description{};
            description.lfHeight = -size;
            description.lfCharSet = DEFAULT_CHARSET;
            description.lfQuality = ANTIALIASED_QUALITY;
            wcscpy_s(description.lfFaceName, face);

            HFONT candidate = CreateFontIndirectW(&description);
            HGDIOBJ previous = SelectObject(dc, candidate);
            wchar_t actual[LF_FACESIZE]{};
            GetTextFaceW(dc, LF_FACESIZE, actual);
            SelectObject(dc, previous);

            if (_wcsicmp(actual, face) == 0)
            {
                font = candidate;
                break;
            }
            DeleteObject(candidate);
        }

        HIMAGELIST list = font != nullptr ? ImageList_Create(size, size, ILC_COLOR32, ARRAYSIZE(kGlyphs), 0)
                                          : nullptr;
        if (list != nullptr)
        {
            BITMAPINFO info{};
            info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth       = size;
            info.bmiHeader.biHeight      = -size;
            info.bmiHeader.biPlanes      = 1;
            info.bmiHeader.biBitCount    = 32;
            info.bmiHeader.biCompression = BI_RGB;

            const std::uint32_t red   = GetRValue(colour);
            const std::uint32_t green = GetGValue(colour);
            const std::uint32_t blue  = GetBValue(colour);

            for (const wchar_t glyph : kGlyphs)
            {
                void* bits = nullptr;
                HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                if (bitmap == nullptr)
                {
                    continue;
                }

                auto* pixels = static_cast<std::uint32_t*>(bits);
                std::fill(pixels, pixels + static_cast<std::size_t>(size) * size, 0u);

                HGDIOBJ previousBitmap = SelectObject(dc, bitmap);
                HGDIOBJ previousFont = SelectObject(dc, font);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(255, 255, 255));
                RECT area{ 0, 0, size, size };
                DrawTextW(dc, &glyph, 1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                GdiFlush();

                // Premultiplied alpha, as image lists expect.
                for (std::size_t i = 0; i < static_cast<std::size_t>(size) * size; ++i)
                {
                    const std::uint32_t p = pixels[i];
                    const std::uint32_t alpha = std::max({ (p >> 16) & 0xFF, (p >> 8) & 0xFF, p & 0xFF });
                    pixels[i] = (alpha << 24) | ((red * alpha / 255) << 16) |
                                ((green * alpha / 255) << 8) | (blue * alpha / 255);
                }

                SelectObject(dc, previousFont);
                SelectObject(dc, previousBitmap);
                ImageList_Add(list, bitmap, nullptr);
                DeleteObject(bitmap);
            }
        }

        if (font != nullptr)
        {
            DeleteObject(font);
        }
        DeleteDC(dc);
        return list;
    }

    /// @brief Tooltip of a toolbar button, with its shortcut.
    const wchar_t* ToolbarTip(int command)
    {
        switch (command)
        {
        case IDM_MONITOR:    return L"Follow clipboard changes (Ctrl+M)";
        case IDM_NEW_WINDOW: return L"Open another window (Ctrl+N)";
        case IDM_COPY:       return L"Copy the selection and show it in a new window (Ctrl+C)";
        case IDM_FORMAT:     return L"Indent JSON and XML, show CSV as a table (Ctrl+Shift+F)";
        case IDM_WORD_WRAP:  return L"Wrap long lines at the window width (Alt+Z)";
        default:             return L"";
        }
    }
}

bool MainWindow::Register(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.style         = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.hIcon         = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH));
    windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.lpszMenuName  = MAKEINTRESOURCEW(IDC_CLIPWATCH);
    windowClass.lpszClassName = kClassName;
    windowClass.hIconSm       = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH));
    return RegisterClassExW(&windowClass) != 0;
}

HWND MainWindow::Create(const WindowState* state, int showCommand)
{
    const bool haveGeometry = state != nullptr && state->HasGeometry();

    HWND hwnd = CreateWindowExW(0, kClassName, L"ClipWatch", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                haveGeometry ? state->x : CW_USEDEFAULT, haveGeometry ? state->y : 0,
                                haveGeometry ? state->width : CW_USEDEFAULT, haveGeometry ? state->height : 0,
                                nullptr, nullptr, hInst, nullptr);
    if (hwnd == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"CreateWindowExW failed",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return nullptr;
    }

    // A show command explicitly requested by the shell (e.g. "Run minimized"
    // in a shortcut) takes precedence over the persisted state.
    if (haveGeometry && state->maximized && showCommand == SW_SHOWNORMAL)
    {
        showCommand = SW_SHOWMAXIMIZED;
    }

    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);
    return hwnd;
}

HWND MainWindow::CreateNear(HWND source)
{
    WindowState state;
    if (source == nullptr || !CaptureWindowState(source, state) || !state.HasGeometry())
    {
        return Create(nullptr, SW_SHOWNORMAL);
    }

    // Offset by a title bar, so the source's title stays visible.
    const int offset = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYSIZEFRAME) +
                       GetSystemMetrics(SM_CXPADDEDBORDER);
    state.x += offset;
    state.y += offset;
    state.maximized = false;
    ClampToVisibleArea(state);

    return Create(&state, SW_SHOWNORMAL);
}

void MainWindow::CloseAll()
{
    // Destroying changes the list; the last window saves the geometry.
    const std::vector<MainWindow*> windows = s_windows;
    for (MainWindow* window : windows)
    {
        DestroyWindow(window->m_hwnd);
    }
}

LRESULT CALLBACK MainWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        auto* window = new MainWindow(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    }

    auto* window = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (window == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete window;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    return window->HandleMessage(message, wParam, lParam);
}

bool MainWindow::OnCreate()
{
    m_number = s_nextNumber++;
    s_windows.push_back(this);
    m_formatting = s_settings.formatting;
    m_wordWrap = s_settings.wordWrap;

    CreateToolbar();

    m_contentWindow = ContentWindow::Create(m_hwnd, IDC_CONTENT, hInst);
    m_content = ContentWindow::From(m_contentWindow);
    if (m_content == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Content window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return false;
    }
    m_content->SetFormatting(m_formatting);
    m_content->SetWordWrap(m_wordWrap);

    LayoutChildren();
    UpdateTitle();
    SyncCommandState();

    if (!ReadClipboardContent(true))
    {
        SetTimer(m_hwnd, kClipboardRetryTimer, kClipboardRetryDelay, nullptr);
    }

    AddClipboardFormatListener(m_hwnd);
    LOG_DETAILED_MESSAGE(Info, L"Window opened", L"#" + std::to_wstring(m_number));
    return true;
}

void MainWindow::OnDestroy()
{
    m_inspectionStop.request_stop();
    KillTimer(m_hwnd, kClipboardRetryTimer);
    RemoveClipboardFormatListener(m_hwnd);

    // The last window decides where the next session starts.
    if (s_windows.size() == 1)
    {
        LOG_DURATION(Debug, L"SaveWindowState");

        WindowState state;
        if (CaptureWindowState(m_hwnd, state) && !SaveWindowState(state))
        {
            LOG_DETAILED_MESSAGE(Warning, L"Window state could not be saved",
                                 GetSettingsFilePath().wstring());
        }
    }

    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_SETIMAGELIST, 0, 0);
        SendMessageW(m_toolbar, TB_SETDISABLEDIMAGELIST, 0, 0);
    }
    if (m_images != nullptr)
    {
        ImageList_Destroy(m_images);
        m_images = nullptr;
    }
    if (m_disabledImages != nullptr)
    {
        ImageList_Destroy(m_disabledImages);
        m_disabledImages = nullptr;
    }

    std::erase(s_windows, this);
    LOG_DETAILED_MESSAGE(Info, L"Window closed", L"#" + std::to_wstring(m_number));

    if (s_windows.empty())
    {
        PostQuitMessage(0);
    }
}

void MainWindow::CreateToolbar()
{
    m_toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr,
                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TBSTYLE_FLAT | TBSTYLE_LIST |
                                TBSTYLE_TOOLTIPS | CCS_TOP | CCS_NODIVIDER,
                                0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TOOLBAR)),
                                hInst, nullptr);
    if (m_toolbar == nullptr)
    {
        LOG_DETAILED_MESSAGE(Warning, L"Toolbar could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return;
    }

    SendMessageW(m_toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    SendMessageW(m_toolbar, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_DOUBLEBUFFER);

    const UINT dpi = GetDpiForWindow(m_hwnd);
    m_images = CreateGlyphImages(dpi, GetSysColor(COLOR_BTNTEXT));
    m_disabledImages = CreateGlyphImages(dpi, GetSysColor(COLOR_GRAYTEXT));
    if (m_images != nullptr)
    {
        SendMessageW(m_toolbar, TB_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(m_images));
        SendMessageW(m_toolbar, TB_SETDISABLEDIMAGELIST, 0, reinterpret_cast<LPARAM>(m_disabledImages));
    }
    else
    {
        // No space reserved for images that do not exist.
        SendMessageW(m_toolbar, TB_SETBITMAPSIZE, 0, MAKELPARAM(0, 0));
        LOG_MESSAGE(Info, L"No icon font found, toolbar shows text only");
    }

    auto image = [&](int index) { return m_images != nullptr ? index : I_IMAGENONE; };
    auto button = [](int bitmap, int command, BYTE state, BYTE style, const wchar_t* text)
    {
        TBBUTTON result{};
        result.iBitmap   = bitmap;
        result.idCommand = command;
        result.fsState   = state;
        result.fsStyle   = style;
        result.iString   = reinterpret_cast<INT_PTR>(text);
        return result;
    };

    const TBBUTTON buttons[] = {
        button(image(kImageMonitor), IDM_MONITOR, TBSTATE_ENABLED | TBSTATE_CHECKED,
               BTNS_CHECK | BTNS_AUTOSIZE, L"Monitor clipboard"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageNewWindow), IDM_NEW_WINDOW, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE,
               L"New window"),
        button(image(kImageCopy), IDM_COPY, 0, BTNS_BUTTON | BTNS_AUTOSIZE, L"Copy"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageFormat), IDM_FORMAT, TBSTATE_ENABLED | TBSTATE_CHECKED,
               BTNS_CHECK | BTNS_AUTOSIZE, L"Format"),
        button(image(kImageWrap), IDM_WORD_WRAP, TBSTATE_ENABLED | TBSTATE_CHECKED,
               BTNS_CHECK | BTNS_AUTOSIZE, L"Wrap"),
    };
    SendMessageW(m_toolbar, TB_ADDBUTTONSW, ARRAYSIZE(buttons), reinterpret_cast<LPARAM>(buttons));
    SendMessageW(m_toolbar, TB_AUTOSIZE, 0, 0);
}

void MainWindow::LayoutChildren()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);

    int toolbarHeight = 0;
    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_AUTOSIZE, 0, 0);
        RECT toolbar{};
        GetWindowRect(m_toolbar, &toolbar);
        toolbarHeight = toolbar.bottom - toolbar.top;
    }

    if (m_contentWindow != nullptr)
    {
        MoveWindow(m_contentWindow, 0, toolbarHeight, client.right - client.left,
                   std::max(0, static_cast<int>(client.bottom - client.top) - toolbarHeight), TRUE);
    }
}

void MainWindow::UpdateTitle()
{
    std::wstring title = L"ClipWatch";
    if (m_number > 1)
    {
        title += L" " + std::to_wstring(m_number);
    }
    if (!m_monitoring)
    {
        title += L" \u2013 paused";  // en dash; escaped, the file is not UTF-8 for MSVC
    }
    SetWindowTextW(m_hwnd, title.c_str());
}

void MainWindow::SyncCommandState()
{
    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_MONITOR, MAKELPARAM(m_monitoring ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_COPY, MAKELPARAM(m_hasSelection ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_FORMAT, MAKELPARAM(m_formatting ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_WORD_WRAP, MAKELPARAM(m_wordWrap ? TRUE : FALSE, 0));
    }

    if (HMENU menu = GetMenu(m_hwnd))
    {
        CheckMenuItem(menu, IDM_MONITOR, MF_BYCOMMAND | (m_monitoring ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_FORMAT, MF_BYCOMMAND | (m_formatting ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_WORD_WRAP, MF_BYCOMMAND | (m_wordWrap ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(menu, IDM_COPY, MF_BYCOMMAND | (m_hasSelection ? MF_ENABLED : MF_GRAYED));

        // Language: the chosen one is checked; "Automatic" names what was detected.
        const std::optional<Language> chosen = m_content != nullptr ? m_content->LanguageOverride() : std::nullopt;
        const UINT checked = chosen ? IDM_LANGUAGE_PLAIN + static_cast<UINT>(*chosen) : IDM_LANGUAGE_AUTO;
        CheckMenuRadioItem(menu, IDM_LANGUAGE_AUTO, IDM_LANGUAGE_CSV, checked, MF_BYCOMMAND);

        std::wstring automatic = L"&Automatic";
        if (m_content != nullptr && m_content->HasCode())
        {
            automatic += L" (";
            automatic += LanguageName(m_content->DetectedLanguage());
            automatic += L")";
        }
        MENUITEMINFOW item{};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_STRING;
        item.dwTypeData = automatic.data();
        SetMenuItemInfoW(menu, IDM_LANGUAGE_AUTO, FALSE, &item);
    }
}

void MainWindow::SetMonitoring(bool monitoring)
{
    if (m_monitoring != monitoring)
    {
        m_monitoring = monitoring;
        LOG_DETAILED_MESSAGE(Info, monitoring ? L"Monitoring resumed" : L"Monitoring paused",
                             L"#" + std::to_wstring(m_number));

        if (monitoring)
        {
            // Catch up with whatever happened while paused.
            m_clipboardRetries = 0;
            RefreshFromClipboard(true);
        }
        else
        {
            KillTimer(m_hwnd, kClipboardRetryTimer);
        }
    }

    UpdateTitle();
    SyncCommandState();
}

void MainWindow::RememberViewSettings()
{
    s_settings.formatting = m_formatting;
    s_settings.wordWrap = m_wordWrap;
    if (!SaveViewSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"View settings could not be saved", GetSettingsFilePath().wstring());
    }
}

void MainWindow::CopySelection()
{
    if (m_content == nullptr || !m_content->HasSelection())
    {
        return;
    }

    const std::wstring text = m_content->SelectedText();
    const ClipboardImage image = m_content->SelectedImage();
    if (text.empty() && image.Empty())
    {
        return;
    }

    // This window keeps showing what the selection was taken from; it must
    // not follow the change it is about to cause.
    SetMonitoring(false);

    if (!SetClipboardContent(m_hwnd, text, &image))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Selection could not be copied", DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }

    LOG_DETAILED_MESSAGE(Info, L"Selection copied",
                         image.Empty() ? std::to_wstring(text.size()) + L" characters"
                                       : std::to_wstring(image.Size().cx) + L" x " +
                                         std::to_wstring(image.Size().cy) + L" pixels");

    // Another window that follows the clipboard shows the copy anyway; only
    // without one a new window is opened. It reads the clipboard while it is
    // created, so it shows the copied part right away.
    if (MainWindow* viewer = FindMonitoringWindow(this))
    {
        HWND other = viewer->m_hwnd;
        if (IsIconic(other))
        {
            ShowWindow(other, SW_SHOWNOACTIVATE);
        }
        // In front, but the focus stays here, where the user is selecting.
        SetWindowPos(other, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(m_hwnd, other, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(other, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    CreateNear(m_hwnd);
}

MainWindow* MainWindow::FindMonitoringWindow(const MainWindow* except) noexcept
{
    for (MainWindow* window : s_windows)
    {
        if (window != except && window->m_monitoring)
        {
            return window;
        }
    }
    return nullptr;
}

bool MainWindow::ReadClipboardContent(bool resetScroll)
{
    if (!OpenClipboard(m_hwnd))
    {
        LOG_DETAILED_MESSAGE(Debug, L"OpenClipboard failed",
                             L"attempt " + std::to_wstring(m_clipboardRetries + 1) + L", " +
                             DescribeClipboardBlocker());
        return false;
    }

    LOG_DETAILED_MESSAGE(Debug, L"Clipboard formats", ListClipboardFormats());

    std::vector<ContentBlock> blocks;

    m_clipboardText = GetClipboardTextContent();
    if (!m_clipboardText.empty())
    {
        const Language language = DetectLanguage(m_clipboardText);
        if (language != Language::None)
        {
            LOG_DETAILED_MESSAGE(Debug, L"Clipboard text language", LanguageName(language));
        }
        blocks.push_back(ContentBlock::MakeCode(ContentBlock::Style::Text, m_clipboardText, language));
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

    m_fileBlocksStart = blocks.size();

    if (files.Empty())
    {
        // Results of an inspection still running would belong to old content.
        m_inspectionStop.request_stop();
        ++m_inspectionGeneration;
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
        StartFileInspection(std::move(files));
    }

    m_content->Replace(0, std::move(blocks), resetScroll);
    SyncCommandState();
    return true;
}

void MainWindow::RefreshFromClipboard(bool resetScroll)
{
    KillTimer(m_hwnd, kClipboardRetryTimer);

    if (!ReadClipboardContent(resetScroll))
    {
        if (++m_clipboardRetries < kClipboardRetryLimit)
        {
            SetTimer(m_hwnd, kClipboardRetryTimer, kClipboardRetryDelay, nullptr);
        }
        else
        {
            LOG_DETAILED_MESSAGE(Warning, L"Clipboard stayed locked, change not shown",
                                 DescribeClipboardBlocker());
            m_clipboardRetries = 0;
        }
        return;
    }

    if (m_clipboardRetries > 0)
    {
        LOG_DETAILED_MESSAGE(Debug, L"Clipboard opened after retrying",
                             std::to_wstring(m_clipboardRetries) + L" failed attempt(s)");
    }
    m_clipboardRetries = 0;

    // Long clipboard content would bloat the log, so it is cut off.
    constexpr std::size_t kMaxLoggedLength = 200;
    std::wstring preview = m_clipboardText.substr(0, kMaxLoggedLength);
    if (m_clipboardText.size() > kMaxLoggedLength)
    {
        preview += L" [...]";
    }
    LOG_DETAILED_MESSAGE(Info,
                         L"Clipboard changed, " + std::to_wstring(m_clipboardText.size()) + L" characters",
                         preview);
}

void MainWindow::StartFileInspection(ClipboardFiles files)
{
    m_inspectionStop.request_stop();
    m_inspectionStop = std::stop_source();

    const unsigned generation = ++m_inspectionGeneration;
    const COLORREF background = GetSysColor(COLOR_WINDOW);
    HWND hwnd = m_hwnd;

    // Detached: a file on a hanging network share must not block the window,
    // neither now nor on exit. Should the window be gone by then, posting
    // fails and the thread frees the result itself.
    std::thread([hwnd, generation, background, files = std::move(files),
                 stop = m_inspectionStop.get_token()]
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
                if (!PostMessageW(hwnd, WM_APP_FILES_INSPECTED, 0, reinterpret_cast<LPARAM>(raw)))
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

void MainWindow::OnCommand(int id)
{
    switch (id)
    {
    case IDM_MONITOR:
        SetMonitoring(!m_monitoring);
        break;
    case IDM_NEW_WINDOW:
        CreateNear(m_hwnd);
        break;
    case IDM_FORMAT:
        m_formatting = !m_formatting;
        if (m_content != nullptr)
        {
            m_content->SetFormatting(m_formatting);
        }
        LOG_MESSAGE(Debug, m_formatting ? L"Formatting on" : L"Formatting off");
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_WORD_WRAP:
        m_wordWrap = !m_wordWrap;
        if (m_content != nullptr)
        {
            m_content->SetWordWrap(m_wordWrap);
        }
        LOG_MESSAGE(Debug, m_wordWrap ? L"Word wrap on" : L"Word wrap off");
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_COPY:
        CopySelection();
        break;
    case IDM_SELECT_ALL:
        if (m_content != nullptr)
        {
            m_content->SelectAll();
        }
        break;
    case IDM_CLOSE_WINDOW:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        break;
    case IDM_ABOUT:
        DialogBoxW(hInst, MAKEINTRESOURCEW(IDD_ABOUTBOX), m_hwnd, About);
        break;
    case IDM_LOG_FOLDER:
        LOG_MESSAGE(Debug, L"Help: open log folder");
        Log::OpenFolder(m_hwnd);
        break;
    case IDM_LOG_OPEN:
        LOG_DETAILED_MESSAGE(Debug, L"Help: open log", Log::FilePath().wstring());
        Log::OpenLog(m_hwnd);
        break;
    case IDM_LOG_HTML:
        LOG_MESSAGE(Debug, L"Help: open HTML view");
        Log::OpenHtmlView(m_hwnd);
        break;
    case IDM_EXIT:
        CloseAll();
        break;
    default:
        if (id == IDM_LANGUAGE_AUTO || (id >= IDM_LANGUAGE_PLAIN && id <= IDM_LANGUAGE_CSV))
        {
            static_assert(IDM_LANGUAGE_CSV - IDM_LANGUAGE_PLAIN == static_cast<int>(Language::Csv) &&
                          IDM_LANGUAGE_CSV - IDM_LANGUAGE_PLAIN + 1 == static_cast<int>(Language::Count),
                          "The language menu must follow the Language enumeration");

            const std::optional<Language> language =
                id == IDM_LANGUAGE_AUTO ? std::nullopt
                                        : std::optional<Language>(static_cast<Language>(id - IDM_LANGUAGE_PLAIN));
            if (m_content != nullptr)
            {
                m_content->SetLanguageOverride(language);
            }
            LOG_DETAILED_MESSAGE(Debug, L"Language chosen",
                                 language ? LanguageName(*language) : L"automatic");
            SyncCommandState();
        }
        break;
    }
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        return OnCreate() ? 0 : -1;

    case WM_DESTROY:
        OnDestroy();
        return 0;

    case WM_SIZE:
        LayoutChildren();
        return 0;

    case WM_SETFOCUS:
        if (m_contentWindow != nullptr)
        {
            SetFocus(m_contentWindow);
        }
        return 0;

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        // E.g. while the toolbar has the focus.
        if (m_contentWindow != nullptr)
        {
            return SendMessageW(m_contentWindow, message, wParam, lParam);
        }
        break;

    case WM_COMMAND:
        OnCommand(LOWORD(wParam));
        return 0;

    case WM_NOTIFY:
    {
        const auto* header = reinterpret_cast<const NMHDR*>(lParam);
        if (header->hwndFrom == m_toolbar && header->code == TBN_GETINFOTIPW)
        {
            auto* tip = reinterpret_cast<NMTBGETINFOTIPW*>(lParam);
            wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), ToolbarTip(tip->iItem), _TRUNCATE);
            return 0;
        }
        break;
    }

    case WM_CONTENT_SELECTION_CHANGED:
        m_hasSelection = wParam != FALSE;
        SyncCommandState();
        return 0;

    case WM_CLIPBOARDUPDATE:
        if (m_monitoring)
        {
            LOG_DURATION(Debug, L"WM_CLIPBOARDUPDATE");

            // A new change starts a new series of attempts.
            m_clipboardRetries = 0;
            RefreshFromClipboard(true);
        }
        return 0;

    case WM_TIMER:
        if (wParam == kClipboardRetryTimer)
        {
            if (m_monitoring)
            {
                RefreshFromClipboard(true);
            }
            else
            {
                KillTimer(m_hwnd, kClipboardRetryTimer);
            }
            return 0;
        }
        break;

    case WM_APP_FILES_INSPECTED:
    {
        std::unique_ptr<InspectionResult> result(reinterpret_cast<InspectionResult*>(lParam));
        if (result && result->generation == m_inspectionGeneration && m_content != nullptr)
        {
            // Keeps the scroll position: the user may already be reading
            // the clipboard text above the files.
            m_content->Replace(m_fileBlocksStart, std::move(result->blocks), false);
            SyncCommandState();
        }
        return 0;
    }

    case WM_SYSCOLORCHANGE:
        if (m_toolbar != nullptr)
        {
            SendMessageW(m_toolbar, message, wParam, lParam);
        }
        if (m_monitoring)
        {
            // Transparent image areas are blended with the window colour.
            m_clipboardRetries = 0;
            RefreshFromClipboard(false);
        }
        return 0;

    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETNONCLIENTMETRICS && m_content != nullptr)
        {
            m_content->UpdateFonts();
            LayoutChildren();
        }
        break;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
