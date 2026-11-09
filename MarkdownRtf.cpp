/**
 * @file MarkdownRtf.cpp
 * @brief Conversion of Markdown to RTF, see MarkdownRtf.h.
 *
 * The converter works in two levels, as CommonMark describes it: the lines
 * are split into blocks first (headings, lists, quotes, code ...), with
 * container blocks parsed recursively from their lines without the
 * container's prefix; then the text of each paragraph, heading and table
 * cell is parsed into inlines, with emphasis resolved by the delimiter
 * algorithm of the specification. Both levels are simplified where the
 * difference only shows in contrived input.
 */

#include "pch.h"
#include "MarkdownRtf.h"
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using Lines = std::vector<std::wstring>;
    constexpr std::size_t npos = std::wstring_view::npos;

    /// Indices into the colour table written by Converter::Convert.
    enum Colour : int
    {
        kText = 1,        ///< Body text.
        kMuted = 2,       ///< Block quotes, image placeholders, level 6 headings.
        kLink = 3,        ///< Links.
        kCodeBack = 4,    ///< Code blocks, table header.
        kBorder = 5,      ///< Rules and table grid.
        kInlineCodeBack = 6,  ///< Code spans.
    };

    constexpr int  kBodySize = 22;       ///< Half points.
    constexpr int  kCodeSize = 19;       ///< Half points, code blocks and code spans.
    constexpr long kIndentStep = 360;    ///< Twips per list or quote level.
    constexpr long kParagraphSpace = 160;
    constexpr long kTightSpace = 40;
    constexpr long kCellPadding = 110;   ///< \\trgaph: half the space between cells.

    // ----------------------------------------------------------------------
    // Characters and lines

    bool IsSpace(wchar_t c) noexcept
    {
        return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == L'\f' || c == L'\v';
    }

    bool IsPunctuation(wchar_t c) noexcept
    {
        if (c < 0x80)
        {
            return (c >= L'!' && c <= L'/') || (c >= L':' && c <= L'@') || (c >= L'[' && c <= L'`') ||
                   (c >= L'{' && c <= L'~');
        }
        return std::iswpunct(c) != 0;
    }

    bool IsBlank(std::wstring_view line) noexcept
    {
        return line.find_first_not_of(L" \t") == npos;
    }

    std::size_t LeadingSpaces(std::wstring_view line) noexcept
    {
        const std::size_t first = line.find_first_not_of(L' ');
        return first == npos ? line.size() : first;
    }

    std::wstring_view Trim(std::wstring_view text) noexcept
    {
        const std::size_t first = text.find_first_not_of(L" \t");
        if (first == npos)
        {
            return {};
        }
        const std::size_t last = text.find_last_not_of(L" \t");
        return text.substr(first, last - first + 1);
    }

    /// @brief Splits into lines; tabs become spaces up to the next multiple of four.
    Lines SplitLines(std::wstring_view text)
    {
        Lines lines;
        std::wstring line;
        for (std::size_t i = 0; i <= text.size(); ++i)
        {
            const wchar_t c = i < text.size() ? text[i] : L'\n';
            if (c == L'\r' || c == L'\n')
            {
                lines.push_back(std::move(line));
                line.clear();
                if (c == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n')
                {
                    ++i;
                }
            }
            else if (c == L'\t')
            {
                line.append(4 - line.size() % 4, L' ');
            }
            else if (c != L'\xFEFF' || i != 0)
            {
                line += c;
            }
        }
        while (!lines.empty() && IsBlank(lines.back()))
        {
            lines.pop_back();
        }
        return lines;
    }

    /// @brief Lower case with runs of white space collapsed, for reference labels.
    std::wstring NormalizeLabel(std::wstring_view label)
    {
        std::wstring key;
        bool space = false;
        for (const wchar_t c : Trim(label))
        {
            if (IsSpace(c))
            {
                space = true;
                continue;
            }
            if (space)
            {
                key += L' ';
                space = false;
            }
            key += static_cast<wchar_t>(std::towlower(c));
        }
        return key;
    }

    // ----------------------------------------------------------------------
    // RTF output

    /// @brief Appends text with RTF escapes; non-ASCII as \\uN?, with surrogate pairs.
    void AppendText(std::string& out, std::wstring_view text)
    {
        auto unicode = [&out](unsigned value)
        {
            out += "\\u";
            out += std::to_string(static_cast<std::int16_t>(static_cast<std::uint16_t>(value)));
            out += '?';
        };
        for (const wchar_t c : text)
        {
            const auto value = static_cast<std::uint32_t>(c);
            switch (c)
            {
            case L'\\': out += "\\\\"; break;
            case L'{':  out += "\\{"; break;
            case L'}':  out += "\\}"; break;
            case L'\t': out += "\\tab "; break;
            case L'\n': out += "\\line "; break;
            case L'\r': break;
            case L'\xA0': out += "\\~"; break;
            default:
                if (value < 0x20)
                {
                    break;
                }
                if (value < 0x80)
                {
                    out += static_cast<char>(value);
                }
                else if (value > 0xFFFF)  // wchar_t of 32 bits
                {
                    unicode(0xD800 + ((value - 0x10000) >> 10));
                    unicode(0xDC00 + ((value - 0x10000) & 0x3FF));
                }
                else
                {
                    unicode(value);
                }
                break;
            }
        }
    }

    std::string Number(long value)
    {
        return std::to_string(value);
    }

    // ----------------------------------------------------------------------
    // Inlines

    /// @brief A piece of a paragraph, heading or table cell.
    struct Inline
    {
        enum class Kind
        {
            Text,
            Code,
            Break,
            Strong,
            Emphasis,
            Strike,
            Link,
            Image,
            Delimiter,  ///< A run of * _ ~ while emphasis is resolved; text afterwards.
        };

        Kind                kind = Kind::Text;
        std::wstring        text;      ///< Text, Code, the alt text of an Image, the run of a Delimiter.
        std::vector<Inline> children;  ///< Strong, Emphasis, Strike, Link.
        std::wstring        url;       ///< Destination of a Link.
        bool                canOpen = false;
        bool                canClose = false;
    };

    using Inlines = std::vector<Inline>;

    Inline MakeBreak()
    {
        Inline item;
        item.kind = Inline::Kind::Break;
        return item;
    }
    using References = std::map<std::wstring, std::wstring>;

    std::wstring PlainText(const Inlines& items)
    {
        std::wstring text;
        for (const Inline& item : items)
        {
            switch (item.kind)
            {
            case Inline::Kind::Break:
                text += L' ';
                break;
            case Inline::Kind::Strong:
            case Inline::Kind::Emphasis:
            case Inline::Kind::Strike:
            case Inline::Kind::Link:
                text += PlainText(item.children);
                break;
            default:
                text += item.text;
                break;
            }
        }
        return text;
    }

    /// @brief Decodes an entity at @p pos ("&amp;", "&#169;", "&#xA9;"); 0 if there is none.
    std::size_t DecodeEntity(std::wstring_view s, std::size_t pos, std::wstring& out)
    {
        const std::size_t end = s.find(L';', pos);
        if (end == npos || end - pos > 10 || end - pos < 3)
        {
            return 0;
        }
        const std::wstring_view name = s.substr(pos + 1, end - pos - 1);
        unsigned long value = 0;
        if (name[0] == L'#')
        {
            const bool hex = name.size() > 1 && (name[1] == L'x' || name[1] == L'X');
            const std::wstring_view digits = name.substr(hex ? 2 : 1);
            if (digits.empty())
            {
                return 0;
            }
            for (const wchar_t c : digits)
            {
                unsigned digit = 0;
                if (c >= L'0' && c <= L'9')
                {
                    digit = c - L'0';
                }
                else if (hex && c >= L'a' && c <= L'f')
                {
                    digit = c - L'a' + 10;
                }
                else if (hex && c >= L'A' && c <= L'F')
                {
                    digit = c - L'A' + 10;
                }
                else
                {
                    return 0;
                }
                value = value * (hex ? 16 : 10) + digit;
                if (value > 0x10FFFF)
                {
                    return 0;
                }
            }
        }
        else
        {
            static const std::map<std::wstring_view, unsigned long> kNames = {
                { L"amp", L'&' },     { L"lt", L'<' },       { L"gt", L'>' },       { L"quot", L'"' },
                { L"apos", L'\'' },   { L"nbsp", 0xA0 },     { L"copy", 0xA9 },     { L"reg", 0xAE },
                { L"trade", 0x2122 }, { L"hellip", 0x2026 }, { L"mdash", 0x2014 },  { L"ndash", 0x2013 },
                { L"laquo", 0xAB },   { L"raquo", 0xBB },    { L"times", 0xD7 },    { L"middot", 0xB7 },
                { L"euro", 0x20AC },  { L"deg", 0xB0 },      { L"larr", 0x2190 },   { L"rarr", 0x2192 },
                { L"uarr", 0x2191 },  { L"darr", 0x2193 },   { L"check", 0x2713 },  { L"auml", 0xE4 },
                { L"ouml", 0xF6 },    { L"uuml", 0xFC },     { L"Auml", 0xC4 },     { L"Ouml", 0xD6 },
                { L"Uuml", 0xDC },    { L"szlig", 0xDF },    { L"para", 0xB6 },     { L"sect", 0xA7 },
            };
            const auto found = kNames.find(name);
            if (found == kNames.end())
            {
                return 0;
            }
            value = found->second;
        }
        if (value == 0)
        {
            value = 0xFFFD;
        }
        if (value > 0xFFFF && sizeof(wchar_t) == 2)
        {
            out += static_cast<wchar_t>(0xD800 + ((value - 0x10000) >> 10));
            out += static_cast<wchar_t>(0xDC00 + ((value - 0x10000) & 0x3FF));
        }
        else
        {
            out += static_cast<wchar_t>(value);
        }
        return end + 1 - pos;
    }

    /**
     * @brief Parses the text of a paragraph, heading or cell into inlines.
     *
     * '\\n' in the text is a hard line break; soft breaks are spaces already.
     */
    class InlineParser
    {
    public:
        InlineParser(const References& references, MarkdownStats& stats) : m_references(references), m_stats(stats) {}

        Inlines Parse(std::wstring_view s)
        {
            Inlines items;
            std::size_t i = 0;
            while (i < s.size())
            {
                const wchar_t c = s[i];
                if (c == L'\\' && i + 1 < s.size() && (IsPunctuation(s[i + 1]) || s[i + 1] == L'\n'))
                {
                    if (s[i + 1] == L'\n')
                    {
                        items.push_back(MakeBreak());
                    }
                    else
                    {
                        AddText(items, std::wstring(1, s[i + 1]));
                    }
                    i += 2;
                }
                else if (c == L'\n')
                {
                    items.push_back(MakeBreak());
                    ++i;
                }
                else if (c == L'`')
                {
                    i = CodeSpan(s, i, items);
                }
                else if (c == L'!' && i + 1 < s.size() && s[i + 1] == L'[')
                {
                    if (const std::size_t end = Link(s, i + 1, true, items); end != 0)
                    {
                        i = end;
                    }
                    else
                    {
                        AddText(items, L"!");
                        ++i;
                    }
                }
                else if (c == L'[')
                {
                    if (const std::size_t end = Link(s, i, false, items); end != 0)
                    {
                        i = end;
                    }
                    else
                    {
                        AddText(items, L"[");
                        ++i;
                    }
                }
                else if (c == L'<')
                {
                    i = Angle(s, i, items);
                }
                else if (c == L'&')
                {
                    std::wstring decoded;
                    if (const std::size_t length = DecodeEntity(s, i, decoded); length != 0)
                    {
                        AddText(items, decoded);
                        i += length;
                    }
                    else
                    {
                        AddText(items, L"&");
                        ++i;
                    }
                }
                else if (c == L'*' || c == L'_' || c == L'~')
                {
                    i = DelimiterRun(s, i, items);
                }
                else if (const std::size_t end = BareUrl(s, i, items); end != 0)
                {
                    i = end;
                }
                else
                {
                    // Plain text up to the next character that may be special.
                    std::size_t next = i + 1;
                    while (next < s.size() && std::wstring_view(L"\\\n`![<&*_~hw").find(s[next]) == npos)
                    {
                        ++next;
                    }
                    AddText(items, s.substr(i, next - i));
                    i = next;
                }
            }
            ResolveEmphasis(items);
            return items;
        }

    private:
        static void AddText(Inlines& items, std::wstring_view text)
        {
            if (!items.empty() && items.back().kind == Inline::Kind::Text)
            {
                items.back().text += text;
            }
            else
            {
                Inline item;
                item.text = std::wstring(text);
                items.push_back(std::move(item));
            }
        }

        static std::size_t CodeSpan(std::wstring_view s, std::size_t i, Inlines& items)
        {
            std::size_t run = 0;
            while (i + run < s.size() && s[i + run] == L'`')
            {
                ++run;
            }
            // The closing run has the same length, not more.
            for (std::size_t pos = i + run; pos < s.size();)
            {
                const std::size_t start = s.find(L'`', pos);
                if (start == npos)
                {
                    break;
                }
                std::size_t length = 0;
                while (start + length < s.size() && s[start + length] == L'`')
                {
                    ++length;
                }
                if (length == run)
                {
                    std::wstring code(s.substr(i + run, start - i - run));
                    std::replace(code.begin(), code.end(), L'\n', L' ');
                    if (code.size() >= 2 && code.front() == L' ' && code.back() == L' ' && !IsBlank(code))
                    {
                        code = code.substr(1, code.size() - 2);
                    }
                    Inline item;
                    item.kind = Inline::Kind::Code;
                    item.text = std::move(code);
                    items.push_back(std::move(item));
                    return start + length;
                }
                pos = start + length;
            }
            AddText(items, s.substr(i, run));
            return i + run;
        }

        /**
         * @brief A link or image starting with the '[' at @p open.
         * @return The position after it, 0 if there is none.
         */
        std::size_t Link(std::wstring_view s, std::size_t open, bool image, Inlines& items)
        {
            // The matching bracket; brackets in code spans and escaped ones do not count.
            std::size_t close = npos;
            int depth = 0;
            for (std::size_t j = open; j < s.size(); ++j)
            {
                if (s[j] == L'\\')
                {
                    ++j;
                }
                else if (s[j] == L'`')
                {
                    std::size_t run = 0;
                    while (j + run < s.size() && s[j + run] == L'`')
                    {
                        ++run;
                    }
                    const std::size_t end = s.find(std::wstring(run, L'`'), j + run);
                    j = end == npos ? j + run - 1 : end + run - 1;
                }
                else if (s[j] == L'[')
                {
                    ++depth;
                }
                else if (s[j] == L']' && --depth == 0)
                {
                    close = j;
                    break;
                }
            }
            if (close == npos)
            {
                return 0;
            }
            const std::wstring_view label = s.substr(open + 1, close - open - 1);

            std::size_t end = 0;
            std::wstring url;
            if (close + 1 < s.size() && s[close + 1] == L'(')
            {
                end = Destination(s, close + 2, url);
            }
            if (end == 0)
            {
                // Reference: [text][label], [label][] or [label].
                std::wstring_view key = label;
                end = close + 1;
                if (close + 1 < s.size() && s[close + 1] == L'[')
                {
                    const std::size_t keyEnd = s.find(L']', close + 2);
                    if (keyEnd == npos)
                    {
                        return 0;
                    }
                    if (keyEnd > close + 2)
                    {
                        key = s.substr(close + 2, keyEnd - close - 2);
                    }
                    end = keyEnd + 1;
                }
                const auto reference = key.empty() ? m_references.end() : m_references.find(NormalizeLabel(key));
                if (reference == m_references.end())
                {
                    return 0;
                }
                url = reference->second;
            }

            Inline item;
            if (image)
            {
                item.kind = Inline::Kind::Image;
                item.text = PlainText(Parse(label));
                ++m_stats.images;
            }
            else
            {
                item.kind = Inline::Kind::Link;
                item.children = Parse(label);
                item.url = std::move(url);
                ++m_stats.links;
            }
            items.push_back(std::move(item));
            return end;
        }

        /// @brief Skips "url \"title\")" starting at @p pos; the position after ')' or 0.
        static std::size_t Destination(std::wstring_view s, std::size_t pos, std::wstring& url)
        {
            auto skipSpaces = [&]
            {
                while (pos < s.size() && IsSpace(s[pos]))
                {
                    ++pos;
                }
            };
            skipSpaces();
            const std::size_t start = pos;
            if (pos < s.size() && s[pos] == L'<')
            {
                const std::size_t end = s.find(L'>', pos);
                if (end == npos)
                {
                    return 0;
                }
                url = std::wstring(s.substr(pos + 1, end - pos - 1));
                pos = end + 1;
            }
            else
            {
                int depth = 0;
                while (pos < s.size() && !IsSpace(s[pos]))
                {
                    if (s[pos] == L'\\')
                    {
                        ++pos;
                    }
                    else if (s[pos] == L'(')
                    {
                        ++depth;
                    }
                    else if (s[pos] == L')')
                    {
                        if (depth == 0)
                        {
                            break;
                        }
                        --depth;
                    }
                    ++pos;
                }
                url = std::wstring(s.substr(start, pos - start));
            }
            skipSpaces();
            if (pos < s.size() && (s[pos] == L'"' || s[pos] == L'\'' || s[pos] == L'('))
            {
                const wchar_t closing = s[pos] == L'(' ? L')' : s[pos];
                const std::size_t end = s.find(closing, pos + 1);
                if (end == npos)
                {
                    return 0;
                }
                pos = end + 1;
                skipSpaces();
            }
            return pos < s.size() && s[pos] == L')' ? pos + 1 : 0;
        }

        /// @brief Autolinks, HTML comments and tags; a plain '<' otherwise.
        std::size_t Angle(std::wstring_view s, std::size_t i, Inlines& items)
        {
            if (s.substr(i, 4) == L"<!--")
            {
                const std::size_t end = s.find(L"-->", i + 4);
                return end == npos ? s.size() : end + 3;
            }
            const std::size_t end = s.find(L'>', i + 1);
            if (end != npos)
            {
                const std::wstring_view inner = s.substr(i + 1, end - i - 1);
                const bool spaces = std::any_of(inner.begin(), inner.end(), IsSpace);
                const std::size_t colon = inner.find(L':');
                if (!spaces && !inner.empty() &&
                    ((colon != npos && colon >= 2 && std::iswalpha(inner[0])) || inner.find(L'@') != npos))
                {
                    Inline link;
                    link.kind = Inline::Kind::Link;
                    AddText(link.children, inner);
                    link.url = (colon == npos || colon > inner.find(L'@') ? L"mailto:" : L"") + std::wstring(inner);
                    items.push_back(std::move(link));
                    ++m_stats.links;
                    return end + 1;
                }
                // A tag: dropped, its text stays. <br> breaks the line.
                std::size_t name = i + 1;
                if (name < end && s[name] == L'/')
                {
                    ++name;
                }
                if (name < end && std::iswalpha(s[name]) && s.substr(i + 1, end - i - 1).find(L'<') == npos)
                {
                    std::wstring tag;
                    for (std::size_t j = name; j < end && std::iswalnum(s[j]); ++j)
                    {
                        tag += static_cast<wchar_t>(std::towlower(s[j]));
                    }
                    if (tag == L"br")
                    {
                        items.push_back(MakeBreak());
                    }
                    return end + 1;
                }
            }
            AddText(items, L"<");
            return i + 1;
        }

        /// @brief GFM's extended autolinks: http://, https:// and www. at the start of a word.
        std::size_t BareUrl(std::wstring_view s, std::size_t i, Inlines& items)
        {
            if (i > 0 && !IsSpace(s[i - 1]) && s[i - 1] != L'(' && s[i - 1] != L'*' && s[i - 1] != L'_')
            {
                return 0;
            }
            const std::wstring_view rest = s.substr(i);
            if (!(rest.starts_with(L"http://") || rest.starts_with(L"https://") || rest.starts_with(L"www.")))
            {
                return 0;
            }
            std::size_t end = i;
            while (end < s.size() && !IsSpace(s[end]) && s[end] != L'<')
            {
                ++end;
            }
            while (end > i && std::wstring_view(L".,:;!?\"')*_~").find(s[end - 1]) != npos)
            {
                // A closing parenthesis stays when it closes one in the URL.
                if (s[end - 1] == L')')
                {
                    const std::wstring_view url = s.substr(i, end - i);
                    if (std::count(url.begin(), url.end(), L'(') >= std::count(url.begin(), url.end(), L')'))
                    {
                        break;
                    }
                }
                --end;
            }
            if (end - i <= 8)
            {
                return 0;
            }
            Inline link;
            link.kind = Inline::Kind::Link;
            AddText(link.children, s.substr(i, end - i));
            link.url = (rest.starts_with(L"www.") ? L"http://" : L"") + std::wstring(s.substr(i, end - i));
            items.push_back(std::move(link));
            ++m_stats.links;
            return end;
        }

        /// @brief A run of * _ or ~, with the flanking rules of CommonMark.
        static std::size_t DelimiterRun(std::wstring_view s, std::size_t i, Inlines& items)
        {
            const wchar_t c = s[i];
            std::size_t run = 0;
            while (i + run < s.size() && s[i + run] == c)
            {
                ++run;
            }
            const wchar_t before = i > 0 ? s[i - 1] : L' ';
            const wchar_t after = i + run < s.size() ? s[i + run] : L' ';
            const bool left = !IsSpace(after) && (!IsPunctuation(after) || IsSpace(before) || IsPunctuation(before));
            const bool right = !IsSpace(before) && (!IsPunctuation(before) || IsSpace(after) || IsPunctuation(after));

            Inline item;
            item.kind = Inline::Kind::Delimiter;
            item.text = std::wstring(run, c);
            if (c == L'_')
            {
                item.canOpen = left && (!right || IsPunctuation(before));
                item.canClose = right && (!left || IsPunctuation(after));
            }
            else if (c == L'~' && run > 2)
            {
                item.kind = Inline::Kind::Text;
            }
            else
            {
                item.canOpen = left;
                item.canClose = right;
            }
            if (item.kind == Inline::Kind::Text)
            {
                AddText(items, item.text);
            }
            else
            {
                items.push_back(std::move(item));
            }
            return i + run;
        }

        /// @brief Matches delimiter runs into emphasis, see "process emphasis" in CommonMark.
        static void ResolveEmphasis(Inlines& items)
        {
            std::size_t c = 0;
            while (c < items.size())
            {
                if (items[c].kind != Inline::Kind::Delimiter || !items[c].canClose || items[c].text.empty())
                {
                    ++c;
                    continue;
                }
                bool matched = false;
                for (std::size_t o = c; o-- > 0;)
                {
                    const Inline& opener = items[o];
                    const Inline& closer = items[c];
                    if (opener.kind != Inline::Kind::Delimiter || !opener.canOpen || opener.text.empty() ||
                        opener.text[0] != closer.text[0])
                    {
                        continue;
                    }
                    const std::size_t open = opener.text.size();
                    const std::size_t close = closer.text.size();
                    const bool tilde = closer.text[0] == L'~';
                    if (tilde ? open != close
                              : (opener.canClose || closer.canOpen) && (open + close) % 3 == 0 &&
                                    !(open % 3 == 0 && close % 3 == 0))
                    {
                        continue;
                    }
                    const std::size_t use = tilde ? close : (open >= 2 && close >= 2 ? 2 : 1);

                    Inline node;
                    node.kind = tilde ? Inline::Kind::Strike : use == 2 ? Inline::Kind::Strong : Inline::Kind::Emphasis;
                    node.children.assign(std::make_move_iterator(items.begin() + static_cast<std::ptrdiff_t>(o) + 1),
                                         std::make_move_iterator(items.begin() + static_cast<std::ptrdiff_t>(c)));
                    items.erase(items.begin() + static_cast<std::ptrdiff_t>(o) + 1,
                                items.begin() + static_cast<std::ptrdiff_t>(c));
                    items.insert(items.begin() + static_cast<std::ptrdiff_t>(o) + 1, std::move(node));
                    c = o + 2;
                    items[o].text.resize(open - use);
                    items[c].text.resize(close - use);
                    if (items[c].text.empty())
                    {
                        items.erase(items.begin() + static_cast<std::ptrdiff_t>(c));
                    }
                    if (items[o].text.empty())
                    {
                        items.erase(items.begin() + static_cast<std::ptrdiff_t>(o));
                        --c;
                    }
                    matched = true;
                    break;
                }
                if (!matched)
                {
                    ++c;
                }
            }
            DelimitersToText(items);
        }

        /// @brief Unmatched runs become text, also inside emphasis; adjacent text is joined.
        static void DelimitersToText(Inlines& items)
        {
            Inlines result;
            for (Inline& item : items)
            {
                if (item.kind == Inline::Kind::Delimiter || item.kind == Inline::Kind::Text)
                {
                    if (!item.text.empty())
                    {
                        AddText(result, item.text);
                    }
                    continue;
                }
                DelimitersToText(item.children);
                result.push_back(std::move(item));
            }
            items = std::move(result);
        }

        const References& m_references;
        MarkdownStats&    m_stats;
    };

    // ----------------------------------------------------------------------
    // Blocks

    struct ListMarker
    {
        bool        ordered = false;
        wchar_t     delimiter = 0;   ///< - + * or . )
        long        number = 0;
        std::size_t content = 0;     ///< Offset of the item's content; its lines are indented as far.
        bool        empty = false;   ///< Nothing follows the marker.
    };

    std::optional<ListMarker> ParseListMarker(std::wstring_view line)
    {
        const std::size_t indent = LeadingSpaces(line);
        if (indent > 3 || indent >= line.size())
        {
            return std::nullopt;
        }
        ListMarker marker;
        std::size_t p = indent;
        if (line[p] == L'-' || line[p] == L'+' || line[p] == L'*')
        {
            marker.delimiter = line[p];
            ++p;
        }
        else
        {
            std::size_t digits = 0;
            while (p < line.size() && line[p] >= L'0' && line[p] <= L'9' && digits < 9)
            {
                marker.number = marker.number * 10 + (line[p] - L'0');
                ++p;
                ++digits;
            }
            if (digits == 0 || p >= line.size() || (line[p] != L'.' && line[p] != L')'))
            {
                return std::nullopt;
            }
            marker.ordered = true;
            marker.delimiter = line[p];
            ++p;
        }
        if (p == line.size() || IsBlank(line.substr(p)))
        {
            marker.empty = true;
            marker.content = p + 1;
            return marker;
        }
        if (line[p] != L' ')
        {
            return std::nullopt;
        }
        std::size_t spaces = 0;
        while (p + spaces < line.size() && line[p + spaces] == L' ')
        {
            ++spaces;
        }
        marker.content = p + (spaces > 4 ? 1 : spaces);  // more: indented code in the item
        return marker;
    }

    bool IsThematicBreak(std::wstring_view line)
    {
        if (LeadingSpaces(line) > 3)
        {
            return false;
        }
        const std::wstring_view text = Trim(line);
        if (text.empty() || (text[0] != L'-' && text[0] != L'*' && text[0] != L'_'))
        {
            return false;
        }
        std::size_t count = 0;
        for (const wchar_t c : text)
        {
            if (c == text[0])
            {
                ++count;
            }
            else if (c != L' ')
            {
                return false;
            }
        }
        return count >= 3;
    }

    /// @brief Level of an ATX heading (1 to 6) and its text; 0 if the line is none.
    int AtxHeading(std::wstring_view line, std::wstring& text)
    {
        const std::size_t indent = LeadingSpaces(line);
        if (indent > 3)
        {
            return 0;
        }
        std::size_t level = 0;
        while (indent + level < line.size() && line[indent + level] == L'#')
        {
            ++level;
        }
        const std::size_t after = indent + level;
        if (level == 0 || level > 6 || (after < line.size() && line[after] != L' '))
        {
            return 0;
        }
        std::wstring_view content = Trim(line.substr(after));
        // A closing sequence of # preceded by a space.
        const std::size_t hashes = content.find_last_not_of(L'#');
        if (hashes == npos)
        {
            content = {};
        }
        else if (hashes + 1 < content.size() && content[hashes] == L' ')
        {
            content = Trim(content.substr(0, hashes));
        }
        text = std::wstring(content);
        return static_cast<int>(level);
    }

    /// @brief An opening code fence: its character, length and indentation.
    struct Fence
    {
        wchar_t     character = 0;
        std::size_t length = 0;
        std::size_t indent = 0;
    };

    std::optional<Fence> OpeningFence(std::wstring_view line)
    {
        Fence fence;
        fence.indent = LeadingSpaces(line);
        if (fence.indent > 3 || fence.indent >= line.size() || (line[fence.indent] != L'`' && line[fence.indent] != L'~'))
        {
            return std::nullopt;
        }
        fence.character = line[fence.indent];
        while (fence.indent + fence.length < line.size() && line[fence.indent + fence.length] == fence.character)
        {
            ++fence.length;
        }
        if (fence.length < 3)
        {
            return std::nullopt;
        }
        // The info string of a backtick fence has no backticks.
        if (fence.character == L'`' && line.find(L'`', fence.indent + fence.length) != npos)
        {
            return std::nullopt;
        }
        return fence;
    }

    bool ClosesFence(std::wstring_view line, const Fence& fence)
    {
        const std::size_t indent = LeadingSpaces(line);
        if (indent > 3)
        {
            return false;
        }
        const std::wstring_view text = Trim(line);
        return text.size() >= fence.length && text.find_first_not_of(fence.character) == npos;
    }

    /// @brief Splits a table row at unescaped pipes outside code spans.
    std::vector<std::wstring> TableCells(std::wstring_view line)
    {
        std::wstring_view row = Trim(line);
        if (!row.empty() && row.front() == L'|')
        {
            row.remove_prefix(1);
        }
        if (!row.empty() && row.back() == L'|' && (row.size() < 2 || row[row.size() - 2] != L'\\'))
        {
            row.remove_suffix(1);
        }
        std::vector<std::wstring> cells;
        std::wstring cell;
        bool code = false;
        for (std::size_t i = 0; i < row.size(); ++i)
        {
            const wchar_t c = row[i];
            if (c == L'\\' && i + 1 < row.size() && row[i + 1] == L'|')
            {
                cell += L'|';
                ++i;
            }
            else if (c == L'`')
            {
                code = !code;
                cell += c;
            }
            else if (c == L'|' && !code)
            {
                cells.emplace_back(Trim(cell));
                cell.clear();
            }
            else
            {
                cell += c;
            }
        }
        cells.emplace_back(Trim(cell));
        return cells;
    }

    enum class Align { Default, Left, Center, Right };

    /// @brief The alignments of a delimiter row ("| :-- | :-: |"), empty if the line is none.
    std::vector<Align> TableDelimiterRow(std::wstring_view line)
    {
        if (line.find(L'-') == npos || LeadingSpaces(line) > 3)
        {
            return {};
        }
        std::vector<Align> aligns;
        for (const std::wstring& cell : TableCells(line))
        {
            if (cell.empty() || cell.find_first_not_of(L":-") != npos || cell.find(L'-') == npos)
            {
                return {};
            }
            if (cell.find(L':', 1) != npos && cell.find(L':', 1) != cell.size() - 1)
            {
                return {};
            }
            const bool left = cell.front() == L':';
            const bool right = cell.size() > 1 && cell.back() == L':';
            aligns.push_back(left && right ? Align::Center : right ? Align::Right : left ? Align::Left : Align::Default);
        }
        return aligns;
    }

    /// @brief Block context: where paragraphs go and how they look.
    struct Context
    {
        long indent = 0;     ///< Left indent in twips.
        int  quote = 0;      ///< Depth of block quotes.
        int  list = 0;       ///< Depth of lists.
        bool tight = false;  ///< In an item of a tight list: little space between paragraphs.
    };

    /**
     * @brief Writes the RTF for a Markdown document.
     */
    class Converter
    {
    public:
        Converter(const MarkdownStyle& style, MarkdownStats& stats)
            : m_style(style), m_width(std::max(style.textWidth, 2880L)), m_stats(stats), m_inlines(m_references, stats)
        {
        }

        std::string Convert(std::wstring_view markdown)
        {
            Lines lines = SplitLines(markdown);
            CollectReferences(lines);

            m_out = "{\\rtf1\\ansi\\ansicpg1252\\deff0\\uc1\\deflang1033\n"
                    "{\\fonttbl{\\f0\\fswiss\\fcharset0 Segoe UI;}{\\f1\\fmodern\\fcharset0 Consolas;}"
                    "{\\f2\\fnil\\fcharset0 Segoe UI Symbol;}}\n"
                    "{\\colortbl;";
            // In the order of enum Colour; the shades lie between text and background.
            for (const std::uint32_t colour :
                 { m_style.text, Mix(m_style.text, m_style.background, 62), m_style.link,
                   Mix(m_style.text, m_style.background, 5), Mix(m_style.text, m_style.background, 20),
                   Mix(m_style.text, m_style.background, 11) })
            {
                m_out += "\\red" + Number(static_cast<long>(colour & 0xFF)) +
                         "\\green" + Number(static_cast<long>((colour >> 8) & 0xFF)) +
                         "\\blue" + Number(static_cast<long>((colour >> 16) & 0xFF)) + ";";
            }
            m_out += "}\n\\viewkind4\n";
            m_bodyStart = m_out.size();

            // YAML front matter: shown as a code block.
            std::size_t first = 0;
            if (!lines.empty() && Trim(lines[0]) == L"---")
            {
                for (std::size_t i = 1; i < lines.size(); ++i)
                {
                    if (Trim(lines[i]) == L"---" || Trim(lines[i]) == L"...")
                    {
                        if (i > 1)
                        {
                            CodeBlock(Lines(lines.begin() + 1, lines.begin() + static_cast<std::ptrdiff_t>(i)), {});
                            --m_stats.codeBlocks;
                            first = i + 1;
                        }
                        break;
                    }
                }
            }
            Blocks(Lines(lines.begin() + static_cast<std::ptrdiff_t>(first), lines.end()), {});

            m_out += "\\pard\\plain\\fs4\\par\n}";
            return std::move(m_out);
        }

    private:
        /// @brief Takes "[label]: url" lines out of the text, outside code blocks.
        void CollectReferences(Lines& lines)
        {
            Lines kept;
            std::optional<Fence> fence;
            bool paragraph = false;
            for (std::wstring& line : lines)
            {
                if (fence)
                {
                    if (ClosesFence(line, *fence))
                    {
                        fence.reset();
                    }
                }
                else if ((fence = OpeningFence(line)))
                {
                }
                else if (!paragraph && LeadingSpaces(line) <= 3)
                {
                    const std::wstring_view text = Trim(line);
                    const std::size_t close = text.find(L"]:");
                    if (text.starts_with(L"[") && close != npos && close > 1 && text[1] != L'^' &&
                        !IsBlank(text.substr(close + 2)))
                    {
                        const std::wstring_view url = Trim(text.substr(close + 2));
                        m_references[NormalizeLabel(text.substr(1, close - 1))] =
                            std::wstring(url.substr(0, url.find(L' ')));
                        continue;
                    }
                }
                paragraph = !fence && !IsBlank(line);
                kept.push_back(std::move(line));
            }
            lines = std::move(kept);
        }

        /// @brief @c true if @p line starts a block that ends a paragraph.
        static bool InterruptsParagraph(std::wstring_view line)
        {
            std::wstring heading;
            if (AtxHeading(line, heading) != 0 || OpeningFence(line) || IsThematicBreak(line))
            {
                return true;
            }
            const std::size_t indent = LeadingSpaces(line);
            if (indent <= 3 && indent < line.size() && line[indent] == L'>')
            {
                return true;
            }
            if (const std::optional<ListMarker> marker = ParseListMarker(line))
            {
                return !marker->empty && (!marker->ordered || marker->number == 1);
            }
            return false;
        }

        // ------------------------------------------------------------------
        // Paragraph level output

        /// @brief Starts a paragraph; puts a pending list marker in front.
        void BeginParagraph(const Context& ctx, long before, long after, int colour = kText)
        {
            m_out += "\\pard\\plain";
            if (m_inCell)
            {
                m_out += "\\intbl";
            }
            m_out += "\\f0\\fs" + Number(kBodySize) + "\\cf" + Number(ctx.quote > 0 ? kMuted : colour);
            m_out += "\\sl276\\slmult1\\li" + Number(ctx.indent);
            if (ctx.quote > 0)
            {
                // A bar left of the quote, where RichEdit draws paragraph borders.
                m_out += "\\brdrl\\brdrs\\brdrw30\\brsp120\\brdrcf" + Number(kBorder);
            }
            if (before > 0)
            {
                m_out += "\\sb" + Number(before);
            }
            m_out += "\\sa" + Number(after);
            if (m_markerPending)
            {
                m_out += "\\fi-" + Number(m_markerHang) + "\\tx" + Number(ctx.indent) + " " + m_marker + "\\tab";
                m_markerPending = false;
            }
            m_out += ' ';
        }

        /// @brief A pending list marker alone, before a block that cannot carry it.
        void FlushMarker(const Context& ctx)
        {
            if (m_markerPending)
            {
                BeginParagraph(ctx, 0, kTightSpace);
                m_out += "\\par\n";
            }
        }

        long ParagraphSpace(const Context& ctx) const
        {
            return ctx.tight ? kTightSpace : kParagraphSpace;
        }

        void EmitInlines(const Inlines& items)
        {
            for (const Inline& item : items)
            {
                switch (item.kind)
                {
                case Inline::Kind::Text:
                case Inline::Kind::Delimiter:
                    AppendText(m_out, item.text);
                    break;
                case Inline::Kind::Code:
                    m_out += "{\\f1\\fs" + Number(kCodeSize) + "\\highlight" + Number(kInlineCodeBack) + " ";
                    AppendText(m_out, item.text);
                    m_out += "}";
                    break;
                case Inline::Kind::Break:
                    m_out += "\\line ";
                    break;
                case Inline::Kind::Strong:
                    m_out += "{\\b ";
                    EmitInlines(item.children);
                    m_out += "}";
                    break;
                case Inline::Kind::Emphasis:
                    m_out += "{\\i ";
                    EmitInlines(item.children);
                    m_out += "}";
                    break;
                case Inline::Kind::Strike:
                    m_out += "{\\strike ";
                    EmitInlines(item.children);
                    m_out += "}";
                    break;
                case Inline::Kind::Link:
                    if (item.url.empty())
                    {
                        m_out += "{\\cf" + Number(kLink) + "\\ul ";
                        EmitInlines(item.children);
                        m_out += "}";
                        break;
                    }
                    // A field RichEdit shows as a link and reports clicks on (EN_LINK).
                    m_out += "{\\field{\\*\\fldinst{HYPERLINK \"";
                    for (const wchar_t c : item.url)
                    {
                        if (c == L'"' || c == L' ')
                        {
                            m_out += c == L'"' ? "%22" : "%20";
                        }
                        else
                        {
                            AppendText(m_out, std::wstring_view(&c, 1));
                        }
                    }
                    m_out += "\"}}{\\fldrslt{\\cf" + Number(kLink) + "\\ul ";
                    EmitInlines(item.children);
                    m_out += "}}}";
                    break;
                case Inline::Kind::Image:
                    m_out += "{\\cf" + Number(kMuted) + "\\i ";
                    AppendText(m_out, L"[" + (item.text.empty() ? std::wstring(L"image") : item.text) + L"]");
                    m_out += "}";
                    break;
                }
            }
        }

        void Paragraph(std::wstring_view text, const Context& ctx)
        {
            BeginParagraph(ctx, 0, ParagraphSpace(ctx));
            EmitInlines(m_inlines.Parse(text));
            m_out += "\\par\n";
        }

        void Heading(int level, std::wstring_view text, const Context& ctx)
        {
            static constexpr int kSizes[] = { 40, 32, 27, 24, 22, 21 };
            const Inlines items = m_inlines.Parse(text);
            ++m_stats.headings;
            if (level == 1 && !m_titleFromLevel1)
            {
                m_stats.title = PlainText(items);
                m_titleFromLevel1 = true;
            }
            else if (m_stats.title.empty())
            {
                m_stats.title = PlainText(items);
            }
            const bool rule = level <= 2;
            BeginParagraph(ctx, m_out.size() == m_bodyStart ? 0 : (level <= 2 ? 300 : 240), rule ? 60 : 120,
                           level == 6 ? kMuted : kText);
            m_out += "\\b\\fs" + Number(kSizes[level - 1]) + " ";
            EmitInlines(items);
            m_out += "\\par\n";
            if (rule)
            {
                Rule(ctx, 10);
                Gap(100);
            }
        }

        /// @brief A small empty paragraph, as space after tables and rules.
        void Gap(long twips)
        {
            m_out += "\\pard\\plain\\fs2\\sa" + Number(twips) + "\\par\n";
        }

        /// @brief A one cell table row; @p cellFormat comes before \\cellx, @p content is a paragraph's text.
        void SingleCell(const Context& ctx, const std::string& cellFormat, const std::function<void()>& content)
        {
            m_out += "\\trowd\\trgaph" + Number(kCellPadding) + "\\trleft" + Number(ctx.indent - kCellPadding) +
                     cellFormat + "\\cellx" + Number(m_width + kCellPadding) + "\n";
            m_inCell = true;
            content();
            m_inCell = false;
            m_out += "\\cell\\row\n";
        }

        void Rule(const Context& ctx, int weight)
        {
            FlushMarker(ctx);
            SingleCell(ctx, "\\clbrdrb\\brdrs\\brdrw" + Number(weight) + "\\brdrcf" + Number(kBorder),
                       [&] { m_out += "\\pard\\plain\\intbl\\fs4 "; });
        }

        void CodeBlock(const Lines& lines, const Context& ctx)
        {
            ++m_stats.codeBlocks;
            FlushMarker(ctx);
            SingleCell(ctx, "\\clcbpat" + Number(kCodeBack), [&]
            {
                m_out += "\\pard\\plain\\intbl\\f1\\fs" + Number(kCodeSize) + "\\cf" + Number(kText) +
                         "\\sb100\\sa100 ";
                for (std::size_t i = 0; i < lines.size(); ++i)
                {
                    if (i > 0)
                    {
                        m_out += "\\line ";
                    }
                    AppendText(m_out, lines[i]);
                }
            });
            Gap(ParagraphSpace(ctx));
        }

        void Table(const std::vector<std::vector<std::wstring>>& rows, const std::vector<Align>& aligns,
                   const Context& ctx)
        {
            ++m_stats.tables;
            FlushMarker(ctx);
            const std::size_t columns = aligns.size();

            // Widths by the longest text in each column, never wider than the page.
            std::vector<long> widths(columns, 0);
            for (const auto& row : rows)
            {
                for (std::size_t c = 0; c < columns && c < row.size(); ++c)
                {
                    const long length = static_cast<long>(std::min<std::size_t>(row[c].size(), 60));
                    widths[c] = std::max(widths[c], length * 115 + 2 * kCellPadding + 120);
                }
            }
            long total = 0;
            for (long& width : widths)
            {
                width = std::max(width, 600L);
                total += width;
            }
            const long available = m_width - ctx.indent;
            if (total > available)
            {
                for (long& width : widths)
                {
                    width = std::max(width * available / total, 300L);
                }
            }

            const std::string border = "\\brdrs\\brdrw10\\brdrcf" + Number(kBorder);
            for (std::size_t r = 0; r < rows.size(); ++r)
            {
                const bool header = r == 0;
                m_out += "\\trowd\\trgaph" + Number(kCellPadding) + "\\trleft" + Number(ctx.indent);
                long right = ctx.indent + kCellPadding;
                for (std::size_t c = 0; c < columns; ++c)
                {
                    m_out += "\\clbrdrt" + border + "\\clbrdrl" + border + "\\clbrdrb" + border + "\\clbrdrr" + border;
                    if (header)
                    {
                        m_out += "\\clcbpat" + Number(kCodeBack);
                    }
                    right += widths[c];
                    m_out += "\\cellx" + Number(right);
                }
                m_out += "\n";
                for (std::size_t c = 0; c < columns; ++c)
                {
                    m_out += "\\pard\\plain\\intbl\\f0\\fs" + Number(kBodySize) + "\\cf" + Number(kText) + "\\sb60\\sa60";
                    switch (aligns[c])
                    {
                    case Align::Center: m_out += "\\qc"; break;
                    case Align::Right:  m_out += "\\qr"; break;
                    default:            m_out += "\\ql"; break;
                    }
                    m_out += header ? "\\b " : " ";
                    if (c < rows[r].size())
                    {
                        EmitInlines(m_inlines.Parse(rows[r][c]));
                    }
                    m_out += "\\cell\n";
                }
                m_out += "\\row\n";
            }
            Gap(ParagraphSpace(ctx));
        }

        // ------------------------------------------------------------------
        // Block structure

        void Blocks(const Lines& lines, const Context& ctx)
        {
            std::size_t i = 0;
            const std::size_t n = lines.size();
            while (i < n)
            {
                const std::wstring& line = lines[i];
                if (IsBlank(line))
                {
                    ++i;
                    continue;
                }
                const std::size_t indent = LeadingSpaces(line);

                // Indented code.
                if (indent >= 4)
                {
                    Lines code;
                    while (i < n && (IsBlank(lines[i]) || LeadingSpaces(lines[i]) >= 4))
                    {
                        code.push_back(lines[i].size() >= 4 ? lines[i].substr(4) : std::wstring());
                        ++i;
                    }
                    while (!code.empty() && IsBlank(code.back()))
                    {
                        code.pop_back();
                    }
                    CodeBlock(code, ctx);
                    continue;
                }

                // Fenced code.
                if (const std::optional<Fence> fence = OpeningFence(line))
                {
                    Lines code;
                    ++i;
                    while (i < n && !ClosesFence(lines[i], *fence))
                    {
                        const std::size_t strip = std::min(fence->indent, LeadingSpaces(lines[i]));
                        code.push_back(lines[i].substr(strip));
                        ++i;
                    }
                    ++i;  // the closing fence
                    CodeBlock(code, ctx);
                    continue;
                }

                std::wstring headingText;
                if (const int level = AtxHeading(line, headingText); level != 0)
                {
                    Heading(level, headingText, ctx);
                    ++i;
                    continue;
                }

                if (IsThematicBreak(line))
                {
                    Gap(60);
                    Rule(ctx, 20);
                    Gap(160);
                    ++i;
                    continue;
                }

                // HTML comment: skipped up to its end.
                if (line.substr(indent).starts_with(L"<!--"))
                {
                    while (i < n && lines[i].find(L"-->") == npos)
                    {
                        ++i;
                    }
                    ++i;
                    continue;
                }

                // Block quote, with lazy continuation lines.
                if (line[indent] == L'>')
                {
                    Lines inner;
                    while (i < n)
                    {
                        const std::wstring& current = lines[i];
                        const std::size_t spaces = LeadingSpaces(current);
                        if (spaces <= 3 && spaces < current.size() && current[spaces] == L'>')
                        {
                            std::size_t start = spaces + 1;
                            if (start < current.size() && current[start] == L' ')
                            {
                                ++start;
                            }
                            inner.push_back(current.substr(start));
                        }
                        else if (!IsBlank(current) && !inner.empty() && !IsBlank(inner.back()) &&
                                 !InterruptsParagraph(current))
                        {
                            inner.push_back(current);
                        }
                        else
                        {
                            break;
                        }
                        ++i;
                    }
                    Context quote = ctx;
                    quote.indent += kIndentStep;
                    ++quote.quote;
                    FlushMarker(ctx);
                    Blocks(inner, quote);
                    continue;
                }

                if (const std::optional<ListMarker> marker = ParseListMarker(line))
                {
                    i = List(lines, i, *marker, ctx);
                    continue;
                }

                // Table: a header row and a delimiter row with as many cells.
                if (line.find(L'|') != npos && i + 1 < n)
                {
                    const std::vector<Align> aligns = TableDelimiterRow(lines[i + 1]);
                    const std::vector<std::wstring> header = TableCells(line);
                    if (!aligns.empty() && aligns.size() == header.size())
                    {
                        std::vector<std::vector<std::wstring>> rows{ header };
                        i += 2;
                        while (i < n && !IsBlank(lines[i]) && !InterruptsParagraph(lines[i]))
                        {
                            std::vector<std::wstring> cells = TableCells(lines[i]);
                            cells.resize(aligns.size());
                            rows.push_back(std::move(cells));
                            ++i;
                        }
                        Table(rows, aligns, ctx);
                        continue;
                    }
                }

                // Paragraph, or a Setext heading if underlined.
                std::wstring text;
                int setext = 0;
                std::size_t k = i;
                while (k < n && !IsBlank(lines[k]))
                {
                    if (k > i)
                    {
                        const std::wstring_view underline = Trim(lines[k]);
                        if (LeadingSpaces(lines[k]) <= 3 && !underline.empty() &&
                            underline.find_first_not_of(underline[0]) == npos &&
                            (underline[0] == L'=' || (underline[0] == L'-' && underline.size() >= 2)))
                        {
                            setext = underline[0] == L'=' ? 1 : 2;
                            ++k;
                            break;
                        }
                        if (InterruptsParagraph(lines[k]))
                        {
                            break;
                        }
                        // A table may follow without a blank line.
                        if (lines[k].find(L'|') != npos && k + 1 < n &&
                            TableDelimiterRow(lines[k + 1]).size() == TableCells(lines[k]).size())
                        {
                            break;
                        }
                        // The line before ends with two spaces or a backslash: a hard break.
                        const std::wstring& previous = lines[k - 1];
                        if (previous.size() >= 2 && previous.ends_with(L"  "))
                        {
                            text += L'\n';
                        }
                        else if (!text.empty() && text.back() == L'\\')
                        {
                            text.back() = L'\n';
                        }
                        else
                        {
                            text += L' ';
                        }
                    }
                    std::wstring_view content = lines[k];
                    content.remove_prefix(std::min(LeadingSpaces(content), content.size()));
                    const std::size_t last = content.find_last_not_of(L' ');
                    text += content.substr(0, last == npos ? 0 : last + 1);
                    ++k;
                }
                i = k;
                if (setext != 0)
                {
                    Heading(setext, text, ctx);
                }
                else
                {
                    if (!text.empty() && text.back() == L'\\')
                    {
                        text.pop_back();
                    }
                    Paragraph(text, ctx);
                }
            }
        }

        /// @brief A list starting at @p start; returns the line after it.
        std::size_t List(const Lines& lines, std::size_t start, const ListMarker& first, const Context& ctx)
        {
            const std::size_t n = lines.size();
            std::vector<Lines> items;
            bool loose = false;
            std::size_t k = start;
            while (k < n)
            {
                const std::optional<ListMarker> marker = ParseListMarker(lines[k]);
                if (!marker || marker->ordered != first.ordered || marker->delimiter != first.delimiter)
                {
                    break;
                }
                const std::size_t content = marker->content;
                Lines item;
                item.push_back(content < lines[k].size() ? lines[k].substr(content) : std::wstring());
                ++k;
                while (k < n)
                {
                    const std::wstring& line = lines[k];
                    if (IsBlank(line))
                    {
                        std::size_t next = k;
                        while (next < n && IsBlank(lines[next]))
                        {
                            ++next;
                        }
                        // An item starts with at most one blank line.
                        if (next < n && LeadingSpaces(lines[next]) >= content && !(item.size() == 1 && IsBlank(item.front())))
                        {
                            for (; k < next; ++k)
                            {
                                item.emplace_back();
                            }
                            continue;
                        }
                        break;
                    }
                    if (LeadingSpaces(line) >= content)
                    {
                        item.push_back(line.substr(content));
                    }
                    else if (!IsBlank(item.back()) && !InterruptsParagraph(line) && ParseListMarker(line) == std::nullopt)
                    {
                        item.push_back(std::wstring(Trim(line)));  // lazy continuation
                    }
                    else
                    {
                        break;
                    }
                    ++k;
                }

                // A blank line between two blocks of the item makes the list loose.
                bool blank = false;
                for (std::size_t j = 1; j < item.size(); ++j)
                {
                    if (IsBlank(item[j]))
                    {
                        blank = true;
                    }
                    else if (blank && LeadingSpaces(item[j]) == 0)
                    {
                        loose = true;
                        break;
                    }
                }
                items.push_back(std::move(item));

                std::size_t next = k;
                while (next < n && IsBlank(lines[next]))
                {
                    ++next;
                }
                if (next == k)
                {
                    continue;
                }
                const std::optional<ListMarker> following = next < n ? ParseListMarker(lines[next]) : std::nullopt;
                if (!following || following->ordered != first.ordered || following->delimiter != first.delimiter)
                {
                    break;
                }
                loose = true;
                k = next;
            }

            static constexpr const char* kBullets[] = { "\\u8226?", "\\u9702?", "\\u9642?" };
            long number = first.number;
            const std::size_t digits = std::to_string(first.number + static_cast<long>(items.size())).size();
            const long hang = first.ordered && digits > 2 ? kIndentStep + 120 * static_cast<long>(digits - 2) : kIndentStep;

            Context inner = ctx;
            inner.indent += hang;
            inner.tight = !loose;
            ++inner.list;
            for (Lines& item : items)
            {
                std::string marker;
                std::wstring_view head = item.front();
                if (!first.ordered && (head.starts_with(L"[ ] ") || head.starts_with(L"[x] ") ||
                                       head.starts_with(L"[X] ") || head == L"[ ]" || head == L"[x]" || head == L"[X]"))
                {
                    const bool done = head[1] != L' ';
                    ++m_stats.tasks;
                    m_stats.tasksDone += done ? 1 : 0;
                    marker = done ? "{\\f2\\u9745?}" : "{\\f2\\u9744?}";
                    item.front() = item.front().size() > 4 ? item.front().substr(4) : std::wstring();
                }
                else if (first.ordered)
                {
                    marker = Number(number++) + (first.delimiter == L')' ? ")" : ".");
                }
                else
                {
                    marker = kBullets[std::min<std::size_t>(static_cast<std::size_t>(ctx.list), 2)];
                }

                m_marker = std::move(marker);
                m_markerHang = hang;
                m_markerPending = true;
                Blocks(item, inner);
                FlushMarker(inner);
            }
            if (!loose && ctx.list == 0)
            {
                Gap(kParagraphSpace - kTightSpace);
            }
            return k;
        }

        /// @brief @p percent of @p a on @p b, per channel; colours as 0x00BBGGRR.
        static std::uint32_t Mix(std::uint32_t a, std::uint32_t b, unsigned percent)
        {
            std::uint32_t result = 0;
            for (unsigned shift = 0; shift < 24; shift += 8)
            {
                const unsigned x = (a >> shift) & 0xFF;
                const unsigned y = (b >> shift) & 0xFF;
                result |= ((x * percent + y * (100 - percent)) / 100) << shift;
            }
            return result;
        }

        MarkdownStyle     m_style;
        long              m_width;
        MarkdownStats&    m_stats;
        References        m_references;
        InlineParser      m_inlines;
        std::string       m_out;
        std::string       m_marker;            ///< RTF of the list marker the next paragraph gets.
        long              m_markerHang = 0;
        bool              m_markerPending = false;
        bool              m_inCell = false;
        bool              m_titleFromLevel1 = false;
        std::size_t       m_bodyStart = 0;     ///< Length of the RTF header; nothing written yet.
    };
}

std::string MarkdownToRtf(std::wstring_view markdown, const MarkdownStyle& style, MarkdownStats* stats)
{
    MarkdownStats ignored;
    Converter converter(style, stats != nullptr ? *stats : ignored);
    return converter.Convert(markdown);
}

