/**
 * @file CodeWindow.cpp
 * @brief Implementation of CodeWindow.
 */

#include "pch.h"
#include "CodeWindow.h"
#include "Resource.h"
#include "Theme.h"
#include "TouchMenu.h"
#include <commctrl.h>
#include <algorithm>
#include <cwchar>
#include <format>
#include <optional>
#include <iterator>
#include <string_view>
#include <vector>

namespace
{
    /// Window class name of the code window.
    constexpr wchar_t kClassName[] = L"ClipWatchCode";

    // Child window identifiers.
    constexpr int kIdEditor = 1;
    constexpr int kIdMiniMap = 2;
    constexpr int kIdFindEdit = 10;
    constexpr int kIdMatchCase = 11;
    constexpr int kIdWholeWord = 12;
    constexpr int kIdRegex = 13;
    constexpr int kIdPrevious = 14;
    constexpr int kIdNext = 15;
    constexpr int kIdStatus = 16;
    constexpr int kIdClose = 17;
    constexpr int kIdFilterLines = 18;
    constexpr int kIdGoToEdit = 20;
    constexpr int kIdGoToStatus = 21;
    constexpr int kIdGoToClose = 22;

    /// Posted on a double-click in the text, to switch between the filtered
    /// and the whole text once Scintilla is done with the click;
    /// @c wParam is the clicked line.
    constexpr UINT WM_APP_TOGGLE_FILTER = WM_APP + 50;

    // Context menu commands handled by the window itself, while editable.
    constexpr UINT kIdUndo = 0x7000;  // apart from the IDM_ commands
    constexpr UINT kIdCut = 0x7001;
    constexpr UINT kIdPaste = 0x7002;
    constexpr UINT kIdDelete = 0x7003;
    constexpr UINT kIdSelectLine = 0x7004;
    constexpr UINT kIdSelectSentence = 0x7005;
    constexpr UINT kIdSelectParagraph = 0x7006;

    /// Copies the edited text to the minimap after the typing paused this long.
    constexpr UINT_PTR kMiniMapSyncTimer = 1;
    constexpr UINT kMiniMapSyncDelay = 300;  // ms

    /// The search controls after the edit field, in layout order.
    constexpr int kFindButtons[] = { kIdMatchCase, kIdWholeWord, kIdRegex, kIdFilterLines, kIdPrevious, kIdNext };

    /// All controls of the search and go-to-line bars.
    constexpr int kBarControls[] = { kIdFindEdit, kIdMatchCase, kIdWholeWord, kIdRegex, kIdFilterLines, kIdPrevious,
                                     kIdNext, kIdStatus, kIdClose, kIdGoToEdit, kIdGoToStatus, kIdGoToClose };

    /// Touch mode: size of the text of the search and go-to-line bars, in percent of the message font.
    constexpr int kTouchBarFontPercent = 135;

    /// Touch mode: minimum height of a row of the bars at 96 DPI, a target for the finger.
    constexpr int kTouchBarRowHeight = 40;

    /// Width of the minimap at 96 DPI, shared by all code windows; see CodeWindow::SetMiniMapWidth.
    int s_miniMapWidth = CodeWindow::kDefaultMiniMapWidth;

    /// The live code windows, to show a new minimap width in all of them.
    std::vector<CodeWindow*> s_codeWindows;

    /// Width of the grip at the left edge of the minimap, at 96 DPI: dragged
    /// there, together with the border before it, the minimap gets wider or
    /// narrower, as in Notepad++.
    constexpr int kSplitterGrip = 4;

    /// The text keeps at least this width when the minimap is dragged wider, at 96 DPI.
    constexpr int kMinEditorWidth = 80;

    /// Width of the fold margin at 96 DPI.
    constexpr int kFoldMarginWidth = 14;

    /// Space around the texts of the status bar at 96 DPI: left and right of
    /// each field, and above plus below the text together.
    constexpr int kStatusPadding = 8;
    constexpr int kStatusVerticalPadding = 6;

    /// Matches beyond this many are neither counted nor marked.
    constexpr std::size_t kMaxMatches = 100000;

    /// The selected word is only marked in texts up to this size (bytes).
    constexpr sptr_t kMaxWordHighlightLength = 8 * 1024 * 1024;

    constexpr std::size_t kNoMatch = static_cast<std::size_t>(-1);

    /// @brief Scales a length at 96 DPI to @p dpi.
    int Scale(int value, UINT dpi) noexcept
    {
        return MulDiv(value, static_cast<int>(dpi), 96);
    }

    /// @brief Text of a range of the document.
    std::string TextRange(const Sci& sci, sptr_t start, sptr_t end)
    {
        if (end <= start)
        {
            return {};
        }
        std::string text(static_cast<std::size_t>(end - start) + 1, '\0');
        Sci_TextRangeFull range{ { start, end }, text.data() };
        sci(SCI_GETTEXTRANGEFULL, 0, &range);
        text.resize(static_cast<std::size_t>(end - start));
        return text;
    }

    /// @brief Text of a window, e.g. of the search field.
    std::wstring WindowText(HWND hwnd)
    {
        std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(hwnd)) + 1, L'\0');
        text.resize(static_cast<std::size_t>(GetWindowTextW(hwnd, text.data(), static_cast<int>(text.size()))));
        return text;
    }
}

bool CodeWindow::Register(HINSTANCE instance)
{
    if (Scintilla_RegisterClasses(instance) == 0)
    {
        return false;
    }

    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.style         = CS_DBLCLKS;  // a double click on the zoom resets it
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.lpszClassName = kClassName;
    return RegisterClassExW(&windowClass) != 0;
}

void CodeWindow::Unregister() noexcept
{
    Scintilla_ReleaseResources();
}

HWND CodeWindow::Create(HWND parent, int id, HINSTANCE instance)
{
    return CreateWindowExW(0, kClassName, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                           0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance,
                           nullptr);
}

CodeWindow* CodeWindow::From(HWND hwnd) noexcept
{
    return hwnd != nullptr ? reinterpret_cast<CodeWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)) : nullptr;
}

LRESULT CALLBACK CodeWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(new CodeWindow(hwnd)));
    }

    CodeWindow* window = From(hwnd);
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

bool CodeWindow::OnCreate()
{
    HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(m_hwnd, GWLP_HINSTANCE));

    // Clips its siblings: the touch bar lies above it.
    HWND editor = CreateWindowExW(0, L"Scintilla", nullptr,
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                  0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEditor)),
                                  instance, nullptr);
    HWND miniMap = CreateWindowExW(0, L"Scintilla", nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                   0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMiniMap)),
                                   instance, nullptr);
    if (editor == nullptr || miniMap == nullptr)
    {
        return false;
    }

    m_editor = Sci(editor);
    m_miniMap = Sci(miniMap);
    ConfigureEditor(m_editor, PointSize());
    ConfigureMiniMap(m_miniMap, PointSize());
    ApplySymbols(m_editor, m_symbols);
    Theme::ApplyToControl(editor);  // scroll bars
    Theme::ApplyToControl(miniMap);

    // Keeps the found match a few lines away from the edge.
    m_editor(SCI_SETVISIBLEPOLICY, VISIBLE_SLOP | VISIBLE_STRICT, 4);
    m_editor(SCI_SETYCARETPOLICY, CARET_SLOP | CARET_STRICT | CARET_EVEN, 4);

    // Counting the characters of a selection then only walks the lines at
    // its ends, not the whole selection; the text is mostly read only, so
    // keeping the index costs next to nothing after loading.
    m_editor(SCI_ALLOCATELINECHARACTERINDEX, SC_LINECHARACTERINDEX_UTF32);

    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        (*sci)(SCI_SETTABWIDTH, kDefaultTabWidth);
    }

    SetWindowSubclass(editor, EditorProc, 0, reinterpret_cast<DWORD_PTR>(this));
    SetWindowSubclass(miniMap, MiniMapProc, 0, reinterpret_cast<DWORD_PTR>(this));
    s_codeWindows.push_back(this);

    m_editor(SCI_SETVSCROLLBAR, m_miniMapVisible ? 0 : 1);  // see SetMiniMap

    CreateFindBar();
    InitTouch();
    UpdateLineNumberWidth();
    UpdateStatusBar();
    return true;
}

void CodeWindow::OnDestroy()
{
    KillTimer(m_hwnd, kMiniMapSyncTimer);
    KillTimer(m_hwnd, kLongPressTimer);
    KillTimer(m_hwnd, kTouchTimer);
    KillTimer(m_hwnd, kZoomMenuTimer);
    std::erase(s_codeWindows, this);
    if (m_findTips != nullptr)
    {
        DestroyWindow(m_findTips);
        m_findTips = nullptr;
    }
    DeleteFindFont();
}

void CodeWindow::DeleteFindFont() noexcept
{
    for (HFONT* font : { &m_findFont, &m_barFont })
    {
        if (*font != nullptr)
        {
            DeleteObject(*font);
            *font = nullptr;
        }
    }
}

int CodeWindow::PointSize() const
{
    // The size of the message font, like ContentView's Consolas.
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
    {
        return 10;
    }
    const int pixels = std::abs(metrics.lfMessageFont.lfHeight);
    return std::max(8, MulDiv(pixels, 72, static_cast<int>(GetDpiForSystem())));
}

HFONT CodeWindow::CreateMessageFont(int percent) const
{
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, GetDpiForWindow(m_hwnd)))
    {
        metrics.lfMessageFont.lfHeight = MulDiv(metrics.lfMessageFont.lfHeight, percent, 100);
        return CreateFontIndirectW(&metrics.lfMessageFont);
    }
    return nullptr;
}

HFONT CodeWindow::CreateBarFont() const
{
    return CreateMessageFont(m_barTouch ? kTouchBarFontPercent : 100);
}

void CodeWindow::UpdateFindFont()
{
    // The controls stay; creating them again would leave the old ones behind
    // with the same ids, and GetDlgItem finds those first.
    HFONT font = CreateMessageFont();
    HFONT barFont = CreateBarFont();
    for (const int id : kBarControls)
    {
        SendMessageW(GetDlgItem(m_hwnd, id), WM_SETFONT, reinterpret_cast<WPARAM>(barFont), TRUE);
    }
    DeleteFindFont();  // no control uses them any more
    m_findFont = font;
    m_barFont = barFont;
}

void CodeWindow::ApplyTouchMode()
{
    const bool touch = TouchMenu::TouchMode();
    for (CodeWindow* window : s_codeWindows)
    {
        if (window->m_barTouch != touch)
        {
            window->m_barTouch = touch;
            window->UpdateFindFont();
            window->Layout();
        }
    }
}

void CodeWindow::CreateFindBar()
{
    HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(m_hwnd, GWLP_HINSTANCE));

    DeleteFindFont();
    m_barTouch = TouchMenu::TouchMode();
    m_findFont = CreateMessageFont();
    m_barFont = CreateBarFont();

    auto control = [&](const wchar_t* className, const wchar_t* text, DWORD style, int id, DWORD exStyle = 0)
    {
        HWND hwnd = CreateWindowExW(exStyle, className, text, WS_CHILD | style, 0, 0, 0, 0, m_hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(m_barFont), FALSE);
        return hwnd;
    };

    m_findEdit = control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdFindEdit, WS_EX_CLIENTEDGE);
    SendMessageW(m_findEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Find"));
    SetWindowSubclass(m_findEdit, FindEditProc, 0, reinterpret_cast<DWORD_PTR>(this));

    control(WC_BUTTONW, L"Aa", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, kIdMatchCase);
    control(WC_BUTTONW, L"W", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, kIdWholeWord);
    control(WC_BUTTONW, L".*", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, kIdRegex);
    control(WC_BUTTONW, L"\u2261", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, kIdFilterLines);
    control(WC_BUTTONW, L"\u25B2", WS_TABSTOP | BS_PUSHBUTTON, kIdPrevious);
    control(WC_BUTTONW, L"\u25BC", WS_TABSTOP | BS_PUSHBUTTON, kIdNext);
    m_findStatus = control(WC_STATICW, L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_NOPREFIX, kIdStatus);
    control(WC_BUTTONW, L"\u00D7", WS_TABSTOP | BS_PUSHBUTTON, kIdClose);

    // The go-to-line bar, a row of its own below the search bar.
    m_gotoEdit = control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, kIdGoToEdit, WS_EX_CLIENTEDGE);
    SendMessageW(m_gotoEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Line number"));
    SetWindowSubclass(m_gotoEdit, GoToEditProc, 0, reinterpret_cast<DWORD_PTR>(this));
    m_gotoStatus = control(WC_STATICW, L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_NOPREFIX, kIdGoToStatus);
    control(WC_BUTTONW, L"\u00D7", WS_TABSTOP | BS_PUSHBUTTON, kIdGoToClose);

    m_findTips = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                 CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_hwnd, nullptr,
                                 instance, nullptr);
    const std::pair<int, const wchar_t*> tips[] = {
        { kIdMatchCase, L"Match case (Alt+C)" },
        { kIdWholeWord, L"Whole word (Alt+W)" },
        { kIdRegex, L"Regular expression, ECMAScript syntax (Alt+R)" },
        { kIdFilterLines, L"Show only the lines with matches (Alt+L); a double-click in the text switches between "
                          L"the filtered and the whole text" },
        { kIdPrevious, L"Previous match (Shift+Enter, Shift+F3)" },
        { kIdNext, L"Next match (Enter, F3)" },
        { kIdClose, L"Close (Escape)" },
        { kIdGoToClose, L"Close and go back (Escape)" },
    };
    for (const auto& [id, text] : tips)
    {
        TTTOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        info.hwnd = m_hwnd;
        info.uId = reinterpret_cast<UINT_PTR>(GetDlgItem(m_hwnd, id));
        info.lpszText = const_cast<LPWSTR>(text);
        SendMessageW(m_findTips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    }
    ApplyFindBarTheme();
}

void CodeWindow::ApplyFindBarTheme()
{
    for (const int id : kBarControls)
    {
        Theme::ApplyToControl(GetDlgItem(m_hwnd, id));
    }
    Theme::ApplyToControl(m_findTips);
}

void CodeWindow::ApplyTheme()
{
    // ApplyLanguage resets all styles to the theme's default colours.
    const int pointSize = PointSize();
    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        ApplyLanguage(*sci, m_language, pointSize);
        if (m_language == Language::Csv && !m_runs.empty())
        {
            StyleFromRuns(*sci, m_text, m_runs);
        }
        Theme::ApplyToControl(sci->Window());  // scroll bars
    }
    ApplyEditorColours(m_editor);
    ApplyMiniMapColours(m_miniMap);
    ApplySymbols(m_editor, m_symbols);  // the symbol colours are in the representations
    ApplyFindBarTheme();

    ApplyFoldedLevels();  // the lexer starts unfolded again
    m_viewFirst = m_viewLast = -1;
    UpdateMiniMapView();
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

void CodeWindow::ShowFindControls(bool show)
{
    for (const int id : { kIdFindEdit, kIdMatchCase, kIdWholeWord, kIdRegex, kIdFilterLines, kIdPrevious, kIdNext,
                          kIdStatus, kIdClose })
    {
        ShowWindow(GetDlgItem(m_hwnd, id), show ? SW_SHOW : SW_HIDE);
    }
}

