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
#include "XPathCompletion.h"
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

    /// Window class of the popup with the suggestions (Ctrl+Space).
    constexpr wchar_t kCompletionClassName[] = L"CLIPWATCH_XPATH_COMPLETION";

    /// Suggestions shown at once; more scroll.
    constexpr int kCompletionRows = 12;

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
    if (RegisterClassExW(&windowClass) == 0)
    {
        return false;
    }

    WNDCLASSEXW completionClass{};
    completionClass.cbSize        = sizeof(completionClass);
    completionClass.style         = CS_DROPSHADOW;
    completionClass.lpfnWndProc   = CompletionProc;
    completionClass.hInstance     = instance;
    completionClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    completionClass.lpszClassName = kCompletionClassName;
    return RegisterClassExW(&completionClass) != 0;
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
    m_code->SetSymbols(options.symbols);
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
    DestroyCompletion();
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
        DestroyCompletion();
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
        m_expressionEdit = info.hwndItem;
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
                        L"(Alt+Down). Ctrl+Space lists the names, axes, functions and operators that may come "
                        L"at the caret. Escape closes the window." },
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
                if (CompletionVisible() && !m_inserting)
                {
                    ShowCompletion(false);  // narrows the list to what was typed
                }
            }
            else if (code == CBN_DROPDOWN)
            {
                HideCompletion();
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

// ---------------------------------------------------------------------------- suggestions (Ctrl+Space)

const XPathCompletion::Names& FilterWindow::DocumentNames()
{
    static const std::wstring empty;
    const std::wstring& text = m_source != nullptr ? *m_source : empty;
    const XPathInput input = XPathEngine::ResolveInput(Input(), m_sourceLanguage, text);
    if (m_names == nullptr || m_namesSource != m_source || m_namesInput != input)
    {
        const XPathCompletion::Source source = input == XPathInput::Xml    ? XPathCompletion::Source::Xml
                                               : input == XPathInput::Json ? XPathCompletion::Source::Json
                                                                           : XPathCompletion::Source::Text;
        m_names = std::make_unique<XPathCompletion::Names>(XPathCompletion::Names::Scan(text, source));
        m_namesSource = m_source;
        m_namesInput = input;
    }
    return *m_names;
}

bool FilterWindow::CompletionVisible() const noexcept
{
    return m_completion != nullptr && IsWindowVisible(m_completion);
}

bool FilterWindow::CreateCompletion()
{
    if (m_completion != nullptr)
    {
        return true;
    }
    // Not activated: the focus stays in the expression, which takes the keys.
    m_completion = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kCompletionClassName, nullptr,
                                   WS_POPUP | WS_BORDER, 0, 0, 0, 0, m_hwnd, nullptr, hInst, nullptr);
    if (m_completion == nullptr)
    {
        return false;
    }
    SetWindowLongPtrW(m_completion, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_completionList = CreateWindowExW(0, WC_LISTBOXW, nullptr,
                                       WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_OWNERDRAWFIXED | LBS_NODATA |
                                           LBS_NOINTEGRALHEIGHT,
                                       0, 0, 0, 0, m_completion, nullptr, hInst, nullptr);
    if (m_completionList == nullptr)
    {
        DestroyCompletion();
        return false;
    }
    SendMessageW(m_completionList, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
    SetWindowSubclass(m_completionList, CompletionListProc, 0, reinterpret_cast<DWORD_PTR>(this));
    Theme::ApplyToControl(m_completionList);

    HDC hdc = GetDC(m_completionList);
    HGDIOBJ old = SelectObject(hdc, m_font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(hdc, &metrics);
    SelectObject(hdc, old);
    ReleaseDC(m_completionList, hdc);
    m_completionItemHeight = metrics.tmHeight + Scale(4, GetDpiForWindow(m_hwnd));
    SendMessageW(m_completionList, LB_SETITEMHEIGHT, 0, m_completionItemHeight);
    return true;
}

void FilterWindow::HideCompletion() noexcept
{
    if (m_completion != nullptr)
    {
        ShowWindow(m_completion, SW_HIDE);
    }
}

void FilterWindow::DestroyCompletion() noexcept
{
    if (m_completion != nullptr)
    {
        DestroyWindow(m_completion);  // and its list
        m_completion = nullptr;
        m_completionList = nullptr;
    }
}

void FilterWindow::ShowCompletion(bool invoked)
{
    if (m_expressionEdit == nullptr)
    {
        return;
    }
    DWORD selectionStart = 0;
    DWORD caret = 0;
    SendMessageW(m_expressionEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&caret));
    const std::wstring expression = Expression();

    XPathCompletion::Result result = XPathCompletion::Complete(expression, caret, DocumentNames());
    const bool visible = CompletionVisible();
    if (result.items.empty() || (!invoked && visible && result.start != m_completionResult.start))
    {
        // Nothing fits, or the word the list was for is left ("/" typed after a name).
        HideCompletion();
        if (invoked)
        {
            MessageBeep(MB_OK);
        }
        return;
    }

    // The selected item stays selected while typing, if it still matches.
    std::wstring selectedLabel;
    if (visible)
    {
        const LRESULT selected = SendMessageW(m_completionList, LB_GETCURSEL, 0, 0);
        if (selected >= 0 && static_cast<std::size_t>(selected) < m_completionResult.items.size())
        {
            selectedLabel = m_completionResult.items[static_cast<std::size_t>(selected)].label;
        }
    }
    m_completionResult = std::move(result);
    if (invoked && m_completionResult.items.size() == 1)
    {
        AcceptCompletion(0);
        return;
    }
    if (!CreateCompletion())
    {
        return;
    }

    const auto& items = m_completionResult.items;
    std::size_t selected = 0;
    if (!selectedLabel.empty())
    {
        const auto it = std::find_if(items.begin(), items.end(),
                                     [&](const XPathCompletion::Item& item) { return item.label == selectedLabel; });
        selected = it != items.end() ? static_cast<std::size_t>(it - items.begin()) : 0;
    }
    SendMessageW(m_completionList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(m_completionList, LB_SETCOUNT, items.size(), 0);
    SendMessageW(m_completionList, LB_SETCURSEL, selected, 0);
    SendMessageW(m_completionList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(m_completionList, nullptr, TRUE);

    // As wide as the longest label with its kind.
    const UINT dpi = GetDpiForWindow(m_hwnd);
    HDC hdc = GetDC(m_completionList);
    HGDIOBJ old = SelectObject(hdc, m_font);
    int labelWidth = 0;
    int kindWidth = 0;
    for (const XPathCompletion::Item& item : items)
    {
        SIZE size{};
        GetTextExtentPoint32W(hdc, item.label.c_str(), static_cast<int>(item.label.size()), &size);
        labelWidth = std::max(labelWidth, static_cast<int>(size.cx));
        const wchar_t* kind = XPathCompletion::KindName(item.kind);
        GetTextExtentPoint32W(hdc, kind, static_cast<int>(std::wcslen(kind)), &size);
        kindWidth = std::max(kindWidth, static_cast<int>(size.cx));
    }
    SelectObject(hdc, old);
    ReleaseDC(m_completionList, hdc);

    const int rows = std::min(static_cast<int>(items.size()), kCompletionRows);
    const int border = GetSystemMetricsForDpi(SM_CXBORDER, dpi);
    const int scrollBar = static_cast<int>(items.size()) > kCompletionRows ? GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) : 0;
    const int width = std::min(Scale(560, dpi), labelWidth + kindWidth + Scale(32, dpi)) + scrollBar + 2 * border;
    const int height = rows * m_completionItemHeight + 2 * border;

    // Under the start of the word, below the expression; above it if there is no room.
    POINT at{};
    const LRESULT position = SendMessageW(m_expressionEdit, EM_POSFROMCHAR, m_completionResult.start, 0);
    if (m_completionResult.start < expression.size() && position != -1)
    {
        at.x = static_cast<short>(LOWORD(position));
    }
    else
    {
        GetCaretPos(&at);
    }
    ClientToScreen(m_expressionEdit, &at);
    RECT combo{};
    GetWindowRect(m_expression, &combo);  // the field only; the drop-down list is a window of its own
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    int x = std::clamp(static_cast<int>(at.x) - Scale(4, dpi), static_cast<int>(work.left),
                       std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width));
    int y = combo.bottom;
    if (y + height > work.bottom && combo.top - height >= work.top)
    {
        y = combo.top - height;
    }
    SetWindowPos(m_completion, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SendMessageW(m_completionList, LB_SETTOPINDEX,
                 selected >= static_cast<std::size_t>(rows) ? selected - static_cast<std::size_t>(rows) + 1 : 0, 0);
}

void FilterWindow::MoveCompletionSelection(int delta)
{
    const LRESULT count = SendMessageW(m_completionList, LB_GETCOUNT, 0, 0);
    if (count <= 0)
    {
        return;
    }
    const LRESULT current = SendMessageW(m_completionList, LB_GETCURSEL, 0, 0);
    LRESULT next = current + delta;
    if (delta == 1 || delta == -1)
    {
        next = (next + count) % count;  // round, as in other lists of this kind
    }
    SendMessageW(m_completionList, LB_SETCURSEL, std::clamp<LRESULT>(next, 0, count - 1), 0);
}

void FilterWindow::AcceptCompletion(std::size_t index)
{
    if (index >= m_completionResult.items.size() || m_expressionEdit == nullptr)
    {
        HideCompletion();
        return;
    }
    const XPathCompletion::Item item = m_completionResult.items[index];
    const std::size_t start = m_completionResult.start;
    HideCompletion();

    DWORD selectionStart = 0;
    DWORD caret = 0;
    SendMessageW(m_expressionEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&caret));
    m_inserting = true;
    SendMessageW(m_expressionEdit, EM_SETSEL, start, std::max<std::size_t>(start, caret));
    SendMessageW(m_expressionEdit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(item.insert.c_str()));
    m_inserting = false;
    const std::size_t position = start + item.caret;
    SendMessageW(m_expressionEdit, EM_SETSEL, position, position);

    // After an axis the name comes next: offer it right away.
    if (item.kind == XPathCompletion::Kind::Axis)
    {
        ShowCompletion(false);
    }
}

void FilterWindow::DrawCompletionItem(const DRAWITEMSTRUCT& item) const
{
    if (item.itemID == static_cast<UINT>(-1) || item.itemID >= m_completionResult.items.size())
    {
        return;
    }
    const XPathCompletion::Item& suggestion = m_completionResult.items[item.itemID];
    const Palette& colours = Theme::Colors();
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const COLORREF back = selected ? colours.selection : colours.window;
    const COLORREF fore = selected ? colours.selectionText : colours.text;

    HDC hdc = item.hDC;
    FillRect(hdc, &item.rcItem, Theme::Brush(back));
    HGDIOBJ old = SelectObject(hdc, m_font);
    SetBkMode(hdc, TRANSPARENT);
    const int padding = Scale(6, GetDpiForWindow(m_hwnd));

    RECT text = item.rcItem;
    text.left += padding;
    text.right -= padding;
    SetTextColor(hdc, selected ? colours.selectionText : colours.grayText);
    const wchar_t* kind = XPathCompletion::KindName(suggestion.kind);
    DrawTextW(hdc, kind, -1, &text, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SIZE kindSize{};
    GetTextExtentPoint32W(hdc, kind, static_cast<int>(std::wcslen(kind)), &kindSize);
    text.right -= kindSize.cx + padding;
    SetTextColor(hdc, fore);
    DrawTextW(hdc, suggestion.label.c_str(), static_cast<int>(suggestion.label.size()), &text,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, old);
}

LRESULT CALLBACK FilterWindow::CompletionProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* window = reinterpret_cast<FilterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SIZE:
        if (window != nullptr && window->m_completionList != nullptr)
        {
            MoveWindow(window->m_completionList, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
        }
        return 0;
    case WM_DRAWITEM:
        if (window != nullptr)
        {
            window->DrawCompletionItem(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        }
        break;
    case WM_CTLCOLORLISTBOX:
        return reinterpret_cast<LRESULT>(Theme::Brush(Theme::Colors().window));
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK FilterWindow::CompletionListProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                                  UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<FilterWindow*>(data);
    switch (message)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    {
        // Handled here, so the list does not take the focus from the expression.
        const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam);
        if (HIWORD(hit) == 0)
        {
            SendMessageW(hwnd, LB_SETCURSEL, LOWORD(hit), 0);
            if (message == WM_LBUTTONDBLCLK)
            {
                window->AcceptCompletion(LOWORD(hit));
            }
        }
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, CompletionListProc, 0);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK FilterWindow::ExpressionEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                                  UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<FilterWindow*>(data);
    switch (message)
    {
    case WM_KEYDOWN:
        window->m_swallowSpace = false;
        if (wParam == VK_SPACE && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0)
        {
            window->m_swallowSpace = true;  // Ctrl+Space also sends a space as WM_CHAR
            window->ShowCompletion(true);
            return 0;
        }
        if (window->CompletionVisible())
        {
            switch (wParam)
            {
            case VK_DOWN:
            case VK_UP:
                window->MoveCompletionSelection(wParam == VK_DOWN ? 1 : -1);
                return 0;
            case VK_NEXT:
            case VK_PRIOR:
                window->MoveCompletionSelection(wParam == VK_NEXT ? kCompletionRows - 1 : 1 - kCompletionRows);
                return 0;
            case VK_RETURN:
            case VK_TAB:
            {
                const LRESULT selected = SendMessageW(window->m_completionList, LB_GETCURSEL, 0, 0);
                if (selected >= 0)
                {
                    window->AcceptCompletion(static_cast<std::size_t>(selected));
                }
                else
                {
                    window->HideCompletion();
                }
                return 0;
            }
            case VK_ESCAPE:
                window->HideCompletion();
                return 0;
            case VK_LEFT:
            case VK_RIGHT:
            case VK_HOME:
            case VK_END:
                window->HideCompletion();
                break;
            default:
                break;
            }
        }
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
        if (window->m_swallowSpace && wParam == L' ')
        {
            window->m_swallowSpace = false;
            return 0;
        }
        break;

    case WM_KILLFOCUS:
    case WM_LBUTTONDOWN:
        window->HideCompletion();
        break;

    case WM_MOUSEWHEEL:
        if (window->CompletionVisible())
        {
            SendMessageW(window->m_completionList, message, wParam, lParam);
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
        HideCompletion();
        Layout();
        return 0;

    case WM_MOVE:
        HideCompletion();
        break;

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
            HideCompletion();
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
