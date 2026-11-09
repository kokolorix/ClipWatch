/**
 * @file Markdown.cpp
 * @brief Conversion of Markdown to HTML, see Markdown.h.
 *
 * The converter works in two levels, as CommonMark describes it: the Parser
 * splits the lines into blocks first (headings, lists, quotes, code ...),
 * with container blocks parsed recursively from their lines without the
 * container's prefix; the text of each paragraph, heading and table cell is
 * parsed into inlines, with emphasis resolved by the delimiter algorithm of
 * the specification. Both levels are simplified where the difference only
 * shows in contrived input. A Writer turns the blocks into the output.
 */

#include "pch.h"
#include "Markdown.h"
#include <algorithm>
#include <cstdint>
#include <cwctype>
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
            Html,       ///< An inline tag as written, e.g. "<kbd>"; text holds it.
        };

        Kind                kind = Kind::Text;
        std::wstring        text;      ///< Text, Code, the alt text of an Image, the run of a Delimiter.
        std::vector<Inline> children;  ///< Strong, Emphasis, Strike, Link.
        std::wstring        url;       ///< Destination of a Link.
        bool                canOpen = false;  ///< Delimiter only.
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
            case Inline::Kind::Html:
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
                item.url = std::move(url);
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
                // A tag: kept as written for HTML; <br> is a line break.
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
                    else
                    {
                        Inline html;
                        html.kind = Inline::Kind::Html;
                        html.text = std::wstring(s.substr(i, end + 1 - i));
                        items.push_back(std::move(html));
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

    // ----------------------------------------------------------------------
    // Output

    /// @brief Rows of a table, cells already parsed.
    using TableRows = std::vector<std::vector<Inlines>>;

    /// @brief Task state of a list item.
    enum class Task { None, Open, Done };

    /**
     * @brief Receives the document from the Parser, block by block.
     *
     * Container blocks come as Begin/End pairs, with their content between.
     */
    class Writer
    {
    public:
        virtual ~Writer() = default;
        virtual void Heading(int level, const Inlines& text) = 0;
        virtual void Paragraph(const Inlines& text) = 0;
        virtual void CodeBlock(const Lines& lines, std::wstring_view info) = 0;
        virtual void Rule() = 0;
        virtual void Table(const TableRows& rows, const std::vector<Align>& aligns) = 0;
        /// @brief Raw HTML as written; @p asText is the same parsed as a paragraph, tags left out.
        virtual void HtmlBlock(const Lines& raw, const Inlines& asText) = 0;
        virtual void BeginQuote() = 0;
        virtual void EndQuote() = 0;
        virtual void BeginList(bool ordered, long start, wchar_t delimiter, bool tight) = 0;
        virtual void BeginItem(Task task) = 0;
        virtual void EndItem() = 0;
        virtual void EndList() = 0;
    };

    /// @brief @c true if @p line starts an HTML block: a tag or a comment at the start of the line.
    bool StartsHtmlBlock(std::wstring_view line)
    {
        const std::size_t indent = LeadingSpaces(line);
        if (indent > 3 || indent + 1 >= line.size() || line[indent] != L'<')
        {
            return false;
        }
        const wchar_t next = line[indent + 1];
        if (next == L'!' || next == L'?')
        {
            return true;
        }
        std::size_t name = indent + 1;
        if (line[name] == L'/')
        {
            ++name;
        }
        std::size_t end = name;
        while (end < line.size() && (std::iswalnum(line[end]) || line[end] == L'-'))
        {
            ++end;
        }
        if (end == name || !std::iswalpha(line[name]))
        {
            return false;
        }
        // The tag name ends the tag or is followed by attributes.
        return end == line.size() || line[end] == L'>' || line[end] == L' ' || line[end] == L'/';
    }

    /**
     * @brief Splits the lines into blocks and hands them to a Writer.
     */
    class Parser
    {
    public:
        Parser(Writer& writer, MarkdownStats& stats) : m_writer(writer), m_stats(stats), m_inlines(m_references, stats) {}

        void Parse(std::wstring_view markdown)
        {
            Lines lines = SplitLines(markdown);
            CollectReferences(lines);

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
                            m_writer.CodeBlock(Lines(lines.begin() + 1, lines.begin() + static_cast<std::ptrdiff_t>(i)),
                                               L"yaml");
                            first = i + 1;
                        }
                        break;
                    }
                }
            }
            Blocks(Lines(lines.begin() + static_cast<std::ptrdiff_t>(first), lines.end()));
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

        void Heading(int level, std::wstring_view text)
        {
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
            m_writer.Heading(level, items);
        }

        void CodeBlock(const Lines& lines, std::wstring_view info)
        {
            ++m_stats.codeBlocks;
            m_writer.CodeBlock(lines, info);
        }

        void Blocks(const Lines& lines)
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
                    CodeBlock(code, {});
                    continue;
                }

                // Fenced code; the first word of the info string names the language.
                if (const std::optional<Fence> fence = OpeningFence(line))
                {
                    const std::wstring_view info = Trim(std::wstring_view(line).substr(fence->indent + fence->length));
                    const std::wstring language(info.substr(0, info.find(L' ')));
                    Lines code;
                    ++i;
                    while (i < n && !ClosesFence(lines[i], *fence))
                    {
                        const std::size_t strip = std::min(fence->indent, LeadingSpaces(lines[i]));
                        code.push_back(lines[i].substr(strip));
                        ++i;
                    }
                    ++i;  // the closing fence
                    CodeBlock(code, language);
                    continue;
                }

                std::wstring headingText;
                if (const int level = AtxHeading(line, headingText); level != 0)
                {
                    Heading(level, headingText);
                    ++i;
                    continue;
                }

                if (IsThematicBreak(line))
                {
                    m_writer.Rule();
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

                // HTML block: up to the next blank line, as written.
                if (StartsHtmlBlock(line))
                {
                    Lines raw;
                    std::wstring text;
                    while (i < n && !IsBlank(lines[i]))
                    {
                        raw.push_back(lines[i]);
                        text += (text.empty() ? L"" : L" ") + std::wstring(Trim(lines[i]));
                        ++i;
                    }
                    m_writer.HtmlBlock(raw, m_inlines.Parse(text));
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
                    m_writer.BeginQuote();
                    Blocks(inner);
                    m_writer.EndQuote();
                    continue;
                }

                if (const std::optional<ListMarker> marker = ParseListMarker(line))
                {
                    i = List(lines, i, *marker);
                    continue;
                }

                // Table: a header row and a delimiter row with as many cells.
                if (line.find(L'|') != npos && i + 1 < n)
                {
                    const std::vector<Align> aligns = TableDelimiterRow(lines[i + 1]);
                    const std::vector<std::wstring> header = TableCells(line);
                    if (!aligns.empty() && aligns.size() == header.size())
                    {
                        std::vector<std::vector<std::wstring>> cells{ header };
                        i += 2;
                        while (i < n && !IsBlank(lines[i]) && !InterruptsParagraph(lines[i]))
                        {
                            std::vector<std::wstring> row = TableCells(lines[i]);
                            row.resize(aligns.size());
                            cells.push_back(std::move(row));
                            ++i;
                        }
                        TableRows rows;
                        for (const auto& row : cells)
                        {
                            std::vector<Inlines> parsed;
                            for (const std::wstring& cell : row)
                            {
                                parsed.push_back(m_inlines.Parse(cell));
                            }
                            rows.push_back(std::move(parsed));
                        }
                        ++m_stats.tables;
                        m_writer.Table(rows, aligns);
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
                    Heading(setext, text);
                }
                else
                {
                    if (!text.empty() && text.back() == L'\\')
                    {
                        text.pop_back();
                    }
                    m_writer.Paragraph(m_inlines.Parse(text));
                }
            }
        }

        /// @brief A list starting at @p start; returns the line after it.
        std::size_t List(const Lines& lines, std::size_t start, const ListMarker& first)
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
                        if (next < n && LeadingSpaces(lines[next]) >= content &&
                            !(item.size() == 1 && IsBlank(item.front())))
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
                    else if (!IsBlank(item.back()) && !InterruptsParagraph(line) &&
                             ParseListMarker(line) == std::nullopt)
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

            m_writer.BeginList(first.ordered, first.number, first.delimiter, !loose);
            for (Lines& item : items)
            {
                Task task = Task::None;
                const std::wstring_view head = item.front();
                if (!first.ordered && (head.starts_with(L"[ ] ") || head.starts_with(L"[x] ") ||
                                       head.starts_with(L"[X] ") || head == L"[ ]" || head == L"[x]" || head == L"[X]"))
                {
                    task = head[1] != L' ' ? Task::Done : Task::Open;
                    ++m_stats.tasks;
                    m_stats.tasksDone += task == Task::Done ? 1 : 0;
                    item.front() = item.front().size() > 4 ? item.front().substr(4) : std::wstring();
                }
                m_writer.BeginItem(task);
                Blocks(item);
                m_writer.EndItem();
            }
            m_writer.EndList();
            return k;
        }

        Writer&        m_writer;
        MarkdownStats& m_stats;
        References     m_references;
        InlineParser   m_inlines;
        bool           m_titleFromLevel1 = false;
    };

    // ----------------------------------------------------------------------
    // HTML

    void AppendHtml(std::wstring& out, std::wstring_view text)
    {
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'&': out += L"&amp;"; break;
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'"': out += L"&quot;"; break;
            default:   out += c; break;
            }
        }
    }

    /**
     * @brief Writes an HTML fragment, the way GitHub and VS Code structure it.
     */
    class HtmlWriter : public Writer
    {
    public:
        explicit HtmlWriter(const MarkdownHighlighter& highlight) : m_highlight(highlight) {}

        std::wstring Finish()
        {
            return std::move(m_out);
        }

        void Heading(int level, const Inlines& text) override
        {
            const std::wstring tag = L"h" + std::to_wstring(level);
            // An id like GitHub's, so links to #sections work.
            std::wstring id;
            for (const wchar_t c : PlainText(text))
            {
                if (std::iswalnum(c) || c == L'-' || c == L'_')
                {
                    id += static_cast<wchar_t>(std::towlower(c));
                }
                else if (c == L' ')
                {
                    id += L'-';
                }
            }
            m_out += L"<" + tag + L" id=\"";
            AppendHtml(m_out, id);
            m_out += L"\">";
            EmitInlines(text);
            m_out += L"</" + tag + L">\n";
        }

        void Paragraph(const Inlines& text) override
        {
            // Directly in an item of a tight list: without <p>, as in CommonMark.
            const bool tight = !m_tight.empty() && m_tight.back();
            m_out += tight ? L"" : L"<p>";
            EmitInlines(text);
            m_out += tight ? L"\n" : L"</p>\n";
        }

        void HtmlBlock(const Lines& raw, const Inlines&) override
        {
            for (const std::wstring& line : raw)
            {
                m_out += line;
                m_out += L'\n';
            }
        }

        void CodeBlock(const Lines& lines, std::wstring_view info) override
        {
            std::wstring code;
            for (std::size_t i = 0; i < lines.size(); ++i)
            {
                if (i > 0)
                {
                    code += L'\n';
                }
                code += lines[i];
            }
            m_out += L"<pre><code";
            if (!info.empty())
            {
                m_out += L" class=\"language-";
                AppendHtml(m_out, info);
                m_out += L"\"";
            }
            m_out += L">";
            std::wstring highlighted = m_highlight ? m_highlight(code, info) : std::wstring();
            if (highlighted.empty())
            {
                AppendHtml(m_out, code);
            }
            else
            {
                m_out += highlighted;
            }
            m_out += L"</code></pre>\n";
        }

        void Rule() override
        {
            m_out += L"<hr>\n";
        }

        void Table(const TableRows& rows, const std::vector<Align>& aligns) override
        {
            m_out += L"<table>\n";
            for (std::size_t r = 0; r < rows.size(); ++r)
            {
                const wchar_t* cell = r == 0 ? L"th" : L"td";
                m_out += r == 0 ? L"<thead>\n<tr>" : L"<tr>";
                for (std::size_t c = 0; c < aligns.size(); ++c)
                {
                    m_out += L"<";
                    m_out += cell;
                    switch (aligns[c])
                    {
                    case Align::Left:   m_out += L" align=\"left\""; break;
                    case Align::Center: m_out += L" align=\"center\""; break;
                    case Align::Right:  m_out += L" align=\"right\""; break;
                    default: break;
                    }
                    m_out += L">";
                    if (c < rows[r].size())
                    {
                        EmitInlines(rows[r][c]);
                    }
                    m_out += L"</";
                    m_out += cell;
                    m_out += L">";
                }
                m_out += r == 0 ? L"</tr>\n</thead>\n<tbody>\n" : L"</tr>\n";
            }
            m_out += L"</tbody>\n</table>\n";
        }

        void BeginQuote() override
        {
            m_tight.push_back(false);
            m_out += L"<blockquote>\n";
        }

        void EndQuote() override
        {
            m_tight.pop_back();
            m_out += L"</blockquote>\n";
        }

        void BeginList(bool ordered, long start, wchar_t, bool tight) override
        {
            m_lists.push_back({ ordered, tight, false, m_out.size() });
            if (ordered)
            {
                m_out += start == 1 ? L"<ol>\n" : L"<ol start=\"" + std::to_wstring(start) + L"\">\n";
            }
            else
            {
                m_out += L"<ul>\n";
            }
        }

        void BeginItem(Task task) override
        {
            if (task == Task::None)
            {
                m_out += L"<li>";
            }
            else
            {
                if (!m_lists.back().tasks)
                {
                    // The list itself: GitHub drops its bullets for task lists.
                    m_lists.back().tasks = true;
                    const std::size_t open = m_lists.back().open;
                    if (m_out.compare(open, 4, L"<ul>") == 0)
                    {
                        m_out.replace(open, 4, L"<ul class=\"contains-task-list\">");
                    }
                }
                m_out += L"<li class=\"task-list-item\"><input type=\"checkbox\" disabled";
                m_out += task == Task::Done ? L" checked> " : L"> ";
            }
            m_tight.push_back(m_lists.back().tight);
        }

        void EndItem() override
        {
            m_tight.pop_back();
            m_out += L"</li>\n";
        }

        void EndList() override
        {
            m_out += m_lists.back().ordered ? L"</ol>\n" : L"</ul>\n";
            m_lists.pop_back();
        }

    private:
        void EmitInlines(const Inlines& items)
        {
            for (const Inline& item : items)
            {
                switch (item.kind)
                {
                case Inline::Kind::Text:
                case Inline::Kind::Delimiter:
                    AppendHtml(m_out, item.text);
                    break;
                case Inline::Kind::Html:
                    m_out += item.text;
                    break;
                case Inline::Kind::Code:
                    m_out += L"<code>";
                    AppendHtml(m_out, item.text);
                    m_out += L"</code>";
                    break;
                case Inline::Kind::Break:
                    m_out += L"<br>\n";
                    break;
                case Inline::Kind::Strong:
                    m_out += L"<strong>";
                    EmitInlines(item.children);
                    m_out += L"</strong>";
                    break;
                case Inline::Kind::Emphasis:
                    m_out += L"<em>";
                    EmitInlines(item.children);
                    m_out += L"</em>";
                    break;
                case Inline::Kind::Strike:
                    m_out += L"<del>";
                    EmitInlines(item.children);
                    m_out += L"</del>";
                    break;
                case Inline::Kind::Link:
                    m_out += L"<a href=\"";
                    AppendHtml(m_out, item.url);
                    m_out += L"\">";
                    EmitInlines(item.children);
                    m_out += L"</a>";
                    break;
                case Inline::Kind::Image:
                    m_out += L"<img src=\"";
                    AppendHtml(m_out, item.url);
                    m_out += L"\" alt=\"";
                    AppendHtml(m_out, item.text);
                    m_out += L"\">";
                    break;
                }
            }
        }

        struct ListState
        {
            bool ordered = false;
            bool tight = false;
            bool tasks = false;
            std::size_t open = 0;  ///< Where its <ul> or <ol> starts in the output.
        };

        const MarkdownHighlighter& m_highlight;
        std::wstring               m_out;
        std::vector<ListState>     m_lists;
        std::vector<bool>          m_tight;  ///< Per open item or quote: paragraphs go without <p>.
    };
}

std::wstring MarkdownToHtml(std::wstring_view markdown, const MarkdownHighlighter& highlight, MarkdownStats* stats)
{
    MarkdownStats ignored;
    HtmlWriter writer(highlight);
    Parser parser(writer, stats != nullptr ? *stats : ignored);
    parser.Parse(markdown);
    return writer.Finish();
}
