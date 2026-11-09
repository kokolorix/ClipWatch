/**
 * @file FilterWindow.cpp
 * @brief Implementation of FilterWindow.
 */

#include "pch.h"
#include "FilterWindow.h"
#include "ClipWatch.h"
#include "CodeWindow.h"
#include "Log.h"
#include "MainWindow.h"
#include "Theme.h"
#include "WindowState.h"
#include <commctrl.h>
#include <algorithm>
#include <cwchar>
#include <iterator>
#include <utility>

namespace
{
    /// Window class name of the filter window.
    constexpr wchar_t kClassName[] = L"CLIPWATCH_FILTER";

    /// Posted by XPathEngine; @c lParam owns an XPathResult.
    constexpr UINT WM_APP_XPATH_RESULT = WM_APP + 40;

    /// Child window identifiers.
    constexpr int kIdExpression = 100;
    constexpr int kIdInput = 101;
    constexpr int kIdAnyNamespace = 102;
    constexpr int kIdStatus = 103;
    constexpr int kIdLabel = 104;

    /// Evaluates a moment after the last key, so typing stays fluent.
    constexpr UINT_PTR kEvaluateTimer = 1;
    constexpr UINT kEvaluateDelay = 350;

    /// Says "Evaluating..." only for queries that take a while.
    constexpr UINT_PTR kBusyTimer = 2;
    constexpr UINT kBusyDelay = 300;

    /// Expressions kept in the list.
    constexpr std::size_t kHistorySize = 25;

    /// Entries of the input combo box, in the order of XPathInput.
    constexpr XPathInput kInputs[] = { XPathInput::Auto, XPathInput::Xml, XPathInput::Json, XPathInput::Text };

    /// Fold level commands, level 1 to 9 (6 to 9 came later, their numbers are not adjacent to 5).
    constexpr UINT kFoldLevelCommands[] = {
        IDM_FOLD_LEVEL_1, IDM_FOLD_LEVEL_2, IDM_FOLD_LEVEL_3, IDM_FOLD_LEVEL_4, IDM_FOLD_LEVEL_5,
        IDM_FOLD_LEVEL_6, IDM_FOLD_LEVEL_7, IDM_FOLD_LEVEL_8, IDM_FOLD_LEVEL_9
    };
    static_assert(std::size(kFoldLevelCommands) == CodeWindow::kFoldLevels);

    /// Settings shared by all filter windows; loaded with the first one.
    XPathSettings s_settings;
    bool s_settingsLoaded = false;

    /// Passed through CreateWindowExW to WM_CREATE.
    struct CreateParameters
    {
        FilterViewOptions options;
    };

    [[nodiscard]] int Scale(int value, UINT dpi) noexcept
    {
        return MulDiv(value, static_cast<int>(dpi), 96);
    }

    /// @brief A count with thousands separators, as the user's locale writes them.
    [[nodiscard]] std::wstring FormatCount(std::size_t count)
    {
        const std::wstring digits = std::to_wstring(count);
        NUMBERFMTW format{};
        wchar_t decimal[] = L".";
        wchar_t thousand[8] = L",";
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, thousand, static_cast<int>(std::size(thousand)));
        format.NumDigits = 0;
        format.LeadingZero = 0;
        format.Grouping = 3;
        format.lpDecimalSep = decimal;
        format.lpThousandSep = thousand;
        wchar_t buffer[64]{};
        if (GetNumberFormatEx(LOCALE_NAME_USER_DEFAULT, 0, digits.c_str(), &format, buffer,
                              static_cast<int>(std::size(buffer))) > 0)
        {
            return buffer;
        }
        return digits;
    }

    [[nodiscard]] std::wstring FormatMilliseconds(double milliseconds)
    {
        if (milliseconds < 10)
        {
            wchar_t buffer[32]{};
            swprintf_s(buffer, L"%.1f ms", milliseconds);
            return buffer;
        }
        return FormatCount(static_cast<std::size_t>(milliseconds + 0.5)) + L" ms";
    }
}

bool FilterWindow::Register(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.style         = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.hIcon         = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH));
    windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.lpszClassName = kClassName;
    windowClass.hIconSm       = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH));
    return RegisterClassExW(&windowClass) != 0;
}

