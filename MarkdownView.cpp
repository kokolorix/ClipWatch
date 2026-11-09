/**
 * @file MarkdownView.cpp
 * @brief Implementation of the Markdown view, see MarkdownView.h.
 */

#include "pch.h"
#include "MarkdownView.h"
#include "Log.h"
#include "MarkdownRtf.h"
#include "Theme.h"
#include <commctrl.h>
#include <richedit.h>
#include <shellapi.h>
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

#pragma comment(lib, "Comctl32.lib")

namespace
{
    constexpr UINT_PTR kSubclassId = 1;
    constexpr UINT_PTR kRenderTimer = 1;
    constexpr UINT     kRenderDelay = 120;  ///< ms after the last resize before the RTF is written anew.
    constexpr int      kPadding = 16;       ///< Space around the text in pixels at 96 dpi.

    /// @brief Feeds EM_STREAMIN from a string.
    struct StreamIn
    {
        const std::string* data = nullptr;
        std::size_t        position = 0;
    };

    DWORD CALLBACK ReadStream(DWORD_PTR cookie, LPBYTE buffer, LONG size, LONG* read)
    {
        auto* source = reinterpret_cast<StreamIn*>(cookie);
        const std::size_t count =
            std::min(static_cast<std::size_t>(std::max(size, 0L)), source->data->size() - source->position);
        std::memcpy(buffer, source->data->data() + source->position, count);
        source->position += count;
        *read = static_cast<LONG>(count);
        return 0;
    }

    DWORD CALLBACK WriteStream(DWORD_PTR cookie, LPBYTE buffer, LONG size, LONG* written)
    {
        auto* target = reinterpret_cast<std::string*>(cookie);
        target->append(reinterpret_cast<const char*>(buffer), static_cast<std::size_t>(std::max(size, 0L)));
        *written = size;
        return 0;
    }

    void LoadRtf(HWND edit, const std::string& rtf)
    {
        StreamIn source{ &rtf };
        EDITSTREAM stream{};
        stream.dwCookie = reinterpret_cast<DWORD_PTR>(&source);
        stream.pfnCallback = ReadStream;
        SendMessageW(edit, EM_STREAMIN, SF_RTF, reinterpret_cast<LPARAM>(&stream));
        if (stream.dwError != 0)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Markdown view: RichEdit could not read the RTF",
                                 L"error " + std::to_wstring(stream.dwError));
        }
    }

    bool LoadRichEdit()
    {
        // Loaded once and kept: the class stays registered for the process.
        static const HMODULE library = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return library != nullptr;
    }

    /// @brief Owns a hidden RichEdit window.
    struct HiddenEdit
    {
        HWND hwnd = nullptr;
        ~HiddenEdit()
        {
            if (hwnd != nullptr)
            {
                DestroyWindow(hwnd);
            }
        }
    };
}

HWND MarkdownView::Create(HWND parent, int id, HINSTANCE instance)
{
    if (!LoadRichEdit())
    {
        LOG_DETAILED_MESSAGE(Warning, L"RichEdit control not available", L"GetLastError: " + std::to_wstring(GetLastError()));
        return nullptr;
    }
    HWND hwnd = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                                WS_CHILD | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                                    ES_NOHIDESEL | ES_SAVESEL,
                                0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance,
                                nullptr);
    if (hwnd == nullptr)
    {
        return nullptr;
    }
    auto view = std::unique_ptr<MarkdownView>(new MarkdownView(hwnd));
    if (!SetWindowSubclass(hwnd, Proc, kSubclassId, reinterpret_cast<DWORD_PTR>(view.get())))
    {
        DestroyWindow(hwnd);
        return nullptr;
    }
    view.release();  // freed on WM_NCDESTROY

    SendMessageW(hwnd, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);
    SendMessageW(hwnd, EM_AUTOURLDETECT, FALSE, 0);  // links come from the Markdown, as fields
    SendMessageW(hwnd, EM_SETEVENTMASK, 0, ENM_SELCHANGE | ENM_LINK);
    SendMessageW(hwnd, EM_SETEDITSTYLE, SES_HYPERLINKTOOLTIPS, SES_HYPERLINKTOOLTIPS);
    if (MarkdownView* created = From(hwnd))
    {
        created->ApplyTheme();
    }
    return hwnd;
}

MarkdownView* MarkdownView::From(HWND hwnd) noexcept
{
    DWORD_PTR data = 0;
    if (hwnd == nullptr || !GetWindowSubclass(hwnd, Proc, kSubclassId, &data))
    {
        return nullptr;
    }
    return reinterpret_cast<MarkdownView*>(data);
}

