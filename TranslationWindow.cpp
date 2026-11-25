/**
 * @file TranslationWindow.cpp
 * @brief Implementation of TranslationWindow.
 */

#include "pch.h"
#include "TranslationWindow.h"
#include "ClaudeApi.h"
#include "ClipWatch.h"
#include "CodeWindow.h"
#include "DockPane.h"
#include "Log.h"
#include "MainWindow.h"
#include "Theme.h"
#include "WindowState.h"
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <memory>
#include <utility>

namespace
{
    constexpr wchar_t kClassName[] = L"CLIPWATCH_TRANSLATION";

    /// Child window identifiers.
    constexpr int kIdLabel = 100;
    constexpr int kIdLanguage = 101;
    constexpr int kIdTranslate = 102;
    constexpr int kIdSettings = 103;
    constexpr int kIdStatus = 104;

    /// The view shows what arrived at most this often, so a long text does not slow it down.
    constexpr UINT_PTR kRefreshTimer = 1;
    constexpr UINT kRefreshDelay = 120;

    /// Offered in the list; any other language can be typed.
    constexpr const wchar_t* kLanguages[] = {
        L"Deutsch", L"English", L"Français", L"Italiano", L"Español", L"Português",
        L"Nederlands", L"Polski", L"Čeština", L"Svenska", L"Dansk", L"Norsk", L"Suomi",
        L"Türkçe", L"Русский",
        L"Українська", L"Ελληνικά",
        L"中文", L"日本語", L"한국어", L"العربية",
        L"עברית", L"हिन्दी",
    };

    TranslationSettings s_settings;
    bool s_settingsLoaded = false;

    struct CreateParameters
    {
        FilterViewOptions options;
        HWND main = nullptr;
    };

    void LoadSettings()
    {
        if (!s_settingsLoaded)
        {
            s_settings = LoadTranslationSettings();
            s_settingsLoaded = true;
        }
    }

    void SaveSettings()
    {
        if (!SaveTranslationSettings(s_settings))
        {
            LOG_DETAILED_MESSAGE(Warning, L"Translation settings could not be saved", GetSettingsFilePath().wstring());
        }
    }

    [[nodiscard]] int Scale(int value, UINT dpi) noexcept
    {
        return MulDiv(value, static_cast<int>(dpi), 96);
    }

    /**
     * @brief Moves a control without letting Windows copy its old picture along.
     *
     * The splitter of the pane moves the controls on every step; copied, the
     * buttons were left half drawn. Not copied, each one draws itself anew,
     * and nothing else needs to be erased, so nothing flickers.
     */
    void PlaceControl(HWND control, int x, int y, int width, int height) noexcept
    {
        SetWindowPos(control, nullptr, x, y, std::max(0, width), std::max(0, height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    }

    [[nodiscard]] std::size_t CountLines(const std::wstring& text) noexcept
    {
        // As Scintilla counts: \r\n, \n and \r each end a line.
        std::size_t lines = 1;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == L'\n' || (text[i] == L'\r' && (i + 1 == text.size() || text[i + 1] != L'\n')))
            {
                ++lines;
            }
        }
        return lines;
    }

    [[nodiscard]] std::wstring Trimmed(std::wstring text)
    {
        const auto notSpace = [](wchar_t c) { return !std::iswspace(c); };
        text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
        text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
        return text;
    }
}

bool TranslationWindow::Register(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.lpszClassName = kClassName;
    return RegisterClassExW(&windowClass) != 0;
}

HWND TranslationWindow::Create(HWND parent, HWND main, const FilterViewOptions& options)
{
    LoadSettings();
    CreateParameters parameters{ options, main };
    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClassName, L"Translation", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                0, 0, 0, 0, parent, nullptr, hInst, &parameters);
    if (hwnd == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Translation window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
    }
    return hwnd;
}

DockState TranslationWindow::Dock()
{
    LoadSettings();
    return s_settings.dock;
}

void TranslationWindow::SaveDock(const DockState& state)
{
    LoadSettings();
    s_settings.dock = state;
    SaveSettings();
}