void CodeWindow::Layout()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int width = client.right;
    const int height = client.bottom;
    const UINT dpi = GetDpiForWindow(m_hwnd);

    const int textHeight = TextHeight(m_findFont);
    m_statusHeight = m_statusBarVisible
                         ? std::min(height, textHeight + Scale(kStatusVerticalPadding, dpi) + 1)  // + top line
                         : 0;

    // Touch mode: larger text (m_barFont), taller rows and square buttons as large targets for the finger.
    int top = 0;
    const int barTextHeight = TextHeight(m_barFont);
    const int pad = Scale(m_barTouch ? 6 : 4, dpi);
    const int rowHeight = m_barTouch ? std::max(barTextHeight + Scale(12, dpi), Scale(kTouchBarRowHeight, dpi))
                                     : barTextHeight + Scale(8, dpi);
    const int button = rowHeight;
    const int gap = Scale(m_barTouch ? 4 : 2, dpi);
    if (m_findVisible)
    {
        // One row: search field, option toggles, previous/next, status, close.
        int x = pad;
        const int editWidth = m_barTouch ? std::clamp(width / 3, Scale(200, dpi), Scale(420, dpi))
                                         : std::clamp(width / 3, Scale(160, dpi), Scale(360, dpi));
        MoveWindow(m_findEdit, x, pad, editWidth, rowHeight, TRUE);
        x += editWidth + gap * 2;
        for (const int id : kFindButtons)
        {
            MoveWindow(GetDlgItem(m_hwnd, id), x, pad, button, rowHeight, TRUE);
            x += button + gap;
            if (id == kIdFilterLines)
            {
                x += gap * 3;
            }
        }
        const int closeX = std::max(x, width - pad - button);
        MoveWindow(m_findStatus, x + gap * 2, pad, std::max(0, closeX - x - gap * 4), rowHeight, TRUE);
        MoveWindow(GetDlgItem(m_hwnd, kIdClose), closeX, pad, button, rowHeight, TRUE);
        top = rowHeight + 2 * pad;
    }
    if (m_gotoVisible)
    {
        // Line number, status, close.
        const int y = top + pad;
        const int editWidth = Scale(m_barTouch ? 140 : 110, dpi);
        MoveWindow(m_gotoEdit, pad, y, editWidth, rowHeight, TRUE);
        const int x = pad + editWidth + gap * 4;
        const int closeX = std::max(x, width - pad - button);
        MoveWindow(m_gotoStatus, x, y, std::max(0, closeX - x - gap * 2), rowHeight, TRUE);
        MoveWindow(GetDlgItem(m_hwnd, kIdGoToClose), closeX, y, button, rowHeight, TRUE);
        top = y + rowHeight + pad;
    }

    int miniMapWidth = 0;
    if (m_miniMapVisible)
    {
        // A narrow window shrinks the minimap first down to its minimum,
        // then the text; the stored width stays for a wider window.
        const int wanted = m_resizing ? m_resizeWidth : Scale(s_miniMapWidth, dpi);
        const int fits = std::max(Scale(kMinMiniMapWidth, dpi), width - Scale(kMinEditorWidth, dpi));
        miniMapWidth = std::min(wanted, fits);
    }
    const int separator = m_miniMapVisible ? 1 : 0;  // the background shows through
    const int editorWidth = std::max(0, width - miniMapWidth - separator);
    const int editorHeight = std::max(0, height - top - m_statusHeight);
    MoveWindow(m_editor.Window(), 0, top, editorWidth, editorHeight, TRUE);
    MoveWindow(m_miniMap.Window(), editorWidth + separator, top, miniMapWidth, editorHeight, TRUE);
    ShowWindow(m_miniMap.Window(), m_miniMapVisible ? SW_SHOWNA : SW_HIDE);
    m_splitter = m_miniMapVisible
                     ? RECT{ editorWidth, top, editorWidth + separator + Scale(kSplitterGrip, dpi), top + editorHeight }
                     : RECT{};

    const RECT bar = StatusBarRect();
    InvalidateRect(m_hwnd, &bar, FALSE);

    m_viewFirst = m_viewLast = -1;
    UpdateMiniMapView();
}

int CodeWindow::TextHeight(HFONT font) const
{
    TEXTMETRICW metrics{};
    if (HDC hdc = GetDC(m_hwnd))
    {
        HGDIOBJ previous = SelectObject(hdc, font);
        GetTextMetricsW(hdc, &metrics);
        SelectObject(hdc, previous);
        ReleaseDC(m_hwnd, hdc);
    }
    return metrics.tmHeight;
}

void CodeWindow::SetContent(const std::wstring& text, Language language, const std::vector<SyntaxRun>& runs)
{
    // While editable, the same text again (a relayout) keeps the edits;
    // read only, the editor shows exactly the text it is given.
    if (text == m_text && language == m_language && (m_editable || !m_edited))
    {
        return;
    }
    const bool resetScroll = text != m_text;
    // Another text, or the edits replaced: the same text with another language is still the same lines.
    if (text != m_text || m_edited)
    {
        ++m_contentVersion;
    }

    const sptr_t firstLine = m_editor(SCI_GETFIRSTVISIBLELINE);
    const std::string utf8 = ToUtf8(text);
    const int pointSize = PointSize();

    // The new text replaces the edits; a pending copy to the minimap too.
    KillTimer(m_hwnd, kMiniMapSyncTimer);
    m_loading = true;
    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        (*sci)(SCI_SETREADONLY, 0);
        (*sci)(SCI_SETTEXT, 0, utf8.c_str());
        ApplyLanguage(*sci, language, pointSize);
        if (language == Language::Csv)
        {
            StyleFromRuns(*sci, text, runs);
        }
        (*sci)(SCI_SETREADONLY, 1);
        (*sci)(SCI_EMPTYUNDOBUFFER);
    }
    m_loading = false;
    m_linesFiltered = false;  // SETTEXT showed all lines; Search below filters again
    UpdateReadOnly();
    m_edited = false;

    m_text = text;
    m_language = language;
    if (language == Language::Csv)
    {
        m_runs = runs;
    }
    else
    {
        m_runs.clear();
    }
    m_matches.clear();
    m_current = kNoMatch;

    if (resetScroll)
    {
        m_editor(SCI_GOTOPOS, 0);
    }
    else
    {
        m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(firstLine));
    }

    UpdateFoldMargin();
    UpdateLineNumberWidth();
    ApplyFoldedLevels();

    m_viewFirst = m_viewLast = -1;
    UpdateMiniMapView();

    if (m_findVisible && GetWindowTextLengthW(m_findEdit) > 0)
    {
        Search(false);
    }
    if (m_gotoVisible)
    {
        UpdateGoToStatus();  // the number of lines changed
    }
    m_placedSelection = SelectionPositions();  // the caret at the start is not the user's
    NotifySelection();
    UpdateStatusBar();
}

void CodeWindow::Clear()
{
    SetContent(std::wstring(), Language::None, {});
}

void CodeWindow::SetEditable(bool editable)
{
    if (m_editable == editable)
    {
        return;
    }
    m_editable = editable;
    UpdateReadOnly();

    // Undo only within one editing session: not back across a pause, and no
    // history is kept while read only.
    m_editor(SCI_SETUNDOCOLLECTION, editable ? 1 : 0);
    m_editor(SCI_EMPTYUNDOBUFFER);
}

std::wstring CodeWindow::Text() const
{
    const sptr_t length = m_editor(SCI_GETLENGTH);
    return FromUtf8(TextRange(m_editor, 0, length));
}

void CodeWindow::OnTextEdited()
{
    m_edited = true;
    ++m_contentVersion;

    // The scanner's runs (CSV) no longer fit the text; the styles of the
    // edit stay as they are until the next SetContent.
    m_runs.clear();

    // Typing should not copy a large text to the minimap at every key.
    SetTimer(m_hwnd, kMiniMapSyncTimer, kMiniMapSyncDelay, nullptr);
}

void CodeWindow::SyncMiniMap()
{
    KillTimer(m_hwnd, kMiniMapSyncTimer);

    const sptr_t firstLine = m_miniMap(SCI_GETFIRSTVISIBLELINE);
    // A pointer into the editor's buffer, terminated with a zero byte.
    const auto* text = reinterpret_cast<const char*>(m_editor(SCI_GETCHARACTERPOINTER));
    m_miniMap(SCI_SETREADONLY, 0);
    m_miniMap(SCI_SETTEXT, 0, text);
    m_miniMap(SCI_SETREADONLY, 1);
    m_miniMap(SCI_EMPTYUNDOBUFFER);
    m_miniMap(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(firstLine));

    UpdateLineNumberWidth();
    if (m_findVisible && GetWindowTextLengthW(m_findEdit) > 0)
    {
        Search(false);  // the matches moved, or new ones were typed
    }
    m_viewFirst = m_viewLast = -1;  // SETTEXT removed the markers
    UpdateMiniMapView();
}

void CodeWindow::SetWordWrap(bool wrap)
{
    m_editor(SCI_SETWRAPMODE, wrap ? SC_WRAP_WORD : SC_WRAP_NONE);
    m_viewFirst = m_viewLast = -1;
    UpdateMiniMapView();
}

void CodeWindow::SetMiniMap(bool show)
{
    if (m_miniMapVisible != show)
    {
        m_miniMapVisible = show;
        // The minimap shows the position and scrolls; the editor's own
        // vertical scroll bar beside it would only repeat that.
        m_editor(SCI_SETVSCROLLBAR, show ? 0 : 1);
        Layout();
    }
}

void CodeWindow::SetMiniMapWidth(int width)
{
    width = std::clamp(width, kMinMiniMapWidth, kMaxMiniMapWidth);
    if (width != s_miniMapWidth)
    {
        s_miniMapWidth = width;
        for (CodeWindow* window : s_codeWindows)
        {
            if (window->m_miniMapVisible)
            {
                window->Layout();
            }
        }
    }
}

int CodeWindow::MiniMapWidth() noexcept
{
    return s_miniMapWidth;
}

bool CodeWindow::OnSplitter(POINT client) const noexcept
{
    return m_miniMapVisible && PtInRect(&m_splitter, client) != FALSE;
}

void CodeWindow::BeginSplitterDrag(POINT client)
{
    RECT miniMap{};
    GetWindowRect(m_miniMap.Window(), &miniMap);
    MapWindowPoints(nullptr, m_hwnd, reinterpret_cast<POINT*>(&miniMap), 2);
    m_resizing = true;
    m_resizeWidth = miniMap.right - miniMap.left;
    m_resizeGrab = client.x - m_splitter.left;
    SetCapture(m_hwnd);
    SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
}

void CodeWindow::DragSplitter(POINT client)
{
    RECT area{};
    GetClientRect(m_hwnd, &area);
    const UINT dpi = GetDpiForWindow(m_hwnd);
    // The border follows the mouse; the minimap ends at the right edge.
    const int border = client.x - m_resizeGrab;
    // The text keeps its minimum, as in Layout.
    const int widest = std::max(Scale(kMinMiniMapWidth, dpi),
                                std::min(Scale(kMaxMiniMapWidth, dpi),
                                         static_cast<int>(area.right) - Scale(kMinEditorWidth, dpi)));
    const int width = std::clamp(static_cast<int>(area.right) - border - 1, Scale(kMinMiniMapWidth, dpi), widest);
    SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
    if (width != m_resizeWidth)
    {
        m_resizeWidth = width;
        Layout();
    }
}

void CodeWindow::EndSplitterDrag()
{
    if (!m_resizing)
    {
        return;
    }
    m_resizing = false;
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int width = std::clamp(MulDiv(m_resizeWidth, 96, static_cast<int>(dpi)), kMinMiniMapWidth,
                                 kMaxMiniMapWidth);
    const bool changed = width != s_miniMapWidth;
    SetMiniMapWidth(width);  // also lays out the other code windows
    Layout();                // this one in any case: rounded to 96 DPI
    if (changed)
    {
        if (HWND owner = GetAncestor(m_hwnd, GA_ROOTOWNER))
        {
            SendMessageW(owner, WM_CODE_MINIMAP_WIDTH_CHANGED, static_cast<WPARAM>(width), 0);
        }
    }
}

void CodeWindow::SetSymbols(const SymbolOptions& options)
{
    if (m_symbols != options)
    {
        m_symbols = options;
        ApplySymbols(m_editor, m_symbols);
        // Shown line ends and blobs change the line widths, with word wrap
        // also the wrapping; the minimap shades what the editor shows.
        m_viewFirst = m_viewLast = -1;
        UpdateMiniMapView();
    }
}

void CodeWindow::SetStatusBar(bool show)
{
    if (m_statusBarVisible != show)
    {
        m_statusBarVisible = show;
        Layout();
    }
}

void CodeWindow::SetTabWidth(int columns)
{
    // The minimap too, so its lines are as long as the editor's.
    const int width = std::clamp(columns, kMinTabWidth, kMaxTabWidth);
    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        (*sci)(SCI_SETTABWIDTH, static_cast<uptr_t>(width));
    }
    UpdateStatusBar();
}

int CodeWindow::TabWidth() const
{
    return static_cast<int>(m_editor(SCI_GETTABWIDTH));
}

void CodeWindow::UpdateFonts()
{
    HideTouchBar();  // measured in the old font
    const int pointSize = PointSize();
    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        ApplyLanguage(*sci, m_language, pointSize);
        if (m_language == Language::Csv && !m_runs.empty())
        {
            StyleFromRuns(*sci, m_text, m_runs);
        }
    }
    UpdateFindFont();
    UpdateLineNumberWidth();
    ApplyFoldedLevels();  // the new lexer starts unfolded
    UpdateStatusBar();    // the zoom in percent is relative to the font size
    Layout();
}

namespace
{
    /// @brief A string literal in a line, as offsets: [open, end) with quotes, content [open + 1, close).
    struct LiteralOffsets
    {
        std::size_t open;
        std::size_t close;
        std::size_t end;
    };

    /**
     * @brief The string literal in @p line that contains [@p from, @p to),
     *        the quotes counting as part of it.
     */
    std::optional<LiteralOffsets> FindStringLiteral(std::string_view line, std::size_t from, std::size_t to,
                                                    bool singleQuotes) noexcept
    {
        char quote = 0;
        std::size_t open = 0;
        for (std::size_t i = 0; i <= line.size(); ++i)
        {
            const bool atEnd = i == line.size();
            if (quote == 0)
            {
                if (atEnd)
                {
                    break;
                }
                if (line[i] == '"' || (singleQuotes && line[i] == '\''))
                {
                    if (i > from)
                    {
                        break;  // literals further on cannot contain the selection
                    }
                    quote = line[i];
                    open = i;
                }
                continue;
            }
            if (!atEnd && line[i] == '\\')
            {
                ++i;  // escaped character
                continue;
            }
            if (atEnd || line[i] == quote)
            {
                const std::size_t end = atEnd ? i : i + 1;
                if (from >= open && to <= end)
                {
                    return LiteralOffsets{ open, i, end };
                }
                quote = 0;
            }
        }
        return std::nullopt;
    }

