/**
 * @file Formatter.cpp
 * @brief Implementation of the JSON/XML formatters, the delimited line
 *        splitter and the CSV parser.
 */

#include "pch.h"
#include "Formatter.h"
#include <algorithm>
#include <cwctype>

namespace
{
    /// Indentation per nesting level.
    constexpr std::size_t kIndent = 2;

    constexpr wchar_t kNewLine[] = L"\r\n";

    bool IsSpace(wchar_t c) noexcept
    {
        return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\f' || c == L'\v' || c == L'\xFEFF';
    }

    std::wstring_view Trim(std::wstring_view text) noexcept
    {
        while (!text.empty() && IsSpace(text.front()))
        {
            text.remove_prefix(1);
        }
        while (!text.empty() && IsSpace(text.back()))
        {
            text.remove_suffix(1);
        }
        return text;
    }

    /// @brief @c true if nothing but indentation follows the last line break.
    bool AtLineStart(const std::wstring& out) noexcept
    {
        for (std::size_t i = out.size(); i > 0; --i)
        {
            if (out[i - 1] == L'\n')
            {
                return true;
            }
            if (out[i - 1] != L' ')
            {
                return false;
            }
        }
        return true;
    }

    /// Position after the string starting at @p i, or npos if unterminated.
    std::size_t SkipJsonString(std::wstring_view t, std::size_t i) noexcept
    {
        const wchar_t quote = t[i];
        for (std::size_t j = i + 1; j < t.size(); ++j)
        {
            if (t[j] == L'\\')
            {
                ++j;
            }
            else if (t[j] == quote)
            {
                return j + 1;
            }
            else if (t[j] == L'\n')
            {
                return std::wstring_view::npos;
            }
        }
        return std::wstring_view::npos;
    }

    /// One piece of XML for the formatter.
    struct XmlNode
    {
        enum class Kind { Text, Open, Close, Empty, Other } kind = Kind::Text;
        std::wstring_view raw;
        std::wstring_view name;
    };

    /// Position after the end of a tag starting at @p i, respecting quotes.
    std::size_t TagEnd(std::wstring_view t, std::size_t i) noexcept
    {
        wchar_t quote = 0;
        for (std::size_t j = i + 1; j < t.size(); ++j)
        {
            const wchar_t c = t[j];
            if (quote != 0)
            {
                if (c == quote)
                {
                    quote = 0;
                }
            }
            else if (c == L'"' || c == L'\'')
            {
                quote = c;
            }
            else if (c == L'>')
            {
                return j + 1;
            }
            else if (c == L'<')
            {
                return std::wstring_view::npos;
            }
        }
        return std::wstring_view::npos;
    }

    std::optional<std::vector<XmlNode>> TokenizeXml(std::wstring_view t)
    {
        std::vector<XmlNode> nodes;
        std::size_t i = 0;
        while (i < t.size())
        {
            if (t[i] != L'<')
            {
                const std::size_t next = t.find(L'<', i);
                const std::size_t end = next == std::wstring_view::npos ? t.size() : next;
                nodes.push_back({ XmlNode::Kind::Text, t.substr(i, end - i), {} });
                i = end;
                continue;
            }

            auto until = [&](std::size_t from, std::wstring_view terminator) -> std::size_t
            {
                const std::size_t found = t.find(terminator, from);
                return found == std::wstring_view::npos ? found : found + terminator.size();
            };

            std::size_t end = std::wstring_view::npos;
            XmlNode node;
            node.kind = XmlNode::Kind::Other;

            if (t.compare(i, 4, L"<!--") == 0)
            {
                end = until(i + 4, L"-->");
            }
            else if (t.compare(i, 9, L"<![CDATA[") == 0)
            {
                end = until(i + 9, L"]]>");
            }
            else if (t.compare(i, 2, L"<?") == 0)
            {
                end = until(i + 2, L"?>");
            }
            else if (t.compare(i, 2, L"<!") == 0)
            {
                // DOCTYPE, possibly with an internal subset in brackets.
                int brackets = 0;
                for (std::size_t j = i + 2; j < t.size(); ++j)
                {
                    if (t[j] == L'[')
                    {
                        ++brackets;
                    }
                    else if (t[j] == L']')
                    {
                        --brackets;
                    }
                    else if (t[j] == L'>' && brackets <= 0)
                    {
                        end = j + 1;
                        break;
                    }
                }
            }
            else
            {
                end = TagEnd(t, i);
                if (end != std::wstring_view::npos)
                {
                    const bool closing = i + 1 < t.size() && t[i + 1] == L'/';
                    const bool empty = end >= 2 && t[end - 2] == L'/';
                    std::size_t nameStart = i + (closing ? 2 : 1);
                    std::size_t nameEnd = nameStart;
                    while (nameEnd < end && !IsSpace(t[nameEnd]) && t[nameEnd] != L'/' && t[nameEnd] != L'>')
                    {
                        ++nameEnd;
                    }
                    if (nameEnd == nameStart)
                    {
                        return std::nullopt;
                    }
                    node.kind = closing ? XmlNode::Kind::Close : empty ? XmlNode::Kind::Empty : XmlNode::Kind::Open;
                    node.name = t.substr(nameStart, nameEnd - nameStart);
                }
            }

            if (end == std::wstring_view::npos)
            {
                return std::nullopt;
            }
            node.raw = t.substr(i, end - i);
            nodes.push_back(node);
            i = end;
        }
        return nodes;
    }
}