LRESULT CALLBACK MarkdownView::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
{
    auto* view = reinterpret_cast<MarkdownView*>(data);
    switch (message)
    {
    case WM_SIZE:
    {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        view->UpdateFormattingRect();
        // Tables and code boxes are laid out for a width: written anew
        // once the size settles.
        if (!view->m_markdown.empty() && LOWORD(lParam) != view->m_renderedWidth && LOWORD(lParam) > 0)
        {
            SetTimer(hwnd, kRenderTimer, kRenderDelay, nullptr);
        }
        return result;
    }
    case WM_TIMER:
        if (wParam == kRenderTimer)
        {
            KillTimer(hwnd, kRenderTimer);
            view->Render();
            return 0;
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, Proc, kSubclassId);
        delete view;
        return DefSubclassProc(hwnd, message, wParam, lParam);
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void MarkdownView::UpdateFormattingRect() const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int padding = MulDiv(kPadding, static_cast<int>(GetDpiForWindow(m_hwnd)), 96);
    RECT text{ client.left + padding, client.top + padding / 2, client.right - padding, client.bottom };
    if (text.right <= text.left)
    {
        text = client;
    }
    SendMessageW(m_hwnd, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&text));
}

long MarkdownView::TextWidth() const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int dpi = static_cast<int>(GetDpiForWindow(m_hwnd));
    // Less than the formatting rectangle, so a table never forces a horizontal scroll.
    const int pixels = std::max(160, static_cast<int>(client.right - client.left) - MulDiv(2 * kPadding + 8, dpi, 96));
    return MulDiv(pixels, 1440, dpi);
}

void MarkdownView::Render()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    m_renderedWidth = client.right - client.left;

    if (m_markdown.empty())
    {
        SetWindowTextW(m_hwnd, L"");
        return;
    }

    const Palette& colours = Theme::Colors();
    MarkdownStyle style;
    style.textWidth = TextWidth();
    style.text = colours.text;
    style.background = colours.window;
    style.link = Theme::IsDark() ? RGB(68, 147, 248) : RGB(9, 105, 218);
    const std::string rtf = MarkdownToRtf(m_markdown, style);

    // The same text again: the selection and the first visible character stay.
    CHARRANGE selection{};
    SendMessageW(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    POINTL corner{ 1, 1 };
    const LONG top = static_cast<LONG>(SendMessageW(m_hwnd, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&corner)));

    SendMessageW(m_hwnd, WM_SETREDRAW, FALSE, 0);
    LoadRtf(m_hwnd, rtf);
    SendMessageW(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    const LONG first = static_cast<LONG>(SendMessageW(m_hwnd, EM_GETFIRSTVISIBLELINE, 0, 0));
    const LONG line = static_cast<LONG>(SendMessageW(m_hwnd, EM_EXLINEFROMCHAR, 0, top));
    SendMessageW(m_hwnd, EM_LINESCROLL, 0, line - first);
    SendMessageW(m_hwnd, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
}

void MarkdownView::SetMarkdown(std::wstring_view markdown)
{
    if (markdown == m_markdown && m_renderedWidth >= 0)
    {
        return;
    }
    m_markdown = std::wstring(markdown);
    // New text: from the top, nothing selected.
    SetWindowTextW(m_hwnd, L"");
    Render();
    CHARRANGE start{ 0, 0 };
    SendMessageW(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&start));
    SendMessageW(m_hwnd, WM_VSCROLL, SB_TOP, 0);
}

void MarkdownView::Clear()
{
    m_markdown.clear();
    m_renderedWidth = -1;
    KillTimer(m_hwnd, kRenderTimer);
    SetWindowTextW(m_hwnd, L"");
}

void MarkdownView::ApplyTheme()
{
    Theme::ApplyToControl(m_hwnd);  // scroll bar
    SendMessageW(m_hwnd, EM_SETBKGNDCOLOR, 0, Theme::Colors().window);
    if (!m_markdown.empty())
    {
        Render();
    }
}

void MarkdownView::Focus() const
{
    SetFocus(m_hwnd);
}

bool MarkdownView::HasSelection() const
{
    CHARRANGE selection{};
    SendMessageW(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    return selection.cpMax > selection.cpMin;
}

void MarkdownView::SelectAll()
{
    CHARRANGE all{ 0, -1 };
    SendMessageW(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));
}