    /// @brief An XML or HTML element, as byte offsets in the text.
    struct ElementOffsets
    {
        std::size_t start;         ///< The '<' of the start tag.
        std::size_t contentStart;  ///< After the start tag; @c start if the element has no content.
        std::size_t contentEnd;    ///< The '<' of the end tag; @c end if the element has no content.
        std::size_t end;           ///< After the end tag.
        std::string_view name;     ///< The element's name, as in the start tag.
        std::size_t index = 0;     ///< Among the siblings of the same name, from 1.
        std::size_t sameNamed = 0; ///< Siblings of that name, itself included; 0 at the top level (not counted).
    };

    /// @brief What ScanMarkup finds around a range.
    struct MarkupScan
    {
        std::vector<ElementOffsets> elements;  ///< The elements around the range, the innermost first.
        bool inTag = false;                    ///< The range is within a tag, e.g. in an attribute value.
    };

    [[nodiscard]] bool IsNameChar(char c) noexcept
    {
        const auto u = static_cast<unsigned char>(c);
        return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '_' ||
               c == '-' || c == '.' || c == ':' || u >= 0x80;
    }

    [[nodiscard]] char AsciiLower(char c) noexcept
    {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }

    [[nodiscard]] bool EqualNames(std::string_view a, std::string_view b, bool ignoreCase) noexcept
    {
        if (!ignoreCase)
        {
            return a == b;
        }
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return AsciiLower(x) == AsciiLower(y); });
    }

    /// @brief HTML elements without an end tag, like @c br.
    [[nodiscard]] bool IsVoidHtmlElement(std::string_view name) noexcept
    {
        static constexpr std::string_view kVoid[] = { "area", "base", "br",   "col",   "embed",  "hr",    "img",
                                                      "input", "link", "meta", "param", "source", "track", "wbr" };
        return std::any_of(std::begin(kVoid), std::end(kVoid),
                           [name](std::string_view v) { return EqualNames(name, v, true); });
    }

    /// @brief HTML elements whose end tag may be left out before a sibling, like @c li.
    [[nodiscard]] bool EndsBySibling(std::string_view name) noexcept
    {
        static constexpr std::string_view kNames[] = { "dd", "dt", "li", "option", "p", "td", "th", "tr" };
        return std::any_of(std::begin(kNames), std::end(kNames),
                           [name](std::string_view n) { return EqualNames(name, n, true); });
    }

    /// @brief Offset after the first @p what at or after @p from, or the text's end.
    [[nodiscard]] std::size_t After(std::string_view text, std::string_view what, std::size_t from) noexcept
    {
        const std::size_t found = text.find(what, from);
        return found == std::string_view::npos ? text.size() : found + what.size();
    }

    /**
     * @brief The elements of XML or HTML @p text around [@p from, @p to).
     *
     * Not a parser, a tolerant scan: comments, CDATA sections, processing
     * instructions and declarations are skipped, a '>' in quotes does not end
     * a tag. An end tag closes the innermost open element of its name, the
     * ones opened inside it end where it starts (HTML's @c li, @c p, ...); an
     * end tag without a start tag is ignored, an element without an end tag
     * ends with the text. HTML: names in any case, void elements, the content
     * of @c script and @c style is text.
     *
     * Each element comes with its name and its position among the siblings
     * of the same name, for an XPath to it (see ElementXPath).
     */
    [[nodiscard]] MarkupScan ScanMarkup(std::string_view text, std::size_t from, std::size_t to, bool html)
    {
        /// Child elements per name, for the positions in an XPath.
        using NameCounts = std::vector<std::pair<std::string_view, std::size_t>>;
        struct Open
        {
            std::string_view name;
            std::size_t start;
            std::size_t contentStart;
            std::size_t index;    ///< Among the siblings of the same name, from 1.
            NameCounts children;
        };
        std::vector<Open> open;
        NameCounts topLevel;
        MarkupScan scan;

        const auto find = [html](NameCounts& counts, std::string_view name) -> std::size_t&
        {
            const auto it = std::find_if(counts.begin(), counts.end(),
                                         [&](const auto& c) { return EqualNames(c.first, name, html); });
            return it != counts.end() ? it->second : counts.emplace_back(name, 0).second;
        };
        // One more child of the innermost open element; its position among those of its name.
        const auto count = [&](std::string_view name) -> std::size_t
        { return ++find(open.empty() ? topLevel : open.back().children, name); };

        // A caret at the end of an element is in front of what follows it.
        const auto add = [&](std::string_view name, std::size_t index, NameCounts* children, std::size_t start,
                             std::size_t contentStart, std::size_t contentEnd, std::size_t end)
        {
            if (start <= from && to <= end && from < end)
            {
                if (contentStart == contentEnd)
                {
                    contentStart = start;  // nothing between the tags: the element is its content
                    contentEnd = end;
                }
                // The element added before is a child of this one, all of whose children are known now.
                if (!scan.elements.empty() && children != nullptr)
                {
                    scan.elements.back().sameNamed = find(*children, scan.elements.back().name);
                }
                scan.elements.push_back({ start, contentStart, contentEnd, end, name, index });
            }
        };
        const auto tag = [&](std::size_t start, std::size_t end)
        {
            if (from > start && to < end)
            {
                scan.inTag = true;
            }
        };

        std::size_t i = 0;
        while (i < text.size())
        {
            const std::size_t lt = text.find('<', i);
            if (lt == std::string_view::npos || (lt > from && open.empty()))
            {
                break;  // nothing further on can contain the range
            }
            const std::string_view rest = text.substr(lt);
            if (rest.starts_with("<!--"))
            {
                i = After(text, "-->", lt + 4);
                continue;
            }
            if (rest.starts_with("<![CDATA["))
            {
                i = After(text, "]]>", lt + 9);
                continue;
            }
            if (rest.starts_with("<?"))
            {
                i = After(text, "?>", lt + 2);
                tag(lt, i);
                continue;
            }

            // To the '>', past quoted values; a DOCTYPE's internal subset is in brackets.
            const bool declaration = rest.starts_with("<!");
            std::size_t gt = lt + 1;
            char quote = 0;
            int brackets = 0;
            for (; gt < text.size(); ++gt)
            {
                const char c = text[gt];
                if (quote != 0)
                {
                    if (c == quote)
                    {
                        quote = 0;
                    }
                }
                else if (c == '"' || c == '\'')
                {
                    quote = c;
                }
                else if (declaration && c == '[')
                {
                    ++brackets;
                }
                else if (declaration && c == ']')
                {
                    --brackets;
                }
                else if (c == '>' && brackets <= 0)
                {
                    break;
                }
                else if (c == '<' && !declaration)
                {
                    break;  // a tag without '>': it ends where the next one starts
                }
            }
            const bool closed = gt < text.size() && text[gt] == '>';
            const std::size_t end = closed ? gt + 1 : gt;

            const bool closing = rest.size() > 1 && rest[1] == '/';
            const std::size_t nameStart = lt + (closing ? 2 : 1);
            std::size_t nameEnd = nameStart;
            while (nameEnd < text.size() && IsNameChar(text[nameEnd]))
            {
                ++nameEnd;
            }
            if (declaration || nameEnd == nameStart)
            {
                if (declaration)
                {
                    tag(lt, end);
                    i = end;
                }
                else
                {
                    i = lt + 1;  // a lone '<', e.g. "a < b" in HTML
                }
                continue;
            }
            tag(lt, end);
            const std::string_view name = text.substr(nameStart, nameEnd - nameStart);

            if (closing)
            {
                const auto match = std::find_if(open.rbegin(), open.rend(),
                                                [&](const Open& o) { return EqualNames(o.name, name, html); });
                if (match != open.rend())
                {
                    const auto first = match.base() - 1;  // the matching element
                    for (auto inner = open.end(); inner != first + 1;)
                    {
                        --inner;
                        add(inner->name, inner->index, &inner->children, inner->start, inner->contentStart, lt, lt);
                    }
                    add(first->name, first->index, &first->children, first->start, first->contentStart, lt, end);
                    open.erase(first, open.end());
                }
            }
            else if ((closed && text[gt - 1] == '/') || (html && IsVoidHtmlElement(name)))
            {
                add(name, count(name), nullptr, lt, lt, end, end);
            }
            else
            {
                // HTML: a second li, p, td, ... ends the one before, which has no end tag.
                if (html && !open.empty() && EqualNames(open.back().name, name, true) && EndsBySibling(name))
                {
                    Open& sibling = open.back();
                    add(sibling.name, sibling.index, &sibling.children, sibling.start, sibling.contentStart, lt, lt);
                    open.pop_back();
                }
                const std::size_t index = count(name);
                open.push_back({ name, lt, end, index, {} });
                if (html && (EqualNames(name, "script", true) || EqualNames(name, "style", true)))
                {
                    // Raw text: to the end tag, whatever is in between.
                    std::size_t next = end;
                    for (;;)
                    {
                        next = text.find("</", next);
                        if (next == std::string_view::npos ||
                            EqualNames(text.substr(next + 2, name.size()), name, true))
                        {
                            break;
                        }
                        next += 2;
                    }
                    i = next == std::string_view::npos ? text.size() : next;
                    continue;
                }
            }
            i = end;
        }

        // Elements without an end tag end with the text.
        for (auto it = open.rbegin(); it != open.rend(); ++it)
        {
            add(it->name, it->index, &it->children, it->start, it->contentStart, text.size(), text.size());
        }
        return scan;
    }
}

namespace
{
    /// @brief Offset after the '>' of the tag that starts at @p lt, quoted values skipped; or the text's end.
    [[nodiscard]] std::size_t TagEnd(std::string_view text, std::size_t lt) noexcept
    {
        char quote = 0;
        for (std::size_t i = lt + 1; i < text.size(); ++i)
        {
            const char c = text[i];
            if (quote != 0)
            {
                quote = c == quote ? 0 : quote;
            }
            else if (c == '"' || c == '\'')
            {
                quote = c;
            }
            else if (c == '>')
            {
                return i + 1;
            }
            else if (c == '<')
            {
                return i;
            }
        }
        return text.size();
    }

    /**
     * @brief The name of the attribute of the start tag [@p lt, @p tagEnd) at @p offset,
     *        on its name, its '=' or its value; empty if there is none.
     */
    [[nodiscard]] std::string_view AttributeAt(std::string_view text, std::size_t lt, std::size_t tagEnd,
                                               std::size_t offset) noexcept
    {
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        std::size_t i = lt + 1;
        while (i < tagEnd && IsNameChar(text[i]))
        {
            ++i;  // the element's name
        }
        while (i < tagEnd)
        {
            if (!IsNameChar(text[i]))
            {
                ++i;  // space, '/', '>'
                continue;
            }
            const std::size_t nameStart = i;
            while (i < tagEnd && IsNameChar(text[i]))
            {
                ++i;
            }
            const std::string_view name = text.substr(nameStart, i - nameStart);
            std::size_t j = i;
            while (j < tagEnd && space(text[j]))
            {
                ++j;
            }
            if (j < tagEnd && text[j] == '=')
            {
                ++j;
                while (j < tagEnd && space(text[j]))
                {
                    ++j;
                }
                if (j < tagEnd && (text[j] == '"' || text[j] == '\''))
                {
                    const std::size_t close = text.find(text[j], j + 1);
                    j = close == std::string_view::npos || close >= tagEnd ? tagEnd : close + 1;
                }
                else
                {
                    while (j < tagEnd && !space(text[j]) && text[j] != '>')
                    {
                        ++j;  // unquoted, as HTML allows
                    }
                }
                i = j;
            }
            if (offset >= nameStart && offset < i)
            {
                return name;
            }
        }
        return {};
    }

    /**
     * @brief XPath to the innermost of @p scan's elements, e.g. @c /catalog/book[2]/title;
     *        with @c /@name if @p offset is on an attribute of its start tag.
     *
     * A position only where siblings have the same name; the root has none.
     */
    [[nodiscard]] std::string ElementXPath(std::string_view text, const MarkupScan& scan, std::size_t offset)
    {
        std::string path;
        for (auto it = scan.elements.rbegin(); it != scan.elements.rend(); ++it)
        {
            path += '/';
            path += it->name;
            if (it->sameNamed > 1)
            {
                path += std::format("[{}]", it->index);
            }
        }
        if (scan.inTag && !scan.elements.empty())
        {
            const ElementOffsets& element = scan.elements.front();
            const std::size_t tagEnd = TagEnd(text, element.start);
            if (offset > element.start && offset < tagEnd)
            {
                const std::string_view attribute = AttributeAt(text, element.start, tagEnd, offset);
                if (!attribute.empty() && !attribute.starts_with("xmlns"))
                {
                    path += "/@";
                    path += attribute;
                }
            }
        }
        return path;
    }