std::optional<std::wstring> FormatJson(std::wstring_view t)
{
    std::wstring out;
    out.reserve(t.size() + t.size() / 4);

    std::vector<wchar_t> closers;  // Expected closing brackets.
    bool pendingBreak = false;     // A line break is due before the next token.
    bool justOpened = false;       // No blank line right after "{" or "[".
    int newlines = 0;              // Line breaks in the skipped whitespace.
    bool anyValue = false;

    auto flush = [&]
    {
        if (pendingBreak)
        {
            if (!out.empty())
            {
                out += kNewLine;
                if (newlines >= 2 && !justOpened)
                {
                    out += kNewLine;  // Keep one blank line between groups.
                }
            }
            out.append(closers.size() * kIndent, L' ');
            pendingBreak = false;
        }
        justOpened = false;
        newlines = 0;
    };

    std::size_t i = 0;
    while (i < t.size())
    {
        const wchar_t c = t[i];

        if (IsSpace(c))
        {
            newlines += c == L'\n';
            ++i;
            continue;
        }

        if (c == L'/' && i + 1 < t.size() && (t[i + 1] == L'/' || t[i + 1] == L'*'))
        {
            const bool lineComment = t[i + 1] == L'/';
            std::size_t end;
            if (lineComment)
            {
                end = t.find_first_of(L"\r\n", i);
                end = end == std::wstring_view::npos ? t.size() : end;
            }
            else
            {
                end = t.find(L"*/", i + 2);
                if (end == std::wstring_view::npos)
                {
                    return std::nullopt;
                }
                end += 2;
            }

            // A comment on the same line as the previous token stays there,
            // even if a line break is already due (as after a comma).
            const bool sameLine = newlines == 0 && !out.empty() && !AtLineStart(out);
            if (sameLine)
            {
                out += L' ';
                out.append(t.substr(i, end - i));
            }
            else
            {
                pendingBreak = !out.empty();
                flush();
                out.append(t.substr(i, end - i));
            }

            // After a line comment, or a comment on a line of its own, the
            // next token starts on a new line.
            if (lineComment || !sameLine)
            {
                pendingBreak = true;
            }
            newlines = 0;
            i = end;
            continue;
        }

        if (c == L'{' || c == L'[')
        {
            flush();
            out += c;
            const wchar_t closer = c == L'{' ? L'}' : L']';

            // Empty containers stay on one line.
            std::size_t k = i + 1;
            while (k < t.size() && IsSpace(t[k]))
            {
                ++k;
            }
            if (k < t.size() && t[k] == closer)
            {
                out += closer;
                i = k + 1;
                anyValue = true;
                if (closers.empty())
                {
                    pendingBreak = true;
                }
                continue;
            }

            closers.push_back(closer);
            pendingBreak = true;
            justOpened = true;
            newlines = 0;
            ++i;
            continue;
        }

        if (c == L'}' || c == L']')
        {
            if (closers.empty() || closers.back() != c)
            {
                return std::nullopt;
            }
            closers.pop_back();
            pendingBreak = true;
            newlines = 0;  // No blank line before a closing bracket.
            justOpened = false;
            flush();
            out += c;
            anyValue = true;
            if (closers.empty())
            {
                pendingBreak = true;  // Several top level values, e.g. JSON Lines.
            }
            ++i;
            continue;
        }

        if (c == L',')
        {
            if (pendingBreak)
            {
                // E.g. "value // comment" with the comma on the next line: the
                // comma must not end up inside the comment.
                flush();
            }
            out += L',';
            pendingBreak = true;
            newlines = 0;
            ++i;
            continue;
        }

        if (c == L':')
        {
            out += L": ";
            newlines = 0;
            ++i;
            continue;
        }

        if (c == L'"' || c == L'\'')
        {
            const std::size_t end = SkipJsonString(t, i);
            if (end == std::wstring_view::npos)
            {
                return std::nullopt;
            }
            flush();
            out.append(t.substr(i, end - i));
            anyValue = true;
            i = end;
            continue;
        }

        // Number, true, false, null or a bare identifier (JSON5).
        std::size_t end = i;
        while (end < t.size() && !IsSpace(t[end]) && std::wstring_view(L",:[]{}\"'/").find(t[end]) == std::wstring_view::npos)
        {
            ++end;
        }
        if (end == i)
        {
            return std::nullopt;
        }
        flush();
        out.append(t.substr(i, end - i));
        anyValue = true;
        i = end;
    }

    if (!closers.empty() || !anyValue)
    {
        return std::nullopt;
    }
    return out;
}

