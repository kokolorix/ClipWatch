/**
 * @file RtfPreview.cpp
 * @brief Implementation of the RTF preview with the RichEdit control.
 */

#include "pch.h"
#include "RtfPreview.h"
#include "ClipboardImage.h"
#include "Log.h"
#include <richedit.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    /// Twips (1/20 point) per inch, the unit of RTF and EM_FORMATRANGE.
    constexpr long kTwipsPerInch = 1440;

    /// Formatting is looked for at the start only: it precedes the text.
    constexpr std::size_t kHeaderBytes = 64 * 1024;

    /// Pages counted beyond those rendered, to give the total.
    constexpr unsigned kMaxCountedPages = 2000;

    /// Paper and margins in twips.
    struct PageSetup
    {
        long width = 11906;   ///< A4
        long height = 16838;
        long left = 1417;     ///< 2.5 cm, Word's default
        long right = 1417;
        long top = 1417;
        long bottom = 1134;   ///< 2 cm
        bool fromDocument = false;  ///< The paper size was set by the document.
    };

    void Add(std::vector<ContentBlock::Property>& properties, std::wstring label, std::wstring value)
    {
        properties.emplace_back(std::move(label), std::move(value));
    }

    /**
     * @brief Value of the first control word @p word ("\\paperw") with a
     *        numeric parameter; "\\marglsxn" is not "\\margl".
     */
    std::optional<long> ControlWord(std::string_view rtf, std::string_view word)
    {
        for (std::size_t pos = rtf.find(word); pos != std::string_view::npos; pos = rtf.find(word, pos + 1))
        {
            std::size_t i = pos + word.size();
            const bool negative = i < rtf.size() && rtf[i] == '-';
            if (negative)
            {
                ++i;
            }
            const std::size_t digits = i;
            long value = 0;
            while (i < rtf.size() && rtf[i] >= '0' && rtf[i] <= '9' && i - digits < 9)
            {
                value = value * 10 + (rtf[i] - '0');
                ++i;
            }
            if (i > digits)
            {
                return negative ? -value : value;
            }
        }
        return std::nullopt;
    }

    PageSetup ReadPageSetup(std::string_view rtf)
    {
        rtf = rtf.substr(0, std::min(rtf.size(), kHeaderBytes));

        PageSetup page;
        // Between 1 and 50 inches; anything else is not meant seriously.
        auto take = [](std::optional<long> value, long& target, long minimum, long maximum)
        {
            if (value && *value >= minimum && *value <= maximum)
            {
                target = *value;
                return true;
            }
            return false;
        };
        const bool width = take(ControlWord(rtf, "\\paperw"), page.width, kTwipsPerInch, 50 * kTwipsPerInch);
        const bool height = take(ControlWord(rtf, "\\paperh"), page.height, kTwipsPerInch, 50 * kTwipsPerInch);
        page.fromDocument = width || height;
        take(ControlWord(rtf, "\\margl"), page.left, 0, 10 * kTwipsPerInch);
        take(ControlWord(rtf, "\\margr"), page.right, 0, 10 * kTwipsPerInch);
        take(ControlWord(rtf, "\\margt"), page.top, 0, 10 * kTwipsPerInch);
        take(ControlWord(rtf, "\\margb"), page.bottom, 0, 10 * kTwipsPerInch);

        // \landscape with portrait numbers: the paper is turned.
        if (rtf.find("\\landscape") != std::string_view::npos && page.width < page.height)
        {
            std::swap(page.width, page.height);
        }

        // Margins that leave less than an inch are ignored.
        if (page.width - page.left - page.right < kTwipsPerInch || page.height - page.top - page.bottom < kTwipsPerInch)
        {
            const PageSetup defaults;
            page.left = page.right = page.top = defaults.left;
            page.bottom = defaults.bottom;
        }
        return page;
    }

    /// @brief The program that wrote the document, from {\*\generator ...;}.
    std::wstring Generator(std::string_view rtf)
    {
        rtf = rtf.substr(0, std::min(rtf.size(), kHeaderBytes));
        constexpr std::string_view kGenerator = "{\\*\\generator";
        const std::size_t start = rtf.find(kGenerator);
        if (start == std::string_view::npos)
        {
            return {};
        }
        std::wstring name;
        for (std::size_t i = start + kGenerator.size(); i < rtf.size() && name.size() < 200; ++i)
        {
            const char c = rtf[i];
            if (c == ';' || c == '}' || c == '\\' || c == '{')
            {
                break;
            }
            if (c >= 0x20 && c < 0x7F)
            {
                name += static_cast<wchar_t>(c);
            }
        }
        const std::size_t first = name.find_first_not_of(L' ');
        const std::size_t last = name.find_last_not_of(L' ');
        return first == std::wstring::npos ? std::wstring() : name.substr(first, last - first + 1);
    }

    /// @brief Feeds EM_STREAMIN from memory.
    struct StreamSource
    {
        std::span<const std::uint8_t> data;
        std::size_t                   position = 0;
    };

    DWORD CALLBACK ReadStream(DWORD_PTR cookie, LPBYTE buffer, LONG size, LONG* read)
    {
        auto* source = reinterpret_cast<StreamSource*>(cookie);
        const std::size_t count =
            std::min(static_cast<std::size_t>(std::max(size, 0L)), source->data.size() - source->position);
        std::memcpy(buffer, source->data.data() + source->position, count);
        source->position += count;
        *read = static_cast<LONG>(count);
        return 0;
    }

    /// @brief Owns the hidden RichEdit window.
    struct EditWindow
    {
        HWND hwnd = nullptr;
        ~EditWindow()
        {
            if (hwnd != nullptr)
            {
                DestroyWindow(hwnd);
            }
        }
    };

    /// @brief Owns the screen DC used as the formatting device.
    struct ScreenDc
    {
        HDC hdc = GetDC(nullptr);
        ~ScreenDc()
        {
            if (hdc != nullptr)
            {
                ReleaseDC(nullptr, hdc);
            }
        }
    };

    /**
     * @brief Draws one page into a white bitmap.
     *
     * @param edit   The RichEdit window with the document.
     * @param range  Page and text rectangles in twips; hdc and chrg are set here.
     * @param screen Reference DC the bitmap is compatible with.
     * @param size   Size of the page in pixels.
     * @param first  First character of the page.
     * @param[out] next First character of the next page.
     */
    ClipboardImage DrawPage(HWND edit, FORMATRANGE& range, HDC screen, SIZE size, LONG first, LONG& next)
    {
        next = first;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;  // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        HDC dc = CreateCompatibleDC(screen);
        if (bitmap == nullptr || dc == nullptr || bits == nullptr)
        {
            if (bitmap != nullptr)
            {
                DeleteObject(bitmap);
            }
            if (dc != nullptr)
            {
                DeleteDC(dc);
            }
            return {};
        }

        HGDIOBJ previous = SelectObject(dc, bitmap);
        const RECT all{ 0, 0, size.cx, size.cy };
        FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        SetBkMode(dc, TRANSPARENT);

        range.hdc = dc;
        range.hdcTarget = dc;  // laid out for the device it is drawn on
        range.chrg.cpMin = first;
        range.chrg.cpMax = -1;
        next = static_cast<LONG>(SendMessageW(edit, EM_FORMATRANGE, TRUE, reinterpret_cast<LPARAM>(&range)));
        GdiFlush();

        // GDI leaves the alpha byte alone; the page is opaque.
        auto* pixel = static_cast<std::uint8_t*>(bits);
        const std::size_t count = static_cast<std::size_t>(size.cx) * static_cast<std::size_t>(size.cy);
        for (std::size_t i = 0; i < count; ++i)
        {
            pixel[i * 4 + 3] = 0xFF;
        }
        ClipboardImage image =
            ClipboardImage::FromPremultipliedBgra(pixel, size.cx, size.cy, size.cx * 4, RGB(255, 255, 255));

        SelectObject(dc, previous);
        DeleteDC(dc);
        DeleteObject(bitmap);
        return image;
    }
}