TranslationWindow* TranslationWindow::From(HWND hwnd) noexcept
{
    wchar_t className[32]{};
    if (hwnd == nullptr || GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) == 0 ||
        wcscmp(className, kClassName) != 0)
    {
        return nullptr;
    }
    return reinterpret_cast<TranslationWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

LRESULT CALLBACK TranslationWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        const auto* parameters = static_cast<const CreateParameters*>(create->lpCreateParams);
        auto* window = new TranslationWindow(hwnd, parameters != nullptr ? parameters->main : nullptr);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    }

    auto* window = reinterpret_cast<TranslationWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

bool TranslationWindow::OnCreate(const FilterViewOptions& options)
{
    CreateControls();

    m_codeWindow = CodeWindow::Create(m_hwnd, IDC_CODE, hInst);
    m_code = CodeWindow::From(m_codeWindow);
    if (m_code == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Code window of the translation could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return false;
    }
    m_code->SetWordWrap(options.wordWrap);
    m_code->SetMiniMap(options.miniMap);
    m_code->SetStatusBar(options.statusBar);
    m_code->SetSymbols(options.symbols);
    m_code->SetTabWidth(options.tabWidth);
    m_code->SetZoom(options.zoom);
    ShowWindow(m_codeWindow, SW_SHOWNA);

    ApplyTheme();
    Layout();
    UpdateTitle();
    UpdateButtons();
    if (ClaudeApi::ApiKey().empty())
    {
        SetStatus(L"Enter an API key from console.anthropic.com with \"Claude settings\" first.", false);
    }
    LOG_MESSAGE(Info, L"Translation opened");
    return true;
}

void TranslationWindow::OnDestroy()
{
    m_stop.request_stop();
    KillTimer(m_hwnd, kRefreshTimer);
    if (m_font != nullptr)
    {
        DeleteObject(m_font);
        m_font = nullptr;
    }
    if (m_main != nullptr)
    {
        SendMessageW(m_main, WM_TRANSLATION_CLOSED, reinterpret_cast<WPARAM>(m_hwnd), 0);
    }
    LOG_MESSAGE(Info, L"Translation closed");
}

void TranslationWindow::CreateControls()
{
    HFONT old = m_font;
    m_font = nullptr;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, GetDpiForWindow(m_hwnd)))
    {
        m_font = CreateFontIndirectW(&metrics.lfMessageFont);
    }

    if (m_language != nullptr)
    {
        // A new font for controls that exist: after a change of the system font or the DPI.
        for (HWND control : { m_label, m_language, m_translate, m_settings, m_status })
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

    m_label = control(WC_STATICW, L"Into", SS_CENTERIMAGE | SS_NOPREFIX, kIdLabel);
    m_language = control(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL, kIdLanguage, 300);
    m_translate = control(WC_BUTTONW, L"Translate", WS_TABSTOP | BS_PUSHBUTTON, kIdTranslate);
    m_settings = control(WC_BUTTONW, L"Claude settings", WS_TABSTOP | BS_PUSHBUTTON, kIdSettings);
    m_status = control(WC_STATICW, L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS, kIdStatus);

    for (const wchar_t* language : kLanguages)
    {
        SendMessageW(m_language, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(language));
    }
    SetWindowTextW(m_language, s_settings.language.c_str());

    COMBOBOXINFO info{};
    info.cbSize = sizeof(info);
    if (GetComboBoxInfo(m_language, &info) && info.hwndItem != nullptr)
    {
        SendMessageW(info.hwndItem, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Target language"));
        SetWindowSubclass(info.hwndItem, LanguageEditProc, 0, reinterpret_cast<DWORD_PTR>(this));
    }
}

void TranslationWindow::Layout()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int margin = Scale(6, dpi);
    const int gap = Scale(4, dpi);
    const int width = client.right - client.left;

    RECT comboRect{};
    GetWindowRect(m_language, &comboRect);
    const int rowHeight = comboRect.bottom - comboRect.top;

    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ old = SelectObject(hdc, m_font);
    auto textWidth = [hdc](const wchar_t* text)
    {
        SIZE size{};
        GetTextExtentPoint32W(hdc, text, static_cast<int>(wcslen(text)), &size);
        return static_cast<int>(size.cx);
    };
    const int labelWidth = textWidth(L"Into");
    const int buttonPadding = Scale(20, dpi);
    const int translateWidth = std::max(textWidth(L"Translate"), textWidth(L"Stop")) + buttonPadding;
    const int settingsWidth = textWidth(L"Claude settings") + buttonPadding;
    TEXTMETRICW metrics{};
    GetTextMetricsW(hdc, &metrics);
    SelectObject(hdc, old);
    ReleaseDC(m_hwnd, hdc);

    int x = margin;
    const int y = margin;
    PlaceControl(m_label, x, y, labelWidth, rowHeight);
    x += labelWidth + gap;
    const int languageWidth = std::max(Scale(90, dpi), width - x - gap - translateWidth - gap - settingsWidth - margin);
    PlaceControl(m_language, x, y, languageWidth, Scale(300, dpi));
    x += languageWidth + gap;
    PlaceControl(m_translate, x, y, translateWidth, rowHeight);
    x += translateWidth + gap;
    PlaceControl(m_settings, x, y, settingsWidth, rowHeight);

    const int statusTop = y + rowHeight + gap;
    const int statusHeight = metrics.tmHeight + Scale(4, dpi);
    PlaceControl(m_status, margin, statusTop, std::max(0, width - 2 * margin), statusHeight);

    const int codeTop = statusTop + statusHeight + gap;
    MoveWindow(m_codeWindow, 0, codeTop, width, std::max(0, static_cast<int>(client.bottom) - codeTop), TRUE);
}