std::optional<std::wstring> FormatXml(std::wstring_view t)
{
    const std::optional<std::vector<XmlNode>> parsed = TokenizeXml(t);
    if (!parsed)
    {
        return std::nullopt;
    }
    const std::vector<XmlNode>& nodes = *parsed;

    // Tags must nest properly.
    std::vector<std::wstring_view> open;
    bool anyElement = false;
    for (const XmlNode& node : nodes)
    {
        if (node.kind == XmlNode::Kind::Open)
        {
            open.push_back(node.name);
            anyElement = true;
        }
        else if (node.kind == XmlNode::Kind::Close)
        {
            if (open.empty() || open.back() != node.name)
            {
                return std::nullopt;
            }
            open.pop_back();
        }
        else if (node.kind == XmlNode::Kind::Empty)
        {
            anyElement = true;
        }
    }
    if (!open.empty() || !anyElement)
    {
        return std::nullopt;
    }

    std::wstring out;
    out.reserve(t.size() + t.size() / 4);
    std::size_t depth = 0;
    auto line = [&](std::wstring_view content)
    {
        if (!out.empty())
        {
            out += kNewLine;
        }
        out.append(depth * kIndent, L' ');
        out.append(content);
    };

    for (std::size_t k = 0; k < nodes.size(); ++k)
    {
        const XmlNode& node = nodes[k];
        switch (node.kind)
        {
        case XmlNode::Kind::Text:
            if (const std::wstring_view text = Trim(node.raw); !text.empty())
            {
                line(text);
            }
            break;

        case XmlNode::Kind::Open:
        {
            // <a>text</a> and <a></a> stay on one line.
            std::size_t next = k + 1;
            std::wstring_view inner;
            if (next < nodes.size() && nodes[next].kind == XmlNode::Kind::Text)
            {
                inner = Trim(nodes[next].raw);
                if (inner.find(L'\n') != std::wstring_view::npos)
                {
                    inner = {};
                }
                else
                {
                    ++next;
                }
            }
            if (next < nodes.size() && nodes[next].kind == XmlNode::Kind::Close && nodes[next].name == node.name &&
                (next == k + 1 || next == k + 2))
            {
                std::wstring combined(node.raw);
                combined += inner;
                combined += nodes[next].raw;
                line(combined);
                k = next;
                break;
            }
            line(node.raw);
            ++depth;
            break;
        }

        case XmlNode::Kind::Close:
            depth = depth > 0 ? depth - 1 : 0;
            line(node.raw);
            break;

        default:
            line(node.raw);
            break;
        }
    }
    return out;
}