PdfPreview RenderRtfPreview(std::span<const std::uint8_t> rtf, unsigned maxPages, std::stop_token stop)
{
    PdfPreview preview;
    if (maxPages == 0 || rtf.empty())
    {
        return preview;
    }

    const std::string_view text(reinterpret_cast<const char*>(rtf.data()), rtf.size());
    if (const std::wstring generator = Generator(text); !generator.empty())
    {
        Add(preview.properties, L"Written by", generator);
    }

    // Loaded once and kept: the class stays registered for the process.
    static const HMODULE library = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    EditWindow edit;
    if (library != nullptr)
    {
        edit.hwnd = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_POPUP | ES_MULTILINE, 0, 0, 0, 0, nullptr, nullptr,
                                    nullptr, nullptr);
    }
    if (edit.hwnd == nullptr)
    {
        LOG_DETAILED_MESSAGE(Warning, L"RichEdit control not available", L"GetLastError: " + std::to_wstring(GetLastError()));
        preview.blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note, L"No preview: the RichEdit control (Msftedit.dll) is not available."));
        return preview;
    }
    SendMessageW(edit.hwnd, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);

    StreamSource source{ rtf };
    EDITSTREAM stream{};
    stream.dwCookie = reinterpret_cast<DWORD_PTR>(&source);
    stream.pfnCallback = ReadStream;
    SendMessageW(edit.hwnd, EM_STREAMIN, SF_RTF, reinterpret_cast<LPARAM>(&stream));
    if (stream.dwError != 0)
    {
        LOG_DETAILED_MESSAGE(Warning, L"RichEdit could not read the RTF", L"error " + std::to_wstring(stream.dwError));
        preview.blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note, std::format(L"No preview: the RTF could not be read (error 0x{:08X}).", stream.dwError)));
        return preview;
    }

    GETTEXTLENGTHEX lengthQuery{ GTL_NUMCHARS | GTL_PRECISE, 1200 };
    const LONG length =
        static_cast<LONG>(SendMessageW(edit.hwnd, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&lengthQuery), 0));

    const PageSetup page = ReadPageSetup(text);
    Add(preview.properties, L"Page size",
        FormatPageSize(page.width * 25.4 / kTwipsPerInch, page.height * 25.4 / kTwipsPerInch) +
            (page.fromDocument ? L"" : L" (not set in the document)"));

    ScreenDc screen;
    if (screen.hdc == nullptr)
    {
        return preview;
    }
    // The screen's resolution: the page as large as it would print at 100 %.
    const SIZE size{ MulDiv(page.width, GetDeviceCaps(screen.hdc, LOGPIXELSX), kTwipsPerInch),
                     MulDiv(page.height, GetDeviceCaps(screen.hdc, LOGPIXELSY), kTwipsPerInch) };

    FORMATRANGE range{};
    range.rcPage = RECT{ 0, 0, page.width, page.height };
    range.rc = RECT{ page.left, page.top, page.width - page.right, page.height - page.bottom };

    // Whether text is left: the length may or may not count the final
    // paragraph mark that EM_FORMATRANGE lays out, so one character is no page.
    const auto textLeft = [length](LONG position) { return length - position > 1; };

    std::vector<ClipboardImage> pages;
    LONG position = 0;
    bool truncated = false;
    do
    {
        if (stop.stop_requested())
        {
            break;
        }
        LONG next = position;
        pages.push_back(DrawPage(edit.hwnd, range, screen.hdc, size, position, next));
        if (next <= position)
        {
            truncated = textLeft(next);  // no progress: something larger than a page
            position = length;
            break;
        }
        position = next;
    } while (textLeft(position) && pages.size() < maxPages);

    // The rest is laid out without drawing, for the total.
    unsigned total = static_cast<unsigned>(pages.size());
    range.hdc = screen.hdc;
    range.hdcTarget = screen.hdc;
    while (textLeft(position) && total < kMaxCountedPages && !stop.stop_requested())
    {
        range.chrg.cpMin = position;
        range.chrg.cpMax = -1;
        const LONG next = static_cast<LONG>(SendMessageW(edit.hwnd, EM_FORMATRANGE, FALSE,
                                                         reinterpret_cast<LPARAM>(&range)));
        if (next <= position)
        {
            break;
        }
        position = next;
        ++total;
    }
    SendMessageW(edit.hwnd, EM_FORMATRANGE, FALSE, 0);  // frees RichEdit's cached layout
    const bool counted = !textLeft(position);

    Add(preview.properties, L"Pages", counted ? std::to_wstring(total) : std::format(L"more than {}", total));
    Add(preview.properties, L"Characters", std::to_wstring(length));

    for (std::size_t i = 0; i < pages.size(); ++i)
    {
        preview.blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note, counted ? std::format(L"Page {} of {}", i + 1, total)
                                               : std::format(L"Page {}", i + 1)));
        if (pages[i].Empty())
        {
            preview.blocks.push_back(
                ContentBlock::MakeText(ContentBlock::Style::Note, L"The page could not be drawn."));
        }
        else
        {
            preview.blocks.push_back(ContentBlock::MakeImage(std::move(pages[i])));
        }
    }
    if (truncated)
    {
        preview.blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note, L"The rest of the document does not fit on a page and is not shown."));
    }
    else if (total > pages.size())
    {
        const unsigned rest = total - static_cast<unsigned>(pages.size());
        preview.blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note,
            std::format(L"{}{} more page{} not shown (View > Page preview).", counted ? L"" : L"At least ", rest,
                        rest == 1 ? L"" : L"s")));
    }
    return preview;
}