void TranslationWindow::UpdateTitle()
{
    std::wstring title = L"Translation";
    if (const std::wstring& language = m_targetLanguage.empty() ? s_settings.language : m_targetLanguage;
        !language.empty())
    {
        title += L" – ";  // en dash; escaped, the file is not UTF-8 for MSVC
        title += language;
    }
    SetWindowTextW(m_hwnd, title.c_str());
    if (DockPane* pane = DockPane::From(GetParent(m_hwnd)))
    {
        pane->SetTitle(m_hwnd, title);
    }
}

void TranslationWindow::UpdateButtons()
{
    SetWindowTextW(m_translate, m_running ? L"Stop" : L"Translate");
}

void TranslationWindow::SetStatus(std::wstring text, bool error)
{
    m_statusError = error;
    SetWindowTextW(m_status, text.c_str());
    InvalidateRect(m_status, nullptr, TRUE);
}

void TranslationWindow::ApplyTheme()
{
    for (HWND control : { m_label, m_language, m_translate, m_settings, m_status })
    {
        Theme::ApplyToControl(control);
    }
    if (m_code != nullptr)
    {
        m_code->ApplyTheme();
    }
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

void TranslationWindow::Focus() const
{
    if (m_code != nullptr)
    {
        m_code->Focus();
    }
}

std::wstring TranslationWindow::LanguageText() const
{
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(m_language)), L'\0');
    if (!text.empty())
    {
        GetWindowTextW(m_language, text.data(), static_cast<int>(text.size() + 1));
    }
    return Trimmed(std::move(text));
}

void TranslationWindow::TakeLanguage()
{
    const std::wstring language = LanguageText();
    if (language.empty())
    {
        SetWindowTextW(m_language, s_settings.language.c_str());
        return;
    }
    if (language == s_settings.language)
    {
        return;
    }
    s_settings.language = language;
    SaveSettings();
    LOG_DETAILED_MESSAGE(Info, L"Translation language changed", language);
    UpdateTitle();
    if (HasSource())
    {
        Start();  // the same text into the new language
    }
}

bool TranslationWindow::ShowSettings(HWND owner)
{
    LoadSettings();
    std::wstring model = s_settings.model;
    if (!ClaudeApi::ShowSettingsDialog(owner, model))
    {
        return false;
    }
    if (model != s_settings.model)
    {
        s_settings.model = model;
        SaveSettings();
        LOG_DETAILED_MESSAGE(Info, L"Translation model changed", model);
    }
    return true;
}