std::wstring MarkdownView::SelectedText() const
{
    CHARRANGE selection{};
    SendMessageW(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    if (selection.cpMax <= selection.cpMin)
    {
        return {};
    }
    // CRLF can double the line ends; the terminating zero.
    std::wstring text(static_cast<std::size_t>(selection.cpMax - selection.cpMin) * 2 + 1, L'\0');
    GETTEXTEX get{};
    get.cb = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    get.flags = GT_SELECTION | GT_USECRLF;
    get.codepage = 1200;  // UTF-16
    const LRESULT length =
        SendMessageW(m_hwnd, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&get), reinterpret_cast<LPARAM>(text.data()));
    text.resize(static_cast<std::size_t>(std::max<LRESULT>(length, 0)));
    // Tables and fields leave control characters of their own.
    std::erase_if(text, [](wchar_t c) { return c < 0x20 && c != L'\r' && c != L'\n' && c != L'\t'; });
    std::replace(text.begin(), text.end(), L'\xFFFC', L' ');
    return text;
}

std::string MarkdownView::SelectedRtf() const
{
    CHARRANGE selection{};
    SendMessageW(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    if (selection.cpMax <= selection.cpMin || m_markdown.empty())
    {
        return {};
    }

    // The colours do not move the characters: the selection is the same in
    // a copy written with the light style.
    HiddenEdit edit;
    edit.hwnd = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_POPUP | ES_MULTILINE, 0, 0, 0, 0, nullptr, nullptr,
                                nullptr, nullptr);
    if (edit.hwnd == nullptr)
    {
        return {};
    }
    SendMessageW(edit.hwnd, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);
    MarkdownStyle style;
    style.textWidth = TextWidth();
    LoadRtf(edit.hwnd, MarkdownToRtf(m_markdown, style));
    SendMessageW(edit.hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));

    std::string rtf;
    EDITSTREAM stream{};
    stream.dwCookie = reinterpret_cast<DWORD_PTR>(&rtf);
    stream.pfnCallback = WriteStream;
    SendMessageW(edit.hwnd, EM_STREAMOUT, SF_RTF | SFF_SELECTION, reinterpret_cast<LPARAM>(&stream));
    return stream.dwError == 0 ? rtf : std::string();
}

int MarkdownView::ZoomPercent() const
{
    int numerator = 0;
    int denominator = 0;
    SendMessageW(m_hwnd, EM_GETZOOM, reinterpret_cast<WPARAM>(&numerator), reinterpret_cast<LPARAM>(&denominator));
    if (numerator <= 0 || denominator <= 0)
    {
        return 100;
    }
    return MulDiv(numerator, 100, denominator);
}

void MarkdownView::SetZoom(int percent)
{
    percent = std::clamp(percent, kMinZoom, kMaxZoom);
    // 0/0 switches zooming off, which is 100 %.
    SendMessageW(m_hwnd, EM_SETZOOM, percent == 100 ? 0 : static_cast<WPARAM>(percent), percent == 100 ? 0 : 100);
}

bool MarkdownView::HandleNotify(const NMHDR* header)
{
    if (header == nullptr || header->hwndFrom != m_hwnd)
    {
        return false;
    }
    if (header->code == EN_LINK)
    {
        const auto* link = reinterpret_cast<const ENLINK*>(header);
        if (link->msg != WM_LBUTTONUP)
        {
            return true;
        }
        // A click, not the end of a selection that started on the link.
        CHARRANGE selection{};
        SendMessageW(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        if (selection.cpMax > selection.cpMin)
        {
            return true;
        }
        std::wstring url(static_cast<std::size_t>(std::max(link->chrg.cpMax - link->chrg.cpMin, 0L)) + 1, L'\0');
        TEXTRANGEW range{ link->chrg, url.data() };
        const LRESULT length = SendMessageW(m_hwnd, EM_GETTEXTRANGE, 0, reinterpret_cast<LPARAM>(&range));
        url.resize(static_cast<std::size_t>(std::max<LRESULT>(length, 0)));
        // A friendly name link: the range holds the hidden field instruction
        // HYPERLINK "url" before the text shown.
        if (const std::size_t field = url.find(L"HYPERLINK \""); field != std::wstring::npos)
        {
            const std::size_t start = field + 11;
            const std::size_t end = url.find(L'"', start);
            url = url.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        }

        // Only what a browser or mail program opens; never a program or a file.
        std::wstring lower = url;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        if (lower.starts_with(L"http://") || lower.starts_with(L"https://") || lower.starts_with(L"mailto:"))
        {
            LOG_DETAILED_MESSAGE(Info, L"Markdown link opened", url);
            ShellExecuteW(GetAncestor(m_hwnd, GA_ROOT), L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else
        {
            LOG_DETAILED_MESSAGE(Debug, L"Markdown link not opened", url);
            MessageBeep(MB_OK);
        }
    }
    return true;
}