    /// @brief Appends code point @p cp to @p out as UTF-8.
    void AppendUtf8(std::string& out, char32_t cp)
    {
        if (cp < 0x80)
        {
            out += static_cast<char>(cp);
        }
        else if (cp < 0x800)
        {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        else if (cp < 0x10000)
        {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        else
        {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    /// @brief The four hex digits at @p at, or @c std::nullopt.
    [[nodiscard]] std::optional<char32_t> Hex4(std::string_view text, std::size_t at) noexcept
    {
        if (at + 4 > text.size())
        {
            return std::nullopt;
        }
        char32_t value = 0;
        for (std::size_t i = at; i < at + 4; ++i)
        {
            const char c = text[i];
            const int digit = c >= '0' && c <= '9'   ? c - '0'
                              : c >= 'a' && c <= 'f' ? c - 'a' + 10
                              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                     : -1;
            if (digit < 0)
            {
                return std::nullopt;
            }
            value = value * 16 + static_cast<char32_t>(digit);
        }
        return value;
    }

    /**
     * @brief The JSON string whose opening quote is at @p open, unescaped, as UTF-8.
     * @param[out] end After the closing quote, or the text's end if it has none.
     */
    [[nodiscard]] std::string JsonString(std::string_view text, std::size_t open, std::size_t& end)
    {
        std::string value;
        std::size_t i = open + 1;
        while (i < text.size() && text[i] != '"')
        {
            if (text[i] != '\\' || i + 1 >= text.size())
            {
                value += text[i++];
                continue;
            }
            const char escaped = text[i + 1];
            i += 2;
            switch (escaped)
            {
            case 'b': value += '\b'; break;
            case 'f': value += '\f'; break;
            case 'n': value += '\n'; break;
            case 'r': value += '\r'; break;
            case 't': value += '\t'; break;
            case 'u':
                if (std::optional<char32_t> cp = Hex4(text, i))
                {
                    i += 4;
                    // A surrogate pair is one code point.
                    if (*cp >= 0xD800 && *cp < 0xDC00 && text.substr(i, 2) == "\\u")
                    {
                        if (const std::optional<char32_t> low = Hex4(text, i + 2); low && *low >= 0xDC00 && *low < 0xE000)
                        {
                            cp = 0x10000 + ((*cp - 0xD800) << 10) + (*low - 0xDC00);
                            i += 6;
                        }
                    }
                    AppendUtf8(value, *cp);
                }
                else
                {
                    value += 'u';
                }
                break;
            default:  // '"', '\\', '/'
                value += escaped;
                break;
            }
        }
        end = i < text.size() ? i + 1 : i;
        return value;
    }

    /// @brief @c true if @p key can follow '?' as it is: an NCName (non-ASCII taken as letters).
    [[nodiscard]] bool IsNcName(std::string_view key) noexcept
    {
        if (key.empty())
        {
            return false;
        }
        const auto letter = [](char c)
        {
            const auto u = static_cast<unsigned char>(c);
            return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || c == '_' || u >= 0x80;
        };
        return letter(key.front()) &&
               std::all_of(key.begin() + 1, key.end(), [&](char c)
                           { return letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; });
    }

    /**
     * @brief XPath 3.1 lookups from the JSON value of @p text to the value at
     *        @p offset, e.g. @c ?store?book?2?title; @c . for the whole value.
     *
     * A tolerant scan, not a parser: strings, brackets, commas and colons.
     * The caret on a key, or in front of it on its line, stands for that
     * member's value; in front of an array item for that item. Array
     * positions count from 1; keys that are no NCName are string literals,
     * @c ?("first name").
     */
    [[nodiscard]] std::string JsonXPath(std::string_view text, std::size_t offset)
    {
        struct Frame
        {
            bool object = false;
            std::string key;
            bool hasKey = false;     ///< Object: a key was read since '{' or the last ','.
            std::size_t index = 0;   ///< Array: items begun so far.
            bool inItem = false;     ///< Array: an item has begun since '[' or the last ','.
        };
        std::vector<Frame> frames;
        // A value starts: in an array, the next item.
        const auto value = [&]
        {
            if (!frames.empty() && !frames.back().object && !frames.back().inItem)
            {
                ++frames.back().index;
                frames.back().inItem = true;
            }
        };

        std::size_t i = 0;
        while (i < offset && i < text.size())
        {
            const char c = text[i];
            switch (c)
            {
            case '"':
            {
                std::size_t end = 0;
                std::string string = JsonString(text, i, end);
                if (!frames.empty() && frames.back().object && !frames.back().hasKey)
                {
                    frames.back().key = std::move(string);
                    frames.back().hasKey = true;
                }
                else
                {
                    value();
                }
                i = end;  // a caret in the string: past it
                continue;
            }
            case '{':
            case '[':
                value();
                frames.emplace_back().object = c == '{';
                break;
            case '}':
            case ']':
                if (!frames.empty())
                {
                    frames.pop_back();
                }
                break;
            case ',':
                if (!frames.empty())
                {
                    frames.back().hasKey = false;
                    frames.back().inItem = false;
                }
                break;
            case ':':
            case ' ':
            case '\t':
            case '\r':
            case '\n':
                break;
            default:
                value();  // a number, true, false, null
                break;
            }
            ++i;
        }

        // In front of a key or an item on the same line: that one.
        if (i == offset && !frames.empty())
        {
            std::size_t next = offset;
            while (next < text.size() && (text[next] == ' ' || text[next] == '\t'))
            {
                ++next;
            }
            if (next < text.size())
            {
                Frame& frame = frames.back();
                const char c = text[next];
                if (frame.object && !frame.hasKey && c == '"')
                {
                    std::size_t end = 0;
                    frame.key = JsonString(text, next, end);
                    frame.hasKey = true;
                }
                else if (!frame.object && !frame.inItem && c != ']' && c != ',' && c != '\r' && c != '\n')
                {
                    ++frame.index;
                    frame.inItem = true;
                }
            }
        }

        std::string path;
        for (const Frame& frame : frames)
        {
            if (frame.object && frame.hasKey)
            {
                if (IsNcName(frame.key))
                {
                    path += '?' + frame.key;
                }
                else
                {
                    path += "?(\"";
                    for (const char c : frame.key)
                    {
                        path += c;
                        if (c == '"')
                        {
                            path += '"';  // doubled in an XPath string literal
                        }
                    }
                    path += "\")";
                }
            }
            else if (!frame.object && frame.inItem)
            {
                path += std::format("?{}", frame.index);
            }
            else
            {
                break;  // at the container itself
            }
        }
        return path.empty() ? "." : path;
    }
}

std::optional<CodeWindow::Enclosure> CodeWindow::StringLiteralAtSelection() const
{
    if (m_editor(SCI_GETSELECTIONS) != 1)
    {
        return std::nullopt;
    }
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
    if (m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end)) != line)
    {
        return std::nullopt;
    }

    const sptr_t lineStart = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
    const sptr_t lineEnd = m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line));
    const auto* text = reinterpret_cast<const char*>(
        m_editor(SCI_GETRANGEPOINTER, static_cast<uptr_t>(lineStart), lineEnd - lineStart));
    if (text == nullptr)
    {
        return std::nullopt;
    }

    // Byte offsets, like Scintilla's positions; quotes and backslashes are ASCII in UTF-8.
    const std::string_view lineText(text, static_cast<std::size_t>(lineEnd - lineStart));
    const auto from = static_cast<std::size_t>(start - lineStart);
    const auto to = static_cast<std::size_t>(end - lineStart);
    for (const bool singleQuotes : { false, true })
    {
        if (const std::optional<LiteralOffsets> found = FindStringLiteral(lineText, from, to, singleQuotes))
        {
            return Enclosure{ lineStart + static_cast<sptr_t>(found->open),
                                  lineStart + static_cast<sptr_t>(found->end),
                                  lineStart + static_cast<sptr_t>(found->open) + 1,
                                  lineStart + static_cast<sptr_t>(found->close) };
        }
    }
    return std::nullopt;
}

std::vector<CodeWindow::Enclosure> CodeWindow::ElementsAtSelection(bool& inTag) const
{
    inTag = false;
    if ((m_language != Language::Xml && m_language != Language::Html) || m_editor(SCI_GETSELECTIONS) != 1)
    {
        return {};
    }
    const auto* text = reinterpret_cast<const char*>(m_editor(SCI_GETCHARACTERPOINTER));
    if (text == nullptr)
    {
        return {};
    }

    // Byte offsets, like Scintilla's positions; the markup's characters are ASCII in UTF-8.
    const std::string_view document(text, static_cast<std::size_t>(m_editor(SCI_GETLENGTH)));
    const auto from = static_cast<std::size_t>(m_editor(SCI_GETSELECTIONSTART));
    const auto to = static_cast<std::size_t>(m_editor(SCI_GETSELECTIONEND));
    const MarkupScan scan = ScanMarkup(document, from, to, m_language == Language::Html);
    inTag = scan.inTag;

    std::vector<Enclosure> elements;
    elements.reserve(scan.elements.size());
    for (const ElementOffsets& element : scan.elements)
    {
        elements.push_back({ static_cast<sptr_t>(element.start), static_cast<sptr_t>(element.end),
                             static_cast<sptr_t>(element.contentStart), static_cast<sptr_t>(element.contentEnd) });
    }
    return elements;
}

std::optional<CodeWindow::ElementPath> CodeWindow::XPathAtSelection() const
{
    const bool json = m_language == Language::Json;
    if ((!json && m_language != Language::Xml) || m_editor(SCI_GETSELECTIONS) != 1)
    {
        return std::nullopt;
    }
    const auto* text = reinterpret_cast<const char*>(m_editor(SCI_GETCHARACTERPOINTER));
    if (text == nullptr)
    {
        return std::nullopt;
    }

    // Byte offsets, like Scintilla's positions; the syntax is ASCII in UTF-8.
    const std::string_view document(text, static_cast<std::size_t>(m_editor(SCI_GETLENGTH)));
    const auto from = static_cast<std::size_t>(m_editor(SCI_GETSELECTIONSTART));
    const auto to = static_cast<std::size_t>(m_editor(SCI_GETSELECTIONEND));
    std::string path;
    if (json)
    {
        path = JsonXPath(document, from);
    }
    else
    {
        path = ElementXPath(document, ScanMarkup(document, from, to, false), from);
        if (path.empty())
        {
            return std::nullopt;  // before or after the root element
        }
    }
    return ElementPath{ FromUtf8(path), json };
}

CodeWindow::ContentKind CodeWindow::ContentAtSelection() const
{
    bool inTag = false;
    const std::vector<Enclosure> elements = ElementsAtSelection(inTag);
    // In markup, quotes count only in tags: in text they are just characters.
    const bool markup = m_language == Language::Xml || m_language == Language::Html;
    if ((!markup || inTag) && StringLiteralAtSelection())
    {
        return ContentKind::String;
    }
    return elements.empty() ? ContentKind::None : ContentKind::Element;
}

void CodeWindow::SelectRange(sptr_t from, sptr_t to)
{
    // The caret at the start: a long string is shown from its beginning.
    m_editor(SCI_SETSELECTION, static_cast<uptr_t>(from), to);
    m_editor(SCI_SCROLLCARET);
    NotifySelection();
}

bool CodeWindow::SelectContent(bool expand)
{
    bool inTag = false;
    const std::vector<Enclosure> elements = ElementsAtSelection(inTag);
    const bool markup = m_language == Language::Xml || m_language == Language::Html;
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);

    if (const std::optional<Enclosure> literal = (!markup || inTag) ? StringLiteralAtSelection() : std::nullopt)
    {
        sptr_t from = literal->contentStart;
        sptr_t to = literal->contentEnd;
        if (expand && start == from && end == to)
        {
            from = literal->start;
            to = literal->end;
        }
        if (start != from || end != to)
        {
            SelectRange(from, to);
            return true;
        }
        if (!expand)
        {
            return false;
        }
        // The attribute value with its quotes: on to the element of the tag.
    }

    // From the innermost element outwards: its content, then the whole element.
    for (const Enclosure& element : elements)
    {
        if (start >= element.contentStart && end <= element.contentEnd)
        {
            if (start != element.contentStart || end != element.contentEnd)
            {
                SelectRange(element.contentStart, element.contentEnd);
                return true;
            }
            if (!expand)
            {
                return false;
            }
            if (element.start != element.contentStart || element.end != element.contentEnd)
            {
                SelectRange(element.start, element.end);
                return true;
            }
            continue;  // no content of its own: on to the parent
        }
        if (expand && start == element.start && end == element.end)
        {
            continue;  // the whole element: on to the parent's content
        }
        // In a tag, or across one.
        SelectRange(element.contentStart, element.contentEnd);
        return true;
    }
    return false;
}

namespace
{
    /// @brief The line of @p end: a selection ending at a line start belongs to the line before.
    sptr_t LastSelectedLine(const Sci& sci, sptr_t start, sptr_t end)
    {
        sptr_t line = sci(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end));
        if (end > start && line > 0 && sci(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line)) == end)
        {
            --line;
        }
        return line;
    }

    /// @brief @c true if @p line holds nothing but white space.
    bool IsBlankLine(const Sci& sci, sptr_t line)
    {
        const sptr_t from = sci(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
        const sptr_t to = sci(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line));
        for (sptr_t position = from; position < to; ++position)
        {
            const char c = static_cast<char>(sci(SCI_GETCHARAT, static_cast<uptr_t>(position)));
            if (c != ' ' && c != '\t' && c != '\f' && c != '\v')
            {
                return false;
            }
        }
        return true;
    }

    /// @brief The paragraph's first and last line around the lines @p first to @p last.
    std::pair<sptr_t, sptr_t> ParagraphLines(const Sci& sci, sptr_t first, sptr_t last)
    {
        // On a blank line the paragraph is that line.
        if (first == last && IsBlankLine(sci, first))
        {
            return { first, last };
        }
        const sptr_t lines = sci(SCI_GETLINECOUNT);
        while (first > 0 && !IsBlankLine(sci, first - 1))
        {
            --first;
        }
        while (last + 1 < lines && !IsBlankLine(sci, last + 1))
        {
            ++last;
        }
        return { first, last };
    }

    bool IsSpace(char c) noexcept
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
    }

    bool EndsSentence(char c) noexcept
    {
        return c == '.' || c == '!' || c == '?';
    }

    /// @brief Closing quotes and brackets may follow the full stop: "So." or (so.)
    bool ClosesSentence(char c) noexcept
    {
        return c == '"' || c == '\'' || c == ')' || c == ']';
    }
}

void CodeWindow::SelectLine()
{
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    const sptr_t first = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
    const sptr_t last = LastSelectedLine(m_editor, start, end);
    SelectRange(m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(first)),
                m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(last)));
}

void CodeWindow::SelectParagraph()
{
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    const auto [first, last] = ParagraphLines(m_editor, m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start)),
                                              LastSelectedLine(m_editor, start, end));
    SelectRange(m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(first)),
                m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(last)));
}

void CodeWindow::SelectSentence()
{
    // Within the paragraph: a blank line ends every sentence.
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    const auto [first, last] = ParagraphLines(m_editor, m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start)),
                                              LastSelectedLine(m_editor, start, end));
    const sptr_t base = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(first));
    const std::string text = TextRange(m_editor, base, m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(last)));
    const std::size_t length = text.size();
    const std::size_t a = static_cast<std::size_t>(std::clamp<sptr_t>(start - base, 0, static_cast<sptr_t>(length)));
    const std::size_t b = static_cast<std::size_t>(std::clamp<sptr_t>(end - base, 0, static_cast<sptr_t>(length)));

    // Index after the end of the sentence the full stop at @p i ends, or npos.
    auto sentenceEnd = [&](std::size_t i) -> std::size_t
    {
        if (!EndsSentence(text[i]))
        {
            return std::string::npos;
        }
        std::size_t after = i + 1;
        while (after < length && (EndsSentence(text[after]) || ClosesSentence(text[after])))
        {
            ++after;  // "?!", "..." and closing quotes belong to it
        }
        return after == length || IsSpace(text[after]) ? after : std::string::npos;
    };

    // Back from the selection to the end of the sentence before.
    std::size_t from = 0;
    for (std::size_t i = a; i > 0; --i)
    {
        const std::size_t after = sentenceEnd(i - 1);
        if (after != std::string::npos && after <= a)
        {
            from = after;
            break;
        }
    }
    while (from < a && IsSpace(text[from]))
    {
        ++from;
    }

    // On from the selection's end to the end of its sentence.
    std::size_t to = length;
    for (std::size_t i = b > from ? b - 1 : from; i < length; ++i)
    {
        if (const std::size_t after = sentenceEnd(i); after != std::string::npos && after >= b)
        {
            to = after;
            break;
        }
    }
    while (to > std::max(from, b) && IsSpace(text[to - 1]))
    {
        --to;
    }
    SelectRange(base + static_cast<sptr_t>(from), base + static_cast<sptr_t>(to));
}

bool CodeWindow::HasSelection() const
{
    return m_editor(SCI_GETSELECTIONEMPTY) == 0;
}