void TranslationWindow::OnSettingsChanged()
{
    if (!m_running && !HasSource())
    {
        SetStatus(ClaudeApi::ApiKey().empty()
                      ? L"Enter an API key from console.anthropic.com with \"Claude settings\" first."
                      : L"Select text in the window, or nothing for all of it, and press Translate (Ctrl+Shift+T).",
                  false);
    }
}

// ---------------------------------------------------------------------------- translating

void TranslationWindow::Translate(const std::wstring& text, std::size_t firstLine, unsigned version,
                                  const std::wstring& what)
{
    // A language typed but not confirmed yet counts.
    if (const std::wstring language = LanguageText(); !language.empty() && language != s_settings.language)
    {
        s_settings.language = language;
        SaveSettings();
    }
    m_text = text;
    m_image.reset();
    m_what = what;
    m_sourceVersion = version;
    m_sourceShown = version != 0;
    m_doneStatus.clear();
    m_firstLine = firstLine;
    m_textLines = CountLines(text);
    Start();
}

void TranslationWindow::TranslateImage(std::shared_ptr<const std::vector<std::uint8_t>> png, const std::wstring& what)
{
    if (png == nullptr || png->empty())
    {
        return;
    }
    if (const std::wstring language = LanguageText(); !language.empty() && language != s_settings.language)
    {
        s_settings.language = language;
        SaveSettings();
    }
    m_text.clear();
    m_image = std::move(png);
    m_what = what;
    m_sourceVersion = 0;  // an image does not scroll with its translation
    m_sourceShown = false;
    m_doneStatus.clear();
    m_firstLine = 0;
    m_textLines = 1;
    Start();
}

void TranslationWindow::Start()
{
    Stop();
    if (!HasSource())
    {
        return;
    }
    m_stop = std::stop_source();
    ++m_generation;
    m_running = true;
    m_dirty = false;
    m_translation.clear();
    m_targetLanguage = s_settings.language;
    m_sourceLanguage.clear();
    m_started = GetTickCount64();
    m_setTop = -1;
    m_code->Clear();
    UpdateTitle();
    UpdateButtons();
    SetStatus(L"Translating " + m_what + L" into " + m_targetLanguage + L" with " + s_settings.model + L"...", false);

    ClaudeApi::StartTranslation(m_hwnd, m_generation, { m_text, m_image, m_targetLanguage, s_settings.model },
                                m_stop.get_token());
}

void TranslationWindow::Stop()
{
    if (!m_running)
    {
        return;
    }
    m_stop.request_stop();
    ++m_generation;  // what the old request still posts is dropped
    m_running = false;
    KillTimer(m_hwnd, kRefreshTimer);
    Refresh();
    UpdateButtons();
    SetStatus(L"Stopped; the translation is incomplete.", false);
}

