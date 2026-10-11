/**
 * @file MainWindow.cpp
 * @brief Implementation of MainWindow.
 */

#include "pch.h"
#include "MainWindow.h"
#include "ClipWatch.h"
#include "Clipboard.h"
#include "CodeWindow.h"
#include "ContentWindow.h"
#include "Log.h"
#include "SyntaxHighlighter.h"
#include <objbase.h>
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

#pragma comment(lib, "Comctl32.lib")

// Common Controls 6: themed controls and toolbar images with alpha channel.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

std::vector<MainWindow*> MainWindow::s_windows;
HWND MainWindow::s_topBeforeHiding = nullptr;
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

    /// Commands of the Language menu, in the order of the Language enumeration.
    constexpr UINT kLanguageCommands[] = {
        IDM_LANGUAGE_PLAIN, IDM_LANGUAGE_JSON, IDM_LANGUAGE_XML, IDM_LANGUAGE_HTML, IDM_LANGUAGE_CPP,
        IDM_LANGUAGE_CSHARP, IDM_LANGUAGE_JAVASCRIPT, IDM_LANGUAGE_SQL, IDM_LANGUAGE_POWERSHELL,
        IDM_LANGUAGE_PYTHON, IDM_LANGUAGE_INI, IDM_LANGUAGE_CSV, IDM_LANGUAGE_DFM, IDM_LANGUAGE_BATCH,
        IDM_LANGUAGE_MARKDOWN, IDM_LANGUAGE_YAML, IDM_LANGUAGE_PASCAL, IDM_LANGUAGE_CSS,
    };
    static_assert(std::size(kLanguageCommands) == static_cast<std::size_t>(Language::Count),
                  "Every language needs a command in the Language menu");

    /// The language of a Language menu command, @c std::nullopt for another command.
    std::optional<Language> LanguageFromCommand(UINT command) noexcept
    {
        for (std::size_t i = 0; i < std::size(kLanguageCommands); ++i)
        {
            if (kLanguageCommands[i] == command)
            {
                return static_cast<Language>(i);
            }
        }
        return std::nullopt;
    }

    /// Toolbar image indices, in the order CreateGlyphImages adds them.
    enum ToolbarImage : int
    {
        kImageMonitor = 0,
        kImageNewWindow = 1,
        kImageCopy = 2,
        kImageFormat = 3,
        kImageWrap = 4,
        kImageFind = 5,
        kImageFoldLevel1 = 6  ///< Digits 1 to CodeWindow::kFoldLevels follow.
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
     * provide crisp glyphs at any DPI; the digits of the fold level buttons
     * come from Segoe UI. Each glyph is drawn white on black, and the grey
     * levels become the alpha channel of a solid colour.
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
            L'\xE721',  // Search: find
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

        HIMAGELIST list = font != nullptr ? ImageList_Create(size, size, ILC_COLOR32,
                                                             ARRAYSIZE(kGlyphs) + CodeWindow::kFoldLevels, 0)
                                          : nullptr;
        HFONT digitFont = list != nullptr ? CreateFontW(-size, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                                        DEFAULT_PITCH, L"Segoe UI")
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

            // Icons first, then the digits; the indices follow ToolbarImage.
            std::vector<std::pair<HFONT, wchar_t>> glyphs;
            for (const wchar_t glyph : kGlyphs)
            {
                glyphs.emplace_back(font, glyph);
            }
            for (int level = 1; level <= CodeWindow::kFoldLevels; ++level)
            {
                glyphs.emplace_back(digitFont, static_cast<wchar_t>(L'0' + level));
            }

            for (const auto& [glyphFont, glyph] : glyphs)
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
                HGDIOBJ previousFont = SelectObject(dc, glyphFont);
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
        if (digitFont != nullptr)
        {
            DeleteObject(digitFont);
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
        case IDM_FIND:       return L"Find in the text (Ctrl+F)";
        case IDM_FOLD_LEVEL_1: return L"Fold the outermost blocks (Alt+1); pressed: folded";
        case IDM_FOLD_LEVEL_2: return L"Fold the blocks at depth 2 (Alt+2); pressed: folded";
        case IDM_FOLD_LEVEL_3: return L"Fold the blocks at depth 3 (Alt+3); pressed: folded";
        case IDM_FOLD_LEVEL_4: return L"Fold the blocks at depth 4 (Alt+4); pressed: folded";
        case IDM_FOLD_LEVEL_5: return L"Fold the blocks at depth 5 (Alt+5); pressed: folded";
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

bool MainWindow::AnyWindowShown() noexcept
{
    return std::any_of(s_windows.begin(), s_windows.end(), [](const MainWindow* window)
                       { return IsWindowVisible(window->m_hwnd) && !IsIconic(window->m_hwnd); });
}

HWND MainWindow::TopWindow() noexcept
{
    // EnumWindows goes from the top of the z-order down. A window on the
    // screen beats a minimized one.
    struct Search
    {
        HWND shown = nullptr;
        HWND minimized = nullptr;
    } search;
    EnumWindows([](HWND hwnd, LPARAM data) -> BOOL
                {
                    auto& found = *reinterpret_cast<Search*>(data);
                    const bool ours = std::any_of(s_windows.begin(), s_windows.end(),
                                                  [hwnd](const MainWindow* w) { return w->m_hwnd == hwnd; });
                    if (!ours || !IsWindowVisible(hwnd))
                    {
                        return TRUE;
                    }
                    if (!IsIconic(hwnd))
                    {
                        found.shown = hwnd;
                        return FALSE;
                    }
                    if (found.minimized == nullptr)
                    {
                        found.minimized = hwnd;
                    }
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&search));
    return search.shown != nullptr ? search.shown : search.minimized;
}

void MainWindow::HideAll()
{
    s_topBeforeHiding = TopWindow();
    for (const MainWindow* window : s_windows)
    {
        ShowWindow(window->m_hwnd, SW_HIDE);
    }
}

void MainWindow::ShowAll()
{
    if (s_windows.empty())
    {
        return;
    }

    // The window that was on top: before hiding, or else (all minimized) now.
    const bool hidden = std::any_of(s_windows.begin(), s_windows.end(),
                                    [](const MainWindow* w) { return !IsWindowVisible(w->m_hwnd); });
    HWND top = hidden ? s_topBeforeHiding : TopWindow();
    if (std::none_of(s_windows.begin(), s_windows.end(), [top](const MainWindow* w) { return w->m_hwnd == top; }))
    {
        top = s_windows.back()->m_hwnd;
    }
    s_topBeforeHiding = nullptr;

    // The top one last, so it ends up in front.
    auto show = [](HWND hwnd) { ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW); };
    for (const MainWindow* window : s_windows)
    {
        if (window->m_hwnd != top)
        {
            show(window->m_hwnd);
        }
    }
    show(top);
    SetForegroundWindow(top);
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
    m_miniMap = s_settings.miniMap;
    m_toolbarLabels = s_settings.toolbarLabels;
    m_foldedLevels = s_settings.foldedLevels & CodeWindow::kAllFoldLevels;
    m_zoom = std::clamp(s_settings.zoom, CodeWindow::kMinZoom, CodeWindow::kMaxZoom);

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

    // Without Scintilla the content window shows everything, as before.
    m_codeWindow = CodeWindow::Create(m_hwnd, IDC_CODE, hInst);
    m_code = CodeWindow::From(m_codeWindow);
    if (m_code != nullptr)
    {
        m_code->SetWordWrap(m_wordWrap);
        m_code->SetMiniMap(m_miniMap);
        m_code->SetFoldedLevels(m_foldedLevels);
        m_code->SetZoom(m_zoom);
        m_content->SetCodeHosting(true);
    }
    else
    {
        LOG_DETAILED_MESSAGE(Warning, L"Code window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
    }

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

        // Mixed buttons: a button shows its text only with BTNS_SHOWTEXT,
        // which ApplyToolbarLabels sets or clears. Only with images: without
        // them, mixed buttons would have no height for the text.
        SendMessageW(m_toolbar, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_DOUBLEBUFFER | TBSTYLE_EX_MIXEDBUTTONS);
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
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageFind), IDM_FIND, 0, BTNS_BUTTON | BTNS_AUTOSIZE, L"Find"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
    };
    SendMessageW(m_toolbar, TB_ADDBUTTONSW, ARRAYSIZE(buttons), reinterpret_cast<LPARAM>(buttons));

    // Fold levels: the digit says it all, so no label; without the image
    // list the digit is the label.
    static constexpr const wchar_t* kDigits[] = { L"1", L"2", L"3", L"4", L"5" };
    static_assert(ARRAYSIZE(kDigits) == CodeWindow::kFoldLevels);
    for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
    {
        const TBBUTTON levelButton = button(image(kImageFoldLevel1 + level), IDM_FOLD_LEVEL_1 + level, 0,
                                            BTNS_CHECK | BTNS_AUTOSIZE, m_images != nullptr ? nullptr : kDigits[level]);
        SendMessageW(m_toolbar, TB_ADDBUTTONSW, 1, reinterpret_cast<LPARAM>(&levelButton));
    }

    ApplyToolbarLabels();
}