std::wstring CodeWindow::SelectedText() const
{
    // Like Scintilla's own copy: several selections (a rectangle, Ctrl+click)
    // in text order, one per line.
    std::vector<Match> ranges;
    const sptr_t count = m_editor(SCI_GETSELECTIONS);
    for (sptr_t i = 0; i < count; ++i)
    {
        const sptr_t start = m_editor(SCI_GETSELECTIONNSTART, static_cast<uptr_t>(i));
        const sptr_t end = m_editor(SCI_GETSELECTIONNEND, static_cast<uptr_t>(i));
        if (end > start)
        {
            ranges.emplace_back(start, end);
        }
    }
    std::sort(ranges.begin(), ranges.end());

    std::string text;
    for (const auto& [start, end] : ranges)
    {
        if (!text.empty())
        {
            text += "\r\n";
        }
        if (!m_linesFiltered)
        {
            text += TextRange(m_editor, start, end);
            continue;
        }

        // Filtered: only what is shown, the hidden lines are left out.
        const sptr_t first = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
        const sptr_t last = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end));
        for (sptr_t line = first; line <= last; ++line)
        {
            if (m_editor(SCI_GETLINEVISIBLE, static_cast<uptr_t>(line)) != 0)
            {
                // With the line end, so the shown lines stay apart.
                const sptr_t from = std::max(start, m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line)));
                const sptr_t to = line < last ? m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line + 1)) : end;
                text += TextRange(m_editor, from, to);
            }
        }
    }
    return FromUtf8(text);
}

void CodeWindow::SelectAll()
{
    m_editor(SCI_SELECTALL);
}

void CodeWindow::Focus() const
{
    SetFocus(m_editor.Window());
}

bool CodeWindow::Contains(HWND hwnd) const noexcept
{
    return hwnd != nullptr && (hwnd == m_hwnd || IsChild(m_hwnd, hwnd));
}

void CodeWindow::SetFoldedLevels(unsigned levels)
{
    m_foldedLevels = levels & kAllFoldLevels;
    ApplyFoldedLevels();
    m_editor(SCI_SCROLLCARET);
}

void CodeWindow::ApplyFoldedLevels()
{
    m_foldableLevels = 0;
    if (!HasLexer(m_language) || m_text.empty())
    {
        return;
    }

    // The fold points of the whole text, then a defined state: all open,
    // and the headers of the chosen levels closed.
    m_editor(SCI_COLOURISE, 0, -1);
    m_editor(SCI_FOLDALL, SC_FOLDACTION_EXPAND);

    // The depth of a block is the number of blocks it is nested in, plus one.
    // Not the fold level itself: lexers that fold by indentation (Python,
    // YAML) use the indentation in columns as the level, so the levels of
    // nested blocks are 0, 4, 8 rather than 0, 1, 2.
    std::vector<sptr_t> open;  // levels of the enclosing headers
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    for (sptr_t line = 0; line < lines; ++line)
    {
        const sptr_t level = m_editor(SCI_GETFOLDLEVEL, static_cast<uptr_t>(line));
        if ((level & SC_FOLDLEVELHEADERFLAG) == 0)
        {
            continue;
        }
        const sptr_t number = level & SC_FOLDLEVELNUMBERMASK;
        while (!open.empty() && open.back() >= number)
        {
            open.pop_back();
        }
        open.push_back(number);
        const auto depth = static_cast<sptr_t>(open.size());
        if (depth > kFoldLevels)
        {
            continue;
        }

        const unsigned bit = 1u << (depth - 1);
        m_foldableLevels |= bit;
        if ((m_foldedLevels & bit) != 0 && !m_linesFiltered)
        {
            m_editor(SCI_FOLDLINE, static_cast<uptr_t>(line), SC_FOLDACTION_CONTRACT);
        }
    }

    // FOLDALL showed all lines again; the filter keeps the folds open.
    if (m_linesFiltered)
    {
        HideUnmatchedLines();
    }

    m_viewFirst = m_viewLast = -1;
    UpdateMiniMapView();
}

void CodeWindow::UpdateLineNumberWidth()
{
    // Room for the digits of the last line, at least three.
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    std::string digits = "_9";
    for (sptr_t n = std::max<sptr_t>(lines, 100); n >= 10; n /= 10)
    {
        digits += '9';
    }
    const sptr_t width = m_editor(SCI_TEXTWIDTH, STYLE_LINENUMBER, digits.c_str());
    m_editor(SCI_SETMARGINWIDTHN, 0, width);
}

void CodeWindow::UpdateMiniMapView()
{
    if (!m_miniMapVisible || !m_miniMap)
    {
        return;
    }

    const sptr_t lineCount = m_editor(SCI_GETLINECOUNT);
    const sptr_t firstVisible = m_editor(SCI_GETFIRSTVISIBLELINE);
    const sptr_t onScreen = std::max<sptr_t>(1, m_editor(SCI_LINESONSCREEN));
    const sptr_t first = std::min(m_editor(SCI_DOCLINEFROMVISIBLE, static_cast<uptr_t>(firstVisible)), lineCount - 1);
    const sptr_t last = std::min(m_editor(SCI_DOCLINEFROMVISIBLE, static_cast<uptr_t>(firstVisible + onScreen - 1)),
                                 lineCount - 1);

    if (first != m_viewFirst || last != m_viewLast)
    {
        m_miniMap(SCI_MARKERDELETEALL, kViewMarker);
        for (sptr_t line = first; line <= last; ++line)
        {
            m_miniMap(SCI_MARKERADD, static_cast<uptr_t>(line), kViewMarker);
        }
        m_viewFirst = first;
        m_viewLast = last;
    }

    // While the user drags on the minimap it stays put under the mouse.
    if (m_dragging)
    {
        return;
    }

    // Scrolled in proportion, so the shaded part reaches both ends.
    const sptr_t miniOnScreen = std::max<sptr_t>(1, m_miniMap(SCI_LINESONSCREEN));
    sptr_t top = 0;
    if (lineCount > miniOnScreen)
    {
        const sptr_t span = last - first + 1;
        const sptr_t rest = std::max<sptr_t>(1, lineCount - span);
        top = std::clamp<sptr_t>(first * (lineCount - miniOnScreen) / rest, 0, lineCount - miniOnScreen);
    }
    m_miniMap(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(top));
    m_miniMap(SCI_SETXOFFSET, 0);
}

void CodeWindow::ScrollToMiniMapPoint(POINT client)
{
    const sptr_t position = m_miniMap(SCI_POSITIONFROMPOINT, static_cast<uptr_t>(std::max(0L, client.x)),
                                      static_cast<sptr_t>(std::max(0L, client.y)));
    const sptr_t line = m_miniMap(SCI_LINEFROMPOSITION, static_cast<uptr_t>(position));

    // Centre the line in the editor.
    const sptr_t visible = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line));
    const sptr_t onScreen = m_editor(SCI_LINESONSCREEN);
    m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<sptr_t>(0, visible - onScreen / 2)));
}

void CodeWindow::HighlightBraces()
{
    auto isBrace = [&](sptr_t position)
    {
        const int c = static_cast<int>(m_editor(SCI_GETCHARAT, static_cast<uptr_t>(position)));
        return c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}';
    };

    sptr_t caret = m_editor(SCI_GETCURRENTPOS);
    if (!isBrace(caret) && caret > 0 && isBrace(caret - 1))
    {
        --caret;
    }
    if (!isBrace(caret))
    {
        m_editor(SCI_BRACEHIGHLIGHT, static_cast<uptr_t>(-1), -1);
        return;
    }

    const sptr_t match = m_editor(SCI_BRACEMATCH, static_cast<uptr_t>(caret), 0);
    if (match < 0)
    {
        m_editor(SCI_BRACEBADLIGHT, static_cast<uptr_t>(caret));
    }
    else
    {
        m_editor(SCI_BRACEHIGHLIGHT, static_cast<uptr_t>(caret), match);
    }
}

void CodeWindow::HighlightSelectedWord()
{
    const sptr_t length = m_editor(SCI_GETLENGTH);
    m_editor(SCI_SETINDICATORCURRENT, kWordIndicator);
    m_editor(SCI_INDICATORCLEARRANGE, 0, length);

    // One selection, one word, on one line: mark the other occurrences.
    if (m_editor(SCI_GETSELECTIONS) != 1 || length > kMaxWordHighlightLength)
    {
        return;
    }
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    if (end - start < 2 || end - start > 200 ||
        m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start)) !=
            m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end)) ||
        m_editor(SCI_ISRANGEWORD, static_cast<uptr_t>(start), end) == 0)
    {
        return;
    }

    const std::string word = TextRange(m_editor, start, end);
    m_editor(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE | SCFIND_WHOLEWORD);
    sptr_t position = 0;
    for (int count = 0; count < 5000; ++count)
    {
        m_editor(SCI_SETTARGETRANGE, static_cast<uptr_t>(position), length);
        if (m_editor(SCI_SEARCHINTARGET, word.size(), word.c_str()) < 0)
        {
            break;
        }
        const sptr_t from = m_editor(SCI_GETTARGETSTART);
        const sptr_t to = m_editor(SCI_GETTARGETEND);
        m_editor(SCI_INDICATORFILLRANGE, static_cast<uptr_t>(from), to - from);
        position = to;
    }
}

void CodeWindow::NotifySelection()
{
    const bool selected = HasSelection();
    if (selected != m_hadSelection)
    {
        m_hadSelection = selected;
        SendMessageW(GetParent(m_hwnd), WM_CODE_SELECTION_CHANGED, selected ? TRUE : FALSE, 0);
    }
}

// --- Status bar ----------------------------------------------------------------

sptr_t CodeWindow::CharacterIndex(sptr_t position) const
{
    // The index gives the characters before the line; the rest of the way
    // is counted within the line.
    const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(position));
    const sptr_t lineStart = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
    return m_editor(SCI_INDEXPOSITIONFROMLINE, static_cast<uptr_t>(line), SC_LINECHARACTERINDEX_UTF32) +
           m_editor(SCI_COUNTCHARACTERS, static_cast<uptr_t>(lineStart), position);
}

void CodeWindow::UpdateStatusBar()
{
    // Line and column counted from 1, the column in characters (a tab is
    // one), as VS Code and Visual Studio show them.
    struct LineColumn
    {
        sptr_t line;
        sptr_t column;
    };
    auto lineColumn = [&](sptr_t position)
    {
        const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(position));
        const sptr_t lineStart = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
        return LineColumn{ line + 1, m_editor(SCI_COUNTCHARACTERS, static_cast<uptr_t>(lineStart), position) + 1 };
    };
    auto plural = [](sptr_t count, const wchar_t* one, const wchar_t* many)
    {
        return std::format(L"{} {}", count, count == 1 ? one : many);
    };

    // All selections together: a rectangle or Ctrl+click makes several.
    sptr_t first = -1;
    sptr_t last = -1;
    sptr_t characters = 0;
    sptr_t lines = 0;
    sptr_t ranges = 0;
    const sptr_t count = m_editor(SCI_GETSELECTIONS);
    for (sptr_t i = 0; i < count; ++i)
    {
        const sptr_t start = m_editor(SCI_GETSELECTIONNSTART, static_cast<uptr_t>(i));
        const sptr_t end = m_editor(SCI_GETSELECTIONNEND, static_cast<uptr_t>(i));
        if (end <= start)
        {
            continue;
        }
        ++ranges;
        first = first < 0 ? start : std::min(first, start);
        last = std::max(last, end);
        characters += CharacterIndex(end) - CharacterIndex(start);

        // A selection that ends at the start of a line does not span it.
        const sptr_t startLine = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
        const sptr_t endLine = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end));
        const bool endsAtLineStart =
            endLine > startLine && m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine)) == end;
        lines += endLine - startLine + (endsAtLineStart ? 0 : 1);
    }

    std::wstring position;
    if (ranges == 0)
    {
        const LineColumn caret = lineColumn(m_editor(SCI_GETCURRENTPOS));
        position = std::format(L"Ln {}, Col {}", caret.line, caret.column);
    }
    else
    {
        const LineColumn from = lineColumn(first);
        const LineColumn to = lineColumn(last);
        position = from.line == to.line
                       ? std::format(L"Ln {}, Col {}\u2013{}", from.line, from.column, to.column)
                       : std::format(L"Ln {}, Col {} \u2013 Ln {}, Col {}", from.line, from.column, to.line,
                                     to.column);
        position += L"   (";
        if (ranges > 1)
        {
            position += plural(ranges, L"selection", L"selections") + L", ";
        }
        position += plural(characters, L"character", L"characters") + L", " + plural(lines, L"line", L"lines") + L")";
    }

    std::wstring tabWidth = std::format(L"Tab size: {}", m_editor(SCI_GETTABWIDTH));
    std::wstring language = LanguageName(m_language);
    // As LogViewer shows it; relative to the normal font size, see ZoomPercent.
    std::wstring zoom = std::format(L"Zoom {}%", ZoomPercent());
    const bool zoomed = Zoom() != 0;

    if (position != m_statusPosition || tabWidth != m_statusTabWidth || language != m_statusLanguage ||
        zoom != m_statusZoom || zoomed != m_statusZoomed)
    {
        m_statusPosition = std::move(position);
        m_statusTabWidth = std::move(tabWidth);
        m_statusLanguage = std::move(language);
        m_statusZoom = std::move(zoom);
        m_statusZoomed = zoomed;
        const RECT bar = StatusBarRect();
        InvalidateRect(m_hwnd, &bar, FALSE);
    }
}

RECT CodeWindow::StatusBarRect() const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    client.top = std::max(client.top, client.bottom - m_statusHeight);
    return client;
}