void TranslationWindow::OnEvent(unsigned generation, const ClaudeTranslationEvent& event)
{
    if (generation != m_generation || !m_running)
    {
        return;
    }
    switch (event.kind)
    {
    case ClaudeTranslationEvent::Kind::Source:
        m_sourceLanguage = event.text;
        if (_wcsicmp(m_sourceLanguage.c_str(), L"none") == 0)
        {
            m_sourceLanguage.clear();  // an image without text; the translation says so
            break;
        }
        SetStatus(L"Translating " + m_what + L" from " + m_sourceLanguage + L" into " + m_targetLanguage + L"...", false);
        break;

    case ClaudeTranslationEvent::Kind::Text:
        // The prompt puts the text on a line of its own after <text>; a first line break is not the text's.
        if (m_translation.empty() && !event.text.empty() && (event.text.front() == L'\n') &&
            !(m_text.starts_with(L"\n") || m_text.starts_with(L"\r")))
        {
            m_translation.append(event.text, 1);
        }
        else
        {
            m_translation += event.text;
        }
        if (!m_dirty)
        {
            m_dirty = true;
            SetTimer(m_hwnd, kRefreshTimer, kRefreshDelay, nullptr);
        }
        break;

    case ClaudeTranslationEvent::Kind::Done:
    {
        m_running = false;
        KillTimer(m_hwnd, kRefreshTimer);
        // A line break Claude added at the end, that the text does not have.
        if (m_translation.ends_with(L"\n") && !(m_text.ends_with(L"\n") || m_text.ends_with(L"\r")))
        {
            m_translation.pop_back();
        }
        m_dirty = true;
        Refresh();
        UpdateButtons();
        const double seconds = static_cast<double>(GetTickCount64() - m_started) / 1000.0;
        wchar_t time[32]{};
        swprintf_s(time, L"%.1f s", seconds);
        std::wstring status = L"Translated " + m_what +
                              (m_sourceLanguage.empty() ? std::wstring() : L" from " + m_sourceLanguage) + L" into " +
                              m_targetLanguage + L" in " + time + L".";
        if (!event.text.empty())
        {
            status += L" " + event.text;
        }
        else if (m_sourceVersion != 0 && !m_sourceShown)
        {
            status += L" The window shows another text now; Translate translates it.";
        }
        else if (Synchronized() && m_code->LineCount() != m_textLines)
        {
            status += L" The lines do not match exactly; scrolling follows proportionally.";
        }
        SetStatus(status, !event.text.empty());
        m_doneStatus = status;
        LOG_DETAILED_MESSAGE(Info, L"Translation finished", std::wstring(time));
        break;
    }

    case ClaudeTranslationEvent::Kind::Error:
        m_running = false;
        KillTimer(m_hwnd, kRefreshTimer);
        Refresh();
        UpdateButtons();
        // One line in the status; the whole message in the view if nothing was translated.
        if (m_translation.empty())
        {
            m_code->SetContent(event.text, Language::None, {});
        }
        {
            std::wstring line = event.text;
            std::replace(line.begin(), line.end(), L'\n', L' ');
            SetStatus(line, true);
        }
        break;
    }
}

void TranslationWindow::Refresh()
{
    if (!m_dirty || m_code == nullptr)
    {
        return;
    }
    m_dirty = false;
    m_code->SetContent(m_translation, Language::None, {});
    if (Synchronized())
    {
        FollowSource(m_sourceTop);
    }
}

// ---------------------------------------------------------------------------- scrolling together

bool TranslationWindow::Synchronized() const noexcept
{
    return m_sourceShown && !m_text.empty();
}

void TranslationWindow::SetMainVersion(unsigned version)
{
    const bool shown = m_sourceVersion != 0 && version == m_sourceVersion;
    if (shown == m_sourceShown)
    {
        return;
    }
    m_sourceShown = shown;
    LOG_DETAILED_MESSAGE(Debug, shown ? L"Translation follows the text again" : L"Translation no longer follows the text",
                         L"text version " + std::to_wstring(version) + L", translated " + std::to_wstring(m_sourceVersion));
    if (m_running || !HasSource())
    {
        return;
    }
    if (!shown)
    {
        SetStatus(L"The window shows another text now; Translate translates it.", false);
    }
    else if (!m_doneStatus.empty())
    {
        SetStatus(m_doneStatus, false);
    }
}

void TranslationWindow::FollowSourceSelection(std::size_t first, std::size_t last, bool caretOnly)
{
    if (!Synchronized() || m_code == nullptr || m_translation.empty())
    {
        return;
    }
    // Lines before the translated part (a selection was translated) have nothing here.
    if (last < m_firstLine)
    {
        return;
    }
    const std::size_t from = static_cast<std::size_t>(TranslationLine(static_cast<double>(std::max(first, m_firstLine))));
    std::size_t to = static_cast<std::size_t>(TranslationLine(static_cast<double>(last) + 0.999));
    to = std::max(from, std::min(to, m_code->LineCount() - 1));
    if (from >= m_code->LineCount())
    {
        return;
    }
    m_code->SelectLines(from, to, caretOnly);  // CodeWindow does not report it back
}