HWND FilterWindow::Create(HWND owner, const FilterViewOptions& options)
{
    if (!s_settingsLoaded)
    {
        s_settings = LoadXPathSettings();
        s_settingsLoaded = true;
    }

    // To the right of the owner if that fits on its monitor, else over its right half.
    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;

    const UINT dpi = GetDpiForWindow(owner);
    const int ownerWidth = ownerRect.right - ownerRect.left;
    const int width = std::max(Scale(520, dpi), ownerWidth * 3 / 5);
    const int height = std::max(Scale(360, dpi), static_cast<int>(ownerRect.bottom - ownerRect.top));
    int x = ownerRect.right;
    if (x + width > work.right)
    {
        x = std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width);
    }
    const int y = std::clamp(static_cast<int>(ownerRect.top), static_cast<int>(work.top),
                             std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));

    // Where the last filter window was closed, if that is still on a monitor.
    WindowState placement{ x, y, width, std::min(height, static_cast<int>(work.bottom - work.top)), false };
    if (s_settings.window.HasGeometry())
    {
        placement = s_settings.window;
        ClampToVisibleArea(placement);
    }

    CreateParameters parameters{ options };
    HWND hwnd = CreateWindowExW(0, kClassName, L"XPath filter", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, placement.x,
                                placement.y, placement.width, placement.height, owner, nullptr, hInst, &parameters);
    if (hwnd == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Filter window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return nullptr;
    }
    ShowWindow(hwnd, placement.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    return hwnd;
}

FilterWindow* FilterWindow::From(HWND hwnd) noexcept
{
    wchar_t className[32]{};
    if (hwnd == nullptr || GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) == 0 ||
        wcscmp(className, kClassName) != 0)
    {
        return nullptr;
    }
    return reinterpret_cast<FilterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

LRESULT CALLBACK FilterWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        auto* window = new FilterWindow(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    }

    auto* window = reinterpret_cast<FilterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (window == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    if (message == WM_CREATE)
    {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        const auto* parameters = static_cast<const CreateParameters*>(create->lpCreateParams);
        return window->OnCreate(parameters != nullptr ? parameters->options : FilterViewOptions{}) ? 0 : -1;
    }

    const LRESULT result = window->HandleMessage(message, wParam, lParam);
    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete window;
    }
    return result;
}

bool FilterWindow::OnCreate(const FilterViewOptions& options)
{
    CreateControls();

    m_codeWindow = CodeWindow::Create(m_hwnd, IDC_CODE, hInst);
    m_code = CodeWindow::From(m_codeWindow);
    if (m_code == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Code window of the filter could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return false;
    }
    m_code->SetWordWrap(options.wordWrap);
    m_code->SetMiniMap(options.miniMap);
    m_code->SetStatusBar(options.statusBar);
    m_code->SetTabWidth(options.tabWidth);
    m_code->SetZoom(options.zoom);
    m_foldedLevels = options.foldedLevels & CodeWindow::kAllFoldLevels;
    m_code->SetFoldedLevels(m_foldedLevels);
    ShowWindow(m_codeWindow, SW_SHOWNA);

    ApplyTheme();
    Layout();
    UpdateTitle();

    if (!XPathEngine::IsCompiledIn())
    {
        SetStatus(L"This build of ClipWatch has no XPath engine: it was built without the SaxonC-HE SDK "
                  L"(x64 only, see ThirdParty\\README.md).",
                  true);
    }
    else if (!s_settings.history.empty())
    {
        // The last expression, selected, so typing replaces it.
        SetWindowTextW(m_expression, s_settings.history.front().c_str());
        SendMessageW(m_expression, CB_SETEDITSEL, 0, MAKELPARAM(0, -1));
    }
    else
    {
        SetStatus(L"Type an XPath 3.1 expression, e.g. //item[@id = '1'] for XML or ?items?*?name for JSON.", false);
    }

    LOG_MESSAGE(Info, L"XPath filter opened");
    return true;
}