void MainWindow::ApplyToolbarLabels()
{
    if (m_toolbar == nullptr)
    {
        return;
    }
    // Without images the labels are all there is, and nothing to switch.
    if (m_images == nullptr)
    {
        return;
    }
    const bool labels = m_toolbarLabels;
    const int count = static_cast<int>(SendMessageW(m_toolbar, TB_BUTTONCOUNT, 0, 0));
    for (int index = 0; index < count; ++index)
    {
        TBBUTTONINFOW info{};
        info.cbSize = sizeof(info);
        info.dwMask = TBIF_BYINDEX | TBIF_STYLE;
        if (SendMessageW(m_toolbar, TB_GETBUTTONINFOW, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(&info)) < 0 ||
            (info.fsStyle & BTNS_SEP) != 0)
        {
            continue;
        }
        info.fsStyle = static_cast<BYTE>(labels ? (info.fsStyle | BTNS_SHOWTEXT) : (info.fsStyle & ~BTNS_SHOWTEXT));
        SendMessageW(m_toolbar, TB_SETBUTTONINFOW, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(&info));
    }
    SendMessageW(m_toolbar, TB_AUTOSIZE, 0, 0);
}

void MainWindow::SetFoldedLevels(unsigned levels)
{
    m_foldedLevels = levels & CodeWindow::kAllFoldLevels;
    if (m_code != nullptr)
    {
        m_code->SetFoldedLevels(m_foldedLevels);
    }
    RememberViewSettings();
    SyncCommandState();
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

    if (m_contentWindow == nullptr)
    {
        return;
    }

    const int width = client.right - client.left;
    const int height = std::max(0, static_cast<int>(client.bottom - client.top) - toolbarHeight);

    if (!m_codeShown)
    {
        ShowWindow(m_contentWindow, SW_SHOWNA);
        MoveWindow(m_contentWindow, 0, toolbarHeight, width, height, TRUE);
        return;
    }

    // The rest of the content (file name, properties, an image) above the
    // text, as high as it needs, but leaving most of the room to the text.
    int contentHeight = 0;
    if (m_content->HasVisibleBlocks())
    {
        contentHeight = std::min(m_content->PreferredHeight(width), height * 2 / 5);
    }
    const int gap = contentHeight > 0 ? 1 : 0;  // the window background shows through

    if (contentHeight > 0)
    {
        ShowWindow(m_contentWindow, SW_SHOWNA);
        MoveWindow(m_contentWindow, 0, toolbarHeight, width, contentHeight, TRUE);
        m_content->Relayout();
    }
    else
    {
        if (GetFocus() == m_contentWindow)
        {
            m_code->Focus();
        }
        ShowWindow(m_contentWindow, SW_HIDE);
    }
    MoveWindow(m_codeWindow, 0, toolbarHeight + contentHeight + gap, width,
               std::max(0, height - contentHeight - gap), TRUE);
}