bool TranslationWindow::SourceSelection(std::size_t& first, std::size_t& last, bool& caretOnly) const
{
    if (!Synchronized() || m_code == nullptr || m_translation.empty())
    {
        return false;
    }
    const auto [from, to] = m_code->SelectedLines();
    caretOnly = !m_code->HasSelection();
    first = static_cast<std::size_t>(SourceLine(static_cast<double>(from)));
    last = static_cast<std::size_t>(SourceLine(static_cast<double>(to) + 0.999));
    last = std::max(first, std::min(last, m_firstLine + m_textLines - 1));
    return true;
}

double TranslationWindow::TranslationLine(double sourceLine) const
{
    const double relative = std::max(0.0, sourceLine - static_cast<double>(m_firstLine));
    const auto sourceLines = static_cast<double>(m_textLines);
    const auto lines = static_cast<double>(m_code->LineCount());
    // Line by line while it comes in, or when the counts agree (but for a last line break).
    if (m_running || std::abs(lines - sourceLines) <= 1.0)
    {
        return relative;
    }
    return relative * lines / sourceLines;
}

double TranslationWindow::SourceLine(double translationLine) const
{
    const auto sourceLines = static_cast<double>(m_textLines);
    const auto lines = static_cast<double>(m_code->LineCount());
    double relative = translationLine;
    if (!m_running && std::abs(lines - sourceLines) > 1.0)
    {
        relative = translationLine * sourceLines / lines;
    }
    return static_cast<double>(m_firstLine) + relative;
}

void TranslationWindow::FollowSource(double topLine)
{
    m_sourceTop = topLine;
    if (!Synchronized() || m_code == nullptr)
    {
        return;
    }
    m_code->ScrollTopTo(TranslationLine(topLine));
    m_setTop = m_code->TopLine();
}

double TranslationWindow::SourceTopLine() const
{
    if (!Synchronized() || m_code == nullptr)
    {
        return -1;
    }
    return SourceLine(m_code->TopLine());
}

void TranslationWindow::SetWordWrap(bool wrap)
{
    if (m_code == nullptr)
    {
        return;
    }
    m_code->SetWordWrap(wrap);
    if (Synchronized())
    {
        FollowSource(m_sourceTop);
    }
}

// ---------------------------------------------------------------------------- commands

void TranslationWindow::CopySelection()
{
    std::wstring text;
    if (m_code->HasSelection())
    {
        text = m_code->SelectedText();
    }
    else if (!m_translation.empty())
    {
        m_code->SelectAll();
        text = m_code->SelectedText();
    }
    if (text.empty())
    {
        MessageBeep(MB_OK);
        return;
    }
    MainWindow::CopyText(m_main, text);
}

void TranslationWindow::OnCommand(int id, int code, HWND control)
{
    if (control != nullptr)
    {
        switch (id)
        {
        case kIdLanguage:
            if (code == CBN_SELCHANGE)
            {
                // The edit field gets the item's text only after this notification.
                const LRESULT index = SendMessageW(m_language, CB_GETCURSEL, 0, 0);
                if (index >= 0 && static_cast<std::size_t>(index) < std::size(kLanguages))
                {
                    SetWindowTextW(m_language, kLanguages[index]);
                    TakeLanguage();
                }
            }
            else if (code == CBN_KILLFOCUS)
            {
                // Typed and left: kept, but translated again only with Enter or Translate.
                if (const std::wstring language = LanguageText(); !language.empty() && language != s_settings.language)
                {
                    s_settings.language = language;
                    SaveSettings();
                    UpdateTitle();
                }
            }
            return;
        case kIdTranslate:
            if (code == BN_CLICKED)
            {
                if (m_running)
                {
                    Stop();
                }
                else
                {
                    // With what is selected in the main window now.
                    PostMessageW(m_main, WM_COMMAND, MAKEWPARAM(IDM_TRANSLATE, 0), 0);
                }
            }
            return;
        case kIdSettings:
            if (code == BN_CLICKED)
            {
                if (ShowSettings(GetAncestor(m_hwnd, GA_ROOT)))
                {
                    OnSettingsChanged();
                }
            }
            return;
        default:
            break;
        }
    }

    if (!HandleCommand(id) && m_main != nullptr)
    {
        SendMessageW(m_main, WM_COMMAND, MAKEWPARAM(id, 0), 0);
    }
}

