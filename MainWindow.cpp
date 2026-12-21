/**
 * @file MainWindow.cpp
 * @brief Implementation of MainWindow.
 */

#include "pch.h"
#include "MainWindow.h"
#include "Base64.h"
#include "ClaudeApi.h"
#include "ClipWatch.h"
#include "Clipboard.h"
#include "CodeWindow.h"
#include "ContentWindow.h"
#include "DockPane.h"
#include "ExplorerWindow.h"
#include "FilterWindow.h"
#include "GlobalHotkey.h"
#include "Log.h"
#include "SettingsPage.h"
#include "SyntaxHighlighter.h"
#include "Theme.h"
#include "TouchMenu.h"
#include "TouchUi.h"
#include "TrayIcon.h"
#include "Updater.h"
#include "TranslationWindow.h"
#include "WebPreview.h"
#include "ZipArchive.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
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
bool MainWindow::s_touch = false;

namespace
{
    /// @brief The image as PNG small enough for the Claude API (5 MB per image as Base64); @c nullptr on failure.
    [[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> PngForClaude(const ClipboardImage& image)
    {
        constexpr std::size_t kMaxPng = 3'700'000;  // Base64 adds a third
        // 2576 pixels keep small print readable; the API scales larger images down anyway.
        for (const int edge : { 2576, 1568, 1024 })
        {
            std::vector<std::uint8_t> png = image.ScaledToFit(edge).EncodePng();
            if (png.empty())
            {
                return nullptr;
            }
            if (png.size() <= kMaxPng)
            {
                return std::make_shared<const std::vector<std::uint8_t>>(std::move(png));
            }
        }
        return nullptr;
    }

    [[nodiscard]] bool IsBlank(const std::wstring& text) noexcept
    {
        return text.find_first_not_of(L" \t\r\n") == std::wstring::npos;
    }

    /// Window class name of the main window.
    constexpr wchar_t kClassName[] = L"CLIPWATCH";

    /// Command id of the separator after the web navigation buttons, so it can be hidden with them.
    constexpr int kWebSeparator = 0x7F00;

    /// Size of the toolbar glyphs at 96 DPI; in touch mode, see MainWindow::CreateToolbar.
    constexpr int kGlyphSize = 16;
    constexpr int kTouchGlyphSize = 24;

    /// Width of a button of the touch toolbar at 96 DPI.
    constexpr int kTouchButtonMinWidth = 64;
    constexpr int kTouchButtonMaxWidth = 96;

    /// Touch toolbar: the buttons that go into "More" when the window is too narrow, the first first.
    /// Menu, Monitor, Copy, Translate and the web navigation always stay.
    constexpr int kOverflowOrder[] = {
        IDM_ROTATE_RIGHT, IDM_NEW_WINDOW, IDM_SETTINGS, IDM_TOOLBAR_DOCKS_MENU, IDM_XPATH_FILTER, IDM_EXPLORER,
        IDM_FIND, IDM_TOOLBAR_FOLD_MENU, IDM_HISTORY_FORWARD, IDM_HISTORY_BACK, IDM_WORD_WRAP, IDM_FORMAT,
    };

    /**
     * @brief Appends copies of the commands of @p from (text, state, id; no submenus) to @p to.
     *
     * For the flyouts of the touch toolbar, which show parts of the window's
     * menu; the copies can be destroyed without touching the menu.
     */
    void AppendMenuCopy(HMENU to, HMENU from)
    {
        const int count = from != nullptr ? GetMenuItemCount(from) : 0;
        for (int position = 0; position < count; ++position)
        {
            wchar_t text[256]{};
            MENUITEMINFOW item{};
            item.cbSize = sizeof(item);
            item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING | MIIM_SUBMENU;
            item.dwTypeData = text;
            item.cch = ARRAYSIZE(text);
            if (!GetMenuItemInfoW(from, static_cast<UINT>(position), TRUE, &item) || item.hSubMenu != nullptr)
            {
                continue;
            }
            item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
            item.dwTypeData = text;
            InsertMenuItemW(to, static_cast<UINT>(GetMenuItemCount(to)), TRUE, &item);
        }
    }

    /**
     * @brief The web address the text consists of: http or https, one line,
     *        no spaces; surrounding white space is ignored.
     *
     * @return The address, or empty if the text is anything else.
     */
    std::wstring_view WebAddress(std::wstring_view text)
    {
        const std::size_t first = text.find_first_not_of(L" \t\r\n");
        if (first == std::wstring_view::npos)
        {
            return {};
        }
        text = text.substr(first, text.find_last_not_of(L" \t\r\n") - first + 1);
        const bool https = text.size() > 8 && _wcsnicmp(text.data(), L"https://", 8) == 0;
        const bool http = text.size() > 7 && _wcsnicmp(text.data(), L"http://", 7) == 0;
        if ((!https && !http) || text.size() > 4096 ||
            std::any_of(text.begin(), text.end(), [](wchar_t c) { return c <= L' ' || c == 0x7F; }))
        {
            return {};
        }
        return text;
    }

    /**
     * @brief Formats a GUID as 8-4-4-4-12 hex digits.
     *
     * @param guid      The GUID.
     * @param braces    Enclosed in @c { and @c }, as the registry writes it.
     * @param uppercase Digits A-F instead of a-f.
     */
    [[nodiscard]] std::wstring FormatGuid(const GUID& guid, bool braces, bool uppercase)
    {
        wchar_t buffer[40] = {};
        const wchar_t* format = uppercase
            ? L"%08lX-%04hX-%04hX-%02hhX%02hhX-%02hhX%02hhX%02hhX%02hhX%02hhX%02hhX"
            : L"%08lx-%04hx-%04hx-%02hhx%02hhx-%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx";
        swprintf_s(buffer, format, guid.Data1, guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1],
                   guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        return braces ? L"{" + std::wstring(buffer) + L"}" : std::wstring(buffer);
    }

    /**
     * @brief Converts bytes in a code page to UTF-16.
     *
     * @param codePage E.g. @c CP_UTF8 or 1252.
     * @param flags    @c MB_ERR_INVALID_CHARS to fail on invalid sequences.
     * @param bytes    The bytes.
     * @return The text, or @c std::nullopt if the bytes are not valid.
     */
    [[nodiscard]] std::optional<std::wstring> BytesToWide(UINT codePage, DWORD flags, std::span<const std::uint8_t> bytes)
    {
        if (bytes.empty())
        {
            return std::wstring();
        }
        if (bytes.size() > static_cast<std::size_t>(INT_MAX))
        {
            return std::nullopt;
        }
        const char* chars = reinterpret_cast<const char*>(bytes.data());
        const int length = static_cast<int>(bytes.size());
        const int size = MultiByteToWideChar(codePage, flags, chars, length, nullptr, 0);
        if (size <= 0)
        {
            return std::nullopt;
        }
        std::wstring text(static_cast<std::size_t>(size), L'\0');
        MultiByteToWideChar(codePage, flags, chars, length, text.data(), size);
        return text;
    }

    /// @brief Appends a code point as UTF-16, a surrogate pair above U+FFFF.
    void AppendCodePoint(std::wstring& text, char32_t codePoint)
    {
        if (codePoint > 0xFFFF)
        {
            codePoint -= 0x10000;
            text += static_cast<wchar_t>(0xD800 + (codePoint >> 10));
            text += static_cast<wchar_t>(0xDC00 + (codePoint & 0x3FF));
        }
        else
        {
            text += static_cast<wchar_t>(codePoint);
        }
    }

    /// @brief Value of a hex digit, or -1.
    [[nodiscard]] constexpr int HexValue(wchar_t c) noexcept
    {
        return c >= L'0' && c <= L'9' ? c - L'0'
             : c >= L'a' && c <= L'f' ? c - L'a' + 10
             : c >= L'A' && c <= L'F' ? c - L'A' + 10
                                      : -1;
    }

    /**
     * @brief Escapes text as the content of a JSON string, without the quotes.
     *
     * Quote, backslash and control characters are escaped; U+2028 and U+2029
     * too, which JavaScript does not allow in a string literal. Everything
     * else stays as it is, also non-ASCII characters.
     */
    [[nodiscard]] std::wstring EncodeJsonString(std::wstring_view text)
    {
        std::wstring result;
        result.reserve(text.size() + text.size() / 8);
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'"':  result += L"\\\""; break;
            case L'\\': result += L"\\\\"; break;
            case L'\b': result += L"\\b"; break;
            case L'\f': result += L"\\f"; break;
            case L'\n': result += L"\\n"; break;
            case L'\r': result += L"\\r"; break;
            case L'\t': result += L"\\t"; break;
            default:
                if (c < 0x20 || c == 0x2028 || c == 0x2029)
                {
                    wchar_t buffer[8] = {};
                    swprintf_s(buffer, L"\\u%04X", static_cast<unsigned>(c));
                    result += buffer;
                }
                else
                {
                    result += c;
                }
                break;
            }
        }
        return result;
    }