void CodeWindow::PaintStatusBar(HDC hdc) const
{
    m_tabWidthField = RECT{};
    m_languageField = RECT{};
    m_zoomField = RECT{};
    const RECT bar = StatusBarRect();
    if (IsRectEmpty(&bar))
    {
        return;
    }

    const Palette& colours = Theme::Colors();
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int pad = Scale(kStatusPadding, dpi);

    // Painted off screen, so the texts do not flicker while the caret moves.
    HDC memory = CreateCompatibleDC(hdc);
    HBITMAP bitmap = memory != nullptr ? CreateCompatibleBitmap(hdc, bar.right - bar.left, bar.bottom - bar.top)
                                       : nullptr;
    if (bitmap == nullptr)
    {
        if (memory != nullptr)
        {
            DeleteDC(memory);
        }
        return;
    }
    HGDIOBJ previousBitmap = SelectObject(memory, bitmap);
    HGDIOBJ previousFont = SelectObject(memory, m_findFont);

    RECT area{ 0, 0, bar.right - bar.left, bar.bottom - bar.top };
    FillRect(memory, &area, Theme::Brush(colours.face));
    RECT topLine{ 0, 0, area.right, 1 };
    FillRect(memory, &topLine, Theme::Brush(colours.shadow));

    SetBkMode(memory, TRANSPARENT);
    SetTextColor(memory, colours.faceText);
    constexpr UINT kFormat = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;

    // The fields on the right first, from the outside in; the position gets
    // what is left and is shortened with an ellipsis if need be.
    RECT text{ pad, 1, area.right - pad, area.bottom };
    const int separatorInset = Scale(4, dpi);
    for (const std::wstring* field : { &m_statusZoom, &m_statusLanguage, &m_statusTabWidth })
    {
        SIZE size{};
        GetTextExtentPoint32W(memory, field->c_str(), static_cast<int>(field->size()), &size);
        RECT fieldRect = text;
        fieldRect.left = std::max(text.left, text.right - size.cx);
        // The zoom dimmed at 100 %, as in LogViewer: there is nothing to reset.
        const bool dimmed = field == &m_statusZoom && !m_statusZoomed;
        SetTextColor(memory, dimmed ? colours.grayText : colours.faceText);
        DrawTextW(memory, field->c_str(), static_cast<int>(field->size()), &fieldRect, kFormat | DT_RIGHT);
        SetTextColor(memory, colours.faceText);

        // The whole height and the padding count as the field.
        const RECT hit{ bar.left + fieldRect.left - pad, bar.top, bar.left + fieldRect.right + pad, bar.bottom };
        if (field == &m_statusTabWidth)
        {
            m_tabWidthField = hit;
        }
        else if (field == &m_statusLanguage)
        {
            m_languageField = hit;
        }
        else if (field == &m_statusZoom)
        {
            m_zoomField = hit;
        }

        const int separatorX = fieldRect.left - pad;
        if (separatorX > text.left)
        {
            RECT separator{ separatorX, area.top + separatorInset, separatorX + 1, area.bottom - separatorInset };
            FillRect(memory, &separator, Theme::Brush(colours.shadow));
        }
        text.right = std::max<long>(text.left, separatorX - pad);
    }
    DrawTextW(memory, m_statusPosition.c_str(), static_cast<int>(m_statusPosition.size()), &text,
              kFormat | DT_LEFT | DT_END_ELLIPSIS);

    BitBlt(hdc, bar.left, bar.top, area.right, area.bottom, memory, 0, 0, SRCCOPY);

    SelectObject(memory, previousFont);
    SelectObject(memory, previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

void CodeWindow::OnNotify(const SCNotification& notification)
{
    if (notification.nmhdr.hwndFrom != m_editor.Window())
    {
        return;
    }

    switch (notification.nmhdr.code)
    {
    case SCN_UPDATEUI:
        if ((notification.updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT)) != 0)
        {
            HighlightBraces();
            HighlightSelectedWord();
            NotifySelection();
            UpdateStatusBar();
        }
        // The grippers follow the selection and the scrolling.
        UpdateTouchHandles();
        // Scrolling, but also folding, which hides lines.
        UpdateMiniMapView();
        if ((notification.updated & SC_UPDATE_V_SCROLL) != 0)
        {
            SendMessageW(GetParent(m_hwnd), WM_CODE_SCROLLED, 0, 0);
        }
        // Scintilla reports it when it paints, maybe long after SelectLines; the place it put is not news.
        if ((notification.updated & SC_UPDATE_SELECTION) != 0 && !SelectionPlaced())
        {
            SendMessageW(GetParent(m_hwnd), WM_CODE_SELECTION_MOVED, 0, 0);
        }
        break;

    case SCN_MODIFIED:
        if (!m_loading && (notification.modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) != 0)
        {
            OnTextEdited();
        }
        break;

    case SCN_DOUBLECLICK:
        // Filtered: the whole text at the same place; there, back again.
        if (m_linesFiltered || m_filterSuspended)
        {
            PostMessageW(m_hwnd, WM_APP_TOGGLE_FILTER, static_cast<WPARAM>(notification.line), 0);
        }
        break;

    case SCN_ZOOM:
        UpdateLineNumberWidth();
        UpdateStatusBar();  // the zoom field, also for Ctrl+wheel and pinch
        SendMessageW(GetParent(m_hwnd), WM_CODE_ZOOM_CHANGED, static_cast<WPARAM>(Zoom()), 0);
        break;

    default:
        break;
    }
}

double CodeWindow::TopLine() const
{
    const sptr_t display = m_editor(SCI_GETFIRSTVISIBLELINE);
    const sptr_t line = m_editor(SCI_DOCLINEFROMVISIBLE, static_cast<uptr_t>(display));
    const sptr_t start = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line));
    const sptr_t wraps = std::max<sptr_t>(1, m_editor(SCI_WRAPCOUNT, static_cast<uptr_t>(line)));
    const double part = std::clamp(static_cast<double>(display - start) / static_cast<double>(wraps), 0.0, 0.999);
    return static_cast<double>(line) + part;
}

void CodeWindow::ScrollTopTo(double line)
{
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    const double target = std::clamp(line, 0.0, static_cast<double>(std::max<sptr_t>(0, lines - 1)));
    const auto whole = static_cast<sptr_t>(target);
    const sptr_t wraps = std::max<sptr_t>(1, m_editor(SCI_WRAPCOUNT, static_cast<uptr_t>(whole)));
    const auto into = static_cast<sptr_t>((target - static_cast<double>(whole)) * static_cast<double>(wraps));
    const sptr_t display = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(whole)) + std::min(into, wraps - 1);
    if (display != m_editor(SCI_GETFIRSTVISIBLELINE))
    {
        m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(display));
    }
}

std::pair<std::size_t, std::size_t> CodeWindow::SelectedLines() const
{
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    const sptr_t first = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
    sptr_t last = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end));
    if (last > first && m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(last)) == end)
    {
        --last;  // up to the start of the next line: that line is not selected
    }
    return { static_cast<std::size_t>(std::max<sptr_t>(0, first)), static_cast<std::size_t>(std::max<sptr_t>(0, last)) };
}

std::pair<sptr_t, sptr_t> CodeWindow::SelectionPositions() const
{
    return { m_editor(SCI_GETANCHOR), m_editor(SCI_GETCURRENTPOS) };
}

void CodeWindow::SelectLines(std::size_t first, std::size_t last, bool caretOnly)
{
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    const sptr_t from = std::clamp<sptr_t>(static_cast<sptr_t>(first), 0, std::max<sptr_t>(0, lines - 1));
    const sptr_t to = std::clamp<sptr_t>(static_cast<sptr_t>(last), from, std::max<sptr_t>(0, lines - 1));
    const sptr_t start = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(from));
    const sptr_t end = caretOnly ? start : m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(to));
    // SETSELECTION does not scroll the caret into view: the scrolling follows the other view on its own.
    m_editor(SCI_SETSELECTION, static_cast<uptr_t>(end), start);
    m_placedSelection = SelectionPositions();
}

bool CodeWindow::SelectionPlaced() const
{
    return SelectionPositions() == m_placedSelection;
}

std::size_t CodeWindow::LineCount() const
{
    return static_cast<std::size_t>(std::max<sptr_t>(1, m_editor(SCI_GETLINECOUNT)));
}

std::size_t CodeWindow::SelectionStartLine() const
{
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    return static_cast<std::size_t>(std::max<sptr_t>(0, m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start))));
}

void CodeWindow::SetZoom(int points)
{
    m_editor(SCI_SETZOOM, static_cast<uptr_t>(std::clamp(points, kMinZoom, kMaxZoom)));
}

int CodeWindow::Zoom() const
{
    return static_cast<int>(m_editor(SCI_GETZOOM));
}

int CodeWindow::ZoomPercent() const
{
    // Scintilla does not draw below 2 points.
    const int normal = std::max(PointSize(), 1);
    const int zoomed = std::max(normal + Zoom(), 2);
    return (zoomed * 100 + normal / 2) / normal;
}

void CodeWindow::OnStatusBarClick(POINT client)
{
    // The zoom: its menu, but only once it is clear that no double click
    // (back to 100 %) follows; an open menu would swallow the second click.
    if (PtInRect(&m_zoomField, client))
    {
        SetTimer(m_hwnd, kZoomMenuTimer, GetDoubleClickTime(), nullptr);
        return;
    }

    // The language: the parent's menu, which knows the automatic choice.
    if (m_languageMenu && PtInRect(&m_languageField, client))
    {
        POINT screen{ m_languageField.left, m_languageField.top };
        ClientToScreen(m_hwnd, &screen);
        SendMessageW(GetParent(m_hwnd), WM_CODE_LANGUAGE_MENU, 0, reinterpret_cast<LPARAM>(&screen));
        return;
    }

    if (!PtInRect(&m_tabWidthField, client))
    {
        return;
    }

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    const int current = TabWidth();
    for (int width = kMinTabWidth; width <= kMaxTabWidth; ++width)
    {
        const std::wstring text = std::format(L"Tab size &{}", width);
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(width), text.c_str());
    }
    if (current >= kMinTabWidth && current <= kMaxTabWidth)
    {
        CheckMenuRadioItem(menu, kMinTabWidth, kMaxTabWidth, static_cast<UINT>(current), MF_BYCOMMAND);
    }

    // Above the field, like the menus of VS Code's status bar.
    POINT screen{ m_tabWidthField.left, m_tabWidthField.top };
    ClientToScreen(m_hwnd, &screen);
    const int chosen = static_cast<int>(TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN |
                                                                        TPM_BOTTOMALIGN | TPM_LEFTBUTTON,
                                                              screen.x, screen.y, m_hwnd));
    DestroyMenu(menu);
    if (chosen != 0 && chosen != current)
    {
        SetTabWidth(chosen);
        SendMessageW(GetParent(m_hwnd), WM_CODE_TAB_WIDTH_CHANGED, static_cast<WPARAM>(chosen), 0);
    }
}

void CodeWindow::ShowZoomMenu()
{
    // The factors in points, as Scintilla zooms; the nearest one, so 75 % of
    // a 9 point font is 78 %, which the status bar then shows.
    static constexpr int kPercents[] = { 50, 75, 100, 150, 200 };
    constexpr UINT kZoomIn = 1;
    constexpr UINT kZoomOut = 2;
    constexpr UINT kFactorBase = 100;  // + the percent
    const int normal = std::max(PointSize(), 1);
    auto pointsFor = [normal](int percent)
    { return std::clamp((normal * (percent - 100) + (percent >= 100 ? 50 : -50)) / 100, kMinZoom, kMaxZoom); };

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    const int zoom = Zoom();
    AppendMenuW(menu, MF_STRING | (zoom < kMaxZoom ? MF_ENABLED : MF_GRAYED), kZoomIn, L"Zoom &in\tCtrl++");
    AppendMenuW(menu, MF_STRING | (zoom > kMinZoom ? MF_ENABLED : MF_GRAYED), kZoomOut, L"Zoom &out\tCtrl+-");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (const int percent : kPercents)
    {
        std::wstring text = std::format(L"&{}%", percent);
        if (percent == 100)
        {
            text += L"\tCtrl+0";
        }
        AppendMenuW(menu, MF_STRING, kFactorBase + static_cast<UINT>(percent), text.c_str());
        if (pointsFor(percent) == zoom)
        {
            CheckMenuRadioItem(menu, kFactorBase + kPercents[0], kFactorBase + kPercents[std::size(kPercents) - 1],
                               kFactorBase + static_cast<UINT>(percent), MF_BYCOMMAND);
        }
    }

    // Above the field, like the tab width's menu.
    POINT screen{ m_zoomField.left, m_zoomField.top };
    ClientToScreen(m_hwnd, &screen);
    const UINT chosen = TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_BOTTOMALIGN |
                                                        TPM_LEFTBUTTON,
                                              screen.x, screen.y, m_hwnd);
    DestroyMenu(menu);
    // SCN_ZOOM updates the field and tells the parent, as for Ctrl+wheel.
    if (chosen == kZoomIn || chosen == kZoomOut)
    {
        SetZoom(zoom + (chosen == kZoomIn ? 1 : -1));
    }
    else if (chosen > kFactorBase)
    {
        SetZoom(pointsFor(static_cast<int>(chosen - kFactorBase)));
    }
}

void CodeWindow::OnContextMenu(POINT screen)
{
    // From the keyboard (Shift+F10): at the caret.
    if (screen.x == -1 && screen.y == -1)
    {
        const sptr_t caret = m_editor(SCI_GETCURRENTPOS);
        screen.x = static_cast<LONG>(m_editor(SCI_POINTXFROMPOSITION, 0, caret));
        screen.y = static_cast<LONG>(m_editor(SCI_POINTYFROMPOSITION, 0, caret) + m_editor(SCI_TEXTHEIGHT, 0));
        ClientToScreen(m_editor.Window(), &screen);
    }

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    const bool selected = HasSelection();
    const bool editable = m_editable && !m_linesFiltered;  // see UpdateReadOnly
    if (editable)
    {
        const UINT canUndo = m_editor(SCI_CANUNDO) != 0 ? MF_ENABLED : MF_GRAYED;
        AppendMenuW(menu, MF_STRING | canUndo, kIdUndo, L"&Undo\tCtrl+Z");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (selected ? MF_ENABLED : MF_GRAYED), kIdCut, L"Cu&t\tCtrl+X");
    }
    AppendMenuW(menu, MF_STRING | (selected ? MF_ENABLED : MF_GRAYED), IDM_COPY, L"&Copy\tCtrl+C");
    if (editable)
    {
        const UINT canPaste = m_editor(SCI_CANPASTE) != 0 ? MF_ENABLED : MF_GRAYED;
        AppendMenuW(menu, MF_STRING | canPaste, kIdPaste, L"&Paste\tCtrl+V");
        AppendMenuW(menu, MF_STRING | (selected ? MF_ENABLED : MF_GRAYED), kIdDelete, L"&Delete\tDel");
    }
    AppendMenuW(menu, MF_STRING, IDM_SELECT_ALL, L"Select &all\tCtrl+A");
    AppendMenuW(menu, MF_STRING, kIdSelectLine, L"Select &line");
    AppendMenuW(menu, MF_STRING, kIdSelectSentence, L"Select &sentence");
    AppendMenuW(menu, MF_STRING, kIdSelectParagraph, L"Select pa&ragraph");
    const ContentKind content = ContentAtSelection();
    const UINT inContent = content != ContentKind::None ? MF_ENABLED : MF_GRAYED;
    const bool element = content == ContentKind::Element;
    AppendMenuW(menu, MF_STRING | inContent, IDM_SELECT_STRING,
                element ? L"Select element co&ntent\tCtrl+Shift+A" : L"Select string co&ntent\tCtrl+Shift+A");
    AppendMenuW(menu, MF_STRING | inContent, IDM_COPY_STRING,
                element ? L"Cop&y element content\tCtrl+Shift+C" : L"Cop&y string content\tCtrl+Shift+C");
    if (m_xpathCommand && (m_language == Language::Xml || m_language == Language::Json))
    {
        AppendMenuW(menu, MF_STRING | (XPathAtSelection() ? MF_ENABLED : MF_GRAYED), IDM_XPATH_OF_ELEMENT,
                    L"XPath of ele&ment to filter\tCtrl+Shift+X");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    // The selection, or else the string or element the caret is in.
    const UINT coding = selected || inContent == MF_ENABLED ? MF_ENABLED : MF_GRAYED;
    for (const bool encode : { true, false })
    {
        if (HMENU sub = CreatePopupMenu())
        {
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_BASE64_ENCODED : IDM_COPY_BASE64_DECODED, L"&Base64");
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_JSON_ENCODED : IDM_COPY_JSON_DECODED, L"&JSON string");
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_URL_ENCODED : IDM_COPY_URL_DECODED, L"&URL");
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_XML_ENCODED : IDM_COPY_XML_DECODED, L"&XML");
            // The menu owns the submenu and destroys it with itself.
            AppendMenuW(menu, MF_POPUP | coding, reinterpret_cast<UINT_PTR>(sub),
                        encode ? L"Copy &encoded" : L"Copy &decoded");
        }
    }
    if (m_translateCommand)
    {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_TRANSLATE,
                    selected ? L"&Translate selection with Claude\tCtrl+Shift+T" : L"&Translate with Claude\tCtrl+Shift+T");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_FIND, L"&Find...\tCtrl+F");
    AppendMenuW(menu, MF_STRING, IDM_GOTO_LINE, L"&Go to line...\tAlt+G");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const UINT folding = HasLexer(m_language) ? MF_ENABLED : MF_GRAYED;
    AppendMenuW(menu, MF_STRING | folding, IDM_FOLD_ALL, L"F&old all\tAlt+0");
    AppendMenuW(menu, MF_STRING | folding, IDM_UNFOLD_ALL, L"&Unfold all\tAlt+Shift+0");

    // The commands are the top level window's, like those of the menu bar.
    const UINT command = TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                               screen.x, screen.y, m_hwnd);
    DestroyMenu(menu);
    switch (command)
    {
    case 0:
        break;
    case kIdUndo:   m_editor(SCI_UNDO); break;
    case kIdCut:    m_editor(SCI_CUT); break;
    case kIdPaste:  m_editor(SCI_PASTE); break;
    case kIdDelete: m_editor(SCI_CLEAR); break;
    case kIdSelectLine:      SelectLine(); break;
    case kIdSelectSentence:  SelectSentence(); break;
    case kIdSelectParagraph: SelectParagraph(); break;
    default:
        SendMessageW(GetAncestor(m_hwnd, GA_ROOT), WM_COMMAND, MAKEWPARAM(command, 0), 0);
        break;
    }
}