void FilterWindow::OnDestroy()
{
    XPathEngine::Cancel(m_hwnd);
    KillTimer(m_hwnd, kEvaluateTimer);
    KillTimer(m_hwnd, kBusyTimer);

    // The next filter window opens where this one was; saved with the history below.
    WindowState placement;
    const bool placed = CaptureWindowState(m_hwnd, placement);
    if (placed)
    {
        s_settings.window = placement;
    }

    // An expression that worked is worth keeping, even without Enter.
    if (!m_lastGood.empty())
    {
        Remember(m_lastGood);
    }
    if (placed && !SaveXPathSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"XPath filter position could not be saved", GetSettingsFilePath().wstring());
    }
    if (m_tips != nullptr)
    {
        DestroyWindow(m_tips);
        m_tips = nullptr;
    }
    DeleteFont();
    if (HWND owner = GetWindow(m_hwnd, GW_OWNER))
    {
        SendMessageW(owner, WM_FILTER_CLOSED, reinterpret_cast<WPARAM>(m_hwnd), 0);
    }
    LOG_MESSAGE(Info, L"XPath filter closed");
}

void FilterWindow::DeleteFont() noexcept
{
    if (m_font != nullptr)
    {
        DeleteObject(m_font);
        m_font = nullptr;
    }
}