namespace
{
    /// @brief Splits @p line at @p delimiter, outside double quotes.
    std::vector<std::wstring_view> SplitOutsideQuotes(std::wstring_view line, wchar_t delimiter)
    {
        std::vector<std::wstring_view> items;
        bool quoted = false;
        std::size_t start = 0;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == L'"')
            {
                quoted = !quoted;
            }
            else if (line[i] == delimiter && !quoted)
            {
                items.push_back(line.substr(start, i + 1 - start));  // with its delimiter
                start = i + 1;
            }
        }
        items.push_back(line.substr(start));
        return items;
    }

    /// @brief Number of items that are not empty once trimmed of blanks and
    ///        the delimiter itself.
    std::size_t CountItems(const std::vector<std::wstring_view>& items, wchar_t delimiter)
    {
        std::size_t count = 0;
        for (std::wstring_view item : items)
        {
            if (!item.empty() && item.back() == delimiter)
            {
                item.remove_suffix(1);
            }
            count += Trim(item).empty() ? 0 : 1;
        }
        return count;
    }

    /// @brief @c true if comma separated items look like a list, not prose:
    ///        short items of a few words, no sentences.
    bool LooksLikeCommaList(std::wstring_view line, const std::vector<std::wstring_view>& items)
    {
        if (line.find(L". ") != std::wstring_view::npos || line.find(L"? ") != std::wstring_view::npos ||
            line.find(L"! ") != std::wstring_view::npos)
        {
            return false;
        }
        for (const std::wstring_view item : items)
        {
            const std::wstring_view trimmed = Trim(item);
            if (trimmed.size() > 80 || std::count(trimmed.begin(), trimmed.end(), L' ') > 3)
            {
                return false;
            }
        }
        return true;
    }
}

std::optional<std::wstring> FormatDelimitedLine(std::wstring_view text)
{
    if (!text.empty() && text.front() == L'\xFEFF')
    {
        text.remove_prefix(1);
    }
    const std::wstring_view line = Trim(text);
    if (line.empty() || line.find_first_of(L"\r\n") != std::wstring_view::npos)
    {
        return std::nullopt;
    }

    constexpr std::size_t kMinItems = 3;
    wchar_t best = 0;
    std::vector<std::wstring_view> bestItems;
    std::size_t bestCount = 0;
    for (const wchar_t delimiter : { L';', L'|', L',' })
    {
        std::vector<std::wstring_view> items = SplitOutsideQuotes(line, delimiter);
        const std::size_t count = CountItems(items, delimiter);
        if (count < kMinItems || count <= bestCount)
        {
            continue;
        }
        if (delimiter == L',' && !LooksLikeCommaList(line, items))
        {
            continue;
        }
        best = delimiter;
        bestItems = std::move(items);
        bestCount = count;
    }
    if (best == 0)
    {
        return std::nullopt;
    }

    std::wstring out;
    out.reserve(line.size() + bestItems.size() * 2);
    for (std::size_t i = 0; i < bestItems.size(); ++i)
    {
        // Blanks after the previous delimiter go; an empty item (";;") stays
        // as a line of its own, the one after the last delimiter does not.
        const std::wstring_view trimmed = Trim(bestItems[i]);
        if (trimmed.empty() && i + 1 == bestItems.size())
        {
            break;
        }
        if (!out.empty())
        {
            out += kNewLine;
        }
        out += trimmed;
    }
    return out;
}

CsvTable ParseCsv(std::wstring_view text, wchar_t delimiter, std::size_t maxRows, std::size_t& totalRows)
{
    CsvTable rows;
    totalRows = 0;

    std::vector<std::wstring> row;
    std::wstring field;
    bool quoted = false;
    bool fieldStarted = false;

    auto endField = [&]
    {
        row.push_back(std::move(field));
        field.clear();
        fieldStarted = false;
    };
    auto endRow = [&]
    {
        endField();
        ++totalRows;
        if (rows.size() < maxRows)
        {
            rows.push_back(std::move(row));
        }
        row.clear();
    };

    std::size_t i = 0;
    if (!text.empty() && text.front() == L'\xFEFF')
    {
        ++i;
    }
    for (; i < text.size(); ++i)
    {
        const wchar_t c = text[i];
        if (quoted)
        {
            if (c == L'"')
            {
                if (i + 1 < text.size() && text[i + 1] == L'"')
                {
                    field += L'"';
                    ++i;
                }
                else
                {
                    quoted = false;
                }
            }
            else
            {
                field += c;
            }
            continue;
        }

        if (c == L'"' && !fieldStarted)
        {
            quoted = true;
            fieldStarted = true;
        }
        else if (c == delimiter)
        {
            endField();
        }
        else if (c == L'\r' || c == L'\n')
        {
            if (c == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n')
            {
                ++i;
            }
            endRow();
        }
        else
        {
            field += c;
            fieldStarted = true;
        }
    }

    // The last row, unless the text ended with a line break.
    if (fieldStarted || !field.empty() || !row.empty())
    {
        endRow();
    }
    return rows;
}