// --- Search ------------------------------------------------------------------

int CodeWindow::SearchFlags() const
{
    int flags = 0;
    if (m_matchCase)
    {
        flags |= SCFIND_MATCHCASE;
    }
    if (m_wholeWord)
    {
        flags |= SCFIND_WHOLEWORD;
    }
    if (m_regex)
    {
        flags |= SCFIND_REGEXP | SCFIND_CXX11REGEX;
    }
    return flags;
}

void CodeWindow::ShowFind()
{
    if (!m_findVisible)
    {
        m_findVisible = true;
        ShowFindControls(true);
        Layout();
        SendMessageW(GetParent(m_hwnd), WM_CODE_FIND_CHANGED, TRUE, 0);
    }

    // A selected word (or short phrase) becomes the search text.
    const std::wstring selected = HasSelection() ? SelectedText() : std::wstring();
    if (!selected.empty() && selected.size() <= 200 && selected.find_first_of(L"\r\n") == std::wstring::npos &&
        selected != WindowText(m_findEdit))
    {
        SetWindowTextW(m_findEdit, selected.c_str());  // searches through EN_CHANGE
    }
    else
    {
        Search(false);
    }

    SetFocus(m_findEdit);
    SendMessageW(m_findEdit, EM_SETSEL, 0, -1);
}

void CodeWindow::HideFind()
{
    if (m_findVisible)
    {
        m_findVisible = false;
        ShowFindControls(false);
        Layout();
        SendMessageW(GetParent(m_hwnd), WM_CODE_FIND_CHANGED, FALSE, 0);
    }

    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        (*sci)(SCI_SETINDICATORCURRENT, kFindIndicator);
        (*sci)(SCI_INDICATORCLEARRANGE, 0, (*sci)(SCI_GETLENGTH));
    }
    m_matches.clear();
    m_current = kNoMatch;
    m_filterSuspended = false;
    UpdateLineFilter();
    Focus();
}

void CodeWindow::Search(bool selectMatch)
{
    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        (*sci)(SCI_SETINDICATORCURRENT, kFindIndicator);
        (*sci)(SCI_INDICATORCLEARRANGE, 0, (*sci)(SCI_GETLENGTH));
    }
    m_matches.clear();
    m_current = kNoMatch;
    m_invalidRegex = false;

    const std::string query = ToUtf8(WindowText(m_findEdit));
    if (query.empty())
    {
        UpdateLineFilter();
        UpdateFindStatus();
        return;
    }

    const sptr_t length = m_editor(SCI_GETLENGTH);
    m_editor(SCI_SETSEARCHFLAGS, static_cast<uptr_t>(SearchFlags()));
    m_editor(SCI_SETSTATUS, SC_STATUS_OK);
    sptr_t position = 0;
    while (position <= length && m_matches.size() < kMaxMatches)
    {
        m_editor(SCI_SETTARGETRANGE, static_cast<uptr_t>(position), length);
        const sptr_t found = m_editor(SCI_SEARCHINTARGET, query.size(), query.c_str());

        // A bad expression: -2 in newer Scintilla versions, -1 plus a
        // warning status in older ones.
        if (found == -2 || (found == -1 && m_editor(SCI_GETSTATUS) == SC_STATUS_WARN_REGEX))
        {
            m_invalidRegex = true;
            m_editor(SCI_SETSTATUS, SC_STATUS_OK);
            break;
        }
        if (found < 0)
        {
            break;
        }

        const sptr_t start = m_editor(SCI_GETTARGETSTART);
        const sptr_t end = m_editor(SCI_GETTARGETEND);
        if (end <= start)
        {
            // An empty match (e.g. "^" or "x*"): nothing to mark, move on.
            const sptr_t next = m_editor(SCI_POSITIONAFTER, static_cast<uptr_t>(start));
            if (next <= start)
            {
                break;
            }
            position = next;
            continue;
        }
        m_matches.emplace_back(start, end);
        position = end;
    }

    for (const Sci* sci : { &m_editor, &m_miniMap })
    {
        (*sci)(SCI_SETINDICATORCURRENT, kFindIndicator);
        for (const auto& [start, end] : m_matches)
        {
            (*sci)(SCI_INDICATORFILLRANGE, static_cast<uptr_t>(start), end - start);
        }
    }
    UpdateLineFilter();  // before a match is selected and scrolled to

    if (!m_matches.empty())
    {
        // The first match from where the selection starts, so typing more
        // characters keeps the current match where it is.
        const sptr_t from = m_editor(SCI_GETSELECTIONSTART);
        auto it = std::lower_bound(m_matches.begin(), m_matches.end(), Match{ from, from });
        const std::size_t index = it != m_matches.end() ? static_cast<std::size_t>(it - m_matches.begin()) : 0;
        if (selectMatch)
        {
            SelectMatch(index);
            return;
        }
    }
    UpdateFindStatus();
}

void CodeWindow::FindNext(bool forward)
{
    if (GetWindowTextLengthW(m_findEdit) == 0)
    {
        ShowFind();
        return;
    }
    if (m_matches.empty())
    {
        Search(false);
        if (m_matches.empty())
        {
            MessageBeep(MB_OK);
            return;
        }
    }

    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    std::size_t index = 0;
    if (forward)
    {
        // The first match that starts at or after the end of the selection.
        auto it = std::lower_bound(m_matches.begin(), m_matches.end(), end,
                                   [](const Match& match, sptr_t position) { return match.first < position; });
        if (it != m_matches.end() && it->first == start && it->second == end)
        {
            ++it;
        }
        index = it != m_matches.end() ? static_cast<std::size_t>(it - m_matches.begin()) : 0;
    }
    else
    {
        // The last match that ends at or before the start of the selection.
        auto it = std::upper_bound(m_matches.begin(), m_matches.end(), start,
                                   [](sptr_t position, const Match& match) { return position < match.second; });
        index = it != m_matches.begin() ? static_cast<std::size_t>(it - m_matches.begin()) - 1
                                        : m_matches.size() - 1;
    }
    SelectMatch(index);
}

void CodeWindow::SelectMatch(std::size_t index)
{
    if (index >= m_matches.size())
    {
        return;
    }
    m_current = index;
    const auto [start, end] = m_matches[index];

    // A match inside a folded block unfolds it.
    const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
    m_editor(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<uptr_t>(line));
    m_editor(SCI_SETSEL, static_cast<uptr_t>(start), end);
    m_editor(SCI_SCROLLRANGE, static_cast<uptr_t>(end), start);
    UpdateFindStatus();
}

// --- Go to line ----------------------------------------------------------------

void CodeWindow::Reveal(std::size_t line, std::size_t column, std::size_t length, const std::wstring& text,
                        std::size_t occurrence)
{
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    const std::string wanted = ToUtf8(text);
    sptr_t start = -1;
    sptr_t end = -1;

    if (static_cast<sptr_t>(line) < lines)
    {
        const sptr_t lineStart = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
        const sptr_t lineEnd = m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line));
        const sptr_t from = m_editor(SCI_POSITIONRELATIVECODEUNITS, static_cast<uptr_t>(lineStart),
                                     static_cast<sptr_t>(column));
        const sptr_t to = m_editor(SCI_POSITIONRELATIVECODEUNITS, static_cast<uptr_t>(from),
                                   static_cast<sptr_t>(length));
        if (from >= lineStart && to >= from && to <= lineEnd && (wanted.empty() || TextRange(m_editor, from, to) == wanted))
        {
            start = from;
            end = to;
        }
    }

    // Re-indented: the lines moved, the text did not change.
    if (start < 0 && !wanted.empty())
    {
        const sptr_t size = m_editor(SCI_GETLENGTH);
        m_editor(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE);
        sptr_t position = 0;
        for (std::size_t n = 0; position <= size; ++n)
        {
            m_editor(SCI_SETTARGETRANGE, static_cast<uptr_t>(position), size);
            const sptr_t found = m_editor(SCI_SEARCHINTARGET, wanted.size(), wanted.c_str());
            if (found < 0)
            {
                break;
            }
            if (n == occurrence)
            {
                start = found;
                end = m_editor(SCI_GETTARGETEND);
                break;
            }
            position = std::max(m_editor(SCI_GETTARGETEND), found + 1);
        }
    }

    if (start < 0)
    {
        if (static_cast<sptr_t>(line) >= lines)
        {
            return;
        }
        start = end = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
    }

    const sptr_t at = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
    m_editor(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<uptr_t>(at));
    m_editor(SCI_SETSEL, static_cast<uptr_t>(start), end);
    m_editor(SCI_SCROLLRANGE, static_cast<uptr_t>(end), start);
    NotifySelection();
}

void CodeWindow::ShowGoToLine()
{
    if (!m_gotoVisible)
    {
        // Escape comes back here.
        m_gotoAnchor = m_editor(SCI_GETANCHOR);
        m_gotoCaret = m_editor(SCI_GETCURRENTPOS);
        m_gotoFirstLine = m_editor(SCI_GETFIRSTVISIBLELINE);

        m_gotoVisible = true;
        for (const int id : { kIdGoToEdit, kIdGoToStatus, kIdGoToClose })
        {
            ShowWindow(GetDlgItem(m_hwnd, id), SW_SHOW);
        }
        Layout();

        // The caret's line to start with, without moving there.
        const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(m_gotoCaret)) + 1;
        m_gotoLoading = true;
        SetWindowTextW(m_gotoEdit, std::to_wstring(line).c_str());
        m_gotoLoading = false;
    }
    UpdateGoToStatus();
    SetFocus(m_gotoEdit);
    SendMessageW(m_gotoEdit, EM_SETSEL, 0, -1);
}

void CodeWindow::HideGoToLine(bool goBack)
{
    if (!m_gotoVisible)
    {
        return;
    }
    if (goBack)
    {
        m_editor(SCI_SETSEL, static_cast<uptr_t>(m_gotoAnchor), m_gotoCaret);
        m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(m_gotoFirstLine));
    }
    m_gotoVisible = false;
    for (const int id : { kIdGoToEdit, kIdGoToStatus, kIdGoToClose })
    {
        ShowWindow(GetDlgItem(m_hwnd, id), SW_HIDE);
    }
    Layout();
    Focus();
}

std::optional<sptr_t> CodeWindow::GoToTarget() const
{
    const std::wstring text = WindowText(m_gotoEdit);
    if (text.empty() || text.size() > 12)
    {
        return std::nullopt;
    }
    const long long number = std::wcstoll(text.c_str(), nullptr, 10);  // ES_NUMBER: digits only
    if (number < 1 || number > m_editor(SCI_GETLINECOUNT))
    {
        return std::nullopt;
    }
    return static_cast<sptr_t>(number - 1);
}

void CodeWindow::ScrollToLine(sptr_t line)
{
    // The line in the middle of the window; a hidden one: where it would be.
    const sptr_t visible = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line));
    const sptr_t onScreen = m_editor(SCI_LINESONSCREEN);
    m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<sptr_t>(0, visible - onScreen / 2)));
}

void CodeWindow::PreviewGoToLine()
{
    UpdateGoToStatus();
    if (const std::optional<sptr_t> line = GoToTarget())
    {
        // Only shown lines get the caret; folds and the filter stay until Enter.
        if (m_editor(SCI_GETLINEVISIBLE, static_cast<uptr_t>(*line)) != 0)
        {
            m_editor(SCI_SETEMPTYSELECTION, m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(*line)));
        }
        ScrollToLine(*line);
    }
}

void CodeWindow::CommitGoToLine()
{
    const std::optional<sptr_t> line = GoToTarget();
    if (!line)
    {
        MessageBeep(MB_OK);
        return;
    }

    // A line hidden by the filter: the whole text, as after a double-click.
    if (m_linesFiltered && m_editor(SCI_GETLINEVISIBLE, static_cast<uptr_t>(*line)) == 0)
    {
        m_filterSuspended = true;
        UpdateLineFilter();
        UpdateFindStatus();
    }
    m_editor(SCI_ENSUREVISIBLE, static_cast<uptr_t>(*line));  // opens folds
    m_editor(SCI_SETEMPTYSELECTION, m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(*line)));
    ScrollToLine(*line);
    HideGoToLine(false);
}

void CodeWindow::UpdateGoToStatus()
{
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    const std::optional<sptr_t> line = GoToTarget();
    m_gotoInvalid = !line && GetWindowTextLengthW(m_gotoEdit) > 0;

    std::wstring status = std::format(L"of {} (1\u2013{})", lines, lines);
    if (line && m_linesFiltered && m_editor(SCI_GETLINEVISIBLE, static_cast<uptr_t>(*line)) == 0)
    {
        status = std::format(L"of {}, hidden by the filter: Enter shows all lines", lines);
    }
    SetWindowTextW(m_gotoStatus, status.c_str());
    InvalidateRect(m_gotoStatus, nullptr, TRUE);  // the colour
}