void FilterWindow::CreateControls()
{
    // The old font goes only once the controls have the new one.
    HFONT old = m_font;
    m_font = nullptr;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, GetDpiForWindow(m_hwnd)))
    {
        m_font = CreateFontIndirectW(&metrics.lfMessageFont);
    }

    if (m_expression != nullptr)
    {
        // A new font for controls that exist: after a change of the system font.
        for (HWND control : { m_label, m_expression, m_input, m_anyNamespace, m_status })
        {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        }
        if (old != nullptr)
        {
            DeleteObject(old);
        }
        return;
    }
    if (old != nullptr)
    {
        DeleteObject(old);
    }

    auto control = [&](const wchar_t* className, const wchar_t* text, DWORD style, int id, int height = 0)
    {
        HWND hwnd = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, height, m_hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
        return hwnd;
    };

    m_label = control(WC_STATICW, L"XPath 3.1", SS_CENTERIMAGE | SS_NOPREFIX, kIdLabel);
    // The height of a combo box includes its drop-down list.
    m_expression = control(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL,
                           kIdExpression, 300);
    m_input = control(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, kIdInput, 200);
    m_anyNamespace = control(WC_BUTTONW, L"Any ns", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, kIdAnyNamespace);
    m_status = control(WC_STATICW, L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS, kIdStatus);

    COMBOBOXINFO info{};
    info.cbSize = sizeof(info);
    if (GetComboBoxInfo(m_expression, &info) && info.hwndItem != nullptr)
    {
        SendMessageW(info.hwndItem, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"XPath 3.1, e.g. //book[price > 10]/title or ?store?book?*?title"));
        SetWindowSubclass(info.hwndItem, ExpressionEditProc, 0, reinterpret_cast<DWORD_PTR>(this));
    }
    FillHistory();

    for (const XPathInput input : kInputs)
    {
        SendMessageW(m_input, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(XPathInputName(input)));
    }
    const auto selected = std::find(std::begin(kInputs), std::end(kInputs), s_settings.input);
    SendMessageW(m_input, CB_SETCURSEL, static_cast<WPARAM>(selected != std::end(kInputs) ? selected - std::begin(kInputs) : 0), 0);
    SendMessageW(m_anyNamespace, BM_SETCHECK, s_settings.anyNamespace ? BST_CHECKED : BST_UNCHECKED, 0);

    m_tips = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT,
                             CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_hwnd, nullptr, hInst, nullptr);
    SendMessageW(m_tips, TTM_SETMAXTIPWIDTH, 0, 480);
    const std::pair<HWND, const wchar_t*> tips[] = {
        { m_expression, L"Evaluated while you type; Enter evaluates at once and keeps the expression in the list "
                        L"(Alt+Down). Escape closes the window." },
        { m_input, L"What the text is parsed as. XML: the context item is the document node. JSON: the value "
                   L"parse-json gives, use ? to look up keys (?name, ?items?*, ?1). Text: the text as one "
                   L"string. Auto takes XML or JSON by the content, otherwise text." },
        { m_anyNamespace, L"Any namespace: element names without a prefix also match elements in a namespace, "
                          L"so a default namespace (xmlns=\"...\") needs no prefix. Prefixes declared on the "
                          L"root element can always be used." },
    };
    for (const auto& [hwnd, text] : tips)
    {
        TTTOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = m_hwnd;
        tool.uId = reinterpret_cast<UINT_PTR>(hwnd);
        tool.lpszText = const_cast<LPWSTR>(text);
        SendMessageW(m_tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        // The edit field of the combo box gets the mouse, not the combo box.
        if (hwnd == m_expression && info.hwndItem != nullptr)
        {
            tool.uId = reinterpret_cast<UINT_PTR>(info.hwndItem);
            SendMessageW(m_tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
    }
}

void FilterWindow::FillHistory()
{
    // Keeps the text in the edit field, which CB_RESETCONTENT would clear.
    const std::wstring text = Expression();
    SendMessageW(m_expression, CB_RESETCONTENT, 0, 0);
    for (const std::wstring& expression : s_settings.history)
    {
        SendMessageW(m_expression, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(expression.c_str()));
    }
    SetWindowTextW(m_expression, text.c_str());
}

void FilterWindow::Remember(const std::wstring& expression)
{
    if (expression.empty() || (!s_settings.history.empty() && s_settings.history.front() == expression))
    {
        return;
    }
    std::erase(s_settings.history, expression);
    s_settings.history.insert(s_settings.history.begin(), expression);
    if (s_settings.history.size() > kHistorySize)
    {
        s_settings.history.resize(kHistorySize);
    }
    if (!SaveXPathSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"XPath history could not be saved", GetSettingsFilePath().wstring());
    }
    if (m_expression != nullptr && IsWindow(m_expression))
    {
        DWORD start = 0;
        DWORD end = 0;
        SendMessageW(m_expression, CB_GETEDITSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
        FillHistory();
        SendMessageW(m_expression, CB_SETEDITSEL, 0, MAKELPARAM(start, end));
    }
}

void FilterWindow::Layout()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int margin = Scale(6, dpi);
    const int gap = Scale(4, dpi);
    const int width = client.right - client.left;

    // The visible height of a combo box follows its font.
    RECT comboRect{};
    GetWindowRect(m_input, &comboRect);
    const int rowHeight = comboRect.bottom - comboRect.top;

    int x = margin;
    const int y = margin;

    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ old = SelectObject(hdc, m_font);
    SIZE labelSize{};
    GetTextExtentPoint32W(hdc, L"XPath 3.1", 9, &labelSize);
    SIZE inputSize{};
    GetTextExtentPoint32W(hdc, L"JSONWW", 6, &inputSize);
    SIZE namespaceSize{};
    GetTextExtentPoint32W(hdc, L"Any nsWW", 8, &namespaceSize);
    TEXTMETRICW metrics{};
    GetTextMetricsW(hdc, &metrics);
    SelectObject(hdc, old);
    ReleaseDC(m_hwnd, hdc);

    const int inputWidth = inputSize.cx + GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + Scale(8, dpi);
    const int namespaceWidth = namespaceSize.cx;

    MoveWindow(m_label, x, y, labelSize.cx, rowHeight, TRUE);
    x += labelSize.cx + gap;

    const int expressionWidth = std::max(Scale(80, dpi), width - x - gap - inputWidth - gap - namespaceWidth - margin);
    MoveWindow(m_expression, x, y, expressionWidth, Scale(300, dpi), TRUE);
    x += expressionWidth + gap;
    MoveWindow(m_input, x, y, inputWidth, Scale(200, dpi), TRUE);
    x += inputWidth + gap;
    MoveWindow(m_anyNamespace, x, y, namespaceWidth, rowHeight, TRUE);

    const int statusTop = y + rowHeight + gap;
    const int statusHeight = metrics.tmHeight + Scale(4, dpi);
    MoveWindow(m_status, margin, statusTop, std::max(0, width - 2 * margin), statusHeight, TRUE);

    const int codeTop = statusTop + statusHeight + gap;
    MoveWindow(m_codeWindow, 0, codeTop, width, std::max(0, static_cast<int>(client.bottom) - codeTop), TRUE);
}

void FilterWindow::UpdateTitle()
{
    std::wstring title = L"XPath filter";
    if (!m_origin.empty())
    {
        title += L" \u2013 ";  // en dash; escaped, the file is not UTF-8 for MSVC
        title += m_origin;
    }
    SetWindowTextW(m_hwnd, title.c_str());
}

void FilterWindow::ApplyTheme()
{
    Theme::ApplyToTopLevel(m_hwnd);
    for (HWND control : { m_label, m_expression, m_input, m_anyNamespace, m_status, m_tips })
    {
        Theme::ApplyToControl(control);
    }
    if (m_code != nullptr)
    {
        m_code->ApplyTheme();
    }
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

void FilterWindow::FocusExpression() const
{
    SetFocus(m_expression);
    SendMessageW(m_expression, CB_SETEDITSEL, 0, MAKELPARAM(0, -1));
}

void FilterWindow::SetExpression(const std::wstring& expression, XPathInput input)
{
    SetWindowTextW(m_expression, expression.c_str());
    const XPathInput current = Input();
    if (current != XPathInput::Auto && current != input)
    {
        const auto selected = std::find(std::begin(kInputs), std::end(kInputs), input);
        SendMessageW(m_input, CB_SETCURSEL, static_cast<WPARAM>(selected - std::begin(kInputs)), 0);
        s_settings.input = input;
        SaveXPathSettings(s_settings);
    }
    Evaluate();
    SetFocus(m_expression);
    const auto length = static_cast<WORD>(std::min<std::size_t>(expression.size(), 0xFFFF));
    SendMessageW(m_expression, CB_SETEDITSEL, 0, MAKELPARAM(length, length));
}

void FilterWindow::SetSource(const std::wstring& text, Language language, const std::wstring& origin)
{
    if (origin != m_origin)
    {
        m_origin = origin;
        UpdateTitle();
    }
    if (m_source != nullptr && *m_source == text && m_sourceLanguage == language)
    {
        return;
    }
    m_source = std::make_shared<const std::wstring>(text);
    m_sourceLanguage = language;
    Evaluate();
}

std::wstring FilterWindow::Expression() const
{
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(m_expression)), L'\0');
    if (!text.empty())
    {
        GetWindowTextW(m_expression, text.data(), static_cast<int>(text.size() + 1));
    }
    return text;
}