void MainWindow::UpdateCodePane()
{
    if (m_code == nullptr || m_content == nullptr)
    {
        return;
    }

    const bool show = m_content->HasHostedBlock();
    if (show)
    {
        m_code->SetContent(m_content->HostedText(), m_content->HostedLanguage(), m_content->HostedRuns());
    }
    else
    {
        m_code->Clear();
        m_codeHasSelection = false;
    }

    if (show != m_codeShown)
    {
        const HWND focus = GetFocus();
        m_codeShown = show;
        ShowWindow(m_codeWindow, show ? SW_SHOWNA : SW_HIDE);
        if (!show && m_code->Contains(focus))
        {
            SetFocus(m_contentWindow);
        }
    }

    LayoutChildren();
    SyncCommandState();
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
    const bool canCopy = m_hasSelection || (m_codeShown && m_codeHasSelection);
    // Levels the shown text has; the others are greyed, but keep their state.
    const unsigned foldable = m_codeShown ? m_code->FoldableLevels() : 0u;

    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_MONITOR, MAKELPARAM(m_monitoring ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_COPY, MAKELPARAM(canCopy ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_FIND, MAKELPARAM(m_codeShown ? TRUE : FALSE, 0));
        for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
        {
            const unsigned bit = 1u << level;
            SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_FOLD_LEVEL_1 + level,
                         MAKELPARAM((m_foldedLevels & bit) != 0 ? TRUE : FALSE, 0));
            SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_FOLD_LEVEL_1 + level,
                         MAKELPARAM((foldable & bit) != 0 ? TRUE : FALSE, 0));
        }
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_FORMAT, MAKELPARAM(m_formatting ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_WORD_WRAP, MAKELPARAM(m_wordWrap ? TRUE : FALSE, 0));
    }

    if (HMENU menu = GetMenu(m_hwnd))
    {
        CheckMenuItem(menu, IDM_MONITOR, MF_BYCOMMAND | (m_monitoring ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_FORMAT, MF_BYCOMMAND | (m_formatting ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_WORD_WRAP, MF_BYCOMMAND | (m_wordWrap ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_MINIMAP, MF_BYCOMMAND | (m_miniMap ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(menu, IDM_COPY, MF_BYCOMMAND | (canCopy ? MF_ENABLED : MF_GRAYED));
        for (const UINT command : { IDM_FIND, IDM_FIND_NEXT, IDM_FIND_PREVIOUS, IDM_FOLD_ALL, IDM_UNFOLD_ALL })
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | (m_codeShown ? MF_ENABLED : MF_GRAYED));
        }
        EnableMenuItem(menu, IDM_MINIMAP, MF_BYCOMMAND | (m_code != nullptr ? MF_ENABLED : MF_GRAYED));

        // Zoom: kept for the next text, so available without one; "Reset" shows the factor.
        const int zoom = m_code != nullptr ? m_code->Zoom() : 0;
        const bool canZoomIn = m_code != nullptr && zoom < CodeWindow::kMaxZoom;
        const bool canZoomOut = m_code != nullptr && zoom > CodeWindow::kMinZoom;
        EnableMenuItem(menu, IDM_ZOOM_IN, MF_BYCOMMAND | (canZoomIn ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_ZOOM_OUT, MF_BYCOMMAND | (canZoomOut ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_ZOOM_RESET, MF_BYCOMMAND | (zoom != 0 ? MF_ENABLED : MF_GRAYED));
        std::wstring reset = L"&Reset zoom (";
        reset += std::to_wstring(m_code != nullptr ? m_code->ZoomPercent() : 100);
        reset += L" %)\tCtrl+0";
        MENUITEMINFOW resetItem{};
        resetItem.cbSize = sizeof(resetItem);
        resetItem.fMask = MIIM_STRING;
        resetItem.dwTypeData = reset.data();
        SetMenuItemInfoW(menu, IDM_ZOOM_RESET, FALSE, &resetItem);
        CheckMenuItem(menu, IDM_TOOLBAR_LABELS, MF_BYCOMMAND | (m_toolbarLabels || m_images == nullptr ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(menu, IDM_TOOLBAR_LABELS, MF_BYCOMMAND | (m_images != nullptr ? MF_ENABLED : MF_GRAYED));
        for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
        {
            const unsigned bit = 1u << level;
            const UINT command = static_cast<UINT>(IDM_FOLD_LEVEL_1 + level);
            CheckMenuItem(menu, command, MF_BYCOMMAND | ((m_foldedLevels & bit) != 0 ? MF_CHECKED : MF_UNCHECKED));
            EnableMenuItem(menu, command, MF_BYCOMMAND | ((foldable & bit) != 0 ? MF_ENABLED : MF_GRAYED));
        }

        // Language: the chosen one is checked; "Automatic" names what was detected.
        const std::optional<Language> chosen = m_content != nullptr ? m_content->LanguageOverride() : std::nullopt;
        const UINT checked = chosen ? kLanguageCommands[static_cast<std::size_t>(*chosen)] : IDM_LANGUAGE_AUTO;
        // By command, the range runs from the first to the last item of the menu.
        CheckMenuRadioItem(menu, IDM_LANGUAGE_AUTO, kLanguageCommands[std::size(kLanguageCommands) - 1], checked,
                           MF_BYCOMMAND);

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
    s_settings.miniMap = m_miniMap;
    s_settings.toolbarLabels = m_toolbarLabels;
    s_settings.foldedLevels = m_foldedLevels;
    s_settings.zoom = m_zoom;
    if (!SaveViewSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"View settings could not be saved", GetSettingsFilePath().wstring());
    }
}

void MainWindow::CopySelection()
{
    if (m_content == nullptr)
    {
        return;
    }

    // From the pane with the focus; otherwise from the one with a selection.
    const bool codeSelected = m_codeShown && m_code->HasSelection();
    const bool contentSelected = m_content->HasSelection();
    const bool fromCode = codeSelected && (m_code->Contains(GetFocus()) || !contentSelected);
    if (!fromCode && !contentSelected)
    {
        return;
    }

    const std::wstring text = fromCode ? m_code->SelectedText() : m_content->SelectedText();
    const ClipboardImage image = fromCode ? ClipboardImage() : m_content->SelectedImage();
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

void MainWindow::SelectAll()
{
    // In the pane with the focus; the text, if it is all there is.
    if (m_codeShown && (m_code->Contains(GetFocus()) || !m_content->HasVisibleBlocks()))
    {
        m_code->SelectAll();
        m_code->Focus();
    }
    else if (m_content != nullptr)
    {
        m_content->SelectAll();
    }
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
    UpdateCodePane();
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
        UpdateCodePane();
        break;
    case IDM_WORD_WRAP:
        m_wordWrap = !m_wordWrap;
        if (m_content != nullptr)
        {
            m_content->SetWordWrap(m_wordWrap);
        }
        if (m_code != nullptr)
        {
            m_code->SetWordWrap(m_wordWrap);
        }
        LOG_MESSAGE(Debug, m_wordWrap ? L"Word wrap on" : L"Word wrap off");
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_COPY:
        CopySelection();
        break;
    case IDM_SELECT_ALL:
        SelectAll();
        break;
    case IDM_FIND:
        if (m_codeShown)
        {
            m_code->ShowFind();
        }
        else
        {
            MessageBeep(MB_OK);
        }
        break;
    case IDM_FIND_NEXT:
    case IDM_FIND_PREVIOUS:
        if (m_codeShown)
        {
            m_code->FindNext(id == IDM_FIND_NEXT);
        }
        else
        {
            MessageBeep(MB_OK);
        }
        break;
    case IDM_FOLD_ALL:
    case IDM_UNFOLD_ALL:
        // As levels, so the buttons show it and the next text gets it too.
        SetFoldedLevels(id == IDM_FOLD_ALL ? CodeWindow::kAllFoldLevels : 0u);
        break;
    case IDM_FOLD_LEVEL_1:
    case IDM_FOLD_LEVEL_2:
    case IDM_FOLD_LEVEL_3:
    case IDM_FOLD_LEVEL_4:
    case IDM_FOLD_LEVEL_5:
        static_assert(IDM_FOLD_LEVEL_5 - IDM_FOLD_LEVEL_1 + 1 == CodeWindow::kFoldLevels,
                      "One command per fold level");
        SetFoldedLevels(m_foldedLevels ^ (1u << (id - IDM_FOLD_LEVEL_1)));
        LOG_DETAILED_MESSAGE(Debug, L"Fold level toggled", std::to_wstring(id - IDM_FOLD_LEVEL_1 + 1));
        break;
    case IDM_TOOLBAR_LABELS:
        m_toolbarLabels = !m_toolbarLabels;
        ApplyToolbarLabels();
        LayoutChildren();
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_ZOOM_IN:
    case IDM_ZOOM_OUT:
    case IDM_ZOOM_RESET:
        // The CodeWindow reports the change back (WM_CODE_ZOOM_CHANGED), as for Ctrl+wheel.
        if (m_code != nullptr)
        {
            m_code->SetZoom(id == IDM_ZOOM_RESET ? 0 : m_code->Zoom() + (id == IDM_ZOOM_IN ? 1 : -1));
        }
        break;
    case IDM_MINIMAP:
        m_miniMap = !m_miniMap;
        if (m_code != nullptr)
        {
            m_code->SetMiniMap(m_miniMap);
        }
        LOG_MESSAGE(Debug, m_miniMap ? L"Minimap on" : L"Minimap off");
        RememberViewSettings();
        SyncCommandState();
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
        if (const std::optional<Language> chosen = LanguageFromCommand(static_cast<UINT>(id));
            id == IDM_LANGUAGE_AUTO || chosen)
        {
            const std::optional<Language> language = id == IDM_LANGUAGE_AUTO ? std::nullopt : chosen;
            if (m_content != nullptr)
            {
                m_content->SetLanguageOverride(language);
            }
            LOG_DETAILED_MESSAGE(Debug, L"Language chosen",
                                 language ? LanguageName(*language) : L"automatic");
            UpdateCodePane();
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
        if (m_codeShown)
        {
            m_code->Focus();
        }
        else if (m_contentWindow != nullptr)
        {
            SetFocus(m_contentWindow);
        }
        return 0;

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        // E.g. while the toolbar has the focus.
        if (m_codeShown)
        {
            return SendMessageW(m_codeWindow, message, wParam, lParam);
        }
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
        if (header->hwndFrom == m_toolbar && header->code == NM_RCLICK && m_images != nullptr)
        {
            // The labels can be switched where they are.
            POINT point{};
            GetCursorPos(&point);
            if (HMENU menu = CreatePopupMenu())
            {
                AppendMenuW(menu, MF_STRING | (m_toolbarLabels ? MF_CHECKED : MF_UNCHECKED), IDM_TOOLBAR_LABELS,
                            L"Show &labels");
                const UINT command = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                                      point.x, point.y, 0, m_hwnd, nullptr));
                DestroyMenu(menu);
                if (command != 0)
                {
                    OnCommand(static_cast<int>(command));
                }
            }
            return TRUE;
        }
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

    case WM_CODE_SELECTION_CHANGED:
        m_codeHasSelection = wParam != FALSE;
        SyncCommandState();
        return 0;

    case WM_CODE_ZOOM_CHANGED:
        // Also when applying the setting at start; only a real change is saved.
        if (const int zoom = static_cast<int>(wParam); zoom != m_zoom)
        {
            m_zoom = zoom;
            LOG_DETAILED_MESSAGE(Debug, L"Zoom changed",
                                 std::to_wstring(m_code != nullptr ? m_code->ZoomPercent() : 100) + L" %");
            RememberViewSettings();
        }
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
            UpdateCodePane();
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
            if (m_code != nullptr)
            {
                m_code->UpdateFonts();
            }
            LayoutChildren();
        }
        break;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