void CodeWindow::UpdateLineFilter()
{
    const bool wanted = FilterWanted() && !m_filterSuspended;
    if (wanted)
    {
        if (!m_linesFiltered)
        {
            // Folding and hiding share the lines' visibility: all folds open,
            // and no fold margin, whose clicks would show hidden lines again.
            m_linesFiltered = true;
            m_editor(SCI_FOLDALL, SC_FOLDACTION_EXPAND);
            UpdateFoldMargin();
            UpdateReadOnly();
        }
        HideUnmatchedLines();
    }
    else if (m_linesFiltered)
    {
        m_linesFiltered = false;
        m_shownLines = 0;
        m_editor(SCI_SHOWLINES, 0, m_editor(SCI_GETLINECOUNT) - 1);
        UpdateFoldMargin();
        UpdateReadOnly();
        ApplyFoldedLevels();  // the chosen levels closed again
        m_editor(SCI_SCROLLCARET);
    }
}

bool CodeWindow::FilterWanted() const
{
    return m_filterLines && m_findVisible && !m_invalidRegex && GetWindowTextLengthW(m_findEdit) > 0;
}

void CodeWindow::ToggleFilterSuspended(sptr_t line)
{
    if (!FilterWanted())
    {
        m_filterSuspended = false;
        return;
    }

    // The clicked line stays on the same row of the window.
    m_editor(SCI_ENSUREVISIBLE, static_cast<uptr_t>(line));
    const sptr_t row = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line)) - m_editor(SCI_GETFIRSTVISIBLELINE);

    m_filterSuspended = !m_filterSuspended;
    UpdateLineFilter();

    // Unfiltered, a folded level may hide the line; filtered, a line without
    // a match is hidden and the next shown line takes its place.
    if (m_filterSuspended)
    {
        m_editor(SCI_ENSUREVISIBLE, static_cast<uptr_t>(line));
    }
    const sptr_t visible = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line));
    m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<sptr_t>(0, visible - row)));
    UpdateFindStatus();
}

void CodeWindow::HideUnmatchedLines()
{
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    std::vector<bool> shown(static_cast<std::size_t>(lines), false);
    for (const auto& [start, end] : m_matches)
    {
        // A match of a regular expression may span lines.
        const sptr_t first = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
        const sptr_t last = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end - 1));
        for (sptr_t line = first; line <= last && line < lines; ++line)
        {
            shown[static_cast<std::size_t>(line)] = true;
        }
    }

    // Runs of equal lines, one message each.
    m_shownLines = 0;
    for (sptr_t line = 0; line < lines;)
    {
        const bool show = shown[static_cast<std::size_t>(line)];
        sptr_t last = line;
        while (last + 1 < lines && shown[static_cast<std::size_t>(last + 1)] == show)
        {
            ++last;
        }
        m_editor(show ? SCI_SHOWLINES : SCI_HIDELINES, static_cast<uptr_t>(line), last);
        if (show)
        {
            m_shownLines += last - line + 1;
        }
        line = last + 1;
    }

    m_viewFirst = m_viewLast = -1;
    UpdateMiniMapView();
}

void CodeWindow::UpdateFoldMargin()
{
    // Folding needs a lexer; without one the margin would stay empty.
    const bool fold = HasLexer(m_language) && !m_linesFiltered;
    m_editor(SCI_SETMARGINWIDTHN, 2, fold ? Scale(kFoldMarginWidth, GetDpiForWindow(m_hwnd)) : 0);
}

void CodeWindow::UpdateReadOnly()
{
    // Filtered, a selection may span hidden lines; Delete would remove them unseen.
    m_editor(SCI_SETREADONLY, m_editable && !m_linesFiltered ? 0 : 1);
}

void CodeWindow::UpdateFindStatus()
{
    std::wstring status;
    if (m_invalidRegex)
    {
        status = L"Invalid expression";
    }
    else if (GetWindowTextLengthW(m_findEdit) > 0)
    {
        const std::wstring total = m_matches.size() >= kMaxMatches ? std::format(L"{}+", kMaxMatches)
                                                                     : std::to_wstring(m_matches.size());
        if (m_matches.empty())
        {
            status = L"No results";
        }
        else if (m_current != kNoMatch)
        {
            status = std::format(L"{} of {}", m_current + 1, total);
        }
        else
        {
            status = total + (m_matches.size() == 1 ? L" result" : L" results");
        }
        if (m_linesFiltered)
        {
            status += std::format(L" \u00B7 {} of {} lines", m_shownLines, m_editor(SCI_GETLINECOUNT));
        }
        else if (m_filterSuspended)
        {
            status += L" \u00B7 all lines (double-click filters)";
        }
    }
    SetWindowTextW(m_findStatus, status.c_str());
}

void CodeWindow::ToggleOption(int id)
{
    HWND button = GetDlgItem(m_hwnd, id);
    const bool checked = SendMessageW(button, BM_GETCHECK, 0, 0) != BST_CHECKED;
    SendMessageW(button, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_hwnd, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(button));
}

// --- Subclasses ----------------------------------------------------------------

LRESULT CALLBACK CodeWindow::FindEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<CodeWindow*>(data);
    const bool shift = GetKeyState(VK_SHIFT) < 0;

    switch (message)
    {
    case WM_KEYDOWN:
        switch (wParam)
        {
        case VK_RETURN:
        case VK_F3:
            window->FindNext(!shift);
            return 0;
        case VK_ESCAPE:
            window->HideFind();
            return 0;
        case 'A':
            if (GetKeyState(VK_CONTROL) < 0)
            {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
            break;
        default:
            break;
        }
        break;

    case WM_CHAR:
        // Enter and Escape are handled above; the edit control would beep.
        if (wParam == L'\r' || wParam == 0x1B || wParam == 0x01)
        {
            return 0;
        }
        break;

    case WM_SYSKEYDOWN:
        switch (wParam)
        {
        case 'C': window->ToggleOption(kIdMatchCase); return 0;
        case 'W': window->ToggleOption(kIdWholeWord); return 0;
        case 'R': window->ToggleOption(kIdRegex); return 0;
        case 'L': window->ToggleOption(kIdFilterLines); return 0;
        default: break;
        }
        break;

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, FindEditProc, 0);
        break;

    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK CodeWindow::GoToEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<CodeWindow*>(data);
    switch (message)
    {
    case WM_KEYDOWN:
        if (wParam == VK_RETURN)
        {
            window->CommitGoToLine();
            return 0;
        }
        if (wParam == VK_ESCAPE)
        {
            window->HideGoToLine(true);
            return 0;
        }
        break;

    case WM_CHAR:
        // Enter and Escape are handled above; the edit control would beep.
        if (wParam == L'\r' || wParam == 0x1B)
        {
            return 0;
        }
        break;

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, GoToEditProc, 0);
        break;

    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK CodeWindow::EditorProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                        UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<CodeWindow*>(data);
    switch (message)
    {
    case WM_KEYDOWN:
        window->m_placedSelection = { -1, -1 };  // what the keys select is the user's
        // Typing ends the touch selection; Ctrl+C and the like keep it.
        if (wParam != VK_SHIFT && wParam != VK_CONTROL && wParam != VK_MENU && GetKeyState(VK_CONTROL) >= 0)
        {
            window->ExitTouchSelection();
        }
        if (wParam == VK_ESCAPE && window->m_findVisible)
        {
            window->HideFind();
            return 0;
        }
        break;

    // Touch: scrolling, long press, grippers (CodeTouch.cpp); mouse and pen go on.
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERCAPTURECHANGED:
        if (message == WM_POINTERDOWN)
        {
            window->m_placedSelection = { -1, -1 };  // a tap or the grippers: the user's
        }
        if (window->OnPointer(message, wParam, lParam))
        {
            return 0;
        }
        break;

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        // The mouse, or the click a tap makes; what it selects is the user's.
        window->m_placedSelection = { -1, -1 };
        window->StopInertia();
        window->ExitTouchSelection();
        break;

    case WM_KILLFOCUS:
        window->ExitTouchSelection();
        break;

    case WM_PAINT:
    {
        // The grippers over the text.
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        window->PaintTouchHandles();
        return result;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, EditorProc, 0);
        break;

    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK CodeWindow::MiniMapProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<CodeWindow*>(data);
    const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };

    switch (message)
    {
    // The minimap is a scroll control: no caret, no selection, no focus.
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    {
        POINT parent = point;
        MapWindowPoints(hwnd, window->m_hwnd, &parent, 1);
        if (window->OnSplitter(parent))
        {
            window->BeginSplitterDrag(parent);  // the code window takes the mouse
            return 0;
        }
    }
        SetCapture(hwnd);
        window->m_dragging = true;
        window->ScrollToMiniMapPoint(point);
        return 0;

    case WM_MOUSEMOVE:
        if (window->m_dragging)
        {
            window->ScrollToMiniMapPoint(point);
        }
        return 0;

    case WM_LBUTTONUP:
        if (window->m_dragging)
        {
            ReleaseCapture();
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (window->m_dragging)
        {
            window->m_dragging = false;
            window->UpdateMiniMapView();
        }
        return 0;

    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_CONTEXTMENU:
        return 0;

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        return SendMessageW(window->m_editor.Window(), message, wParam, lParam);

    case WM_SETCURSOR:
    {
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(window->m_hwnd, &cursor);
        SetCursor(LoadCursorW(nullptr, window->OnSplitter(cursor) ? IDC_SIZEWE : IDC_ARROW));
        return TRUE;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, MiniMapProc, 0);
        break;

    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- Messages ----------------------------------------------------------------

LRESULT CodeWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        return OnCreate() ? 0 : -1;

    case WM_APP_TOGGLE_FILTER:
        ToggleFilterSuspended(static_cast<sptr_t>(wParam));
        return 0;

    case WM_DESTROY:
        OnDestroy();
        return 0;

    case WM_SIZE:
        Layout();
        return 0;

    case WM_TIMER:
        if (wParam == kMiniMapSyncTimer)
        {
            SyncMiniMap();
            return 0;
        }
        if (wParam == kZoomMenuTimer)
        {
            KillTimer(m_hwnd, kZoomMenuTimer);
            ShowZoomMenu();
            return 0;
        }
        if (wParam == kLongPressTimer)
        {
            OnLongPress();
            return 0;
        }
        if (wParam == kTouchTimer)
        {
            OnTouchTimer();
            return 0;
        }
        break;

    case WM_SETFOCUS:
        Focus();
        return 0;

    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN:
    {
        const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        // A double click on the zoom: back to 100 %, as Ctrl+0, instead of its menu.
        // Elsewhere the second click counts as a single one, as before CS_DBLCLKS.
        if (message == WM_LBUTTONDBLCLK && PtInRect(&m_zoomField, point))
        {
            KillTimer(m_hwnd, kZoomMenuTimer);
            if (Zoom() != 0)
            {
                SetZoom(0);
            }
            return 0;
        }
        if (OnSplitter(point))
        {
            BeginSplitterDrag(point);
        }
        else
        {
            OnStatusBarClick(point);
        }
        return 0;
    }

    case WM_MOUSEMOVE:
        if (m_resizing)
        {
            DragSplitter(POINT{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) });
            return 0;
        }
        break;

    case WM_LBUTTONUP:
        if (m_resizing)
        {
            ReleaseCapture();  // WM_CAPTURECHANGED ends the drag
            return 0;
        }
        break;

    case WM_CAPTURECHANGED:
        // Also when another window takes the mouse, e.g. a message box: the
        // width reached so far stays.
        EndSplitterDrag();
        return 0;

    case WM_SETCURSOR:
        // A hand over the tab width, the language and the zoom, which open
        // menus; arrows to the sides
        // over the border before the minimap.
        if (reinterpret_cast<HWND>(wParam) == m_hwnd && LOWORD(lParam) == HTCLIENT)
        {
            POINT point{};
            GetCursorPos(&point);
            ScreenToClient(m_hwnd, &point);
            const wchar_t* cursor = OnSplitter(point)                    ? IDC_SIZEWE
                                    : PtInRect(&m_tabWidthField, point) || PtInRect(&m_zoomField, point) ||
                                              (m_languageMenu && PtInRect(&m_languageField, point))
                                        ? IDC_HAND
                                        : IDC_ARROW;
            SetCursor(LoadCursorW(nullptr, cursor));
            return TRUE;
        }
        break;

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        // Forwarded by the main window, e.g. while the toolbar has the focus.
        return SendMessageW(m_editor.Window(), message, wParam, lParam);

    case WM_NOTIFY:
        if (reinterpret_cast<const NMHDR*>(lParam)->idFrom == kIdEditor)
        {
            OnNotify(*reinterpret_cast<const SCNotification*>(lParam));
        }
        return 0;

    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wParam) == m_editor.Window())
        {
            OnContextMenu(POINT{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) });
            return 0;
        }
        break;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case kIdFindEdit:
            if (HIWORD(wParam) == EN_CHANGE)
            {
                m_filterSuspended = false;  // a new search text: its lines
                Search(true);
            }
            return 0;
        case kIdMatchCase:
        case kIdWholeWord:
        case kIdRegex:
        case kIdFilterLines:
            m_matchCase = IsDlgButtonChecked(m_hwnd, kIdMatchCase) == BST_CHECKED;
            m_wholeWord = IsDlgButtonChecked(m_hwnd, kIdWholeWord) == BST_CHECKED;
            m_regex = IsDlgButtonChecked(m_hwnd, kIdRegex) == BST_CHECKED;
            m_filterLines = IsDlgButtonChecked(m_hwnd, kIdFilterLines) == BST_CHECKED;
            m_filterSuspended = false;
            Search(true);
            SetFocus(m_findEdit);
            return 0;
        case kIdPrevious:
        case kIdNext:
            FindNext(LOWORD(wParam) == kIdNext);
            SetFocus(m_findEdit);
            return 0;
        case kIdClose:
            HideFind();
            return 0;
        case kIdGoToEdit:
            if (HIWORD(wParam) == EN_CHANGE && !m_gotoLoading)
            {
                PreviewGoToLine();
            }
            return 0;
        case kIdGoToClose:
            HideGoToLine(true);
            return 0;
        default:
            break;
        }
        break;

    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(lParam) == m_findStatus || reinterpret_cast<HWND>(lParam) == m_gotoStatus)
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            const Palette& colours = Theme::Colors();
            const bool problem = reinterpret_cast<HWND>(lParam) == m_gotoStatus
                                     ? m_gotoInvalid
                                     : m_invalidRegex || (m_matches.empty() && GetWindowTextLengthW(m_findEdit) > 0);
            SetTextColor(hdc, problem ? colours.error : colours.faceText);
            SetBkColor(hdc, colours.face);
            return reinterpret_cast<LRESULT>(Theme::Brush(colours.face));
        }
        [[fallthrough]];
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
        if (LRESULT brush = 0; Theme::HandleCtlColor(message, wParam, brush))
        {
            return brush;
        }
        break;

    case WM_PAINT:
    {
        // The status bar; the children paint themselves.
        PAINTSTRUCT paint{};
        if (HDC hdc = BeginPaint(m_hwnd, &paint))
        {
            PaintStatusBar(hdc);
            EndPaint(m_hwnd, &paint);
        }
        return 0;
    }

    case WM_ERASEBKGND:
    {
        // The search bar; the class brush is the light system colour.
        RECT client{};
        GetClientRect(m_hwnd, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, Theme::Brush(Theme::Colors().face));
        return 1;
    }

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