XPathInput FilterWindow::Input() const
{
    const LRESULT index = SendMessageW(m_input, CB_GETCURSEL, 0, 0);
    return index >= 0 && static_cast<std::size_t>(index) < std::size(kInputs) ? kInputs[index] : XPathInput::Auto;
}

bool FilterWindow::AnyNamespace() const
{
    return SendMessageW(m_anyNamespace, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void FilterWindow::Evaluate()
{
    KillTimer(m_hwnd, kEvaluateTimer);
    if (!XPathEngine::IsCompiledIn())
    {
        return;
    }

    XPathQuery query;
    query.expression = Expression();
    if (query.expression.find_first_not_of(L" \t\r\n") == std::wstring::npos)
    {
        // Nothing to evaluate; a result still to come belongs to an old expression.
        ++m_generation;
        m_pending = false;
        KillTimer(m_hwnd, kBusyTimer);
        m_code->Clear();
        m_hasResult = false;
        SetStatus(L"Type an XPath 3.1 expression, e.g. //item[@id = '1'] for XML or ?items?*?name for JSON.", false);
        return;
    }
    if (m_source == nullptr || m_source->empty())
    {
        ++m_generation;
        SetStatus(L"The window has no text to filter.", true);
        return;
    }

    query.source = m_source;
    query.sourceLanguage = m_sourceLanguage;
    query.input = Input();
    query.anyNamespace = AnyNamespace();

    XPathEngine::Submit(m_hwnd, WM_APP_XPATH_RESULT, ++m_generation, std::move(query));
    m_pending = true;
    SetTimer(m_hwnd, kBusyTimer, kBusyDelay, nullptr);
}

void FilterWindow::OnResult(std::unique_ptr<XPathResult> result)
{
    if (!result || result->id != m_generation)
    {
        return;  // superseded meanwhile
    }
    m_pending = false;
    KillTimer(m_hwnd, kBusyTimer);

    if (!result->ok)
    {
        // The last result stays: while typing, most expressions are incomplete.
        SetStatus(result->error, true);
        if (result->unavailable)
        {
            m_code->Clear();
            m_hasResult = false;
        }
        return;
    }

    m_code->SetContent(result->text, result->language, {});
    m_hasResult = true;
    m_lastGood = Expression();

    std::wstring status;
    if (result->items == 0)
    {
        status = L"No items";
    }
    else if (result->shownItems < result->items)
    {
        status = L"First " + FormatCount(result->shownItems) + L" of " + FormatCount(result->items) + L" items";
    }
    else
    {
        status = FormatCount(result->items) + (result->items == 1 ? L" item" : L" items");
    }
    status += L"  \u00B7  ";  // middle dot
    status += XPathInputName(result->input);
    status += L"  \u00B7  ";
    status += FormatMilliseconds(result->milliseconds);
    SetStatus(std::move(status), false);
}

void FilterWindow::SetStatus(std::wstring text, bool error)
{
    m_statusError = error;
    SetWindowTextW(m_status, text.c_str());
    InvalidateRect(m_status, nullptr, TRUE);
}

void FilterWindow::CopySelection()
{
    // Without a selection the whole result: what the filter is for.
    std::wstring text;
    if (m_code->HasSelection())
    {
        text = m_code->SelectedText();
    }
    else if (m_hasResult)
    {
        m_code->SelectAll();
        text = m_code->SelectedText();
    }
    if (text.empty())
    {
        MessageBeep(MB_OK);
        return;
    }
    MainWindow::CopyText(GetWindow(m_hwnd, GW_OWNER), text);
}

void FilterWindow::OnCommand(int id, int code, HWND control)
{
    if (control != nullptr)
    {
        switch (id)
        {
        case kIdExpression:
            if (code == CBN_EDITCHANGE)
            {
                SetTimer(m_hwnd, kEvaluateTimer, kEvaluateDelay, nullptr);
            }
            else if (code == CBN_SELCHANGE)
            {
                // The edit field gets the item's text only after this notification.
                const LRESULT index = SendMessageW(m_expression, CB_GETCURSEL, 0, 0);
                if (index >= 0 && static_cast<std::size_t>(index) < s_settings.history.size())
                {
                    SetWindowTextW(m_expression, s_settings.history[static_cast<std::size_t>(index)].c_str());
                    Evaluate();
                }
            }
            return;
        case kIdInput:
            if (code == CBN_SELCHANGE)
            {
                s_settings.input = Input();
                SaveXPathSettings(s_settings);
                Evaluate();
            }
            return;
        case kIdAnyNamespace:
            if (code == BN_CLICKED)
            {
                s_settings.anyNamespace = AnyNamespace();
                SaveXPathSettings(s_settings);
                Evaluate();
            }
            return;
        default:
            break;
        }
    }

    // Menu commands: from the accelerators and the CodeWindow's context menu.
    switch (id)
    {
    case IDM_COPY:
        CopySelection();
        return;
    case IDM_SELECT_ALL:
        m_code->SelectAll();
        m_code->Focus();
        return;
    case IDM_SELECT_STRING:
    case IDM_COPY_STRING:
        if (m_code->SelectContent(id == IDM_SELECT_STRING))
        {
            m_code->Focus();
            if (id == IDM_COPY_STRING)
            {
                CopySelection();
            }
        }
        else if (id == IDM_COPY_STRING && m_code->ContentAtSelection() != CodeWindow::ContentKind::None)
        {
            CopySelection();
        }
        else
        {
            MessageBeep(MB_OK);
        }
        return;
    case IDM_FIND:
        m_code->ShowFind();
        return;
    case IDM_GOTO_LINE:
        m_code->ShowGoToLine();
        return;
    case IDM_FIND_NEXT:
    case IDM_FIND_PREVIOUS:
        m_code->FindNext(id == IDM_FIND_NEXT);
        return;
    case IDM_FOLD_ALL:
    case IDM_UNFOLD_ALL:
        m_foldedLevels = id == IDM_FOLD_ALL ? CodeWindow::kAllFoldLevels : 0u;
        m_code->SetFoldedLevels(m_foldedLevels);
        return;
    case IDM_ZOOM_IN:
    case IDM_ZOOM_OUT:
    case IDM_ZOOM_RESET:
        m_code->SetZoom(id == IDM_ZOOM_RESET ? 0 : m_code->Zoom() + (id == IDM_ZOOM_IN ? 1 : -1));
        return;
    case IDM_XPATH_FILTER:
        FocusExpression();
        return;
    case IDM_CLOSE_WINDOW:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        return;
    default:
        break;
    }

    for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
    {
        if (kFoldLevelCommands[level] == static_cast<UINT>(id))
        {
            m_foldedLevels ^= 1u << level;
            m_code->SetFoldedLevels(m_foldedLevels);
            return;
        }
    }

    // Everything else is the main window's business: Ctrl+M, Ctrl+N, Ctrl+H, ...
    if (HWND owner = GetWindow(m_hwnd, GW_OWNER))
    {
        SendMessageW(owner, WM_COMMAND, MAKEWPARAM(id, 0), 0);
    }
}

LRESULT CALLBACK FilterWindow::ExpressionEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                                  UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<FilterWindow*>(data);
    switch (message)
    {
    case WM_KEYDOWN:
        switch (wParam)
        {
        case VK_RETURN:
            // Unless the list is open: then Enter takes the item, as usual.
            if (SendMessageW(window->m_expression, CB_GETDROPPEDSTATE, 0, 0) == FALSE)
            {
                window->Evaluate();
                window->Remember(window->Expression());
                return 0;
            }
            break;
        case VK_ESCAPE:
            if (SendMessageW(window->m_expression, CB_GETDROPPEDSTATE, 0, 0) == FALSE)
            {
                PostMessageW(window->m_hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            break;
        case VK_TAB:
            if (GetKeyState(VK_SHIFT) >= 0)
            {
                window->m_code->Focus();
            }
            else
            {
                SetFocus(window->m_anyNamespace);
            }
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
        // Handled on WM_KEYDOWN; the edit would beep. Ctrl+A arrives as 0x01.
        if (wParam == L'\r' || wParam == 0x1B || wParam == L'\t' || wParam == 0x01)
        {
            return 0;
        }
        break;

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, ExpressionEditProc, 0);
        break;

    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT FilterWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_DESTROY:
        OnDestroy();
        return 0;

    case WM_SIZE:
        Layout();
        return 0;

    case WM_GETMINMAXINFO:
    {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        const UINT dpi = GetDpiForWindow(m_hwnd);
        info->ptMinTrackSize.x = Scale(420, dpi);
        info->ptMinTrackSize.y = Scale(200, dpi);
        return 0;
    }

    case WM_ACTIVATE:
        // Back to where the focus was when the window was left, as dialogs do.
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            const HWND focus = GetFocus();
            m_lastFocus = focus != nullptr && IsChild(m_hwnd, focus) ? focus : nullptr;
        }
        else if (HIWORD(wParam) == 0 && m_lastFocus != nullptr && IsWindow(m_lastFocus) && IsChild(m_hwnd, m_lastFocus))
        {
            SetFocus(m_lastFocus);
            return 0;
        }
        break;

    case WM_SETFOCUS:
        SetFocus(m_expression);
        return 0;

    case WM_TIMER:
        if (wParam == kEvaluateTimer)
        {
            Evaluate();
            return 0;
        }
        if (wParam == kBusyTimer)
        {
            KillTimer(m_hwnd, kBusyTimer);
            if (m_pending)
            {
                SetStatus(L"Evaluating...", false);
            }
            return 0;
        }
        break;

    case WM_APP_XPATH_RESULT:
        OnResult(std::unique_ptr<XPathResult>(reinterpret_cast<XPathResult*>(lParam)));
        return 0;

    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
        return 0;

    case WM_CODE_SELECTION_CHANGED:
    case WM_CODE_ZOOM_CHANGED:
    case WM_CODE_TAB_WIDTH_CHANGED:
        return 0;

    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(lParam) == m_status)
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            const Palette& colours = Theme::Colors();
            SetTextColor(hdc, m_statusError ? colours.error : colours.faceText);
            SetBkColor(hdc, colours.face);
            return reinterpret_cast<LRESULT>(Theme::Brush(colours.face));
        }
        [[fallthrough]];
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
        if (LRESULT brush = 0; Theme::HandleCtlColor(message, wParam, brush))
        {
            return brush;
        }
        break;

    case WM_ERASEBKGND:
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, Theme::Brush(Theme::Colors().face));
        return 1;
    }

    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETNONCLIENTMETRICS)
        {
            CreateControls();
            if (m_code != nullptr)
            {
                m_code->UpdateFonts();
            }
            Layout();
        }
        break;

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