    /**
     * @brief Resolves the escapes of JSON string content.
     *
     * Surrounding whitespace and a pair of enclosing quotes are dropped, so
     * a whole literal can be selected too.
     *
     * @param text The content, or the literal with its quotes.
     * @param error Receives what is wrong, if decoding fails.
     * @return The text, or @c std::nullopt for an invalid escape.
     */
    [[nodiscard]] std::optional<std::wstring> DecodeJsonString(std::wstring_view text, std::wstring& error)
    {
        const std::size_t first = text.find_first_not_of(L" \t\r\n");
        const std::size_t last = text.find_last_not_of(L" \t\r\n");
        text = first == std::wstring_view::npos ? std::wstring_view() : text.substr(first, last - first + 1);
        if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        {
            text = text.substr(1, text.size() - 2);
        }

        std::wstring result;
        result.reserve(text.size());
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != L'\\')
            {
                result += text[i];
                continue;
            }
            if (++i == text.size())
            {
                error = L"The text ends with a backslash.";
                return std::nullopt;
            }
            switch (text[i])
            {
            case L'"':  result += L'"'; break;
            case L'\\': result += L'\\'; break;
            case L'/':  result += L'/'; break;
            case L'b':  result += L'\b'; break;
            case L'f':  result += L'\f'; break;
            case L'n':  result += L'\n'; break;
            case L'r':  result += L'\r'; break;
            case L't':  result += L'\t'; break;
            case L'u':
            {
                // Surrogate pairs come as two escapes, each one UTF-16 unit.
                unsigned value = 0;
                for (int digit = 0; digit < 4; ++digit)
                {
                    const int hex = i + 1 < text.size() ? HexValue(text[i + 1]) : -1;
                    if (hex < 0)
                    {
                        error = L"\\u at position " + std::to_wstring(i) + L" is not followed by four hex digits.";
                        return std::nullopt;
                    }
                    value = value * 16 + static_cast<unsigned>(hex);
                    ++i;
                }
                result += static_cast<wchar_t>(value);
                break;
            }
            default:
                error = std::wstring(L"Unknown escape \\") + text[i] + L" at position " + std::to_wstring(i) + L".";
                return std::nullopt;
            }
        }
        return result;
    }

    /**
     * @brief Percent-encodes text as UTF-8, like a URL component.
     *
     * Only the unreserved characters of RFC 3986 stay as they are:
     * letters, digits and @c - @c . @c _ @c ~; a space becomes @c %20.
     */
    [[nodiscard]] std::wstring EncodeUrl(std::wstring_view text)
    {
        static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
        std::wstring result;
        for (const char byte : ToUtf8(text))
        {
            const auto c = static_cast<unsigned char>(byte);
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                c == '_' || c == '~')
            {
                result += static_cast<wchar_t>(c);
            }
            else
            {
                result += L'%';
                result += kHex[c >> 4];
                result += kHex[c & 0x0F];
            }
        }
        return result;
    }

    /**
     * @brief Resolves percent escapes, and @c + as a space (form encoding).
     *
     * A @c % not followed by two hex digits stays as it is. The bytes are
     * read as UTF-8, or as Windows-1252 if they are not valid UTF-8.
     */
    [[nodiscard]] std::wstring DecodeUrl(std::wstring_view text)
    {
        const std::string utf8 = ToUtf8(text);
        std::vector<std::uint8_t> bytes;
        bytes.reserve(utf8.size());
        for (std::size_t i = 0; i < utf8.size(); ++i)
        {
            const char c = utf8[i];
            if (c == '%' && i + 2 < utf8.size() && HexValue(utf8[i + 1]) >= 0 && HexValue(utf8[i + 2]) >= 0)
            {
                bytes.push_back(static_cast<std::uint8_t>(HexValue(utf8[i + 1]) * 16 + HexValue(utf8[i + 2])));
                i += 2;
            }
            else
            {
                bytes.push_back(c == '+' ? std::uint8_t{ ' ' } : static_cast<std::uint8_t>(c));
            }
        }
        std::optional<std::wstring> result = BytesToWide(CP_UTF8, MB_ERR_INVALID_CHARS, bytes);
        if (!result)
        {
            result = BytesToWide(1252, 0, bytes);
        }
        return result ? std::move(*result) : std::wstring(text);
    }

    /// @brief Replaces @c & @c < @c > @c " @c ' by XML's predefined entities.
    [[nodiscard]] std::wstring EncodeXml(std::wstring_view text)
    {
        std::wstring result;
        result.reserve(text.size() + text.size() / 8);
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'&':  result += L"&amp;"; break;
            case L'<':  result += L"&lt;"; break;
            case L'>':  result += L"&gt;"; break;
            case L'"':  result += L"&quot;"; break;
            case L'\'': result += L"&apos;"; break;
            default:    result += c; break;
            }
        }
        return result;
    }

    /**
     * @brief Resolves XML's predefined entities and character references.
     *
     * @c &amp; @c &lt; @c &gt; @c &quot; @c &apos;, @c &#65; and @c &#x41;,
     * plus HTML's @c &nbsp;. Anything else, e.g. an entity a DTD declares,
     * stays as it is.
     */
    [[nodiscard]] std::wstring DecodeXml(std::wstring_view text)
    {
        static constexpr std::pair<std::wstring_view, wchar_t> kEntities[] = {
            { L"amp", L'&' }, { L"lt", L'<' }, { L"gt", L'>' }, { L"quot", L'"' }, { L"apos", L'\'' },
            { L"nbsp", L' ' },
        };

        std::wstring result;
        result.reserve(text.size());
        std::size_t i = 0;
        while (i < text.size())
        {
            const std::size_t end = text[i] == L'&' ? text.find(L';', i + 1) : std::wstring_view::npos;
            if (end == std::wstring_view::npos || end - i > 12)
            {
                result += text[i++];
                continue;
            }

            const std::wstring_view name = text.substr(i + 1, end - i - 1);
            bool resolved = false;
            if (name.size() >= 2 && name[0] == L'#')
            {
                const bool hex = name[1] == L'x' || name[1] == L'X';
                const std::wstring_view digits = name.substr(hex ? 2 : 1);
                char32_t value = 0;
                bool valid = !digits.empty();
                for (const wchar_t c : digits)
                {
                    const int digit = hex ? HexValue(c) : (c >= L'0' && c <= L'9' ? c - L'0' : -1);
                    if (digit < 0 || value > 0x10FFFF)
                    {
                        valid = false;
                        break;
                    }
                    value = value * (hex ? 16 : 10) + static_cast<char32_t>(digit);
                }
                // Not a character: 0, surrogates, beyond Unicode.
                if (valid && value != 0 && value <= 0x10FFFF && (value < 0xD800 || value > 0xDFFF))
                {
                    AppendCodePoint(result, value);
                    resolved = true;
                }
            }
            else
            {
                const auto entity = std::ranges::find(kEntities, name, &std::pair<std::wstring_view, wchar_t>::first);
                if (entity != std::end(kEntities))
                {
                    result += entity->second;
                    resolved = true;
                }
            }

            if (resolved)
            {
                i = end + 1;
            }
            else
            {
                result += text[i++];
            }
        }
        return result;
    }

    /**
     * @brief Turns decoded Base64 data into text, if it is text.
     *
     * Byte order marks decide UTF-8 or UTF-16; without one, valid UTF-8 is
     * taken, else Windows-1252. Text has no control characters besides tab,
     * line breaks and form feed, so binary data is not mistaken for text.
     *
     * @param data The decoded bytes.
     * @return The text, or @c std::nullopt for binary data.
     */
    [[nodiscard]] std::optional<std::wstring> DecodedText(std::span<const std::uint8_t> data)
    {
        const auto isText = [](const std::wstring& text)
        {
            return std::ranges::none_of(text, [](wchar_t c)
            {
                return (c < 0x20 && c != L'\t' && c != L'\n' && c != L'\r' && c != L'\f') || c == 0x7F;
            });
        };

        std::optional<std::wstring> text;
        if (data.size() >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) || (data[0] == 0xFE && data[1] == 0xFF)))
        {
            // UTF-16 with byte order mark, little or big endian.
            if (data.size() % 2 != 0)
            {
                return std::nullopt;
            }
            const bool bigEndian = data[0] == 0xFE;
            std::wstring utf16;
            utf16.reserve(data.size() / 2 - 1);
            for (std::size_t i = 2; i + 1 < data.size(); i += 2)
            {
                utf16 += static_cast<wchar_t>(bigEndian ? (data[i] << 8) | data[i + 1] : data[i] | (data[i + 1] << 8));
            }
            text = std::move(utf16);
        }
        else
        {
            const bool bom = data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF;
            text = BytesToWide(CP_UTF8, MB_ERR_INVALID_CHARS, bom ? data.subspan(3) : data);
            if (!text && !bom)
            {
                text = BytesToWide(1252, 0, data);
            }
        }

        if (!text || !isText(*text))
        {
            return std::nullopt;
        }
        return text;
    }

    /// Timer that retries reading a clipboard another application keeps open.
    constexpr UINT_PTR kClipboardRetryTimer = 1;

    /// Delay between two attempts to open the clipboard, in milliseconds.
    constexpr UINT kClipboardRetryDelay = 50;

    /// Attempts before giving up on one clipboard change (2 seconds in total).
    constexpr int kClipboardRetryLimit = 40;

    /// Largest entry or folder of an archive the explorer's choice unpacks, in bytes.
    constexpr std::uint64_t kMaxExtractSize = 512ull * 1024 * 1024;

    /// Posted by the file inspection thread; @c lParam owns an InspectionResult.
    constexpr UINT WM_APP_FILES_INSPECTED = WM_APP + 1;

    /// Posted on minimizing with "Minimize to tray": hidden once WM_SIZE is through.
    constexpr UINT WM_APP_MINIMIZED_TO_TRAY = WM_APP + 2;

    /**
     * @brief Posted by the menu button and the flyout buttons of the touch toolbar; @c wParam is the command.
     *
     * The panel and the flyouts are modal; they open once the toolbar has
     * finished with the click, not inside its notification.
     */
    constexpr UINT WM_APP_SHOW_FLYOUT = WM_APP + 3;

    /// Commands of the Language menu, in the order of the Language enumeration.
    constexpr UINT kLanguageCommands[] = {
        IDM_LANGUAGE_PLAIN, IDM_LANGUAGE_JSON, IDM_LANGUAGE_XML, IDM_LANGUAGE_HTML, IDM_LANGUAGE_CPP,
        IDM_LANGUAGE_CSHARP, IDM_LANGUAGE_JAVASCRIPT, IDM_LANGUAGE_SQL, IDM_LANGUAGE_POWERSHELL,
        IDM_LANGUAGE_PYTHON, IDM_LANGUAGE_INI, IDM_LANGUAGE_CSV, IDM_LANGUAGE_DFM, IDM_LANGUAGE_BATCH,
        IDM_LANGUAGE_MARKDOWN, IDM_LANGUAGE_YAML, IDM_LANGUAGE_PASCAL, IDM_LANGUAGE_CSS,
    };
    static_assert(std::size(kLanguageCommands) == static_cast<std::size_t>(Language::Count),
                  "Every language needs a command in the Language menu");

    /// Commands of View > PDF preview and the number of pages each stands for.
    constexpr std::pair<UINT, unsigned> kPdfPageCommands[] = {
        { IDM_PDF_PAGES_OFF, 0 }, { IDM_PDF_PAGES_1, 1 },   { IDM_PDF_PAGES_3, 3 },
        { IDM_PDF_PAGES_5, 5 },   { IDM_PDF_PAGES_10, 10 }, { IDM_PDF_PAGES_20, 20 },
    };

    /// @brief File extension (without dot) for clipboard text in a language.
    const wchar_t* TextExtension(Language language, std::wstring_view text) noexcept
    {
        switch (language)
        {
        case Language::Json:       return L"json";
        case Language::Xml:        return L"xml";
        case Language::Html:       return L"html";
        case Language::Cpp:        return L"cpp";
        case Language::CSharp:     return L"cs";
        case Language::JavaScript: return L"js";
        case Language::Sql:        return L"sql";
        case Language::PowerShell: return L"ps1";
        case Language::Python:     return L"py";
        case Language::Ini:        return L"ini";
        case Language::Csv:        return text.find(L'\t') != std::wstring_view::npos ? L"tsv" : L"csv";
        case Language::Dfm:        return L"dfm";
        case Language::Batch:      return L"cmd";
        case Language::Markdown:   return L"md";
        case Language::Yaml:       return L"yaml";
        case Language::Pascal:     return L"pas";
        case Language::Css:        return L"css";
        default:                   return L"txt";
        }
    }

    /// @brief Writes a file, replacing an existing one.
    bool WriteWholeFile(const std::filesystem::path& path, const void* data, std::size_t size)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        const auto* bytes = static_cast<const std::byte*>(data);
        bool succeeded = true;
        while (succeeded && size > 0)
        {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 30));
            DWORD written = 0;
            succeeded = WriteFile(file, bytes, chunk, &written, nullptr) && written == chunk;
            bytes += chunk;
            size -= chunk;
        }
        succeeded = CloseHandle(file) && succeeded;
        if (!succeeded)
        {
            // No half written file; the caller still sees the original error.
            const DWORD error = GetLastError();
            DeleteFileW(path.c_str());
            SetLastError(error);
        }
        return succeeded;
    }

    /// Explorer windows opened at most by one Open folder command.
    constexpr std::size_t kMaxRevealedFolders = 10;

    /**
     * @brief Opens each folder of @p paths in Explorer with its items selected.
     *
     * Items in the same folder share one window; Explorer reuses a window
     * that already shows the folder.
     *
     * @return Number of folders opened.
     */
    std::size_t RevealInExplorer(const std::vector<std::filesystem::path>& paths)
    {
        // Absolute item IDs, grouped by folder in the order they first occur.
        std::vector<std::filesystem::path> order;
        std::map<std::filesystem::path, std::vector<PIDLIST_ABSOLUTE>> groups;
        for (const auto& path : paths)
        {
            PIDLIST_ABSOLUTE item = nullptr;
            if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr)))
            {
                LOG_DETAILED_MESSAGE(Warning, L"Open folder: path not found", path.wstring());
                continue;
            }
            const std::filesystem::path folder = path.parent_path();
            auto [group, added] = groups.try_emplace(folder);
            if (added)
            {
                order.push_back(folder);
            }
            group->second.push_back(item);
        }

        std::size_t opened = 0;
        for (const auto& folder : order)
        {
            std::vector<PIDLIST_ABSOLUTE>& items = groups[folder];
            if (opened < kMaxRevealedFolders)
            {
                // The folder is the first item without its last ID; the
                // selection is given relative to it.
                if (PIDLIST_ABSOLUTE folderId = ILClone(items.front()))
                {
                    ILRemoveLastID(folderId);
                    std::vector<PCUITEMID_CHILD> children;
                    for (PIDLIST_ABSOLUTE item : items)
                    {
                        children.push_back(ILFindLastID(item));
                    }
                    if (SUCCEEDED(SHOpenFolderAndSelectItems(folderId, static_cast<UINT>(children.size()),
                                                             children.data(), 0)))
                    {
                        ++opened;
                    }
                    ILFree(folderId);
                }
            }
            for (PIDLIST_ABSOLUTE item : items)
            {
                ILFree(item);
            }
        }
        if (order.size() > kMaxRevealedFolders)
        {
            LOG_DETAILED_MESSAGE(Info, L"Open folder: not all folders opened",
                                 std::to_wstring(order.size()) + L" folders, " +
                                 std::to_wstring(kMaxRevealedFolders) + L" opened");
        }
        return opened;
    }

    /**
     * @brief Collects what a shell copy operation created directly in the
     *        target folder (not the content of copied folders).
     */
    class CopyResultSink final : public IFileOperationProgressSink
    {
    public:
        explicit CopyResultSink(std::filesystem::path folder) : m_folder(std::move(folder)) {}

        std::vector<std::filesystem::path> created;  ///< New top level items.

        // Lives on the stack and outlives the operation, so no deletion here.
        IFACEMETHODIMP QueryInterface(REFIID riid, void** object) override
        {
            if (riid == IID_IUnknown || riid == IID_IFileOperationProgressSink)
            {
                *object = static_cast<IFileOperationProgressSink*>(this);
                AddRef();
                return S_OK;
            }
            *object = nullptr;
            return E_NOINTERFACE;
        }
        IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_references)); }
        IFACEMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(InterlockedDecrement(&m_references)); }

        IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT result,
                                    IShellItem* newItem) override
        {
            PWSTR rawPath = nullptr;
            if (SUCCEEDED(result) && newItem != nullptr &&
                SUCCEEDED(newItem->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)))
            {
                std::filesystem::path path(rawPath);
                CoTaskMemFree(rawPath);
                if (_wcsicmp(path.parent_path().c_str(), m_folder.c_str()) == 0)
                {
                    created.push_back(std::move(path));
                }
            }
            return S_OK;
        }

        IFACEMETHODIMP StartOperations() override { return S_OK; }
        IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
        IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
        IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
        IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
        IFACEMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
        IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
        IFACEMETHODIMP PreDeleteItem(DWORD, IShellItem*) override { return S_OK; }
        IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
        IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
        IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
        IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
        IFACEMETHODIMP ResetTimer() override { return S_OK; }
        IFACEMETHODIMP PauseTimer() override { return S_OK; }
        IFACEMETHODIMP ResumeTimer() override { return S_OK; }

    private:
        std::filesystem::path m_folder;
        LONG m_references = 1;
    };

    /**
     * @brief Copies items into a folder with the shell, as Explorer does.
     *
     * @param owner   Owner of the progress and conflict dialogs.
     * @param sources Files or folders to copy.
     * @param folder  Existing target folder.
     * @param newName Name of the copy, for a single item already confirmed
     *                by a Save dialog (replaces without asking); empty to
     *                keep the names and let the shell ask about conflicts.
     * @return Paths of the created items; empty if nothing was copied.
     */
    std::vector<std::filesystem::path> ShellCopy(HWND owner, const std::vector<std::filesystem::path>& sources,
                                                 const std::filesystem::path& folder, const std::wstring& newName)
    {
        using Microsoft::WRL::ComPtr;

        CopyResultSink sink(folder);  // declared first: outlives the operation
        ComPtr<IFileOperation> operation;
        ComPtr<IShellItem> target;
        if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&operation))) ||
            FAILED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&target))))
        {
            LOG_DETAILED_MESSAGE(Error, L"Shell copy could not be prepared", folder.wstring());
            return {};
        }

        operation->SetOwnerWindow(owner);
        DWORD flags = FOF_NOCONFIRMMKDIR | FOFX_NOMINIMIZEBOX;
        if (!newName.empty())
        {
            flags |= FOF_NOCONFIRMATION;  // the Save dialog asked already
        }
        operation->SetOperationFlags(flags);

        DWORD cookie = 0;
        operation->Advise(&sink, &cookie);
        for (const auto& source : sources)
        {
            ComPtr<IShellItem> item;
            if (FAILED(SHCreateItemFromParsingName(source.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
                FAILED(operation->CopyItem(item.Get(), target.Get(), newName.empty() ? nullptr : newName.c_str(),
                                           nullptr)))
            {
                LOG_DETAILED_MESSAGE(Warning, L"Shell copy: item skipped", source.wstring());
            }
        }

        const HRESULT result = operation->PerformOperations();
        operation->Unadvise(cookie);
        if (FAILED(result) && result != HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            LOG_DETAILED_MESSAGE(Warning, L"Shell copy failed", L"HRESULT " + std::to_wstring(result));
        }
        return std::move(sink.created);
    }

    /// @brief Suggested file name, e.g. "Clipboard 2026-10-12 11-48-05".
    std::wstring DefaultClipboardFileName()
    {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t name[64]{};
        swprintf_s(name, L"Clipboard %04u-%02u-%02u %02u-%02u-%02u", now.wYear, now.wMonth, now.wDay,
                   now.wHour, now.wMinute, now.wSecond);
        return name;
    }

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

    constexpr UINT kFoldLevelCommands[] = {
        IDM_FOLD_LEVEL_1, IDM_FOLD_LEVEL_2, IDM_FOLD_LEVEL_3, IDM_FOLD_LEVEL_4, IDM_FOLD_LEVEL_5,
        IDM_FOLD_LEVEL_6, IDM_FOLD_LEVEL_7, IDM_FOLD_LEVEL_8, IDM_FOLD_LEVEL_9
    };
    static_assert(std::size(kFoldLevelCommands) == CodeWindow::kFoldLevels);

    int FoldLevelIndex(UINT command)
    {
        for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
        {
            if (kFoldLevelCommands[level] == command)
            {
                return level;
            }
        }
        return -1;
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
        kImageRotate = 6,
        kImageBack = 7,
        kImageForward = 8,
        kImageReload = 9,
        kImageFilter = 10,
        kImageExplorer = 11,
        kImageDockLeft = 12,
        kImageDockBottom = 13,
        kImageDockRight = 14,
        kImageMenu = 15,      ///< Touch toolbar: the menu panel.
        kImageSettings = 16,  ///< Touch toolbar: the settings page.
        kImageMore = 17,      ///< Touch toolbar: buttons that do not fit.
        kImageFold = 18,      ///< Touch toolbar: the fold levels.
        kImagePanels = 19,    ///< Touch toolbar: the edges.
        kImageTranslate = 20,
        kImageHistoryBack = 21,     ///< Clipboard history: older entry.
        kImageHistoryForward = 22,  ///< Clipboard history: newer entry.
        kImageFoldLevel1 = 23  ///< Digits 1 to CodeWindow::kFoldLevels follow.
    };

    /**
     * @brief Outcome of a file inspection, handed from the worker to the window.
     */
    struct InspectionResult
    {
        unsigned                  generation = 0;  ///< Clipboard change it belongs to.
        bool                      textSection = false;  ///< Describes the Base64 text, not the files.
        std::vector<ContentBlock> blocks;          ///< Description of the files or of the text's data.
        ClipboardFiles            files;           ///< Described; entries of archives as the extracted files.
        bool                      extracted = false;  ///< Entries of archives were extracted: @c files replaces the window's.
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
     * @param size96 Size of the glyphs at 96 DPI: 16, or 24 for the touch toolbar.
     * @return The image list, or @c nullptr if neither font is installed.
     */
    HIMAGELIST CreateGlyphImages(UINT dpi, COLORREF colour, int size96)
    {
        static constexpr const wchar_t* kFaces[] = { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" };
        static constexpr wchar_t kGlyphs[] = {
            L'\xE890',  // View: monitor clipboard
            L'\xE78B',  // NewWindow
            L'\xE8C8',  // Copy
            L'\xE943',  // Code: format
            L'\xE751',  // ReturnKey: word wrap
            L'\xE721',  // Search: find
            L'\xE7AD',  // Rotate: rotate image right
            L'\xE72B',  // Back
            L'\xE72A',  // Forward
            L'\xE72C',  // Refresh
            L'\xE71C',  // Filter: XPath filter
            L'\xE8B7',  // Folder: explorer
            L'\xE90C',  // DockLeft: left edge on or off
            L'\xE90E',  // DockBottom: bottom edge
            L'\xE90D',  // DockRight: right edge
            L'\xE700',  // GlobalNavigationButton: menu panel
            L'\xE713',  // Setting
            L'\xE712',  // More
            L'\xE8FD',  // BulletedList: fold levels
            L'\xE8A0',  // OpenPane: the edges
            L'\xE8C1',  // Characters: translate with Claude
            L'\xE892',  // Previous: older clipboard history entry
            L'\xE893',  // Next: newer clipboard history entry
        };

        const int size = MulDiv(size96, static_cast<int>(dpi), 96);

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
        case IDM_FORMAT:     return L"Indent JSON and XML, show CSV as a table, split a delimited line (e.g. PATH) into lines, Base64 and rich text as pages or image (Ctrl+Shift+F)";
        case IDM_WORD_WRAP:  return L"Wrap long lines at the window width (Alt+Z)";
        case IDM_FIND:       return L"Find in the text (Ctrl+F)";
        case IDM_XPATH_FILTER: return L"XPath filter: open or close it, docked beside the text or floating (Ctrl+Shift+Q)";
        case IDM_EXPLORER:     return L"Explorer: folders and ZIP archives with filter and search, open or close it (Ctrl+Shift+E)";
        case IDM_DOCK_SHOW_LEFT:   return L"Show or hide the tools docked on the left (Ctrl+B)";
        case IDM_DOCK_SHOW_BOTTOM: return L"Show or hide the tools docked at the bottom (Ctrl+J)";
        case IDM_DOCK_SHOW_RIGHT:  return L"Show or hide the tools docked on the right (Ctrl+Alt+B)";
        case IDM_HISTORY_BACK:    return L"Back to the older entry of the Windows clipboard history (Alt+Left)";
        case IDM_HISTORY_FORWARD: return L"Forward to the newer entry of the Windows clipboard history (Alt+Right)";
        case IDM_WEB_BACK:    return L"Back to the previous page (Alt+Left in the page)";
        case IDM_WEB_FORWARD: return L"Forward to the next page (Alt+Right in the page)";
        case IDM_WEB_RELOAD:  return L"Load the page anew (F5)";
        case IDM_ROTATE_RIGHT: return L"Rotate the image 90\u00B0 clockwise (Ctrl+R; Ctrl+Shift+R: counter-clockwise)";
        case IDM_FOLD_LEVEL_1: return L"Fold the outermost blocks (Alt+1); pressed: folded";
        case IDM_FOLD_LEVEL_2: return L"Fold the blocks at depth 2 (Alt+2); pressed: folded";
        case IDM_FOLD_LEVEL_3: return L"Fold the blocks at depth 3 (Alt+3); pressed: folded";
        case IDM_FOLD_LEVEL_4: return L"Fold the blocks at depth 4 (Alt+4); pressed: folded";
        case IDM_FOLD_LEVEL_5: return L"Fold the blocks at depth 5 (Alt+5); pressed: folded";
        case IDM_FOLD_LEVEL_6: return L"Fold the blocks at depth 6 (Alt+6); pressed: folded";
        case IDM_FOLD_LEVEL_7: return L"Fold the blocks at depth 7 (Alt+7); pressed: folded";
        case IDM_FOLD_LEVEL_8: return L"Fold the blocks at depth 8 (Alt+8); pressed: folded";
        case IDM_FOLD_LEVEL_9: return L"Fold the blocks at depth 9 (Alt+9); pressed: folded";
        case IDM_TRANSLATE:    return L"Translate the selection, or the whole text, with Claude (Ctrl+Shift+T)";
        case IDM_MENU_PANEL:   return L"All menus";
        case IDM_SETTINGS:     return L"Settings (Ctrl+,)";
        case IDM_TOOLBAR_FOLD_MENU:  return L"Fold all, unfold all, fold levels (Alt+0, Alt+1 ...)";
        case IDM_TOOLBAR_DOCKS_MENU: return L"Show or hide the tools docked at the edges";
        case IDM_TOOLBAR_MORE: return L"The buttons that do not fit";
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

    // Hidden (Start in tray): a hidden window cannot be maximized yet, ShowAll does it.
    if (haveGeometry && state->maximized && showCommand == SW_HIDE)
    {
        if (auto* window = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
        {
            window->m_maximizeOnShow = true;
        }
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

bool MainWindow::AnyWindowVisible() noexcept
{
    return std::any_of(s_windows.begin(), s_windows.end(),
                       [](const MainWindow* window) { return IsWindowVisible(window->m_hwnd) != FALSE; });
}

bool MainWindow::AnyWindowMonitoring() noexcept
{
    return std::any_of(s_windows.begin(), s_windows.end(),
                       [](const MainWindow* window) { return window->m_monitoring; });
}

bool MainWindow::IsOwnWindow(HWND hwnd) noexcept
{
    const HWND root = hwnd != nullptr ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    // A floating tool belongs to the window that owns it.
    return root != nullptr &&
           std::any_of(s_windows.begin(), s_windows.end(),
                       [root](const MainWindow* w)
                       {
                           const std::vector<HWND> frames = w->m_docks.Frames();
                           return w->m_hwnd == root || std::find(frames.begin(), frames.end(), root) != frames.end();
                       });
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
        // Hiding the owner leaves owned windows on the screen.
        for (const HWND frame : window->m_docks.Frames())
        {
            ShowWindow(frame, SW_HIDE);
        }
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

    // The windows are back: a balloon about the clipboard is no longer needed.
    TrayIcon::DismissBalloon();

    // The top one last, so it ends up in front.
    auto show = [](MainWindow* window)
    {
        const HWND hwnd = window->m_hwnd;
        const int command = window->m_maximizeOnShow ? SW_SHOWMAXIMIZED : IsIconic(hwnd) ? SW_RESTORE : SW_SHOW;
        window->m_maximizeOnShow = false;
        ShowWindow(hwnd, command);
        for (const HWND frame : window->m_docks.Frames())
        {
            if (!IsWindowVisible(frame))
            {
                ShowWindow(frame, SW_SHOWNA);
            }
        }
    };
    MainWindow* topWindow = nullptr;
    for (MainWindow* window : s_windows)
    {
        if (window->m_hwnd != top)
        {
            show(window);
        }
        else
        {
            topWindow = window;
        }
    }
    if (topWindow != nullptr)
    {
        show(topWindow);
    }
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
    m_webPages = s_settings.webPages;
    m_wordWrap = s_settings.wordWrap;
    m_miniMap = s_settings.miniMap;
    m_statusBar = s_settings.statusBar;
    m_symbols = s_settings.symbols;
    m_tabWidth = std::clamp(s_settings.tabWidth, CodeWindow::kMinTabWidth, CodeWindow::kMaxTabWidth);
    m_toolbarLabels = s_settings.toolbarLabels;
    m_foldedLevels = s_settings.foldedLevels & CodeWindow::kAllFoldLevels;
    m_zoom = std::clamp(s_settings.zoom, CodeWindow::kMinZoom, CodeWindow::kMaxZoom);

    // The menu stays this window's, attached or not; touch mode shows the menu button instead.
    m_menu = GetMenu(m_hwnd);
    if (s_windows.size() == 1)
    {
        s_touch = TouchModeWanted();
        TouchMenu::SetTouchMode(s_touch);
    }
    m_touch = s_touch;
    if (m_touch && m_menu != nullptr)
    {
        SetMenu(m_hwnd, nullptr);
    }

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
        m_code->SetStatusBar(m_statusBar);
        m_code->SetSymbols(m_symbols);
        m_code->SetTabWidth(m_tabWidth);
        m_code->SetFoldedLevels(m_foldedLevels);
        m_code->SetZoom(m_zoom);
        m_code->SetXPathCommand(true);
        m_code->SetLanguageMenu(true);
        m_code->SetTranslateCommand(true);
        m_content->SetCodeHosting(true);
    }
    else
    {
        LOG_DETAILED_MESSAGE(Warning, L"Code window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
    }

    // Markdown and HTML as a web page; without WebView2 they stay code.
    m_previewWindow = WebPreview::Create(m_hwnd, IDC_WEB_PREVIEW, hInst);
    m_preview = WebPreview::From(m_previewWindow);
    if (m_preview == nullptr)
    {
        LOG_DETAILED_MESSAGE(Warning, L"Web preview could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
    }

    // The edges switched off last, and the explorer if it was open, docked:
    // a floating window of its own would show before this one.
    m_docks.SetHiddenSides(s_settings.hiddenDocks);
    if (ExplorerWindow::WasOpen() && !ExplorerWindow::Dock().floating)
    {
        OpenExplorer(false);
    }

    ApplyTheme(false);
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
        const bool captured = CaptureWindowState(m_hwnd, state);
        state.maximized = state.maximized || m_maximizeOnShow;  // never shown since Start in tray
        if (captured && !SaveWindowState(state))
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

    // Windows destroys only the attached menu.
    if (m_menu != nullptr && GetMenu(m_hwnd) != m_menu)
    {
        DestroyMenu(m_menu);
    }
    m_menu = nullptr;

    std::erase(s_windows, this);
    LOG_DETAILED_MESSAGE(Info, L"Window closed", L"#" + std::to_wstring(m_number));

    if (s_windows.empty())
    {
        PostQuitMessage(0);
    }
}

void MainWindow::CreateToolbar()
{
    // Touch mode: names below large glyphs, as in Xodo; otherwise beside them (TBSTYLE_LIST).
    const bool touch = m_touch;
    m_toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr,
                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TBSTYLE_FLAT | (touch ? 0 : TBSTYLE_LIST) |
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
    const int glyphSize = touch ? kTouchGlyphSize : kGlyphSize;
    m_images = CreateGlyphImages(dpi, Theme::Colors().faceText, glyphSize);
    m_disabledImages = CreateGlyphImages(dpi, Theme::Colors().grayText, glyphSize);
    if (m_images != nullptr)
    {
        SendMessageW(m_toolbar, TB_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(m_images));
        SendMessageW(m_toolbar, TB_SETDISABLEDIMAGELIST, 0, reinterpret_cast<LPARAM>(m_disabledImages));

        // Mixed buttons: a button shows its text only with BTNS_SHOWTEXT,
        // which ApplyToolbarLabels sets or clears. Only with images: without
        // them, mixed buttons would have no height for the text. Below the
        // glyphs (touch mode) every button shows its text.
        if (!touch)
        {
            SendMessageW(m_toolbar, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_DOUBLEBUFFER | TBSTYLE_EX_MIXEDBUTTONS);
        }
    }
    else
    {
        // No space reserved for images that do not exist.
        SendMessageW(m_toolbar, TB_SETBITMAPSIZE, 0, MAKELPARAM(0, 0));
        LOG_MESSAGE(Info, L"No icon font found, toolbar shows text only");
    }

    if (touch)
    {
        // Large targets for the finger; one line of text, cut if too long.
        SendMessageW(m_toolbar, TB_SETPADDING, 0, MAKELPARAM(TouchUi::Scale(12, dpi), TouchUi::Scale(12, dpi)));
        SendMessageW(m_toolbar, TB_SETBUTTONWIDTH, 0,
                     MAKELPARAM(TouchUi::Scale(kTouchButtonMinWidth, dpi), TouchUi::Scale(kTouchButtonMaxWidth, dpi)));
        SendMessageW(m_toolbar, TB_SETMAXTEXTROWS, 1, 0);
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

    if (touch)
    {
        // No separators: the wide buttons keep their distance. Short names, as in Xodo.
        const TBBUTTON buttons[] = {
            button(image(kImageMenu), IDM_MENU_PANEL, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Menu"),
            button(image(kImageMonitor), IDM_MONITOR, TBSTATE_ENABLED | TBSTATE_CHECKED,
                   BTNS_CHECK | BTNS_AUTOSIZE, L"Monitor"),
            button(image(kImageHistoryBack), IDM_HISTORY_BACK, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Older"),
            button(image(kImageHistoryForward), IDM_HISTORY_FORWARD, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE,
                   L"Newer"),
            // Shown only with the web page view (SyncCommandState).
            button(image(kImageBack), IDM_WEB_BACK, TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE, L"Back"),
            button(image(kImageForward), IDM_WEB_FORWARD, TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE, L"Forward"),
            button(image(kImageReload), IDM_WEB_RELOAD, TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE, L"Reload"),
            button(image(kImageCopy), IDM_COPY, 0, BTNS_BUTTON | BTNS_AUTOSIZE, L"Copy"),
            button(image(kImageTranslate), IDM_TRANSLATE, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Translate"),
            button(image(kImageNewWindow), IDM_NEW_WINDOW, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"New"),
            button(image(kImageFormat), IDM_FORMAT, TBSTATE_ENABLED | TBSTATE_CHECKED,
                   BTNS_CHECK | BTNS_AUTOSIZE, L"Format"),
            button(image(kImageWrap), IDM_WORD_WRAP, TBSTATE_ENABLED | TBSTATE_CHECKED,
                   BTNS_CHECK | BTNS_AUTOSIZE, L"Wrap"),
            button(image(kImageFind), IDM_FIND, 0, BTNS_CHECK | BTNS_AUTOSIZE, L"Find"),
            button(image(kImageFold), IDM_TOOLBAR_FOLD_MENU, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Fold"),
            button(image(kImageRotate), IDM_ROTATE_RIGHT, 0, BTNS_BUTTON | BTNS_AUTOSIZE, L"Rotate"),
            button(image(kImageExplorer), IDM_EXPLORER, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"Explorer"),
            button(image(kImageFilter), IDM_XPATH_FILTER, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"XPath"),
            // The edges as buttons of their own; FitToolbar folds them into Panels when they do not fit.
            button(image(kImageDockLeft), IDM_DOCK_SHOW_LEFT, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"Left"),
            button(image(kImageDockBottom), IDM_DOCK_SHOW_BOTTOM, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"Bottom"),
            button(image(kImageDockRight), IDM_DOCK_SHOW_RIGHT, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"Right"),
            button(image(kImagePanels), IDM_TOOLBAR_DOCKS_MENU, TBSTATE_ENABLED | TBSTATE_HIDDEN,
                   BTNS_BUTTON | BTNS_AUTOSIZE, L"Panels"),
            button(image(kImageSettings), IDM_SETTINGS, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Settings"),
            // Shown by FitToolbar when buttons do not fit.
            button(image(kImageMore), IDM_TOOLBAR_MORE, TBSTATE_ENABLED | TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE,
                   L"More"),
        };
        SendMessageW(m_toolbar, TB_ADDBUTTONSW, ARRAYSIZE(buttons), reinterpret_cast<LPARAM>(buttons));
        m_overflow.clear();
        m_docksFolded = false;
        m_fittedWidth = -1;
        ApplyToolbarLabels();
        return;
    }

    const TBBUTTON buttons[] = {
        button(image(kImageMonitor), IDM_MONITOR, TBSTATE_ENABLED | TBSTATE_CHECKED,
               BTNS_CHECK | BTNS_AUTOSIZE, L"Monitor clipboard"),
        button(image(kImageHistoryBack), IDM_HISTORY_BACK, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Older"),
        button(image(kImageHistoryForward), IDM_HISTORY_FORWARD, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Newer"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        // Shown only with the web page view (SyncCommandState).
        button(image(kImageBack), IDM_WEB_BACK, TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE, L"Back"),
        button(image(kImageForward), IDM_WEB_FORWARD, TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE, L"Forward"),
        button(image(kImageReload), IDM_WEB_RELOAD, TBSTATE_HIDDEN, BTNS_BUTTON | BTNS_AUTOSIZE, L"Reload"),
        button(0, kWebSeparator, TBSTATE_HIDDEN, BTNS_SEP, nullptr),
        button(image(kImageNewWindow), IDM_NEW_WINDOW, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE,
               L"New window"),
        button(image(kImageCopy), IDM_COPY, 0, BTNS_BUTTON | BTNS_AUTOSIZE, L"Copy"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageFormat), IDM_FORMAT, TBSTATE_ENABLED | TBSTATE_CHECKED,
               BTNS_CHECK | BTNS_AUTOSIZE, L"Format"),
        button(image(kImageWrap), IDM_WORD_WRAP, TBSTATE_ENABLED | TBSTATE_CHECKED,
               BTNS_CHECK | BTNS_AUTOSIZE, L"Wrap"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageFind), IDM_FIND, 0, BTNS_CHECK | BTNS_AUTOSIZE, L"Find"),
        button(image(kImageRotate), IDM_ROTATE_RIGHT, 0, BTNS_BUTTON | BTNS_AUTOSIZE, L"Rotate"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageExplorer), IDM_EXPLORER, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"Explorer"),
        button(image(kImageFilter), IDM_XPATH_FILTER, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE, L"XPath"),
        button(image(kImageTranslate), IDM_TRANSLATE, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_AUTOSIZE, L"Translate"),
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
    };
    SendMessageW(m_toolbar, TB_ADDBUTTONSW, ARRAYSIZE(buttons), reinterpret_cast<LPARAM>(buttons));

    // Fold levels: the digit says it all, so no label; without the image
    // list the digit is the label.
    static constexpr const wchar_t* kDigits[] = { L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9" };
    static_assert(ARRAYSIZE(kDigits) == CodeWindow::kFoldLevels);
    for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
    {
        const TBBUTTON levelButton = button(image(kImageFoldLevel1 + level), kFoldLevelCommands[level], 0,
                                            BTNS_CHECK | BTNS_AUTOSIZE, m_images != nullptr ? nullptr : kDigits[level]);
        SendMessageW(m_toolbar, TB_ADDBUTTONSW, 1, reinterpret_cast<LPARAM>(&levelButton));
    }

    // The edges, as the layout toggles of Visual Studio Code: no label
    // either, the picture shows which edge; pressed: shown.
    const bool glyphs = m_images != nullptr;
    const TBBUTTON docks[] = {
        button(0, 0, TBSTATE_ENABLED, BTNS_SEP, nullptr),
        button(image(kImageDockLeft), IDM_DOCK_SHOW_LEFT, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE,
               glyphs ? nullptr : L"Left"),
        button(image(kImageDockBottom), IDM_DOCK_SHOW_BOTTOM, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE,
               glyphs ? nullptr : L"Bottom"),
        button(image(kImageDockRight), IDM_DOCK_SHOW_RIGHT, TBSTATE_ENABLED, BTNS_CHECK | BTNS_AUTOSIZE,
               glyphs ? nullptr : L"Right"),
    };
    SendMessageW(m_toolbar, TB_ADDBUTTONSW, ARRAYSIZE(docks), reinterpret_cast<LPARAM>(docks));

    ApplyToolbarLabels();
}

void MainWindow::UpdateToolbarImages()
{
    // New glyphs in the new colours; the old lists go only once replaced.
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int glyphSize = m_touch ? kTouchGlyphSize : kGlyphSize;
    HIMAGELIST images = CreateGlyphImages(dpi, Theme::Colors().faceText, glyphSize);
    HIMAGELIST disabledImages = CreateGlyphImages(dpi, Theme::Colors().grayText, glyphSize);
    if (images == nullptr || disabledImages == nullptr)
    {
        if (images != nullptr)
        {
            ImageList_Destroy(images);
        }
        if (disabledImages != nullptr)
        {
            ImageList_Destroy(disabledImages);
        }
        return;
    }
    SendMessageW(m_toolbar, TB_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(images));
    SendMessageW(m_toolbar, TB_SETDISABLEDIMAGELIST, 0, reinterpret_cast<LPARAM>(disabledImages));
    ImageList_Destroy(m_images);
    ImageList_Destroy(m_disabledImages);
    m_images = images;
    m_disabledImages = disabledImages;
    InvalidateRect(m_toolbar, nullptr, TRUE);
}

void MainWindow::ApplyTheme(bool switched)
{
    Theme::ApplyToTopLevel(m_hwnd);
    if (m_toolbar != nullptr)
    {
        Theme::ApplyToControl(reinterpret_cast<HWND>(SendMessageW(m_toolbar, TB_GETTOOLTIPS, 0, 0)));
    }
    Theme::ApplyToControl(m_contentWindow);  // scroll bars
    if (!switched)
    {
        return;
    }

    if (m_toolbar != nullptr && m_images != nullptr)
    {
        UpdateToolbarImages();
    }
    if (m_code != nullptr)
    {
        m_code->ApplyTheme();
    }
    if (m_preview != nullptr)
    {
        m_preview->ApplyTheme();
    }
    m_docks.ApplyTheme();
    if (FilterWindow* filter = FilterWindow::From(m_filterWindow))
    {
        filter->ApplyTheme();
    }
    if (ExplorerWindow* explorer = ExplorerWindow::From(m_explorerWindow))
    {
        explorer->ApplyTheme();
    }
    if (TranslationWindow* translation = TranslationWindow::From(m_translationWindow))
    {
        translation->ApplyTheme();
    }
    SettingsPage::Refresh(OpenSettingsPage());
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);

    // Transparent image areas were blended with the old background. A window
    // that keeps its content keeps that blend until the next change.
    if (m_monitoring)
    {
        m_clipboardRetries = 0;
        RefreshFromClipboard(false);
    }
    SyncCommandState();
}

void MainWindow::ApplyThemeToAll()
{
    for (MainWindow* window : s_windows)
    {
        window->ApplyTheme(true);
    }
}

void MainWindow::ApplyToolbarLabels()
{
    if (m_toolbar == nullptr)
    {
        return;
    }
    // Without images the labels are all there is, and nothing to switch;
    // below the glyphs of the touch toolbar they are always shown.
    if (m_images == nullptr || m_touch)
    {
        SendMessageW(m_toolbar, TB_AUTOSIZE, 0, 0);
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

HMENU MainWindow::MenuOf(HWND window) noexcept
{
    for (const MainWindow* candidate : s_windows)
    {
        if (candidate->m_hwnd == window)
        {
            return candidate->m_menu;
        }
    }
    return window != nullptr ? GetMenu(window) : nullptr;
}

HWND MainWindow::OpenSettingsPage() const noexcept
{
    // The handle stays after the page closed itself; it must still be this window's page.
    return m_settingsPage != nullptr && IsWindow(m_settingsPage) && GetWindow(m_settingsPage, GW_OWNER) == m_hwnd
               ? m_settingsPage
               : nullptr;
}

bool MainWindow::TouchModeWanted() noexcept
{
    switch (s_settings.touchMode)
    {
    case TouchMode::On:
        return true;
    case TouchMode::Off:
        return false;
    case TouchMode::Automatic:
    default:
        break;
    }
    // The tablet posture (0: slate mode), but only with a touch screen: some PCs without one report it too.
    const int digitizer = GetSystemMetrics(SM_DIGITIZER);
    const bool touchScreen = (digitizer & NID_READY) != 0 &&
                             (digitizer & (NID_INTEGRATED_TOUCH | NID_EXTERNAL_TOUCH)) != 0;
    return touchScreen && GetSystemMetrics(SM_CONVERTIBLESLATEMODE) == 0;
}

void MainWindow::UpdateTouchMode(bool force)
{
    const bool touch = TouchModeWanted();
    if (touch == s_touch && !force)
    {
        return;
    }
    s_touch = touch;
    TouchMenu::SetTouchMode(touch);
    LOG_MESSAGE(Info, touch ? L"Touch mode on" : L"Touch mode off");
    CodeWindow::ApplyTouchMode();  // the search bars of all code windows, also those of the translations
    for (MainWindow* window : s_windows)
    {
        window->ApplyTouchMode();
    }
}

void MainWindow::ApplyTouchMode()
{
    if (m_touch == s_touch)
    {
        return;
    }
    m_touch = s_touch;

    // The menu: attached in the classic layout, kept aside in touch mode.
    if (m_menu != nullptr)
    {
        SetMenu(m_hwnd, m_touch ? nullptr : m_menu);
    }

    // A new toolbar: whether the text is below or beside the glyphs is fixed at creation.
    const bool focused = m_toolbar != nullptr && GetFocus() == m_toolbar;
    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_SETIMAGELIST, 0, 0);
        SendMessageW(m_toolbar, TB_SETDISABLEDIMAGELIST, 0, 0);
        DestroyWindow(m_toolbar);
        m_toolbar = nullptr;
    }
    for (HIMAGELIST* list : { &m_images, &m_disabledImages })
    {
        if (*list != nullptr)
        {
            ImageList_Destroy(*list);
            *list = nullptr;
        }
    }
    CreateToolbar();
    if (m_toolbar != nullptr)
    {
        Theme::ApplyToControl(reinterpret_cast<HWND>(SendMessageW(m_toolbar, TB_GETTOOLTIPS, 0, 0)));
    }
    // The splitters of the docked panes are wider in touch mode; their content moves.
    m_docks.UpdateFonts();
    if (focused)
    {
        SetFocus(m_hwnd);  // on to the text, see WM_SETFOCUS
    }
    LayoutChildren();
    SyncCommandState();
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

void MainWindow::FitToolbar()
{
    if (!m_touch || m_toolbar == nullptr)
    {
        return;
    }
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int room = client.right - client.left;
    // Only when the width changed: a splitter calls this on every step.
    if (room == m_fittedWidth)
    {
        return;
    }
    m_fittedWidth = room;
    static constexpr int kDockCommands[] = { IDM_DOCK_SHOW_LEFT, IDM_DOCK_SHOW_BOTTOM, IDM_DOCK_SHOW_RIGHT };

    auto hide = [this](int command, bool hidden)
    {
        SendMessageW(m_toolbar, TB_HIDEBUTTON, static_cast<WPARAM>(command), MAKELPARAM(hidden ? TRUE : FALSE, 0));
    };
    auto width = [this]
    {
        SIZE size{};
        SendMessageW(m_toolbar, TB_GETMAXSIZE, 0, reinterpret_cast<LPARAM>(&size));
        return static_cast<int>(size.cx);
    };

    // Everything shown first: the edges as three buttons, no Panels, no More.
    const std::vector<int> before = m_overflow;
    const bool foldedBefore = m_docksFolded;
    SendMessageW(m_toolbar, WM_SETREDRAW, FALSE, 0);
    for (const int command : m_overflow)
    {
        hide(command, false);
    }
    m_overflow.clear();
    for (const int command : kDockCommands)
    {
        hide(command, false);
    }
    hide(IDM_TOOLBAR_DOCKS_MENU, true);
    hide(IDM_TOOLBAR_MORE, true);
    m_docksFolded = false;

    // Too narrow: first the edges become one button with a flyout.
    if (width() > room)
    {
        for (const int command : kDockCommands)
        {
            hide(command, true);
        }
        hide(IDM_TOOLBAR_DOCKS_MENU, false);
        m_docksFolded = true;
    }

    // Still too narrow: as in Xodo, what does not fit is behind "More", the least used first.
    if (width() > room)
    {
        hide(IDM_TOOLBAR_MORE, false);
        for (const int command : kOverflowOrder)
        {
            if (width() <= room)
            {
                break;
            }
            if (SendMessageW(m_toolbar, TB_ISBUTTONHIDDEN, static_cast<WPARAM>(command), 0) != 0)
            {
                continue;
            }
            hide(command, true);
            m_overflow.push_back(command);
        }
    }
    SendMessageW(m_toolbar, WM_SETREDRAW, TRUE, 0);
    if (m_overflow != before || m_docksFolded != foldedBefore)
    {
        InvalidateRect(m_toolbar, nullptr, TRUE);
    }
}

RECT MainWindow::ToolbarButtonRect(int command) const
{
    RECT rect{};
    if (m_toolbar != nullptr &&
        SendMessageW(m_toolbar, TB_GETRECT, static_cast<WPARAM>(command), reinterpret_cast<LPARAM>(&rect)) != 0)
    {
        MapWindowPoints(m_toolbar, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    }
    return rect;
}

void MainWindow::ShowMenuPanel()
{
    if (m_menu == nullptr)
    {
        return;
    }
    const RECT anchor = ToolbarButtonRect(IDM_MENU_PANEL);
    if (TouchMenu::ClosedOnAnchor(anchor))
    {
        return;  // the tap that closed the panel
    }

    // The menu as the menu bar would show it now.
    SendMessageW(m_hwnd, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(m_menu), 0);

    using namespace TouchUi::Glyph;
    TouchMenu::PanelOptions options;
    options.title = L"ClipWatch";
    options.glyphs = { Document, Edit, View, Code, Help };  // File, Edit, View, Language, Help
    // Fixed at the bottom: within reach however long the File menu is, which ends with Exit.
    options.footer = { { IDM_SETTINGS, L"Settings", Settings }, { IDM_EXIT, L"Exit", PowerButton } };
    options.anchor = anchor;

    const HWND hwnd = m_hwnd;
    const UINT command = TouchMenu::ShowPanel(m_menu, hwnd, options);
    if (command != 0 && IsWindow(hwnd))
    {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(command, 0), 0);
    }
}

void MainWindow::ShowLanguageMenu(POINT screen)
{
    // A copy of the Language menu as the menu bar would show it now: the
    // chosen language checked, "Automatic" naming the detected one.
    HMENU languages = m_menu != nullptr ? TouchUi::FindSubMenuWith(m_menu, IDM_LANGUAGE_AUTO) : nullptr;
    if (languages == nullptr)
    {
        return;
    }
    SendMessageW(m_hwnd, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(m_menu), 0);
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    AppendMenuCopy(menu, languages);

    const HWND hwnd = m_hwnd;
    const UINT command = TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_BOTTOMALIGN |
                                                         TPM_LEFTBUTTON,
                                               screen.x, screen.y, hwnd);
    DestroyMenu(menu);
    if (command != 0 && IsWindow(hwnd))
    {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(command, 0), 0);
    }
}

void MainWindow::ShowToolbarFlyout(int command)
{
    const RECT anchor = ToolbarButtonRect(command);
    if (m_menu == nullptr || TouchMenu::ClosedOnAnchor(anchor))
    {
        return;
    }
    SendMessageW(m_hwnd, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(m_menu), 0);

    // Copies of the menu's items: the flyout menus can go without touching the window's menu.
    auto appendFold = [this](HMENU to)
    {
        AppendMenuW(to, MF_STRING | (TouchUi::IsEnabled(m_menu, IDM_FOLD_ALL) ? MF_ENABLED : MF_GRAYED), IDM_FOLD_ALL,
                    L"Fold all");
        AppendMenuW(to, MF_STRING | (TouchUi::IsEnabled(m_menu, IDM_UNFOLD_ALL) ? MF_ENABLED : MF_GRAYED),
                    IDM_UNFOLD_ALL, L"Unfold all");
        AppendMenuW(to, MF_SEPARATOR, 0, nullptr);
        AppendMenuCopy(to, TouchUi::FindSubMenuWith(m_menu, IDM_FOLD_LEVEL_1));
    };
    auto appendDocks = [this](HMENU to) { AppendMenuCopy(to, TouchUi::FindSubMenuWith(m_menu, IDM_DOCK_SHOW_LEFT)); };

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    std::vector<int> toolbarCommands;  // chosen from "More": carried out as by their button
    if (command == IDM_TOOLBAR_FOLD_MENU)
    {
        appendFold(menu);
    }
    else if (command == IDM_TOOLBAR_DOCKS_MENU)
    {
        appendDocks(menu);
    }
    else
    {
        // The hidden buttons, in the order of the toolbar.
        const int count = static_cast<int>(SendMessageW(m_toolbar, TB_BUTTONCOUNT, 0, 0));
        for (int index = 0; index < count; ++index)
        {
            TBBUTTON info{};
            if (SendMessageW(m_toolbar, TB_GETBUTTON, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(&info)) == 0 ||
                std::find(m_overflow.begin(), m_overflow.end(), info.idCommand) == m_overflow.end())
            {
                continue;
            }
            wchar_t text[64]{};
            SendMessageW(m_toolbar, TB_GETBUTTONTEXTW, static_cast<WPARAM>(info.idCommand), reinterpret_cast<LPARAM>(text));
            if (info.idCommand == IDM_TOOLBAR_FOLD_MENU || info.idCommand == IDM_TOOLBAR_DOCKS_MENU)
            {
                if (HMENU sub = CreatePopupMenu())
                {
                    info.idCommand == IDM_TOOLBAR_FOLD_MENU ? appendFold(sub) : appendDocks(sub);
                    const bool enabled = (info.fsState & TBSTATE_ENABLED) != 0;
                    AppendMenuW(menu, MF_POPUP | (enabled ? MF_ENABLED : MF_GRAYED), reinterpret_cast<UINT_PTR>(sub), text);
                }
                continue;
            }
            UINT flags = MF_STRING;
            flags |= (info.fsState & TBSTATE_ENABLED) != 0 ? MF_ENABLED : MF_GRAYED;
            flags |= (info.fsState & TBSTATE_CHECKED) != 0 ? MF_CHECKED : MF_UNCHECKED;
            AppendMenuW(menu, flags, static_cast<UINT_PTR>(info.idCommand), text);
            toolbarCommands.push_back(info.idCommand);
        }
    }

    const HWND hwnd = m_hwnd;
    const HWND toolbar = m_toolbar;
    const UINT chosen = TouchMenu::ShowFlyout(menu, hwnd, anchor);
    DestroyMenu(menu);  // with the submenus, copies all
    if (chosen == 0 || !IsWindow(hwnd))
    {
        return;
    }
    const bool fromToolbar =
        std::find(toolbarCommands.begin(), toolbarCommands.end(), static_cast<int>(chosen)) != toolbarCommands.end();
    SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(chosen, 0), fromToolbar ? reinterpret_cast<LPARAM>(toolbar) : 0);
}

void MainWindow::ShowClaudeUsage()
{
    const std::wstring address = LoadClaudeUsageAddress();
    LOG_DETAILED_MESSAGE(Info, L"Claude usage", address);

    // Without WebView2 in the default browser.
    if (m_preview == nullptr || !m_preview->Available())
    {
        ShellExecuteW(m_hwnd, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }

    // In a window of its own, as a copy is shown: this one keeps what it shows. Paused, so
    // the clipboard does not replace the page; Monitor clipboard switches back to it.
    const HWND hwnd = CreateNear(m_hwnd);
    const auto found = std::find_if(s_windows.begin(), s_windows.end(),
                                    [hwnd](const MainWindow* window) { return window->m_hwnd == hwnd; });
    if (hwnd == nullptr || found == s_windows.end())
    {
        ShellExecuteW(m_hwnd, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    MainWindow& window = **found;
    window.m_pinnedPage = address;
    window.m_savedUsageAddress = address;
    window.SetMonitoring(false);
    window.UpdateCodePane();
    window.UpdateTitle();
}

void MainWindow::ShowSettings()
{
    if (m_menu == nullptr)
    {
        return;
    }
    m_settingsPage = SettingsPage::Show(m_hwnd, OpenSettingsPage(), m_menu);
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

RECT MainWindow::DockArea() const
{
    RECT area{};
    GetClientRect(m_hwnd, &area);
    if (m_toolbar != nullptr)
    {
        RECT toolbar{};
        GetWindowRect(m_toolbar, &toolbar);
        area.top = std::min(area.bottom, area.top + (toolbar.bottom - toolbar.top));
    }
    return area;
}

void MainWindow::LayoutChildren()
{
    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_AUTOSIZE, 0, 0);
        FitToolbar();
    }

    // The docked tools take their strips first, as panels do in Visual Studio Code.
    const RECT area = m_docks.Layout(DockArea());

    if (m_contentWindow == nullptr)
    {
        return;
    }

    const int left = area.left;
    const int top = area.top;
    const int width = std::max(0, static_cast<int>(area.right - area.left));
    const int height = std::max(0, static_cast<int>(area.bottom - area.top));

    // Markdown and HTML as a web page: the whole area, like in a browser.
    if (m_previewShown)
    {
        ShowWindow(m_contentWindow, SW_HIDE);
        MoveWindow(m_previewWindow, left, top, width, height, TRUE);
        return;
    }

    if (!m_codeShown)
    {
        ShowWindow(m_contentWindow, SW_SHOWNA);
        MoveWindow(m_contentWindow, left, top, width, height, TRUE);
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
        MoveWindow(m_contentWindow, left, top, width, contentHeight, TRUE);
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
    MoveWindow(m_codeWindow, left, top + contentHeight + gap, width, std::max(0, height - contentHeight - gap), TRUE);
}

void MainWindow::UpdateCodePane()
{
    if (m_code == nullptr || m_content == nullptr)
    {
        return;
    }

    const bool hosted = m_content->HasHostedBlock();
    // Markdown and HTML with Format on: as a web page instead of the source.
    // Not while the source has edits, which the switch would drop, nor
    // without the WebView2 runtime.
    // A web address, if the user wants web pages shown.
    const Language language = hosted ? m_content->HostedLanguage() : Language::None;
    const bool canShow = hosted && m_preview != nullptr && m_preview->Available() && !(m_codeShown && m_code->Edited());
    const std::wstring_view address = canShow && m_webPages ? WebAddress(m_content->HostedText()) : std::wstring_view();
    // A page of its own (Help > Claude usage and costs) instead of the clipboard, while paused.
    const bool pinned = !m_pinnedPage.empty() && m_preview != nullptr && m_preview->Available();
    const bool page = pinned || (canShow && (!address.empty() || (m_formatting && (language == Language::Markdown ||
                                                                                    language == Language::Html))));
    const bool show = hosted && !page;
    if (show)
    {
        m_code->SetContent(m_content->HostedText(), m_content->HostedLanguage(), m_content->HostedRuns());
    }
    else
    {
        m_code->Clear();
        m_codeHasSelection = false;
    }
    if (pinned)
    {
        m_preview->ShowWebPage(m_pinnedPage);
    }
    else if (page && !address.empty())
    {
        m_preview->ShowWebPage(address);
    }
    else if (page)
    {
        // A file's folder holds what its relative paths point to.
        const std::filesystem::path file = m_files.paths.size() == 1 ? m_files.paths.front() : std::filesystem::path();
        if (language == Language::Markdown)
        {
            m_preview->ShowMarkdown(m_content->HostedText(), file);
        }
        else
        {
            m_preview->ShowHtml(m_content->HostedText(), file);
        }
    }
    else if (m_preview != nullptr)
    {
        m_preview->Clear();
    }

    const HWND focus = GetFocus();
    if (show != m_codeShown)
    {
        m_codeShown = show;
        ShowWindow(m_codeWindow, show ? SW_SHOWNA : SW_HIDE);
    }
    if (page != m_previewShown)
    {
        m_previewShown = page;
        ShowWindow(m_previewWindow, page ? SW_SHOWNA : SW_HIDE);
    }
    // The focus follows the text to the pane that shows it now.
    const bool focusHidden = (!show && m_code->Contains(focus)) ||
                             (!page && m_preview != nullptr && m_preview->Contains(focus)) ||
                             (page && focus == m_contentWindow);
    if (focusHidden)
    {
        if (page)
        {
            m_preview->Focus();
        }
        else if (show)
        {
            m_code->Focus();
        }
        else
        {
            SetFocus(m_contentWindow);
        }
    }

    LayoutChildren();
    SyncCommandState();
    UpdateFilterSource();
}

void MainWindow::OpenFilter()
{
    if (m_filterWindow != nullptr)
    {
        m_docks.Activate(kToolFilter);
        if (FilterWindow* filter = FilterWindow::From(m_filterWindow))
        {
            filter->FocusExpression();
        }
        return;
    }

    FilterViewOptions options;
    options.wordWrap = m_wordWrap;
    options.miniMap = m_miniMap;
    options.statusBar = m_statusBar;
    options.symbols = m_symbols;
    options.tabWidth = m_tabWidth;
    options.zoom = m_zoom;
    const HWND window = m_docks.Open(kToolFilter, L"XPath filter", FilterWindow::Dock(),
                                     [this, &options](HWND pane) { return FilterWindow::Create(pane, m_hwnd, options); });
    if (window == nullptr)
    {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    m_filterWindow = window;
    UpdateFilterSource();  // also the title of a floating window
    if (FilterWindow* filter = FilterWindow::From(m_filterWindow))
    {
        filter->FocusExpression();
    }
    SyncCommandState();
}

void MainWindow::CloseFilter()
{
    if (!m_docks.IsOpen(kToolFilter))
    {
        return;
    }
    m_docks.Close(kToolFilter);  // saves where it was, see WM_DOCK_PANE; the filter sends WM_FILTER_CLOSED
    m_filterWindow = nullptr;
    m_lastFocus = nullptr;
    LayoutChildren();
    SyncCommandState();
}

void MainWindow::ToggleFilter()
{
    if (m_filterWindow != nullptr && FocusInFilter())
    {
        CloseFilter();
        return;
    }
    OpenFilter();
}

void MainWindow::OpenExplorer(bool focus)
{
    if (m_explorerWindow == nullptr)
    {
        const HWND window = m_docks.Open(kToolExplorer, L"Explorer", ExplorerWindow::Dock(),
                                         [this](HWND pane) { return ExplorerWindow::Create(pane, m_hwnd); });
        if (window == nullptr)
        {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        m_explorerWindow = window;
        SaveDocks();  // open, for the next window

        // A file copied before: its folder, the file selected (ExplorerWindow::OpenAtClipboardFiles).
        if (ExplorerWindow* explorer = ExplorerWindow::From(window);
            explorer != nullptr && ClipboardHasFiles() && !IsOwnWindow(GetClipboardOwner()) && OpenClipboard(m_hwnd))
        {
            const ClipboardFiles files = GetClipboardFiles();
            CloseClipboard();
            explorer->OpenAtClipboardFiles(files.paths);
        }
    }
    else
    {
        m_docks.Activate(kToolExplorer);
    }
    if (focus)
    {
        if (const ExplorerWindow* explorer = ExplorerWindow::From(m_explorerWindow))
        {
            explorer->FocusFilter();
        }
    }
    SyncCommandState();
}

void MainWindow::CloseExplorer()
{
    if (!m_docks.IsOpen(kToolExplorer))
    {
        return;
    }
    m_docks.Close(kToolExplorer);  // saves where it was and that it is closed, see WM_DOCK_PANE
    m_explorerWindow = nullptr;
    m_lastFocus = nullptr;
    LayoutChildren();
    SyncCommandState();
}

void MainWindow::ToggleExplorer()
{
    if (m_explorerWindow != nullptr && FocusIn(kToolExplorer))
    {
        CloseExplorer();
        return;
    }
    OpenExplorer(true);
}

void MainWindow::OpenTranslation()
{
    if (m_translationWindow != nullptr)
    {
        m_docks.Activate(kToolTranslation);
        return;
    }
    FilterViewOptions options;
    options.wordWrap = m_wordWrap;
    options.miniMap = m_miniMap;
    options.statusBar = m_statusBar;
    options.symbols = m_symbols;
    options.tabWidth = m_tabWidth;
    options.zoom = m_zoom;
    const HWND window = m_docks.Open(kToolTranslation, L"Translation", TranslationWindow::Dock(),
                                     [this, &options](HWND pane) { return TranslationWindow::Create(pane, m_hwnd, options); });
    if (window == nullptr)
    {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    m_translationWindow = window;
    SaveDocks();
    SyncCommandState();
}

void MainWindow::CloseTranslation()
{
    if (!m_docks.IsOpen(kToolTranslation))
    {
        return;
    }
    m_docks.Close(kToolTranslation);  // saves where it was, see WM_DOCK_PANE; it sends WM_TRANSLATION_CLOSED
    m_translationWindow = nullptr;
    m_lastFocus = nullptr;
    LayoutChildren();
    SyncCommandState();
}

void MainWindow::TranslateText()
{
    // The selection of the text pane; a selected part of an image; all of the text pane. Without a text
    // pane: what Copy would take, the clipboard text, or the copied image.
    std::wstring text;
    std::size_t firstLine = 0;
    std::wstring what;
    ClipboardImage imagePart = m_content != nullptr ? m_content->SelectedImage() : ClipboardImage();
    const ClipboardImage* image = nullptr;
    // A selection the translation made (the lines matching its own) is not one to translate.
    if (CodePaneShown() && m_code->HasSelection() && !m_code->SelectionPlaced())
    {
        text = m_code->SelectedText();
        firstLine = m_code->SelectionStartLine();
        what = L"the selection";
    }
    else if (!imagePart.Empty())
    {
        image = &imagePart;
        what = L"the selected part of the image";
    }
    else if (CodePaneShown())
    {
        text = m_code->Text();
        what = L"the text";
    }
    else
    {
        text = SelectedTextOfPanes();
        what = L"the selection";
        if (IsBlank(text))
        {
            text = m_clipboardText;
            what = L"the clipboard text";
        }
        if (IsBlank(text) && m_content != nullptr && m_content->FirstImage() != nullptr)
        {
            image = m_content->FirstImage();
            what = L"the image";
        }
    }
    if (image == nullptr && IsBlank(text))
    {
        MessageBeep(MB_OK);
        return;
    }
    if (ClaudeApi::ApiKey().empty() && !TranslationWindow::ShowSettings(m_hwnd))
    {
        return;  // no key, and none entered
    }

    std::shared_ptr<const std::vector<std::uint8_t>> png;
    if (image != nullptr)
    {
        png = PngForClaude(*image);
        if (png == nullptr)
        {
            MessageBoxW(m_hwnd, L"The image could not be prepared for Claude (PNG too large or not encoded).",
                        L"Translate with Claude", MB_OK | MB_ICONERROR);
            return;
        }
        m_translatedImageSequence = m_imageSequence;
    }

    OpenTranslation();
    TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
    if (translation == nullptr)
    {
        return;
    }
    if (png != nullptr)
    {
        what += L" (" + std::to_wstring(image->Size().cx) + L" x " + std::to_wstring(image->Size().cy) + L")";
        translation->SetWordWrap(true);  // nothing to line up with; long lines wrap
        translation->TranslateImage(std::move(png), what);
        return;
    }
    std::size_t lines = 1;
    for (const wchar_t c : text)
    {
        lines += c == L'\n' ? 1 : 0;
    }
    what += L" (" + std::to_wstring(lines) + (lines == 1 ? L" line)" : L" lines)");
    translation->SetWordWrap(m_wordWrap);
    translation->Translate(text, firstLine, CodePaneShown() ? m_code->ContentVersion() : 0u, what);
    if (CodePaneShown())
    {
        translation->FollowSource(m_code->TopLine());
    }
}

bool MainWindow::AutoTranslationDue() const
{
    const TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
    if (translation == nullptr)
    {
        return false;
    }
    if (CodePaneShown())
    {
        // Not still the translated text (e.g. after a theme switch).
        return m_code->ContentVersion() != translation->SourceVersion();
    }
    // An image alone; the sequence number stays the same when the same clipboard is read again.
    return IsBlank(m_clipboardText) && m_imageSequence != 0 && m_imageSequence != m_translatedImageSequence &&
           m_content != nullptr && m_content->FirstImage() != nullptr;
}

void MainWindow::QueueAutoTranslation()
{
    if (!m_monitoring || !AutoTranslationDue())
    {
        return;  // closed, paused, nothing new to translate
    }
    m_translationPending = true;
    TryAutoTranslation();
}

void MainWindow::TryAutoTranslation()
{
    if (!m_translationPending)
    {
        return;
    }
    // In the foreground: this window, or one of its floating panes, is active and on the screen.
    const HWND foreground = GetForegroundWindow();
    if (foreground == nullptr || (foreground != m_hwnd && GetAncestor(foreground, GA_ROOTOWNER) != m_hwnd) ||
        !IsWindowVisible(m_hwnd) || IsIconic(m_hwnd))
    {
        return;
    }
    m_translationPending = false;
    if (!AutoTranslationDue() || ClaudeApi::ApiKey().empty())
    {
        return;
    }
    LOG_MESSAGE(Info, L"New clipboard content translated automatically");
    TranslateText();
}

void MainWindow::UpdateTranslationSource()
{
    if (TranslationWindow* translation = TranslationWindow::From(m_translationWindow))
    {
        translation->SetMainVersion(CodePaneShown() ? m_code->ContentVersion() : 0u);
    }
}

void MainWindow::PlaceTool(int tool, DockSide side, bool floating)
{
    if (!m_docks.IsOpen(tool))
    {
        // Opens there.
        DockState state = tool == kToolFilter ? FilterWindow::Dock() : ExplorerWindow::Dock();
        state.floating = floating;
        if (!floating)
        {
            state.side = side;
        }
        if (tool == kToolFilter)
        {
            FilterWindow::SaveDock(state);
            OpenFilter();
        }
        else
        {
            ExplorerWindow::SaveDock(state, true);
            OpenExplorer(true);
        }
        return;
    }

    const DockState state = m_docks.State(tool);
    if (floating)
    {
        if (state.floating)
        {
            m_docks.Dock(tool, state.side);  // the menu item is checked: unchecking docks it again
        }
        else
        {
            m_docks.Float(tool);
        }
    }
    else
    {
        m_docks.Dock(tool, side);
    }
    m_docks.Activate(tool);
    SyncCommandState();
}

void MainWindow::ToggleDockSide(DockSide side)
{
    if (m_docks.SideHasTools(side))
    {
        m_docks.ShowSide(side, !m_docks.SideShown(side));
        SyncCommandState();
        return;
    }

    // Nothing there: the tool that was there last, as Visual Studio Code's side bar shows its explorer.
    if (const DockState explorer = ExplorerWindow::Dock();
        m_explorerWindow == nullptr && !explorer.floating && explorer.side == side)
    {
        OpenExplorer(false);
        return;
    }
    if (const DockState filter = FilterWindow::Dock(); m_filterWindow == nullptr && !filter.floating && filter.side == side)
    {
        OpenFilter();
        return;
    }
    MessageBeep(MB_OK);
    SyncCommandState();  // the toolbar button checked itself
}

bool MainWindow::FocusIn(int tool) const noexcept
{
    const HWND content = m_docks.Content(tool);
    const HWND focus = GetFocus();
    return content != nullptr && focus != nullptr && (focus == content || IsChild(content, focus));
}

bool MainWindow::RouteToTool(int id)
{
    // Opening and closing them is this window's business.
    if (id == IDM_XPATH_FILTER || id == IDM_EXPLORER || id == IDM_TRANSLATE || id == IDM_TRANSLATE_PENDING ||
        id == IDM_CLAUDE_SETTINGS)
    {
        return false;
    }
    if (FocusIn(kToolFilter))
    {
        FilterWindow* filter = FilterWindow::From(m_filterWindow);
        return filter != nullptr && filter->HandleCommand(id);
    }
    if (FocusIn(kToolExplorer))
    {
        ExplorerWindow* explorer = ExplorerWindow::From(m_explorerWindow);
        return explorer != nullptr && explorer->HandleCommand(id);
    }
    if (FocusIn(kToolTranslation))
    {
        TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
        return translation != nullptr && translation->HandleCommand(id);
    }
    return false;
}

void MainWindow::SaveDocks()
{
    if (m_docks.IsOpen(kToolFilter))
    {
        FilterWindow::SaveDock(m_docks.State(kToolFilter));
    }
    if (m_docks.IsOpen(kToolExplorer))
    {
        ExplorerWindow::SaveDock(m_docks.State(kToolExplorer), true);
    }
    if (m_docks.IsOpen(kToolTranslation))
    {
        TranslationWindow::SaveDock(m_docks.State(kToolTranslation));
    }
    if (s_settings.hiddenDocks != m_docks.HiddenSides())
    {
        RememberViewSettings();
    }
}

void MainWindow::ShowExplorerSelection(const ExplorerSelection& selection)
{
    // What is chosen in the explorer replaces a page of its own (Claude usage).
    if (!selection.items.empty() && !m_pinnedPage.empty())
    {
        m_pinnedPage.clear();
        UpdateTitle();
    }
    if (m_content == nullptr || selection.items.empty())
    {
        return;
    }

    // Text edited while paused is not dropped by a click in the tree.
    if (m_codeShown && m_code->Edited() &&
        MessageBoxW(m_hwnd, L"The text was edited. Drop the edits and show what was chosen in the explorer?",
                    L"Explorer", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK)
    {
        return;
    }

    // As Copy does: the window keeps showing it, whatever is copied next.
    SetMonitoring(false);

    // The clipboard's text and data are no longer shown.
    m_clipboardText.clear();
    m_clipboardTextFormat.clear();
    m_textData.reset();
    m_textInspectionStop.request_stop();
    ++m_textInspectionGeneration;
    m_textBlocks = 0;
    m_fileBlocksStart = 0;

    ClipboardFiles files;
    files.source = L"explorer";
    files.selected = true;
    std::vector<std::wstring> entries;
    const bool archived = std::any_of(selection.items.begin(), selection.items.end(),
                                      [](const ExplorerItem& item) { return !item.entry.empty(); });
    for (const ExplorerItem& item : selection.items)
    {
        files.paths.push_back(item.file);
        files.titles.push_back(item.Title());
        if (archived)
        {
            entries.push_back(item.entry);
        }
    }
    m_files = files;  // the extracted paths once the inspection is in
    m_pendingReveal = selection.reveal ? std::make_shared<ExplorerReveal>(*selection.reveal) : nullptr;

    LOG_DETAILED_MESSAGE(Info, L"Explorer selection shown",
                         std::to_wstring(files.paths.size()) + L" item(s), first: " + files.titles.front());
    std::vector<ContentBlock> blocks;
    blocks.push_back(ContentBlock::MakeText(
        ContentBlock::Style::Note,
        std::wstring(archived ? L"Unpacking and reading " : L"Reading ") + std::to_wstring(files.paths.size()) +
            (files.paths.size() == 1 ? L" file..." : L" files...")));
    m_content->Replace(0, std::move(blocks), true);
    StartFileInspection(std::move(files), std::move(entries));
    UpdateCodePane();
}

void MainWindow::CopyExplorerSelection(const ExplorerSelection& selection)
{
    // Entries of archives are unpacked first, as Explorer does when one is copied out of a ZIP folder.
    std::vector<std::filesystem::path> paths;
    for (const ExplorerItem& item : selection.items)
    {
        if (item.entry.empty())
        {
            paths.push_back(item.file);
            continue;
        }
        std::wstring problem;
        std::filesystem::path extracted = Zip::ExtractToTemp(item.file, item.entry, kMaxExtractSize, {}, problem);
        if (extracted.empty())
        {
            LOG_DETAILED_MESSAGE(Warning, L"Archive entry could not be unpacked", item.Title() + L": " + problem);
            MessageBoxW(m_hwnd, (item.Title() + L"\n\n" + problem).c_str(), L"Copy", MB_OK | MB_ICONWARNING);
            return;
        }
        paths.push_back(std::move(extracted));
    }
    if (paths.empty())
    {
        return;
    }
    if (!SetClipboardFiles(m_hwnd, paths))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Explorer selection could not be copied to the clipboard",
                             DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }
    LOG_DETAILED_MESSAGE(Info, L"Explorer selection copied to the clipboard",
                         std::to_wstring(paths.size()) + L" item(s), first: " + paths.front().wstring());
}

void MainWindow::UpdateExplorerRoots(const ClipboardFiles& files)
{
    // Not what this window or its explorer put there: those are no new roots.
    ExplorerWindow* explorer = ExplorerWindow::From(m_explorerWindow);
    if (explorer != nullptr && !files.Empty() && !IsOwnWindow(GetClipboardOwner()))
    {
        explorer->ShowClipboardFiles(files.paths);
    }
}

void MainWindow::UpdateFilterSource()
{
    UpdateTranslationSource();
    FilterWindow* filter = FilterWindow::From(m_filterWindow);
    if (filter == nullptr || m_content == nullptr)
    {
        return;
    }

    // What the text pane shows (the clipboard text or one text file, also
    // re-indented), otherwise the clipboard text, e.g. Base64 shown as a picture.
    wchar_t title[128]{};
    GetWindowTextW(m_hwnd, title, static_cast<int>(std::size(title)));
    if (m_content->HasHostedBlock())
    {
        filter->SetSource(m_content->HostedText(), m_content->HostedLanguage(), title);
    }
    else
    {
        filter->SetSource(m_clipboardText, DetectLanguage(m_clipboardText), title);
    }
}

void MainWindow::XPathOfElementToFilter()
{
    const std::optional<CodeWindow::ElementPath> path =
        m_codeShown ? m_code->XPathAtSelection() : std::nullopt;
    if (!path)
    {
        MessageBeep(MB_OK);
        return;
    }
    OpenFilter();
    if (FilterWindow* filter = FilterWindow::From(m_filterWindow))
    {
        filter->SetExpression(path->expression, path->json ? XPathInput::Json : XPathInput::Xml);
    }
}

bool MainWindow::ZoomTargetsImages() const
{
    return m_content != nullptr && !m_previewShown && m_content->HasImages() &&
           (!m_codeShown || GetFocus() == m_contentWindow);
}

void MainWindow::UpdateTitle()
{
    std::wstring title = L"ClipWatch";
    if (m_number > 1)
    {
        title += L" " + std::to_wstring(m_number);
    }
    if (!m_pinnedPage.empty())
    {
        title += L" \u2013 Claude usage";
    }
    else if (!m_monitoring)
    {
        title += L" \u2013 paused";  // en dash; escaped, the file is not UTF-8 for MSVC
    }
    else if (!m_historyPosition.empty())
    {
        title += L" \u2013 " + m_historyPosition;
    }
    SetWindowTextW(m_hwnd, title.c_str());
    UpdateFilterSource();  // its title names this window
}

void MainWindow::SyncCommandState()
{
    // The page's selection is known only on asking: Copy stays enabled.
    const bool canCopy = m_hasSelection || (m_codeShown && m_codeHasSelection) || m_previewShown;
    const bool canRotate = m_content != nullptr && m_content->HasImages();
    const bool canGoBack = m_previewShown && m_preview->CanGoBack();
    const bool canGoForward = m_previewShown && m_preview->CanGoForward();
    // Levels the shown text has; the others are greyed, but keep their state.
    const unsigned foldable = m_codeShown ? m_code->FoldableLevels() : 0u;

    if (m_toolbar != nullptr)
    {
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_MONITOR, MAKELPARAM(m_monitoring ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_COPY, MAKELPARAM(canCopy ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_FIND, MAKELPARAM(m_codeShown ? TRUE : FALSE, 0));
        // Pressed while the search bar is open; a click on it closes the bar again.
        const bool findOpen = m_codeShown && m_code != nullptr && m_code->FindVisible();
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_FIND, MAKELPARAM(findOpen ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_ROTATE_RIGHT, MAKELPARAM(canRotate ? TRUE : FALSE, 0));
        // Navigation only while a web page is shown; hidden, not greyed, otherwise.
        for (const int command : { IDM_WEB_BACK, IDM_WEB_FORWARD, IDM_WEB_RELOAD, kWebSeparator })
        {
            const bool hidden = SendMessageW(m_toolbar, TB_ISBUTTONHIDDEN, command, 0) != 0;
            if (hidden == m_previewShown)
            {
                SendMessageW(m_toolbar, TB_HIDEBUTTON, command, MAKELPARAM(m_previewShown ? FALSE : TRUE, 0));
                m_fittedWidth = -1;  // the touch toolbar needs another fit
            }
        }
        if (m_touch && m_fittedWidth < 0)
        {
            FitToolbar();
        }
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_WEB_BACK, MAKELPARAM(canGoBack ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_WEB_FORWARD, MAKELPARAM(canGoForward ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_WEB_RELOAD, MAKELPARAM(m_previewShown ? TRUE : FALSE, 0));
        for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
        {
            const unsigned bit = 1u << level;
            SendMessageW(m_toolbar, TB_CHECKBUTTON, kFoldLevelCommands[level],
                         MAKELPARAM((m_foldedLevels & bit) != 0 ? TRUE : FALSE, 0));
            SendMessageW(m_toolbar, TB_ENABLEBUTTON, kFoldLevelCommands[level],
                         MAKELPARAM((foldable & bit) != 0 ? TRUE : FALSE, 0));
        }
        // Touch toolbar: Fold is pressed while levels are folded, and greyed without anything to fold.
        SendMessageW(m_toolbar, TB_ENABLEBUTTON, IDM_TOOLBAR_FOLD_MENU, MAKELPARAM(m_codeShown ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_TOOLBAR_FOLD_MENU,
                     MAKELPARAM((m_foldedLevels & foldable) != 0 ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_FORMAT, MAKELPARAM(m_formatting ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_WORD_WRAP, MAKELPARAM(m_wordWrap ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_XPATH_FILTER, MAKELPARAM(m_filterWindow != nullptr ? TRUE : FALSE, 0));
        SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_EXPLORER, MAKELPARAM(m_explorerWindow != nullptr ? TRUE : FALSE, 0));
        for (const DockSide side : { DockSide::Left, DockSide::Bottom, DockSide::Right })
        {
            const bool shown = m_docks.SideHasTools(side) && m_docks.SideShown(side);
            SendMessageW(m_toolbar, TB_CHECKBUTTON, IDM_DOCK_SHOW_LEFT + static_cast<int>(side),
                         MAKELPARAM(shown ? TRUE : FALSE, 0));
        }
    }

    if (HMENU menu = m_menu)
    {
        CheckMenuItem(menu, IDM_MONITOR, MF_BYCOMMAND | (m_monitoring ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_FORMAT, MF_BYCOMMAND | (m_formatting ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_WEB_PAGES, MF_BYCOMMAND | (m_webPages ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(menu, IDM_WEB_BACK, MF_BYCOMMAND | (canGoBack ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_WEB_FORWARD, MF_BYCOMMAND | (canGoForward ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_WEB_RELOAD, MF_BYCOMMAND | (m_previewShown ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_WEB_PAGES,
                       MF_BYCOMMAND | (m_preview != nullptr && m_preview->Available() ? MF_ENABLED : MF_GRAYED));
        CheckMenuItem(menu, IDM_WORD_WRAP, MF_BYCOMMAND | (m_wordWrap ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_XPATH_FILTER, MF_BYCOMMAND | (m_filterWindow != nullptr ? MF_CHECKED : MF_UNCHECKED));
        {
            const DockState dock = m_docks.IsOpen(kToolFilter) ? m_docks.State(kToolFilter) : FilterWindow::Dock();
            CheckMenuRadioItem(menu, IDM_FILTER_DOCK_LEFT, IDM_FILTER_FLOAT,
                               dock.floating ? IDM_FILTER_FLOAT : IDM_FILTER_DOCK_LEFT + static_cast<UINT>(dock.side),
                               MF_BYCOMMAND);
        }
        CheckMenuItem(menu, IDM_EXPLORER, MF_BYCOMMAND | (m_explorerWindow != nullptr ? MF_CHECKED : MF_UNCHECKED));
        {
            const DockState dock = m_docks.IsOpen(kToolExplorer) ? m_docks.State(kToolExplorer) : ExplorerWindow::Dock();
            CheckMenuRadioItem(menu, IDM_EXPLORER_DOCK_LEFT, IDM_EXPLORER_FLOAT,
                               dock.floating ? IDM_EXPLORER_FLOAT : IDM_EXPLORER_DOCK_LEFT + static_cast<UINT>(dock.side),
                               MF_BYCOMMAND);
        }
        for (const DockSide side : { DockSide::Left, DockSide::Top, DockSide::Right, DockSide::Bottom })
        {
            const bool shown = m_docks.SideHasTools(side) && m_docks.SideShown(side);
            CheckMenuItem(menu, IDM_DOCK_SHOW_LEFT + static_cast<UINT>(side), MF_BYCOMMAND | (shown ? MF_CHECKED : MF_UNCHECKED));
        }
        CheckMenuItem(menu, IDM_MINIMAP, MF_BYCOMMAND | (m_miniMap ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_STATUS_BAR, MF_BYCOMMAND | (m_statusBar ? MF_CHECKED : MF_UNCHECKED));
        const std::pair<UINT, bool> symbols[] = {
            { IDM_SHOW_SPACE_TAB, m_symbols.spaceTab },
            { IDM_SHOW_END_OF_LINE, m_symbols.endOfLine },
            { IDM_SHOW_NON_PRINTING, m_symbols.nonPrinting },
            { IDM_SHOW_CONTROL_CHARS, m_symbols.controlChars },
            { IDM_SHOW_ALL_CHARS, m_symbols.AllCharacters() },
            { IDM_SHOW_INDENT_GUIDE, m_symbols.indentGuide },
            { IDM_SHOW_WRAP_SYMBOL, m_symbols.wrapSymbol },
        };
        for (const auto& [command, on] : symbols)
        {
            CheckMenuItem(menu, command, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
        }
        CheckMenuRadioItem(menu, IDM_TAB_SIZE_1, IDM_TAB_SIZE_8,
                           static_cast<UINT>(IDM_TAB_SIZE_1 + m_tabWidth - CodeWindow::kMinTabWidth), MF_BYCOMMAND);
        EnableMenuItem(menu, IDM_COPY, MF_BYCOMMAND | (canCopy ? MF_ENABLED : MF_GRAYED));
        for (const UINT command : { IDM_FIND, IDM_FIND_NEXT, IDM_FIND_PREVIOUS, IDM_GOTO_LINE, IDM_FOLD_ALL,
                                    IDM_UNFOLD_ALL, IDM_SELECT_STRING, IDM_COPY_STRING, IDM_XPATH_OF_ELEMENT })
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | (m_codeShown ? MF_ENABLED : MF_GRAYED));
        }
        // What CopyAsBase64 takes: decoded text, a single file, an image.
        const bool canCopyBase64 = m_textData != nullptr || m_files.paths.size() == 1 ||
                                   (m_content != nullptr && m_content->FirstImage() != nullptr);
        for (const UINT command : { IDM_COPY_BASE64, IDM_COPY_DATA_URI })
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | (canCopyBase64 ? MF_ENABLED : MF_GRAYED));
        }
        // Encode/decode the selection; in the code pane also the string at the caret.
        for (const UINT command : { IDM_COPY_BASE64_ENCODED, IDM_COPY_BASE64_DECODED, IDM_COPY_JSON_ENCODED,
                                    IDM_COPY_JSON_DECODED, IDM_COPY_URL_ENCODED, IDM_COPY_URL_DECODED,
                                    IDM_COPY_XML_ENCODED, IDM_COPY_XML_DECODED })
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | (canCopy || m_codeShown ? MF_ENABLED : MF_GRAYED));
        }
        const UINT codeView = m_code != nullptr ? MF_ENABLED : MF_GRAYED;
        EnableMenuItem(menu, IDM_MINIMAP, MF_BYCOMMAND | codeView);
        EnableMenuItem(menu, IDM_STATUS_BAR, MF_BYCOMMAND | codeView);
        for (UINT command = IDM_SHOW_SPACE_TAB; command <= IDM_SHOW_WRAP_SYMBOL; ++command)
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | codeView);
        }
        for (UINT command = IDM_TAB_SIZE_1; command <= IDM_TAB_SIZE_8; ++command)
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | codeView);
        }
        for (const UINT command : { IDM_ROTATE_RIGHT, IDM_ROTATE_LEFT })
        {
            EnableMenuItem(menu, command, MF_BYCOMMAND | (canRotate ? MF_ENABLED : MF_GRAYED));
        }

        // Zoom: kept for the next text, so available without one; "Reset" shows the factor.
        // For images: the factor, or that they are fitted to the width.
        std::wstring reset;
        if (ZoomTargetsImages())
        {
            EnableMenuItem(menu, IDM_ZOOM_IN, MF_BYCOMMAND | (m_content->CanZoomImages(1) ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, IDM_ZOOM_OUT, MF_BYCOMMAND | (m_content->CanZoomImages(-1) ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, IDM_ZOOM_RESET, MF_BYCOMMAND | (m_content->CanZoomImages(0) ? MF_ENABLED : MF_GRAYED));
            const int percent = m_content->ImageZoomPercent();
            reset = percent > 0 ? L"&Reset image zoom (" + std::to_wstring(percent) + L" %)\tCtrl+0"
                                : std::wstring(L"&Reset image zoom (fit to width)\tCtrl+0");
        }
        else if (m_previewShown)
        {
            const int percent = m_preview->ZoomPercent();
            EnableMenuItem(menu, IDM_ZOOM_IN, MF_BYCOMMAND | (percent < WebPreview::kMaxZoom ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, IDM_ZOOM_OUT, MF_BYCOMMAND | (percent > WebPreview::kMinZoom ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, IDM_ZOOM_RESET, MF_BYCOMMAND | (percent != 100 ? MF_ENABLED : MF_GRAYED));
            reset = L"&Reset zoom (" + std::to_wstring(percent) + L" %)\tCtrl+0";
        }
        else
        {
            const int zoom = m_code != nullptr ? m_code->Zoom() : 0;
            const bool canZoomIn = m_code != nullptr && zoom < CodeWindow::kMaxZoom;
            const bool canZoomOut = m_code != nullptr && zoom > CodeWindow::kMinZoom;
            EnableMenuItem(menu, IDM_ZOOM_IN, MF_BYCOMMAND | (canZoomIn ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, IDM_ZOOM_OUT, MF_BYCOMMAND | (canZoomOut ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, IDM_ZOOM_RESET, MF_BYCOMMAND | (zoom != 0 ? MF_ENABLED : MF_GRAYED));
            reset = L"&Reset zoom (";
            reset += std::to_wstring(m_code != nullptr ? m_code->ZoomPercent() : 100);
            reset += L" %)\tCtrl+0";
        }
        MENUITEMINFOW resetItem{};
        resetItem.cbSize = sizeof(resetItem);
        resetItem.fMask = MIIM_STRING;
        resetItem.dwTypeData = reset.data();
        SetMenuItemInfoW(menu, IDM_ZOOM_RESET, FALSE, &resetItem);
        CheckMenuItem(menu, IDM_TOOLBAR_LABELS, MF_BYCOMMAND | (m_toolbarLabels || m_images == nullptr ? MF_CHECKED : MF_UNCHECKED));
        UpdateApplicationMenuItems(menu);
        // The labels are a choice of the compact toolbar only.
        EnableMenuItem(menu, IDM_TOOLBAR_LABELS, MF_BYCOMMAND | (m_images != nullptr && !m_touch ? MF_ENABLED : MF_GRAYED));
        const ThemeMode theme = Theme::Mode();
        CheckMenuRadioItem(menu, IDM_THEME_SYSTEM, IDM_THEME_DARK,
                           theme == ThemeMode::Light ? IDM_THEME_LIGHT
                           : theme == ThemeMode::Dark ? IDM_THEME_DARK
                                                      : IDM_THEME_SYSTEM,
                           MF_BYCOMMAND);
        CheckMenuRadioItem(menu, IDM_TOUCH_AUTO, IDM_TOUCH_OFF,
                           s_settings.touchMode == TouchMode::On    ? IDM_TOUCH_ON
                           : s_settings.touchMode == TouchMode::Off ? IDM_TOUCH_OFF
                                                                    : IDM_TOUCH_AUTO,
                           MF_BYCOMMAND);
        for (int level = 0; level < CodeWindow::kFoldLevels; ++level)
        {
            const unsigned bit = 1u << level;
            const UINT command = kFoldLevelCommands[level];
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

void MainWindow::UpdateApplicationMenuItems(HMENU menu)
{
    if (menu == nullptr)
    {
        return;
    }

    CheckMenuItem(menu, IDM_SINGLE_INSTANCE, MF_BYCOMMAND | (s_settings.singleInstance ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, IDM_START_IN_TRAY, MF_BYCOMMAND | (s_settings.startInTray ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, IDM_TRAY_NOTIFICATIONS,
                  MF_BYCOMMAND | (s_settings.trayNotifications ? MF_CHECKED : MF_UNCHECKED));
    EnableMenuItem(menu, IDM_TRAY_NOTIFICATIONS, MF_BYCOMMAND | (TrayIcon::IsAvailable() ? MF_ENABLED : MF_GRAYED));
    // Without an icon, hidden windows could not be brought back.
    EnableMenuItem(menu, IDM_HIDE_TO_TRAY, MF_BYCOMMAND | (TrayIcon::IsAvailable() ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(menu, IDM_CLOSE_TO_TRAY, MF_BYCOMMAND | (s_settings.closeToTray ? MF_CHECKED : MF_UNCHECKED));
    EnableMenuItem(menu, IDM_CLOSE_TO_TRAY, MF_BYCOMMAND | (TrayIcon::IsAvailable() ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(menu, IDM_MINIMIZE_TO_TRAY, MF_BYCOMMAND | (s_settings.minimizeToTray ? MF_CHECKED : MF_UNCHECKED));
    EnableMenuItem(menu, IDM_MINIMIZE_TO_TRAY, MF_BYCOMMAND | (TrayIcon::IsAvailable() ? MF_ENABLED : MF_GRAYED));

    // The hotkey belongs to the tray window; the item names what is in effect.
    EnableMenuItem(menu, IDM_GLOBAL_HOTKEY, MF_BYCOMMAND | (TrayIcon::IsAvailable() ? MF_ENABLED : MF_GRAYED));
    std::wstring hotkeyText = L"Global hot&key (";
    hotkeyText += !s_settings.hotkey.enabled       ? L"off"
                  : GlobalHotkey::IsRegistered() ? GlobalHotkey::Format(s_settings.hotkey)
                                                 : L"not available";
    hotkeyText += L")...";
    MENUITEMINFOW hotkeyItem{};
    hotkeyItem.cbSize = sizeof(hotkeyItem);
    hotkeyItem.fMask = MIIM_STRING;
    hotkeyItem.dwTypeData = hotkeyText.data();
    SetMenuItemInfoW(menu, IDM_GLOBAL_HOTKEY, FALSE, &hotkeyItem);

    // A newer build found by the update check shows in the Help menu.
    CheckMenuItem(menu, IDM_CHECK_UPDATES_AUTO, MF_BYCOMMAND | (Updater::IsAutomatic() ? MF_CHECKED : MF_UNCHECKED));
    std::wstring updateText = Updater::IsUpdateAvailable()
                                  ? L"&Update to " + Updater::Available().version + L" available..."
                                  : std::wstring(L"Check for &updates...");
    MENUITEMINFOW updateItem{};
    updateItem.cbSize = sizeof(updateItem);
    updateItem.fMask = MIIM_STRING;
    updateItem.dwTypeData = updateText.data();
    SetMenuItemInfoW(menu, IDM_CHECK_UPDATES, FALSE, &updateItem);

    // New GUID: the options, and the item shows what they make.
    CheckMenuItem(menu, IDM_GUID_BRACES, MF_BYCOMMAND | (s_settings.guidBraces ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, IDM_GUID_UPPERCASE, MF_BYCOMMAND | (s_settings.guidUppercase ? MF_CHECKED : MF_UNCHECKED));
    std::wstring guidText = L"&Copy new GUID   ";
    guidText += FormatGuid(GUID{ 0x12345678, 0x9ABC, 0xDEF0, { 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0 } },
                           s_settings.guidBraces, s_settings.guidUppercase);
    guidText += L"\tCtrl+G";
    MENUITEMINFOW guidItem{};
    guidItem.cbSize = sizeof(guidItem);
    guidItem.fMask = MIIM_STRING;
    guidItem.dwTypeData = guidText.data();
    SetMenuItemInfoW(menu, IDM_COPY_NEW_GUID, FALSE, &guidItem);

    // PDF preview: a number set by hand in the settings file checks no item.
    const auto pdfCommand = std::ranges::find(kPdfPageCommands, s_settings.pdfPreviewPages,
                                              &std::pair<UINT, unsigned>::second);
    if (pdfCommand != std::end(kPdfPageCommands))
    {
        CheckMenuRadioItem(menu, IDM_PDF_PAGES_OFF, IDM_PDF_PAGES_20, pdfCommand->first, MF_BYCOMMAND);
    }
    else
    {
        for (const auto& [command, pages] : kPdfPageCommands)
        {
            CheckMenuItem(menu, command, MF_BYCOMMAND | MF_UNCHECKED);
        }
    }
}

void MainWindow::SetMonitoring(bool monitoring)
{
    if (m_monitoring != monitoring)
    {
        // Text edited while paused: the user decides whether it goes to the
        // clipboard (and is shown from there), is dropped, or whether the
        // window stays paused. Edits are often just trying something out.
        // If copying fails, the window stays paused and keeps the edits.
        // Text deleted entirely is just dropped: an empty clipboard text
        // cannot be placed.
        std::wstring edited = monitoring && m_codeShown && m_code->Edited() ? m_code->Text() : std::wstring();
        if (!edited.empty())
        {
            const int answer = MessageBoxW(m_hwnd,
                                           L"The text was edited. Copy the edited text to the clipboard?\n\n"
                                           L"Yes: copy it, then follow the clipboard.\n"
                                           L"No: drop the edits, then follow the clipboard.\n"
                                           L"Cancel: stay paused and keep editing.",
                                           L"Monitor clipboard", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (answer == IDCANCEL)
            {
                SyncCommandState();  // the toolbar button checked itself
                return;
            }
            if (answer == IDNO)
            {
                edited.clear();
                LOG_MESSAGE(Info, L"Edited text dropped");
            }
        }
        if (!edited.empty())
        {
            if (!SetClipboardTextContent(m_hwnd, edited))
            {
                LOG_DETAILED_MESSAGE(Warning, L"Edited text could not be copied, monitoring stays paused",
                                     DescribeClipboardBlocker());
                MessageBeep(MB_ICONWARNING);
                SyncCommandState();  // the toolbar button checked itself
                return;
            }
            LOG_DETAILED_MESSAGE(Info, L"Edited text copied",
                                 std::to_wstring(edited.size()) + L" characters");
        }

        m_monitoring = monitoring;
        LOG_DETAILED_MESSAGE(Info, monitoring ? L"Monitoring resumed" : L"Monitoring paused",
                             L"#" + std::to_wstring(m_number));

        // Paused, the text can be edited; following the clipboard, it is read only.
        if (m_code != nullptr)
        {
            m_code->SetEditable(!monitoring);
        }

        if (monitoring)
        {
            // Catch up with whatever happened while paused; a page of its own gives way.
            m_pinnedPage.clear();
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

void MainWindow::SetCheckForUpdates(bool on)
{
    Updater::SetAutomatic(on);
    s_settings.checkForUpdates = on;
    LOG_MESSAGE(Debug, on ? L"Automatic update checks on" : L"Automatic update checks off");
    if (!s_windows.empty())
    {
        s_windows.front()->RememberViewSettings();
    }
    else if (!SaveViewSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"View settings could not be saved", GetSettingsFilePath().wstring());
    }
    for (MainWindow* window : s_windows)
    {
        window->SyncCommandState();
    }
}

void MainWindow::RememberViewSettings()
{
    s_settings.formatting = m_formatting;
    s_settings.webPages = m_webPages;
    s_settings.wordWrap = m_wordWrap;
    s_settings.miniMap = m_miniMap;
    s_settings.miniMapWidth = CodeWindow::MiniMapWidth();
    s_settings.statusBar = m_statusBar;
    s_settings.symbols = m_symbols;
    s_settings.tabWidth = m_tabWidth;
    s_settings.toolbarLabels = m_toolbarLabels;
    s_settings.foldedLevels = m_foldedLevels;
    s_settings.zoom = m_zoom;
    s_settings.theme = Theme::Mode();
    s_settings.hiddenDocks = m_docks.HiddenSides();
    s_settings.checkForUpdates = Updater::IsAutomatic();
    if (!SaveViewSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"View settings could not be saved", GetSettingsFilePath().wstring());
    }
}

void MainWindow::SetTabWidth(int columns)
{
    const int width = std::clamp(columns, CodeWindow::kMinTabWidth, CodeWindow::kMaxTabWidth);
    if (m_code != nullptr && m_code->TabWidth() != width)
    {
        m_code->SetTabWidth(width);
    }
    if (width != m_tabWidth)
    {
        m_tabWidth = width;
        LOG_DETAILED_MESSAGE(Debug, L"Tab size chosen", std::to_wstring(width));
        RememberViewSettings();
    }
    SyncCommandState();
}

void MainWindow::ToggleSymbol(UINT command)
{
    SymbolOptions& symbols = m_symbols;
    switch (command)
    {
    case IDM_SHOW_SPACE_TAB:     symbols.spaceTab = !symbols.spaceTab; break;
    case IDM_SHOW_END_OF_LINE:   symbols.endOfLine = !symbols.endOfLine; break;
    case IDM_SHOW_NON_PRINTING:  symbols.nonPrinting = !symbols.nonPrinting; break;
    case IDM_SHOW_CONTROL_CHARS: symbols.controlChars = !symbols.controlChars; break;
    // As in Notepad++: checked when the four above are; all on, or all off when checked.
    case IDM_SHOW_ALL_CHARS:     symbols.SetAllCharacters(!symbols.AllCharacters()); break;
    case IDM_SHOW_INDENT_GUIDE:  symbols.indentGuide = !symbols.indentGuide; break;
    case IDM_SHOW_WRAP_SYMBOL:   symbols.wrapSymbol = !symbols.wrapSymbol; break;
    default:                     return;
    }
    if (m_code != nullptr)
    {
        m_code->SetSymbols(symbols);
    }
    const auto flag = [](const wchar_t* name, bool on) { return std::wstring(name) + (on ? L"+" : L"-"); };
    LOG_DETAILED_MESSAGE(Debug, L"Show symbol changed",
                         flag(L"space/tab", symbols.spaceTab) + L" " + flag(L"EOL", symbols.endOfLine) + L" " +
                             flag(L"non-printing", symbols.nonPrinting) + L" " +
                             flag(L"control", symbols.controlChars) + L" " +
                             flag(L"indent guide", symbols.indentGuide) + L" " +
                             flag(L"wrap symbol", symbols.wrapSymbol));
    RememberViewSettings();
    SyncCommandState();
}

void MainWindow::CopySelection()
{
    if (m_content == nullptr)
    {
        return;
    }

    // The web page fills the window: from there, as text and as HTML. The
    // page answers asynchronously; the window may be gone by then.
    if (m_previewShown)
    {
        const HWND hwnd = m_hwnd;
        m_preview->CopySelection(
            [hwnd](std::wstring text, std::wstring html)
            {
                const auto found = std::find_if(s_windows.begin(), s_windows.end(),
                                                [hwnd](const MainWindow* w) { return w->m_hwnd == hwnd; });
                if (found != s_windows.end())
                {
                    (*found)->CopyToClipboard(text, ClipboardImage(), html);
                }
            });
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
    CopyToClipboard(text, image);
}

std::wstring MainWindow::SelectedTextOfPanes() const
{
    if (m_content == nullptr)
    {
        return std::wstring();
    }
    if (m_previewShown)
    {
        return std::wstring();  // the page's selection is only known asynchronously
    }
    const bool codeSelected = m_codeShown && m_code->HasSelection();
    const bool contentSelected = m_content->HasSelection();
    const bool fromCode = codeSelected && (m_code->Contains(GetFocus()) || !contentSelected);
    if (fromCode)
    {
        return m_code->SelectedText();
    }
    return contentSelected ? m_content->SelectedText() : std::wstring();
}

void MainWindow::CopySelectionConverted(TextCoding coding, bool encode)
{
    static constexpr const wchar_t* kNames[] = { L"Base64", L"JSON string", L"URL", L"XML" };
    const std::wstring title = std::wstring(L"Copy ") + kNames[static_cast<int>(coding)] +
                               (encode ? L" encoded" : L" decoded");

    // Nothing selected: the content of the string or element the caret is in, e.g. a JSON value.
    if (m_content == nullptr)
    {
        return;
    }
    const bool anySelection = (m_codeShown && m_code->HasSelection()) || m_content->HasSelection();
    if (!anySelection && m_codeShown && m_code->ContentAtSelection() != CodeWindow::ContentKind::None)
    {
        m_code->SelectContent(false);
        m_code->Focus();
    }
    const std::wstring selected = SelectedTextOfPanes();
    if (selected.empty())
    {
        LOG_MESSAGE(Info, title + L": nothing selected");
        MessageBeep(MB_OK);
        return;
    }

    const auto refuse = [&](const std::wstring& message)
    {
        LOG_DETAILED_MESSAGE(Info, title + L": not copied", message);
        MessageBoxW(m_hwnd, message.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
    };

    std::wstring text;
    switch (coding)
    {
    case TextCoding::Base64:
        if (encode)
        {
            const std::string utf8 = ToUtf8(selected);  // no byte order mark
            text = EncodeBase64(std::span(reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.size()));
        }
        else
        {
            const std::optional<std::vector<std::uint8_t>> data = DecodeBase64(selected);
            if (!data)
            {
                refuse(L"The selection is not Base64 encoded.");
                return;
            }
            std::optional<std::wstring> decoded = DecodedText(*data);
            if (!decoded)
            {
                const MediaType* type = DetectMediaType(*data);
                std::wstring message = L"The decoded data is not text: " + std::to_wstring(data->size()) + L" bytes";
                if (type != nullptr)
                {
                    message += std::wstring(L", ") + type->name;
                }
                message += L".\n\nCopy the Base64 text itself to see the data in ClipWatch, "
                           L"or save it with Save clipboard to file.";
                refuse(message);
                return;
            }
            text = std::move(*decoded);
        }
        break;

    case TextCoding::Json:
        if (encode)
        {
            text = EncodeJsonString(selected);
        }
        else
        {
            std::wstring error;
            std::optional<std::wstring> decoded = DecodeJsonString(selected, error);
            if (!decoded)
            {
                refuse(L"The selection is not the content of a JSON string.\n\n" + error);
                return;
            }
            text = std::move(*decoded);
        }
        break;

    case TextCoding::Url:
        text = encode ? EncodeUrl(selected) : DecodeUrl(selected);
        break;

    case TextCoding::Xml:
        text = encode ? EncodeXml(selected) : DecodeXml(selected);
        break;
    }

    if (text.empty())
    {
        MessageBeep(MB_OK);
        return;
    }

    LOG_DETAILED_MESSAGE(Info, title, std::to_wstring(selected.size()) + L" -> " + std::to_wstring(text.size()) +
                                      L" characters" + (text == selected ? L", unchanged" : L""));
    CopyToClipboard(text, ClipboardImage());
}

bool MainWindow::CopyNewGuid(HWND owner)
{
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid)))
    {
        LOG_MESSAGE(Warning, L"CoCreateGuid failed");
        MessageBeep(MB_ICONWARNING);
        return false;
    }
    const std::wstring text = FormatGuid(guid, s_settings.guidBraces, s_settings.guidUppercase);

    // Nothing is shown that the GUID was taken from: the windows follow the
    // clipboard as usual and show it.
    if (!SetClipboardTextContent(owner, text))
    {
        LOG_DETAILED_MESSAGE(Warning, L"New GUID could not be copied", DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return false;
    }
    LOG_DETAILED_MESSAGE(Info, L"New GUID copied", text);
    return true;
}

void MainWindow::CopyText(HWND window, const std::wstring& text)
{
    const auto found = std::find_if(s_windows.begin(), s_windows.end(),
                                    [window](const MainWindow* w) { return w->m_hwnd == window; });
    if (found != s_windows.end())
    {
        (*found)->CopyToClipboard(text, ClipboardImage());
    }
}

void MainWindow::CopyToClipboard(const std::wstring& text, const ClipboardImage& image, const std::wstring& html)
{
    if (text.empty() && image.Empty())
    {
        return;
    }

    // This window keeps showing what the selection was taken from; it must
    // not follow the change it is about to cause.
    SetMonitoring(false);

    if (!SetClipboardContent(m_hwnd, text, &image, html))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Selection could not be copied", DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }

    LOG_DETAILED_MESSAGE(Info, L"Selection copied",
                         image.Empty() ? std::to_wstring(text.size()) + L" characters"
                                       : std::to_wstring(image.Size().cx) + L" x " +
                                         std::to_wstring(image.Size().cy) + L" pixels");

    ShowNewClipboardContent();
}

void MainWindow::CopyAsBase64(bool dataUri)
{
    // From what this window shows, also when paused: the data decoded from
    // the text, a single copied file, or the clipboard image.
    std::vector<std::uint8_t> owned;
    std::span<const std::uint8_t> data;
    std::wstring source;
    if (m_textData)
    {
        data = m_textData->data;  // written anew: one line, no escapes
        source = std::wstring(m_textData->base64 ? L"decoded text, " : L"clipboard text, ") + m_textData->type->name;
    }
    else if (m_files.paths.size() > 1)
    {
        MessageBoxW(m_hwnd, L"Copy as Base64 takes a single file.", L"Copy as Base64", MB_OK | MB_ICONINFORMATION);
        return;
    }
    else if (m_files.paths.size() == 1)
    {
        const std::filesystem::path& path = m_files.paths.front();
        constexpr std::uintmax_t kMaxFileBytes = 64ull * 1024 * 1024;
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(path, error);
        if (error || !std::filesystem::is_regular_file(path, error))
        {
            MessageBoxW(m_hwnd, (L"Only an existing file can be copied as Base64, not a folder:\n" + path.wstring()).c_str(),
                        L"Copy as Base64", MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (size > kMaxFileBytes)
        {
            MessageBoxW(m_hwnd, (L"The file is larger than 64 MB:\n" + path.wstring()).c_str(), L"Copy as Base64",
                        MB_OK | MB_ICONINFORMATION);
            return;
        }
        std::ifstream file(path, std::ios::binary);
        owned.resize(static_cast<std::size_t>(size));
        if (!file.read(reinterpret_cast<char*>(owned.data()), static_cast<std::streamsize>(owned.size())))
        {
            LOG_DETAILED_MESSAGE(Warning, L"Copy as Base64: file could not be read", path.wstring());
            MessageBoxW(m_hwnd, (L"The file could not be read:\n" + path.wstring()).c_str(), L"Copy as Base64",
                        MB_OK | MB_ICONERROR);
            return;
        }
        data = owned;
        source = path.wstring();
    }
    else if (const ClipboardImage* image = m_content != nullptr ? m_content->FirstImage() : nullptr)
    {
        owned = image->EncodePng();
        data = owned;
        source = L"image as PNG, " + std::to_wstring(image->Size().cx) + L" x " + std::to_wstring(image->Size().cy);
    }

    if (data.empty())
    {
        LOG_MESSAGE(Info, L"Copy as Base64: nothing to copy");
        MessageBeep(MB_OK);
        return;
    }

    std::wstring text;
    if (dataUri)
    {
        const MediaType* type = DetectMediaType(data);
        text = std::wstring(L"data:") + (type != nullptr ? type->mime : L"application/octet-stream") + L";base64,";
    }
    text += EncodeBase64(data);

    // As with Copy: this window keeps its content, another one shows the text.
    SetMonitoring(false);
    if (!SetClipboardTextContent(m_hwnd, text))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Base64 could not be copied", DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }
    LOG_DETAILED_MESSAGE(Info, dataUri ? L"Copied as data URI" : L"Copied as Base64",
                         source + L", " + std::to_wstring(data.size()) + L" bytes, " +
                         std::to_wstring(text.size()) + L" characters");
    ShowNewClipboardContent();
}

void MainWindow::ShowNewClipboardContent()
{
    // Another window that follows the clipboard shows the change anyway;
    // only without one a new window is opened. It reads the clipboard while
    // it is created, so it shows the new content right away.
    if (MainWindow* viewer = FindMonitoringWindow(this))
    {
        HWND other = viewer->m_hwnd;
        if (IsIconic(other))
        {
            ShowWindow(other, SW_SHOWNOACTIVATE);
        }
        // In front, but the focus stays here, where the user is working.
        SetWindowPos(other, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(m_hwnd, other, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(other, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    CreateNear(m_hwnd);
}

void MainWindow::StepClipboardHistory(int steps)
{
    // The entry is shown as the clipboard change it causes: a paused window
    // follows the clipboard again first (and may ask about edited text).
    if (!m_monitoring)
    {
        SetMonitoring(true);
        if (!m_monitoring)
        {
            return;  // the user chose to stay paused
        }
    }

    // The window may be closed before the step is done.
    const HWND hwnd = m_hwnd;
    ClipboardHistory::Step(steps, [hwnd](const ClipboardHistory::Result& result)
    {
        const auto found = std::find_if(s_windows.begin(), s_windows.end(),
                                        [hwnd](const MainWindow* w) { return w->m_hwnd == hwnd; });
        if (found != s_windows.end())
        {
            (*found)->OnClipboardHistoryStep(result);
        }
    });
}

void MainWindow::OnClipboardHistoryStep(const ClipboardHistory::Result& result)
{
    using ClipboardHistory::Status;
    switch (result.status)
    {
    case Status::Shown:
    case Status::AtEnd:
        m_historyPosition = L"history " + std::to_wstring(result.position) + L" of " + std::to_wstring(result.count);
        UpdateTitle();
        if (result.status == Status::AtEnd)
        {
            // Nothing older or newer: as at the end of a search.
            MessageBeep(MB_OK);
        }
        LOG_MESSAGE(Debug, L"Clipboard " + m_historyPosition);
        break;

    case Status::Empty:
        LOG_MESSAGE(Info, L"Clipboard history is empty");
        MessageBeep(MB_OK);
        break;

    case Status::Disabled:
        LOG_MESSAGE(Info, L"Clipboard history is turned off in Windows");
        if (MessageBoxW(m_hwnd,
                        L"The clipboard history of Windows is turned off, so there is nothing to go back to.\n\n"
                        L"Turn it on in Settings > System > Clipboard > Clipboard history (or press Win+V). "
                        L"Open the clipboard settings now?",
                        L"Clipboard history", MB_YESNO | MB_ICONINFORMATION) == IDYES)
        {
            ClipboardHistory::OpenSettings(m_hwnd);
        }
        break;

    case Status::AccessDenied:
        LOG_MESSAGE(Warning, L"Clipboard history: access denied");
        MessageBoxW(m_hwnd,
                    L"Windows did not allow access to the clipboard history. "
                    L"It may be restricted by a policy of your organization.",
                    L"Clipboard history", MB_OK | MB_ICONWARNING);
        break;

    case Status::Unsupported:
        LOG_DETAILED_MESSAGE(Info, L"Clipboard history not supported", result.detail);
        MessageBoxW(m_hwnd, L"This version of Windows has no clipboard history; it needs Windows 10 version 1809 or later.",
                    L"Clipboard history", MB_OK | MB_ICONINFORMATION);
        break;

    case Status::Failed:
    default:
        LOG_DETAILED_MESSAGE(Warning, L"Clipboard history step failed", result.detail);
        MessageBeep(MB_ICONWARNING);
        break;
    }
}

void MainWindow::SaveClipboardToFile()
{
    // A copy, so the clipboard is not held open while the dialog is shown.
    if (!OpenClipboard(m_hwnd))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Clipboard could not be opened for saving", DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }
    ClipboardFiles files = GetClipboardFiles();
    const ClipboardFileContent content = files.Empty() ? GetClipboardFileContent() : ClipboardFileContent();
    CloseClipboard();

    // Files copied in Explorer (or saved here before) are saved as copies.
    if (!files.Empty())
    {
        SaveClipboardFilesAs(files);
        return;
    }

    if (content.Empty())
    {
        LOG_MESSAGE(Info, L"Save clipboard: no text or image to save");
        MessageBeep(MB_OK);
        return;
    }

    // One file type per form the content can be saved in; the first one is
    // the default. The text is offered with the extension of its language,
    // as the Language menu sets or detection finds it.
    enum class Kind { Text, Decoded, Rtf, Png, Bitmap };
    struct Choice
    {
        Kind         kind;
        std::wstring name;
        std::wstring spec;
    };
    std::vector<Choice> choices;
    // Base64 encoded PDF or image: the decoded file is what is most likely wanted.
    // SVG markup: the text itself, as an .svg file.
    const TextData decoded = FindDataInText(content.text);
    if (!decoded.Empty())
    {
        const std::wstring extension = decoded.type->extension;
        choices.push_back({ Kind::Decoded,
                            std::wstring(decoded.type->name) + (decoded.base64 ? L", decoded (*." : L" (*.") +
                                extension + L")",
                            L"*." + extension });
    }
    if (!content.text.empty())
    {
        const std::optional<Language> chosen = m_content != nullptr ? m_content->LanguageOverride() : std::nullopt;
        const Language language = chosen ? *chosen : DetectLanguage(content.text);
        const std::wstring extension = TextExtension(language, content.text);
        if (extension != L"txt")
        {
            choices.push_back({ Kind::Text, std::wstring(LanguageName(language)) + L" (*." + extension + L")",
                                L"*." + extension });
        }
        choices.push_back({ Kind::Text, L"Text (*.txt)", L"*.txt" });
    }
    // Rich text: first if this window shows its pages.
    if (!content.rtf.empty())
    {
        const bool shown = m_textData && !m_textData->base64 && m_textData->type->kind == MediaKind::Rtf;
        const Choice rtf{ Kind::Rtf, L"Rich Text Format (*.rtf)", L"*.rtf" };
        choices.insert(shown ? choices.begin() : choices.end(), rtf);
    }
    if (!content.png.empty())
    {
        choices.push_back({ Kind::Png, L"PNG image (*.png)", L"*.png" });
    }
    if (!content.bitmap.empty())
    {
        choices.push_back({ Kind::Bitmap, L"Bitmap (*.bmp)", L"*.bmp" });
    }

    using Microsoft::WRL::ComPtr;
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    {
        LOG_MESSAGE(Error, L"Save clipboard: file dialog could not be created");
        MessageBeep(MB_ICONERROR);
        return;
    }

    std::vector<COMDLG_FILTERSPEC> specs;
    for (const Choice& choice : choices)
    {
        specs.push_back({ choice.name.c_str(), choice.spec.c_str() });
    }
    dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
    dialog->SetFileTypeIndex(1);
    // Follows the chosen file type, as long as the user types no extension.
    dialog->SetDefaultExtension(choices.front().spec.c_str() + 2);
    dialog->SetFileName(DefaultClipboardFileName().c_str());
    dialog->SetTitle(L"Save clipboard to file");
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);

    if (FAILED(dialog->Show(m_hwnd)))
    {
        return;  // cancelled
    }

    UINT typeIndex = 1;
    dialog->GetFileTypeIndex(&typeIndex);
    const Kind kind = choices[std::clamp<std::size_t>(typeIndex, 1, choices.size()) - 1].kind;

    ComPtr<IShellItem> item;
    PWSTR rawPath = nullptr;
    if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)))
    {
        LOG_MESSAGE(Error, L"Save clipboard: no file system path chosen");
        MessageBeep(MB_ICONERROR);
        return;
    }
    const std::filesystem::path path(rawPath);
    CoTaskMemFree(rawPath);

    bool written = false;
    switch (kind)
    {
    case Kind::Text:
    {
        const std::string utf8 = ToUtf8(content.text);  // CodeStyles.h; no byte order mark
        written = WriteWholeFile(path, utf8.data(), utf8.size());
        break;
    }
    case Kind::Decoded:
        written = WriteWholeFile(path, decoded.data.data(), decoded.data.size());
        break;
    case Kind::Rtf:
        written = WriteWholeFile(path, content.rtf.data(), content.rtf.size());
        break;
    case Kind::Png:
        written = WriteWholeFile(path, content.png.data(), content.png.size());
        break;
    case Kind::Bitmap:
        written = WriteWholeFile(path, content.bitmap.data(), content.bitmap.size());
        break;
    }
    if (!written)
    {
        LOG_DETAILED_MESSAGE(Error, L"Clipboard could not be saved",
                             path.wstring() + L", error " + std::to_wstring(GetLastError()));
        MessageBoxW(m_hwnd, (L"The file could not be written:\n" + path.wstring()).c_str(),
                    L"Save clipboard to file", MB_OK | MB_ICONERROR);
        return;
    }
    LOG_DETAILED_MESSAGE(Info, L"Clipboard saved", path.wstring());
    PutSavedFilesOnClipboard({ path });
}

void MainWindow::PutSavedFilesOnClipboard(const std::vector<std::filesystem::path>& paths)
{
    // The files go on the clipboard, as if copied in Explorer. As with Copy,
    // this window keeps showing what was saved, and another window, a new
    // one if none follows the clipboard, shows the files.
    SetMonitoring(false);
    if (!SetClipboardFiles(m_hwnd, paths))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Saved files could not be copied to the clipboard",
                             DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }
    LOG_DETAILED_MESSAGE(Info, L"Saved files copied to the clipboard",
                         std::to_wstring(paths.size()) + L" item(s), first: " + paths.front().wstring());
    ShowNewClipboardContent();
}

void MainWindow::SaveClipboardFilesAs(const ClipboardFiles& files)
{
    using Microsoft::WRL::ComPtr;

    // One file: a Save As dialog, starting in its folder with its name.
    // A folder or several items: a folder is picked and all are copied there.
    std::error_code error;
    const bool single = files.paths.size() == 1 && !std::filesystem::is_directory(files.paths.front(), error);

    std::filesystem::path destination;  // Target file (single) or folder.
    if (single)
    {
        const std::filesystem::path& source = files.paths.front();
        const std::wstring extension = source.extension().wstring();  // with dot, may be empty

        ComPtr<IFileSaveDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            LOG_MESSAGE(Error, L"Save as: file dialog could not be created");
            MessageBeep(MB_ICONERROR);
            return;
        }

        const std::wstring typeName = extension.empty() ? std::wstring() : extension.substr(1) + L" file (*" + extension + L")";
        const std::wstring typeSpec = L"*" + extension;
        std::vector<COMDLG_FILTERSPEC> specs;
        if (!extension.empty())
        {
            specs.push_back({ typeName.c_str(), typeSpec.c_str() });
            dialog->SetDefaultExtension(extension.c_str() + 1);
        }
        specs.push_back({ L"All files (*.*)", L"*.*" });
        dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
        dialog->SetFileTypeIndex(1);
        dialog->SetFileName(source.filename().c_str());
        dialog->SetTitle(L"Save copied file as");
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(source.parent_path().c_str(), nullptr, IID_PPV_ARGS(&folder))))
        {
            dialog->SetFolder(folder.Get());
        }
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);

        ComPtr<IShellItem> item;
        PWSTR rawPath = nullptr;
        if (FAILED(dialog->Show(m_hwnd)) || FAILED(dialog->GetResult(&item)) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)))
        {
            return;  // cancelled
        }
        destination = rawPath;
        CoTaskMemFree(rawPath);

        if (std::filesystem::equivalent(source, destination, error))
        {
            LOG_DETAILED_MESSAGE(Info, L"Save as: target is the source itself", destination.wstring());
            MessageBeep(MB_OK);
            return;
        }
    }
    else
    {
        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            LOG_MESSAGE(Error, L"Save as: folder dialog could not be created");
            MessageBeep(MB_ICONERROR);
            return;
        }
        dialog->SetTitle((L"Copy " + std::to_wstring(files.paths.size()) +
                          (files.paths.size() == 1 ? L" item" : L" items") + L" to folder").c_str());
        dialog->SetOkButtonLabel(L"Copy here");
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);

        ComPtr<IShellItem> item;
        PWSTR rawPath = nullptr;
        if (FAILED(dialog->Show(m_hwnd)) || FAILED(dialog->GetResult(&item)) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)))
        {
            return;  // cancelled
        }
        destination = rawPath;
        CoTaskMemFree(rawPath);
    }

    // The shell copies, as Explorer does: progress for large files, and for
    // a folder target its questions about name conflicts.
    const std::filesystem::path targetFolder = single ? destination.parent_path() : destination;
    const std::vector<std::filesystem::path> created =
        ShellCopy(m_hwnd, files.paths, targetFolder, single ? destination.filename().wstring() : std::wstring());
    if (created.empty())
    {
        LOG_DETAILED_MESSAGE(Warning, L"Save as: nothing copied", destination.wstring());
        return;
    }
    LOG_DETAILED_MESSAGE(Info, L"Copied files saved",
                         std::to_wstring(created.size()) + L" item(s) to " + targetFolder.wstring());
    PutSavedFilesOnClipboard(created);
}

void MainWindow::OpenClipboardFilesFolder()
{
    // The clipboard itself, not what this window shows: after Save, this
    // window still shows the source while the clipboard holds the file.
    if (!OpenClipboard(m_hwnd))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Open folder: clipboard could not be opened", DescribeClipboardBlocker());
        MessageBeep(MB_ICONWARNING);
        return;
    }
    ClipboardFiles files = GetClipboardFiles();
    CloseClipboard();

    if (files.Empty())
    {
        LOG_MESSAGE(Info, L"Open folder: no files on the clipboard");
        MessageBeep(MB_OK);
        return;
    }

    LOG_DETAILED_MESSAGE(Info, L"Open folder of clipboard files",
                         std::to_wstring(files.paths.size()) + L" item(s), first: " +
                         files.paths.front().wstring());
    if (RevealInExplorer(files.paths) == 0)
    {
        MessageBeep(MB_ICONWARNING);
    }
}

void MainWindow::SelectAll()
{
    // In the pane with the focus; the text, if it is all there is.
    if (m_previewShown)
    {
        m_preview->SelectAll();
        m_preview->Focus();
    }
    else if (m_codeShown && (m_code->Contains(GetFocus()) || !m_content->HasVisibleBlocks()))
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

    const std::wstring formats = ListClipboardFormats();
    LOG_DETAILED_MESSAGE(Debug, L"Clipboard formats", formats);

    m_clipboardText = GetClipboardTextContent();
    m_clipboardTextFormat.clear();

    // No plain text, but an application's own format holding text, e.g. JSON.
    // Not the file lists of Visual Studio or VS Code: their projrefs or URIs
    // as a second text block would keep the file's text out of the code view
    // (and its find bar), which takes only a single text block.
    if (m_clipboardText.empty() && !ClipboardHasFiles())
    {
        if (ClipboardCustomText custom = GetClipboardCustomText(); !custom.text.empty())
        {
            LOG_DETAILED_MESSAGE(Info, L"Clipboard text from a custom format",
                                 custom.format + L", " + std::to_wstring(custom.text.size()) + L" characters");
            m_clipboardText = std::move(custom.text);
            m_clipboardTextFormat = std::move(custom.format);
        }
    }

    // Base64 from JSON, XML, a data URI ...: found whether formatting is on
    // or not, so switching it needs no clipboard.
    m_textData.reset();
    if (TextData found = FindDataInText(m_clipboardText); !found.Empty())
    {
        LOG_DETAILED_MESSAGE(Info, found.base64 ? L"Clipboard text is Base64 encoded data" : L"Clipboard text is SVG",
                             std::wstring(found.type->name) + L", " + std::to_wstring(found.data.size()) + L" bytes");
        m_textData = std::make_shared<const TextData>(std::move(found));
    }

    // Rich text (Word, WordPad, Outlook): its pages. Not for code, which
    // Visual Studio and other editors put on the clipboard as RTF too, nor
    // for CSV, as Excel copies cells, nor for Markdown, which Visual Studio
    // copies as highlighted source: the code view, the table and the Markdown
    // view show these better.
    if (!m_textData)
    {
        if (std::vector<std::uint8_t> rtf = GetClipboardRtf(); !rtf.empty())
        {
            const Language language = DetectLanguage(m_clipboardText);
            if (language == Language::None)
            {
                if (TextData found = RtfFromClipboard(std::move(rtf), m_clipboardText); !found.Empty())
                {
                    LOG_DETAILED_MESSAGE(Info, L"Clipboard rich text shown as pages",
                                         std::to_wstring(found.data.size()) + L" bytes of RTF");
                    m_textData = std::make_shared<const TextData>(std::move(found));
                }
            }
            else
            {
                LOG_DETAILED_MESSAGE(Debug, L"Clipboard rich text shown as code", LanguageName(language));
            }
        }
    }

    std::vector<ContentBlock> blocks = BuildTextSection();
    m_textBlocks = blocks.size();

    std::wstring imageSource;
    m_imageSequence = 0;
    if (ClipboardImage image = ClipboardImage::FromClipboard(Theme::Colors().window, &imageSource);
        !image.Empty())
    {
        m_imageSequence = std::max<DWORD>(GetClipboardSequenceNumber(), 1);
        LOG_DETAILED_MESSAGE(Info, L"Clipboard image",
                             std::to_wstring(image.Size().cx) + L" x " +
                             std::to_wstring(image.Size().cy) + L" pixels from " + imageSource);
        blocks.push_back(ContentBlock::MakeImage(std::move(image)));
    }

    ClipboardFiles files = GetClipboardFiles();

    CloseClipboard();
    UpdateExplorerRoots(files);
    m_pendingReveal.reset();

    // Entries without a local file: at least say what they are. Before the
    // file section, which the inspection results replace.
    if (!files.unresolved.empty())
    {
        std::wstring note = std::wstring(L"Items without a local file (") + files.source + L"):";
        for (const std::wstring& projref : files.unresolved)
        {
            note += L"\n" + projref;
        }
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, std::move(note)));
    }
    // Something is there, but nothing ClipWatch understands: name the formats,
    // so an empty window does not look like an empty clipboard.
    if (blocks.empty() && files.Empty() && formats != L"(empty)")
    {
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note,
                                                L"No text, image or files ClipWatch can show.\n"
                                                L"Formats on the clipboard: " + formats));
    }
    m_fileBlocksStart = blocks.size();

    m_files = files;
    if (files.Empty())
    {
        // Results of an inspection still running would belong to old content.
        m_inspectionStop.request_stop();
        ++m_inspectionGeneration;
    }
    else
    {
        LOG_DETAILED_MESSAGE(Info, L"Clipboard files",
                             std::to_wstring(files.paths.size()) + L" item(s) from " + files.source +
                             L", first: " + files.paths.front().wstring());
        blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note,
            L"Reading " + std::to_wstring(files.paths.size()) +
            (files.paths.size() == 1 ? L" file..." : L" files...")));
        StartFileInspection(std::move(files));
    }

    m_content->Replace(0, std::move(blocks), resetScroll);
    StartTextInspection();
    UpdateCodePane();
    return true;
}

std::vector<ContentBlock> MainWindow::BuildTextSection() const
{
    std::vector<ContentBlock> blocks;
    if (m_textData && m_formatting)
    {
        blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note,
            std::wstring(m_textData->base64 ? L"Decoding the Base64 encoded " : L"Rendering the ") +
                m_textData->type->name + L"..."));
    }
    else if (!m_clipboardText.empty())
    {
        const Language language = DetectLanguage(m_clipboardText);
        if (language != Language::None)
        {
            LOG_DETAILED_MESSAGE(Debug, L"Clipboard text language", LanguageName(language));
        }
        if (!m_clipboardTextFormat.empty())
        {
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note,
                                                    L"Text from the clipboard format " + m_clipboardTextFormat));
        }
        blocks.push_back(ContentBlock::MakeCode(ContentBlock::Style::Text, m_clipboardText, language));
    }
    return blocks;
}

void MainWindow::RebuildTextSection()
{
    if (m_content == nullptr)
    {
        return;
    }
    std::vector<ContentBlock> blocks = BuildTextSection();
    const std::size_t count = blocks.size();
    m_content->Splice(0, m_textBlocks, std::move(blocks), true);
    m_fileBlocksStart = m_fileBlocksStart - m_textBlocks + count;
    m_textBlocks = count;
    StartTextInspection();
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

    QueueAutoTranslation();
}

void MainWindow::StartFileInspection(ClipboardFiles files, std::vector<std::wstring> entries)
{
    m_inspectionStop.request_stop();
    m_inspectionStop = std::stop_source();

    const unsigned generation = ++m_inspectionGeneration;
    const COLORREF background = Theme::Colors().window;
    const unsigned pdfPreviewPages = s_settings.pdfPreviewPages;
    HWND hwnd = m_hwnd;

    // Detached: a file on a hanging network share must not block the window,
    // neither now nor on exit. Should the window be gone by then, posting
    // fails and the thread frees the result itself.
    std::thread([hwnd, generation, background, pdfPreviewPages, files = std::move(files), entries = std::move(entries),
                 stop = m_inspectionStop.get_token()]() mutable
    {
        Log::NameCurrentThread(L"FileInspector");

        // Apartment threaded: some shell property handlers require it.
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        {
            auto result = std::make_unique<InspectionResult>();
            result->generation = generation;

            // Entries of archives chosen in the explorer: into a temporary
            // folder, then described like any file. One that fails is
            // reported and left out.
            std::vector<ContentBlock> problems;
            if (!entries.empty())
            {
                LOG_DURATION_DETAILED(Debug, L"ExtractToTemp", std::to_wstring(entries.size()) + L" item(s)");
                ClipboardFiles extracted = files;
                extracted.paths.clear();
                extracted.titles.clear();
                for (std::size_t i = 0; i < files.paths.size() && !stop.stop_requested(); ++i)
                {
                    const std::wstring title = i < files.titles.size() ? files.titles[i] : files.paths[i].wstring();
                    std::filesystem::path path = files.paths[i];
                    if (i < entries.size() && !entries[i].empty())
                    {
                        std::wstring problem;
                        path = Zip::ExtractToTemp(files.paths[i], entries[i], kMaxExtractSize, stop, problem);
                        if (path.empty())
                        {
                            problems.push_back(ContentBlock::MakeText(ContentBlock::Style::Heading, title));
                            problems.push_back(ContentBlock::MakeText(ContentBlock::Style::Note,
                                                                      L"Could not be unpacked: " + problem));
                            continue;
                        }
                    }
                    extracted.paths.push_back(std::move(path));
                    extracted.titles.push_back(title);
                }
                files = std::move(extracted);
                result->extracted = true;
            }
            if (!files.paths.empty())
            {
                LOG_DURATION_DETAILED(Debug, L"InspectFiles",
                                      std::to_wstring(files.paths.size()) + L" item(s)");
                result->blocks = InspectFiles(files, background, pdfPreviewPages, stop);
            }
            result->blocks.insert(result->blocks.end(), std::make_move_iterator(problems.begin()),
                                  std::make_move_iterator(problems.end()));
            result->files = std::move(files);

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

void MainWindow::StartTextInspection()
{
    m_textInspectionStop.request_stop();
    m_textInspectionStop = std::stop_source();
    const unsigned generation = ++m_textInspectionGeneration;
    if (!m_textData || !m_formatting)
    {
        return;  // the text section shows the text
    }

    const COLORREF background = Theme::Colors().window;
    const unsigned pdfPreviewPages = s_settings.pdfPreviewPages;
    HWND hwnd = m_hwnd;

    // As the file inspection; the data is shared, the window keeps it for
    // switching formatting and for Copy as Base64.
    std::thread([hwnd, generation, background, pdfPreviewPages, data = m_textData,
                 stop = m_textInspectionStop.get_token()]
    {
        Log::NameCurrentThread(L"TextDataInspector");
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        {
            auto result = std::make_unique<InspectionResult>();
            result->generation = generation;
            result->textSection = true;
            {
                LOG_DURATION_DETAILED(Debug, L"InspectTextData", std::wstring(data->type->name) + L", " +
                                                                 std::to_wstring(data->data.size()) + L" bytes");
                result->blocks = InspectTextData(*data, background, pdfPreviewPages, stop);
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
        // Base64 data: its preview, or the text. Also in a paused window, from what it read.
        if (m_textData)
        {
            RebuildTextSection();
        }
        LOG_MESSAGE(Debug, m_formatting ? L"Formatting on" : L"Formatting off");
        RememberViewSettings();
        UpdateCodePane();
        break;
    case IDM_WEB_PAGES:
        // Off by default: showing the page contacts the site.
        m_webPages = !m_webPages;
        LOG_MESSAGE(Debug, m_webPages ? L"Web page preview on" : L"Web page preview off");
        RememberViewSettings();
        UpdateCodePane();
        break;
    case IDM_HISTORY_BACK:
        StepClipboardHistory(1);
        break;
    case IDM_HISTORY_FORWARD:
        StepClipboardHistory(-1);
        break;
    case IDM_WEB_BACK:
        if (m_previewShown)
        {
            m_preview->GoBack();
        }
        break;
    case IDM_WEB_FORWARD:
        if (m_previewShown)
        {
            m_preview->GoForward();
        }
        break;
    case IDM_WEB_RELOAD:
        if (m_previewShown)
        {
            m_preview->Reload();
        }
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
        // The translation wraps as its original does, so both stay readable side by side.
        if (TranslationWindow* translation = TranslationWindow::From(m_translationWindow))
        {
            translation->SetWordWrap(m_wordWrap);
            if (CodePaneShown())
            {
                translation->FollowSource(m_code->TopLine());
            }
        }
        LOG_MESSAGE(Debug, m_wordWrap ? L"Word wrap on" : L"Word wrap off");
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_COPY:
        CopySelection();
        break;
    case IDM_SELECT_STRING:
    case IDM_COPY_STRING:
        // Copying takes the content; selecting again adds the quotes or tags.
        if (m_codeShown && m_code->SelectContent(id == IDM_SELECT_STRING))
        {
            m_code->Focus();  // CopySelection copies from the pane with the focus
            if (id == IDM_COPY_STRING)
            {
                CopySelection();
            }
        }
        else if (id == IDM_COPY_STRING && m_codeShown &&
                 m_code->ContentAtSelection() != CodeWindow::ContentKind::None)
        {
            m_code->Focus();  // the content was selected already
            CopySelection();
        }
        else
        {
            MessageBeep(MB_OK);
        }
        break;
    case IDM_COPY_BASE64:
    case IDM_COPY_DATA_URI:
        CopyAsBase64(id == IDM_COPY_DATA_URI);
        break;
    case IDM_COPY_BASE64_ENCODED:
    case IDM_COPY_BASE64_DECODED:
        CopySelectionConverted(TextCoding::Base64, id == IDM_COPY_BASE64_ENCODED);
        break;
    case IDM_COPY_JSON_ENCODED:
    case IDM_COPY_JSON_DECODED:
        CopySelectionConverted(TextCoding::Json, id == IDM_COPY_JSON_ENCODED);
        break;
    case IDM_COPY_URL_ENCODED:
    case IDM_COPY_URL_DECODED:
        CopySelectionConverted(TextCoding::Url, id == IDM_COPY_URL_ENCODED);
        break;
    case IDM_COPY_XML_ENCODED:
    case IDM_COPY_XML_DECODED:
        CopySelectionConverted(TextCoding::Xml, id == IDM_COPY_XML_ENCODED);
        break;
    case IDM_COPY_NEW_GUID:
        CopyNewGuid(m_hwnd);
        break;
    case IDM_GUID_BRACES:
    case IDM_GUID_UPPERCASE:
        // Application wide, like the tray options.
        if (id == IDM_GUID_BRACES)
        {
            s_settings.guidBraces = !s_settings.guidBraces;
        }
        else
        {
            s_settings.guidUppercase = !s_settings.guidUppercase;
        }
        LOG_MESSAGE(Debug, std::wstring(L"GUID format: ") + (s_settings.guidBraces ? L"braces, " : L"no braces, ") +
                               (s_settings.guidUppercase ? L"uppercase" : L"lowercase"));
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_SAVE_CLIPBOARD:
        SaveClipboardToFile();
        break;
    case IDM_OPEN_FOLDER:
        OpenClipboardFilesFolder();
        break;
    case IDM_SELECT_ALL:
        SelectAll();
        break;
    case IDM_XPATH_FILTER:
        ToggleFilter();
        break;
    case IDM_XPATH_FILTER_CLOSE:
        CloseFilter();
        break;
    case IDM_FILTER_DOCK_LEFT:
    case IDM_FILTER_DOCK_TOP:
    case IDM_FILTER_DOCK_RIGHT:
    case IDM_FILTER_DOCK_BOTTOM:
    case IDM_FILTER_FLOAT:
        static_assert(IDM_FILTER_DOCK_TOP - IDM_FILTER_DOCK_LEFT == static_cast<int>(DockSide::Top) &&
                          IDM_FILTER_DOCK_RIGHT - IDM_FILTER_DOCK_LEFT == static_cast<int>(DockSide::Right) &&
                          IDM_FILTER_DOCK_BOTTOM - IDM_FILTER_DOCK_LEFT == static_cast<int>(DockSide::Bottom) &&
                          IDM_FILTER_FLOAT == IDM_FILTER_DOCK_BOTTOM + 1,
                      "Edit > XPath filter position follows DockSide");
        PlaceTool(kToolFilter, static_cast<DockSide>(id == IDM_FILTER_FLOAT ? 0 : id - IDM_FILTER_DOCK_LEFT),
                  id == IDM_FILTER_FLOAT);
        break;
    case IDM_EXPLORER:
        ToggleExplorer();
        break;
    case IDM_EXPLORER_CLOSE:
        CloseExplorer();
        break;
    case IDM_TRANSLATE:
        TranslateText();
        break;
    case IDM_TRANSLATE_PENDING:
        TryAutoTranslation();
        break;
    case IDM_TRANSLATION_CLOSE:
        CloseTranslation();
        break;
    case IDM_CLAUDE_SETTINGS:
        if (TranslationWindow::ShowSettings(m_hwnd))
        {
            if (TranslationWindow* translation = TranslationWindow::From(m_translationWindow))
            {
                translation->OnSettingsChanged();
            }
        }
        break;
    case IDM_EXPLORER_DOCK_LEFT:
    case IDM_EXPLORER_DOCK_TOP:
    case IDM_EXPLORER_DOCK_RIGHT:
    case IDM_EXPLORER_DOCK_BOTTOM:
    case IDM_EXPLORER_FLOAT:
        static_assert(IDM_EXPLORER_DOCK_TOP - IDM_EXPLORER_DOCK_LEFT == static_cast<int>(DockSide::Top) &&
                          IDM_EXPLORER_DOCK_RIGHT - IDM_EXPLORER_DOCK_LEFT == static_cast<int>(DockSide::Right) &&
                          IDM_EXPLORER_DOCK_BOTTOM - IDM_EXPLORER_DOCK_LEFT == static_cast<int>(DockSide::Bottom) &&
                          IDM_EXPLORER_FLOAT == IDM_EXPLORER_DOCK_BOTTOM + 1,
                      "View > Explorer placement follows DockSide");
        PlaceTool(kToolExplorer,
                  static_cast<DockSide>(id == IDM_EXPLORER_FLOAT ? 0 : id - IDM_EXPLORER_DOCK_LEFT),
                  id == IDM_EXPLORER_FLOAT);
        break;
    case IDM_DOCK_SHOW_LEFT:
    case IDM_DOCK_SHOW_TOP:
    case IDM_DOCK_SHOW_RIGHT:
    case IDM_DOCK_SHOW_BOTTOM:
        static_assert(IDM_DOCK_SHOW_TOP - IDM_DOCK_SHOW_LEFT == static_cast<int>(DockSide::Top) &&
                          IDM_DOCK_SHOW_RIGHT - IDM_DOCK_SHOW_LEFT == static_cast<int>(DockSide::Right) &&
                          IDM_DOCK_SHOW_BOTTOM - IDM_DOCK_SHOW_LEFT == static_cast<int>(DockSide::Bottom),
                      "View > Docks follows DockSide");
        ToggleDockSide(static_cast<DockSide>(id - IDM_DOCK_SHOW_LEFT));
        break;
    case IDM_XPATH_OF_ELEMENT:
        XPathOfElementToFilter();
        break;
    case IDM_FIND:
        if (m_codeShown)
        {
            m_code->ShowFind();
        }
        else if (ExplorerWindow* explorer = FocusIn(kToolExplorer) ? ExplorerWindow::From(m_explorerWindow) : nullptr)
        {
            // Ctrl+F in the explorer's tree with no text shown (a folder, an image): its search.
            explorer->FocusSearch();
        }
        else
        {
            MessageBeep(MB_OK);
        }
        break;
    case IDM_GOTO_LINE:
        if (m_codeShown)
        {
            m_code->ShowGoToLine();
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
    case IDM_FOLD_LEVEL_6:
    case IDM_FOLD_LEVEL_7:
    case IDM_FOLD_LEVEL_8:
    case IDM_FOLD_LEVEL_9:
    {
        const int level = FoldLevelIndex(id);
        SetFoldedLevels(m_foldedLevels ^ (1u << level));
        LOG_DETAILED_MESSAGE(Debug, L"Fold level toggled", std::to_wstring(level + 1));
        break;
    }
    case IDM_THEME_SYSTEM:
    case IDM_THEME_LIGHT:
    case IDM_THEME_DARK:
    {
        const ThemeMode mode = id == IDM_THEME_LIGHT ? ThemeMode::Light
                             : id == IDM_THEME_DARK  ? ThemeMode::Dark
                                                     : ThemeMode::System;
        const bool changed = Theme::SetMode(mode);
        LOG_DETAILED_MESSAGE(Debug, L"Theme chosen",
                             mode == ThemeMode::Light ? L"light" : mode == ThemeMode::Dark ? L"dark" : L"system");
        RememberViewSettings();
        if (changed)
        {
            ApplyThemeToAll();
        }
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    }
    case IDM_PDF_PAGES_OFF:
    case IDM_PDF_PAGES_1:
    case IDM_PDF_PAGES_3:
    case IDM_PDF_PAGES_5:
    case IDM_PDF_PAGES_10:
    case IDM_PDF_PAGES_20:
    {
        // Application wide, like the theme.
        static_assert(static_cast<std::size_t>(IDM_PDF_PAGES_20 - IDM_PDF_PAGES_OFF + 1) ==
                          std::size(kPdfPageCommands),
                      "One command per entry of View > PDF preview");
        const unsigned pages = kPdfPageCommands[id - IDM_PDF_PAGES_OFF].second;
        const bool changed = pages != s_settings.pdfPreviewPages;
        s_settings.pdfPreviewPages = pages;
        LOG_DETAILED_MESSAGE(Debug, L"PDF preview pages chosen", std::to_wstring(pages));
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            // Shown again, for copied files and Base64 PDF text; paused windows keep their content.
            if (changed && window->m_monitoring)
            {
                window->m_clipboardRetries = 0;
                window->RefreshFromClipboard(false);
            }
            window->SyncCommandState();
        }
        break;
    }
    case IDM_SINGLE_INSTANCE:
        // Application wide: all menus show it.
        s_settings.singleInstance = !s_settings.singleInstance;
        LOG_MESSAGE(Debug, s_settings.singleInstance ? L"Single instance on" : L"Single instance off");
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_GLOBAL_HOTKEY:
        if (TrayIcon::IsAvailable())
        {
            Hotkey hotkey = s_settings.hotkey;
            if (GlobalHotkey::ShowDialog(m_hwnd, TrayIcon::Window(), hotkey))
            {
                s_settings.hotkey = hotkey;
                LOG_DETAILED_MESSAGE(Info, L"Global hotkey changed",
                                     hotkey.enabled ? GlobalHotkey::Format(hotkey) : L"off");
                RememberViewSettings();
            }
            for (MainWindow* window : s_windows)
            {
                window->SyncCommandState();
            }
        }
        break;
    case IDM_TRAY_NOTIFICATIONS:
        s_settings.trayNotifications = !s_settings.trayNotifications;
        TrayIcon::SetNotifications(s_settings.trayNotifications);
        LOG_MESSAGE(Debug, s_settings.trayNotifications ? L"Tray balloons on" : L"Tray balloons off");
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_START_IN_TRAY:
        s_settings.startInTray = !s_settings.startInTray;
        LOG_MESSAGE(Debug, s_settings.startInTray ? L"Start in tray on" : L"Start in tray off");
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_MINIMIZE_TO_TRAY:
        s_settings.minimizeToTray = !s_settings.minimizeToTray;
        LOG_MESSAGE(Debug, s_settings.minimizeToTray ? L"Minimize to tray on" : L"Minimize to tray off");
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_CLOSE_TO_TRAY:
        s_settings.closeToTray = !s_settings.closeToTray;
        LOG_MESSAGE(Debug, s_settings.closeToTray ? L"Close to tray on" : L"Close to tray off");
        RememberViewSettings();
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_HIDE_TO_TRAY:
        // Also via the accelerator, which ignores the greyed menu item.
        if (TrayIcon::IsAvailable())
        {
            HideAll();
            LOG_MESSAGE(Debug, L"Windows hidden to the tray");
        }
        break;
    case IDM_TOOLBAR_LABELS:
        m_toolbarLabels = !m_toolbarLabels;
        ApplyToolbarLabels();
        LayoutChildren();
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_TOUCH_AUTO:
    case IDM_TOUCH_ON:
    case IDM_TOUCH_OFF:
        s_settings.touchMode = id == IDM_TOUCH_ON ? TouchMode::On : id == IDM_TOUCH_OFF ? TouchMode::Off : TouchMode::Automatic;
        LOG_DETAILED_MESSAGE(Debug, L"Touch mode chosen",
                             id == IDM_TOUCH_ON ? L"on" : id == IDM_TOUCH_OFF ? L"off" : L"automatic");
        RememberViewSettings();
        UpdateTouchMode(false);
        for (MainWindow* window : s_windows)
        {
            window->SyncCommandState();
        }
        break;
    case IDM_SETTINGS:
        ShowSettings();
        break;
    case IDM_MENU_PANEL:
    case IDM_TOOLBAR_FOLD_MENU:
    case IDM_TOOLBAR_DOCKS_MENU:
    case IDM_TOOLBAR_MORE:
        PostMessageW(m_hwnd, WM_APP_SHOW_FLYOUT, static_cast<WPARAM>(id), 0);
        break;
    case IDM_ZOOM_IN:
    case IDM_ZOOM_OUT:
    case IDM_ZOOM_RESET:
        if (ZoomTargetsImages())
        {
            // Not remembered: new content starts fitted to the width.
            m_content->ZoomImages(id == IDM_ZOOM_RESET ? 0 : id == IDM_ZOOM_IN ? 1 : -1);
            break;
        }
        // Not remembered either; kept for the next page, like in a browser.
        if (m_previewShown)
        {
            m_preview->SetZoom(id == IDM_ZOOM_RESET ? 100 : m_preview->ZoomPercent() + (id == IDM_ZOOM_IN ? 10 : -10));
            break;
        }
        // The CodeWindow reports the change back (WM_CODE_ZOOM_CHANGED), as for Ctrl+wheel.
        if (m_code != nullptr)
        {
            m_code->SetZoom(id == IDM_ZOOM_RESET ? 0 : m_code->Zoom() + (id == IDM_ZOOM_IN ? 1 : -1));
        }
        break;
    case IDM_ROTATE_RIGHT:
    case IDM_ROTATE_LEFT:
        // Not remembered: new content starts upright.
        if (m_content != nullptr && m_content->HasImages())
        {
            m_content->RotateImage(id == IDM_ROTATE_RIGHT ? 1 : -1);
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
    case IDM_STATUS_BAR:
        m_statusBar = !m_statusBar;
        if (m_code != nullptr)
        {
            m_code->SetStatusBar(m_statusBar);
        }
        LOG_MESSAGE(Debug, m_statusBar ? L"Status bar on" : L"Status bar off");
        RememberViewSettings();
        SyncCommandState();
        break;
    case IDM_SHOW_SPACE_TAB:
    case IDM_SHOW_END_OF_LINE:
    case IDM_SHOW_NON_PRINTING:
    case IDM_SHOW_CONTROL_CHARS:
    case IDM_SHOW_ALL_CHARS:
    case IDM_SHOW_INDENT_GUIDE:
    case IDM_SHOW_WRAP_SYMBOL:
        ToggleSymbol(id);
        break;
    case IDM_TAB_SIZE_1:
    case IDM_TAB_SIZE_2:
    case IDM_TAB_SIZE_3:
    case IDM_TAB_SIZE_4:
    case IDM_TAB_SIZE_5:
    case IDM_TAB_SIZE_6:
    case IDM_TAB_SIZE_7:
    case IDM_TAB_SIZE_8:
        static_assert(IDM_TAB_SIZE_8 - IDM_TAB_SIZE_1 == CodeWindow::kMaxTabWidth - CodeWindow::kMinTabWidth,
                      "One command per tab width in View > Tab size");
        SetTabWidth(CodeWindow::kMinTabWidth + static_cast<int>(id - IDM_TAB_SIZE_1));
        break;
    case IDM_CLOSE_WINDOW:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        break;
    case IDM_CHECK_UPDATES:
        Updater::ShowDialog(m_hwnd);
        break;
    case IDM_CHECK_UPDATES_AUTO:
        SetCheckForUpdates(!Updater::IsAutomatic());
        break;
    case IDM_ABOUT:
        // "Updates..." closes the About dialog first; an update and restart closes all windows.
        if (DialogBoxW(hInst, MAKEINTRESOURCEW(IDD_ABOUTBOX), m_hwnd, About) == IDC_ABOUT_UPDATES)
        {
            Updater::ShowDialog(m_hwnd);
        }
        break;
    case IDM_CLAUDE_USAGE:
        ShowClaudeUsage();
        break;
    case IDM_LOG_FOLDER:
        LOG_MESSAGE(Debug, L"Help: open log folder");
        Log::OpenFolder(m_hwnd);
        break;
    case IDM_LOG_OPEN:
        LOG_DETAILED_MESSAGE(Debug, L"Help: open log", Log::FilePath().wstring());
        Log::OpenLog(m_hwnd);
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
    // A touch flyout or the menu panel is open: the title bar stays active, as with a menu.
    if (message == WM_NCACTIVATE && wParam == FALSE && TouchMenu::IsOpenFor(m_hwnd))
    {
        wParam = TRUE;
    }

    // The menu bar in dark mode; Windows itself only draws it light.
    if (LRESULT result = 0; Theme::HandleMenuBar(m_hwnd, message, wParam, lParam, result))
    {
        return result;
    }

    switch (message)
    {
    case WM_CREATE:
        return OnCreate() ? 0 : -1;

    case WM_CLOSE:
        // Every way of closing ends up here; Exit destroys the windows directly.
        if (s_settings.closeToTray && s_windows.size() == 1 && TrayIcon::IsAvailable())
        {
            HideAll();
            LOG_MESSAGE(Debug, L"Last window closed to the tray");
            return 0;
        }
        break;

    case WM_ENDSESSION:
        // Logging off or a restart for an update: end properly, the settings are saved.
        if (wParam != FALSE)
        {
            LOG_MESSAGE(Info, L"Session ends, closing");
            CloseAll();
        }
        return 0;

    case WM_DESTROY:
        OnDestroy();
        return 0;

    case WM_SIZE:
        // Every way of minimizing ends up here, also Win+Down and the taskbar.
        if (wParam == SIZE_MINIMIZED && s_settings.minimizeToTray && TrayIcon::IsAvailable())
        {
            PostMessageW(m_hwnd, WM_APP_MINIMIZED_TO_TRAY, 0, 0);
        }
        LayoutChildren();
        if (wParam != SIZE_MINIMIZED)
        {
            SettingsPage::Place(OpenSettingsPage());
        }
        return 0;

    case WM_SYSCOMMAND:
        // Touch mode has no menu bar: Alt and F10 open the menu panel instead. Alt+Space stays the system menu.
        if (m_touch && (wParam & 0xFFF0) == SC_KEYMENU && lParam != L' ')
        {
            PostMessageW(m_hwnd, WM_APP_SHOW_FLYOUT, IDM_MENU_PANEL, 0);
            return 0;
        }
        break;

    case WM_APP_SHOW_FLYOUT:
        if (wParam == IDM_MENU_PANEL)
        {
            ShowMenuPanel();
        }
        else
        {
            ShowToolbarFlyout(static_cast<int>(wParam));
        }
        return 0;

    case WM_SHOWWINDOW:
        // Hidden (to the tray): the page, a window of its own, would stay on the screen.
        if (wParam == FALSE)
        {
            SettingsPage::Close(OpenSettingsPage());
            m_settingsPage = nullptr;
        }
        break;

    case WM_APP_MINIMIZED_TO_TRAY:
        // Still minimized (not restored meanwhile): hide it. Stays iconic, so
        // ShowAll restores it, maximized again if it was.
        if (IsIconic(m_hwnd) && IsWindowVisible(m_hwnd))
        {
            // The last one on the screen: ShowAll brings it to the front again.
            if (!std::any_of(s_windows.begin(), s_windows.end(), [this](const MainWindow* w)
                             { return w != this && IsWindowVisible(w->m_hwnd); }))
            {
                s_topBeforeHiding = m_hwnd;
            }
            ShowWindow(m_hwnd, SW_HIDE);
            LOG_DETAILED_MESSAGE(Debug, L"Window minimized to the tray", L"#" + std::to_wstring(m_number));
        }
        return 0;

    case WM_ERASEBKGND:
    {
        // Gaps between the children; the class brush is the light system colour.
        RECT client{};
        GetClientRect(m_hwnd, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, Theme::Brush(Theme::Colors().face));
        return 1;
    }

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
        // The toolbar buttons open and close the tools, wherever the focus is.
        if (reinterpret_cast<HWND>(lParam) == m_toolbar && LOWORD(wParam) == IDM_XPATH_FILTER)
        {
            if (m_filterWindow != nullptr)
            {
                CloseFilter();
            }
            else
            {
                OpenFilter();
            }
            SyncCommandState();
            return 0;
        }
        // The Find button opens the search bar, and closes it while open; Ctrl+F and the menu only open it.
        if (reinterpret_cast<HWND>(lParam) == m_toolbar && LOWORD(wParam) == IDM_FIND)
        {
            if (m_codeShown && m_code->FindVisible())
            {
                m_code->HideFind();
            }
            else
            {
                OnCommand(IDM_FIND);
            }
            SyncCommandState();
            return 0;
        }
        if (reinterpret_cast<HWND>(lParam) == m_toolbar && LOWORD(wParam) == IDM_EXPLORER)
        {
            if (m_explorerWindow != nullptr)
            {
                CloseExplorer();
            }
            else
            {
                OpenExplorer(true);
            }
            SyncCommandState();
            return 0;
        }
        // Menus and shortcuts act on a tool while it has the focus; the toolbar on this window.
        if (lParam == 0 && RouteToTool(LOWORD(wParam)))
        {
            return 0;
        }
        OnCommand(LOWORD(wParam));
        return 0;

    case WM_DOCK_PANE:
        switch (static_cast<DockNotify>(wParam))
        {
        case DockNotify::Layout:
            LayoutChildren();
            break;
        case DockNotify::Changed:
            LayoutChildren();
            SaveDocks();
            SyncCommandState();
            break;
        case DockNotify::Closing:
            // Where it was, for the next time; ExplorerSettings also that it is closed.
            if (lParam == kToolFilter)
            {
                FilterWindow::SaveDock(m_docks.State(kToolFilter));
            }
            else if (lParam == kToolExplorer)
            {
                ExplorerWindow::SaveDock(m_docks.State(kToolExplorer), false);
            }
            else if (lParam == kToolTranslation)
            {
                TranslationWindow::SaveDock(m_docks.State(kToolTranslation));
            }
            break;
        }
        return 0;

    case WM_DOCK_AREA:
        *reinterpret_cast<RECT*>(lParam) = DockArea();
        return TRUE;

    case WM_ACTIVATE:
        // Clipboard text that came while in the background is translated now.
        if (LOWORD(wParam) != WA_INACTIVE && m_translationPending)
        {
            PostMessageW(m_hwnd, WM_COMMAND, MAKEWPARAM(IDM_TRANSLATE_PENDING, 0), 0);
        }
        // Back into the docked tool if it had the focus when the window was left.
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            const HWND focus = GetFocus();
            m_lastFocus = (FocusIn(kToolFilter) || FocusIn(kToolExplorer) || FocusIn(kToolTranslation)) && IsChild(m_hwnd, focus) ? focus : nullptr;
        }
        else if (HIWORD(wParam) == 0 && m_lastFocus != nullptr && IsWindow(m_lastFocus) &&
                 m_docks.ToolAt(m_lastFocus) != 0 && IsChild(m_hwnd, m_lastFocus))
        {
            SetFocus(m_lastFocus);
            return 0;
        }
        break;

    case WM_MOVE:
        SettingsPage::Place(OpenSettingsPage());
        // The suggestions of the filter stay where they were otherwise.
        if (m_filterWindow != nullptr)
        {
            SendMessageW(m_filterWindow, WM_MOVE, 0, 0);
        }
        break;

    case WM_NOTIFY:
    {
        const auto* header = reinterpret_cast<const NMHDR*>(lParam);
        if (header->hwndFrom == m_toolbar && header->code == NM_RCLICK && m_images != nullptr && !m_touch)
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
        if (header->hwndFrom == m_toolbar && header->code == NM_CUSTOMDRAW && Theme::IsDark())
        {
            // Light mode keeps the themed look; dark draws the states itself.
            auto* draw = reinterpret_cast<NMTBCUSTOMDRAW*>(lParam);
            const Palette& colours = Theme::Colors();
            switch (draw->nmcd.dwDrawStage)
            {
            case CDDS_PREPAINT:
            {
                RECT client{};
                GetClientRect(m_toolbar, &client);
                FillRect(draw->nmcd.hdc, &client, Theme::Brush(colours.face));
                return CDRF_NOTIFYITEMDRAW;
            }
            case CDDS_ITEMPREPAINT:
            {
                const UINT state = draw->nmcd.uItemState;
                COLORREF back = colours.face;
                if ((state & CDIS_CHECKED) != 0)
                {
                    back = colours.faceChecked;
                }
                if ((state & CDIS_HOT) != 0)
                {
                    back = colours.faceHot;
                }
                if ((state & CDIS_SELECTED) != 0)
                {
                    back = colours.facePressed;
                }
                if (back != colours.face)
                {
                    FillRect(draw->nmcd.hdc, &draw->nmcd.rc, Theme::Brush(back));
                }
                draw->clrText = (state & CDIS_DISABLED) != 0 ? colours.grayText : colours.faceText;
                return TBCDRF_NOEDGES | TBCDRF_NOBACKGROUND | TBCDRF_USECDCOLORS | TBCDRF_NOOFFSET;
            }
            default:
                return CDRF_DODEFAULT;
            }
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

    case WM_CODE_FIND_CHANGED:
        // Opened or closed by Ctrl+F, Escape, its close button: the Find button follows.
        SyncCommandState();
        return 0;

    case WM_FILTER_CLOSED:
        if (reinterpret_cast<HWND>(wParam) == m_filterWindow)
        {
            m_filterWindow = nullptr;
            m_lastFocus = nullptr;
            // Not while this window goes: its children, the code view among them, are being destroyed.
            if (std::find(s_windows.begin(), s_windows.end(), this) != s_windows.end())
            {
                SyncCommandState();
            }
        }
        return 0;

    case WM_EXPLORER_CLOSED:
        if (reinterpret_cast<HWND>(wParam) == m_explorerWindow)
        {
            m_explorerWindow = nullptr;
            m_lastFocus = nullptr;
            // Not while this window goes: its children, the code view among them, are being destroyed.
            if (std::find(s_windows.begin(), s_windows.end(), this) != s_windows.end())
            {
                SyncCommandState();
            }
        }
        return 0;

    case WM_TRANSLATION_CLOSED:
        if (reinterpret_cast<HWND>(wParam) == m_translationWindow)
        {
            m_translationWindow = nullptr;
            m_lastFocus = nullptr;
            if (std::find(s_windows.begin(), s_windows.end(), this) != s_windows.end())
            {
                SyncCommandState();
            }
        }
        return 0;

    case WM_CODE_SCROLLED:
        // The user scrolled the text (not the translation, through WM_TRANSLATION_SCROLLED): the translation follows.
        if (TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
            translation != nullptr && CodePaneShown())
        {
            UpdateTranslationSource();
            if (const double top = m_code->TopLine(); std::abs(top - m_syncedTop) > 1e-6)
            {
                m_syncedTop = -1;
                translation->FollowSource(top);
            }
        }
        return 0;

    case WM_CODE_SELECTION_MOVED:
        // Selected in the text (not by the translation): the translation selects the matching lines.
        if (TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
            translation != nullptr && CodePaneShown())
        {
            UpdateTranslationSource();
            const auto [first, last] = m_code->SelectedLines();
            translation->FollowSourceSelection(first, last, !m_code->HasSelection());
        }
        return 0;

    case WM_TRANSLATION_SELECTED:
        if (const TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
            translation != nullptr && CodePaneShown())
        {
            UpdateTranslationSource();
            std::size_t first = 0;
            std::size_t last = 0;
            bool caretOnly = true;
            if (translation->SourceSelection(first, last, caretOnly))
            {
                m_code->SelectLines(first, last, caretOnly);  // CodeWindow does not report it back
            }
        }
        return 0;

    case WM_TRANSLATION_SCROLLED:
        if (const TranslationWindow* translation = TranslationWindow::From(m_translationWindow);
            translation != nullptr && CodePaneShown())
        {
            UpdateTranslationSource();
            if (const double line = translation->SourceTopLine(); line >= 0)
            {
                m_code->ScrollTopTo(line);
                m_syncedTop = m_code->TopLine();
            }
        }
        return 0;

    case WM_EXPLORER_OPEN:
        if (const auto* selection = reinterpret_cast<const ExplorerSelection*>(lParam))
        {
            ShowExplorerSelection(*selection);
        }
        return 0;

    case WM_EXPLORER_COPY:
        if (const auto* selection = reinterpret_cast<const ExplorerSelection*>(lParam))
        {
            CopyExplorerSelection(*selection);
        }
        return 0;

    case WM_CODE_TAB_WIDTH_CHANGED:
        // Chosen in the status bar; the CodeWindow has it already.
        SetTabWidth(static_cast<int>(wParam));
        return 0;

    case WM_CODE_LANGUAGE_MENU:
        // The language clicked in the status bar.
        if (lParam != 0)
        {
            ShowLanguageMenu(*reinterpret_cast<const POINT*>(lParam));
        }
        return 0;

    case WM_WEB_PREVIEW_CHANGED:
        // The usage page: a filter chosen on it (the API key, the range) is kept for the next time.
        if (!m_pinnedPage.empty() && m_preview != nullptr)
        {
            const std::wstring address = m_preview->CurrentAddress();
            static constexpr std::wstring_view kCostPage = L"https://platform.claude.com/cost";
            if (address.starts_with(kCostPage) && address != m_savedUsageAddress)
            {
                m_savedUsageAddress = address;
                if (!SaveClaudeUsageAddress(address))
                {
                    LOG_DETAILED_MESSAGE(Warning, L"Claude usage address could not be saved", GetSettingsFilePath().wstring());
                }
            }
        }
        // Without the WebView2 runtime the source is shown instead.
        if (m_previewShown && m_preview != nullptr && !m_preview->Available())
        {
            UpdateCodePane();
        }
        else
        {
            SyncCommandState();
        }
        return 0;

    case WM_CODE_MINIMAP_WIDTH_CHANGED:
        // Dragged in this window's or the filter window's code view; all show it already.
        LOG_DETAILED_MESSAGE(Debug, L"Minimap width changed", std::to_wstring(static_cast<int>(wParam)));
        RememberViewSettings();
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

    case WM_INITMENUPOPUP:
        // Also sent before an accelerator is translated, so Ctrl+E sees the
        // current state; checking the format does not open the clipboard.
    {
        const bool files = ClipboardHasFiles();
        HMENU menu = m_menu;

        // The tray icon and the hotkey come after the first window: as they are now.
        UpdateApplicationMenuItems(menu);
        EnableMenuItem(menu, IDM_OPEN_FOLDER, MF_BYCOMMAND | (files ? MF_ENABLED : MF_GRAYED));

        // With files on the clipboard, Save makes copies of them.
        wchar_t saveText[] = L"&Save clipboard to file...\tCtrl+S";
        wchar_t saveFilesText[] = L"&Save copied file(s) as...\tCtrl+S";
        MENUITEMINFOW item{};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_STRING;
        item.dwTypeData = files ? saveFilesText : saveText;
        SetMenuItemInfoW(menu, IDM_SAVE_CLIPBOARD, FALSE, &item);
        return 0;
    }

    case WM_APPCOMMAND:
        // The Back and Forward keys of keyboards and mice. In the web page view
        // WebView2 takes them for the page before they get here.
        switch (GET_APPCOMMAND_LPARAM(lParam))
        {
        case APPCOMMAND_BROWSER_BACKWARD:
            OnCommand(IDM_HISTORY_BACK);
            return TRUE;
        case APPCOMMAND_BROWSER_FORWARD:
            OnCommand(IDM_HISTORY_FORWARD);
            return TRUE;
        default:
            break;
        }
        break;

    case WM_CLIPBOARDUPDATE:
        // A change from elsewhere: the title no longer names a history entry.
        if (!ClipboardHistory::NoteClipboardChange() && !m_historyPosition.empty())
        {
            m_historyPosition.clear();
            UpdateTitle();
        }
        if (m_monitoring)
        {
            LOG_DURATION(Debug, L"WM_CLIPBOARDUPDATE");

            // A new change starts a new series of attempts.
            m_clipboardRetries = 0;
            RefreshFromClipboard(true);
        }
        else if (m_explorerWindow != nullptr && ClipboardHasFiles() && !IsOwnWindow(GetClipboardOwner()) &&
                 OpenClipboard(m_hwnd))
        {
            // Paused, but the explorer still takes the folders copied last.
            const ClipboardFiles files = GetClipboardFiles();
            CloseClipboard();
            UpdateExplorerRoots(files);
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
        if (!result || m_content == nullptr)
        {
            return 0;
        }
        if (result->textSection && result->generation == m_textInspectionGeneration)
        {
            // Replaces the note in the text section; the file section moves.
            const std::size_t count = result->blocks.size();
            m_content->Splice(0, m_textBlocks, std::move(result->blocks), false);
            m_fileBlocksStart = m_fileBlocksStart - m_textBlocks + count;
            m_textBlocks = count;
            UpdateCodePane();
        }
        else if (!result->textSection && result->generation == m_inspectionGeneration)
        {
            // Keeps the scroll position: the user may already be reading
            // the clipboard text above the files.
            if (result->extracted)
            {
                m_files = std::move(result->files);  // Save, Open folder and Copy as Base64 take the extracted files
            }
            m_content->Replace(m_fileBlocksStart, std::move(result->blocks), false);
            UpdateCodePane();

            // A line found by the explorer's search.
            if (const std::shared_ptr<ExplorerReveal> reveal = std::exchange(m_pendingReveal, nullptr);
                reveal != nullptr && m_codeShown)
            {
                m_code->Reveal(reveal->line, reveal->column, reveal->length, reveal->text, reveal->occurrence);
            }
        }
        return 0;
    }

    case WM_SYSCOLORCHANGE:
        // The light palette consists of system colours.
        if (Theme::Update())
        {
            ApplyThemeToAll();
        }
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
        // The keyboard of a Surface detached or attached: touch mode Automatic follows.
        // Every window gets the message; the first one switches all.
        if (lParam != 0 && std::wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ConvertibleSlateMode") == 0)
        {
            UpdateTouchMode(false);
        }
        // "Choose your app mode" or high contrast changed. Every window gets
        // the message; the first one re-themes all, the others find no change.
        if ((Theme::IsColorSetChange(lParam) || wParam == SPI_SETHIGHCONTRAST) && Theme::Update())
        {
            ApplyThemeToAll();
        }
        if (wParam == SPI_SETNONCLIENTMETRICS)
        {
            // Children get no WM_SETTINGCHANGE of their own.
            m_docks.UpdateFonts();
            m_docks.Broadcast(message, wParam, lParam);
        }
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