bool TranslationWindow::HandleCommand(int id)
{
    switch (id)
    {
    case IDM_COPY:
        CopySelection();
        return true;
    case IDM_SELECT_ALL:
        m_code->SelectAll();
        m_code->Focus();
        return true;
    case IDM_FIND:
        m_code->ShowFind();
        return true;
    case IDM_GOTO_LINE:
        m_code->ShowGoToLine();
        return true;
    case IDM_FIND_NEXT:
    case IDM_FIND_PREVIOUS:
        m_code->FindNext(id == IDM_FIND_NEXT);
        return true;
    case IDM_ZOOM_IN:
    case IDM_ZOOM_OUT:
    case IDM_ZOOM_RESET:
        m_code->SetZoom(id == IDM_ZOOM_RESET ? 0 : m_code->Zoom() + (id == IDM_ZOOM_IN ? 1 : -1));
        return true;
    case IDM_CLOSE_WINDOW:
        // Ctrl+W in the translation closes the translation, not its main window.
        PostMessageW(m_main, WM_COMMAND, MAKEWPARAM(IDM_TRANSLATION_CLOSE, 0), 0);
        return true;
    default:
        return false;
    }
}

LRESULT CALLBACK TranslationWindow::LanguageEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                                     UINT_PTR /*id*/, DWORD_PTR data)
{
    auto* window = reinterpret_cast<TranslationWindow*>(data);
    if (message == WM_KEYDOWN && wParam == VK_RETURN)
    {
        // Enter: this language from now on, and the text again in it.
        if (window->LanguageText() == s_settings.language && window->HasSource())
        {
            window->Start();
        }
        else
        {
            window->TakeLanguage();
        }
        return 0;
    }
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE)
    {
        SetWindowTextW(window->m_language, s_settings.language.c_str());
        window->Focus();
        return 0;
    }
    if (message == WM_CHAR && (wParam == L'\r' || wParam == 0x1B))
    {
        return 0;  // no beep
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT TranslationWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_DESTROY:
        OnDestroy();
        return 0;

    case WM_SIZE:
        Layout();
        // Another width wraps the lines anew: back to where the source is.
        if (Synchronized() && m_code != nullptr)
        {
            FollowSource(m_sourceTop);
        }
        return 0;

    case WM_SETFOCUS:
        Focus();
        return 0;

    case WM_DPICHANGED_AFTERPARENT:
        CreateControls();
        if (m_code != nullptr)
        {
            m_code->UpdateFonts();
        }
        Layout();
        return 0;

    case WM_TIMER:
        if (wParam == kRefreshTimer)
        {
            KillTimer(m_hwnd, kRefreshTimer);
            Refresh();
            return 0;
        }
        break;

    case WM_CLAUDE_TRANSLATION:
    {
        const std::unique_ptr<ClaudeTranslationEvent> event(reinterpret_cast<ClaudeTranslationEvent*>(lParam));
        if (event != nullptr)
        {
            OnEvent(static_cast<unsigned>(wParam), *event);
        }
        return 0;
    }

    case WM_CODE_SCROLLED:
        // Scrolled by the user (not by FollowSource): the main window's text follows.
        if (m_code != nullptr && Synchronized())
        {
            if (const double top = m_code->TopLine(); std::abs(top - m_setTop) > 1e-6)
            {
                m_setTop = -1;
                SendMessageW(m_main, WM_TRANSLATION_SCROLLED, 0, 0);
            }
        }
        return 0;

    case WM_CODE_SELECTION_MOVED:
        // Selected by the user (not by FollowSourceSelection): the main window selects the matching lines.
        if (m_code != nullptr && Synchronized() && !m_running)
        {
            SendMessageW(m_main, WM_TRANSLATION_SELECTED, 0, 0);
        }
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
