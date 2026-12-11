/**
 * @file ContentView.cpp
 * @brief Implementation of ContentView.
 */

#include "pch.h"
#include "ContentView.h"
#include "Formatter.h"
#include "SvgPreview.h"
#include "Theme.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cwctype>
#include <iterator>
#include <string>

namespace
{
    /// Space between the label and the value column of a property table.
    constexpr int kColumnGap = 16;

    /// Space between two rows of a property table.
    constexpr int kRowGap = 2;

    /// Horizontal space between a table cell's border and its text.
    constexpr int kCellPadding = 6;

    /// Vertical space between a table cell's border and its text.
    constexpr int kCellVerticalPadding = 2;

    /// Rows a CSV table shows; beyond that the raw text is the better view.
    constexpr std::size_t kMaxTableRows = 2000;

    /// Characters measured per GetTextExtentExPointW call.
    constexpr std::size_t kMeasureChunk = 1024;

    /// "No image selected".
    constexpr std::size_t kNoBlock = static_cast<std::size_t>(-1);

    /// Longest edge a zoomed image may get, in pixels.
    constexpr double kMaxImageEdge = 1 << 20;

    /// Pictures from SVG are rendered at most this large; beyond, they are enlarged.
    constexpr double kMaxSharpPixels = 16.0 * 1024 * 1024;

    /// @brief A line may be broken after this character.
    bool IsBreakAfter(wchar_t c) noexcept
    {
        return c == L' ' || c == L'\t' || c == L'-' || c == L'\\' || c == L'/' || c == L',' || c == L';';
    }

    /**
     * @brief Caret positions of a run of text.
     *
     * Tabs advance to the next multiple of @p tabWidth. Measuring stops at
     * the first character that would end beyond @p maxWidth, but always
     * takes at least one character, so wrapping makes progress.
     *
     * @param hdc      Device context with the font selected.
     * @param text     First character.
     * @param count    Number of characters.
     * @param tabWidth Tab stop distance in pixels.
     * @param maxWidth Available width.
     * @param[out] xs  Caret position after each measured character.
     * @return Number of characters that fit.
     */
    std::size_t Measure(HDC hdc, const wchar_t* text, std::size_t count, int tabWidth, int maxWidth,
                        std::vector<int>& xs)
    {
        xs.clear();

        thread_local std::vector<int> extents;
        int x = 0;
        std::size_t i = 0;
        while (i < count)
        {
            if (text[i] == L'\t')
            {
                const int next = (x / tabWidth + 1) * tabWidth;
                if (next > maxWidth && i > 0)
                {
                    return i;
                }
                x = next;
                xs.push_back(x);
                ++i;
                continue;
            }

            std::size_t end = i;
            while (end < count && text[end] != L'\t' && end - i < kMeasureChunk)
            {
                ++end;
            }

            const int length = static_cast<int>(end - i);
            extents.resize(static_cast<std::size_t>(length));
            SIZE size{};
            if (!GetTextExtentExPointW(hdc, text + i, length, 0, nullptr, extents.data(), &size))
            {
                TEXTMETRICW metrics{};
                GetTextMetricsW(hdc, &metrics);
                for (int k = 0; k < length; ++k)
                {
                    extents[static_cast<std::size_t>(k)] = (k + 1) * std::max(1L, metrics.tmAveCharWidth);
                }
            }

            for (int k = 0; k < length; ++k)
            {
                const int caret = x + extents[static_cast<std::size_t>(k)];
                if (caret > maxWidth && i + static_cast<std::size_t>(k) > 0)
                {
                    return i + static_cast<std::size_t>(k);
                }
                xs.push_back(caret);
            }

            x += extents[static_cast<std::size_t>(length - 1)];
            i = end;
        }
        return count;
    }

    /// @brief Converts lone CR or LF to CRLF, the clipboard convention.
    std::wstring NormalizeLineEnds(const std::wstring& text)
    {
        std::wstring result;
        result.reserve(text.size() + text.size() / 32);
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            const wchar_t c = text[i];
            if (c == L'\r')
            {
                result += L"\r\n";
                if (i + 1 < text.size() && text[i + 1] == L'\n')
                {
                    ++i;
                }
            }
            else if (c == L'\n')
            {
                result += L"\r\n";
            }
            else
            {
                result += c;
            }
        }
        return result;
    }

    /// @brief Selectable text of a table: tab separated, CRLF between rows.
    std::wstring JoinTable(const std::vector<std::vector<std::wstring>>& rows)
    {
        std::wstring text;
        for (std::size_t r = 0; r < rows.size(); ++r)
        {
            if (r > 0)
            {
                text += L"\r\n";
            }
            for (std::size_t c = 0; c < rows[r].size(); ++c)
            {
                if (c > 0)
                {
                    text += L'\t';
                }
                text += rows[r][c];
            }
        }
        return text;
    }

    /// @brief Mixes two colours; @p percent of @p b.
    COLORREF Mix(COLORREF a, COLORREF b, int percent) noexcept
    {
        auto channel = [&](int x, int y) { return static_cast<BYTE>((x * (100 - percent) + y * percent) / 100); };
        return RGB(channel(GetRValue(a), GetRValue(b)), channel(GetGValue(a), GetGValue(b)),
                   channel(GetBValue(a), GetBValue(b)));
    }

    /// Character classes for word selection.
    int CharacterClass(wchar_t c) noexcept
    {
        if (c == L'\r' || c == L'\n') return 0;
        if (std::iswspace(c))         return 1;
        if (std::iswalnum(c) || c == L'_') return 2;
        return 3;
    }
}

ContentBlock ContentBlock::MakeText(Style style, std::wstring text)
{
    ContentBlock block;
    block.style = style;
    block.text = std::move(text);
    return block;
}

ContentBlock ContentBlock::MakeCode(Style style, std::wstring text, Language language)
{
    ContentBlock block = MakeText(style, std::move(text));
    block.plainStyle = style;
    block.code = true;
    block.language = language;
    return block;
}

ContentBlock ContentBlock::MakeProperties(std::vector<Property> properties)
{
    ContentBlock block;
    block.style = Style::Properties;
    block.properties = std::move(properties);
    return block;
}

ContentBlock ContentBlock::MakeImage(ClipboardImage image, std::shared_ptr<const SvgDocument> vector)
{
    ContentBlock block;
    block.style = Style::Image;
    block.image = std::move(image);
    block.vector = std::move(vector);
    return block;
}

ContentView::~ContentView()
{
    DeleteFonts();
}

void ContentView::DeleteFonts() noexcept
{
    for (HFONT* font : { &m_textFont, &m_headingFont, &m_noteFont, &m_monospaceFont, &m_monospaceItalicFont })
    {
        if (*font != nullptr)
        {
            DeleteObject(*font);
            *font = nullptr;
        }
    }
}

void ContentView::UpdateFonts()
{
    DeleteFonts();

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
    {
        GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(metrics.lfMessageFont), &metrics.lfMessageFont);
    }

    LOGFONTW font = metrics.lfMessageFont;
    m_textFont = CreateFontIndirectW(&font);

    font.lfWeight = FW_BOLD;
    m_headingFont = CreateFontIndirectW(&font);

    font.lfWeight = FW_NORMAL;
    font.lfItalic = TRUE;
    m_noteFont = CreateFontIndirectW(&font);

    font.lfItalic = FALSE;
    font.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    wcscpy_s(font.lfFaceName, L"Consolas");
    m_monospaceFont = CreateFontIndirectW(&font);

    font.lfItalic = TRUE;
    m_monospaceItalicFont = CreateFontIndirectW(&font);
}

HFONT ContentView::FontFor(ContentBlock::Style style) const noexcept
{
    HFONT font = nullptr;
    switch (style)
    {
    case ContentBlock::Style::Heading:   font = m_headingFont;   break;
    case ContentBlock::Style::Note:      font = m_noteFont;      break;
    case ContentBlock::Style::Monospace: font = m_monospaceFont; break;
    default:                             font = m_textFont;      break;
    }
    return font != nullptr ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

void ContentView::BuildText(std::size_t block)
{
    const ContentBlock& source = m_blocks[block];
    std::wstring& text = m_texts[block];

    switch (source.style)
    {
    case ContentBlock::Style::Image:
        text.clear();
        break;

    case ContentBlock::Style::Properties:
        text.clear();
        for (std::size_t row = 0; row < source.properties.size(); ++row)
        {
            if (row > 0)
            {
                text += L"\r\n";
            }
            text += source.properties[row].first;
            text += L'\t';
            text += source.properties[row].second;
        }
        break;

    default:
        text = source.text;
        break;
    }
}

void ContentView::Replace(std::size_t first, std::vector<ContentBlock>&& blocks)
{
    Splice(first, m_blocks.size(), std::move(blocks));
}

void ContentView::Splice(std::size_t first, std::size_t count, std::vector<ContentBlock>&& blocks)
{
    first = std::min(first, m_blocks.size());
    count = std::min(count, m_blocks.size() - first);

    // New content is detected afresh.
    if (first == 0 && count == m_blocks.size())
    {
        m_languageOverride.reset();
    }

    const auto at = [first](auto& list) { return list.begin() + static_cast<std::ptrdiff_t>(first); };
    const auto length = static_cast<std::ptrdiff_t>(count);
    m_blocks.erase(at(m_blocks), at(m_blocks) + length);
    m_texts.erase(at(m_texts), at(m_texts) + length);
    m_runs.erase(at(m_runs), at(m_runs) + length);

    const auto inserted = static_cast<std::ptrdiff_t>(blocks.size());
    m_blocks.insert(at(m_blocks), std::make_move_iterator(blocks.begin()), std::make_move_iterator(blocks.end()));
    m_texts.insert(at(m_texts), blocks.size(), std::wstring());
    m_runs.insert(at(m_runs), blocks.size(), std::vector<SyntaxRun>());
    for (std::size_t i = first; i < first + static_cast<std::size_t>(inserted); ++i)
    {
        BuildText(i);
        ApplyLanguage(i);
    }
    blocks.clear();

    UpdateHostedBlock();
    ClearSelection();

    // Stale until the next Layout call; painting checks the sizes match.
    m_placements.clear();
    m_height = 0;
}

void ContentView::ApplyLanguage(std::size_t block)
{
    ContentBlock& content = m_blocks[block];
    if (!content.code)
    {
        return;
    }

    const Language language = m_languageOverride.value_or(content.language);
    content.cells.clear();
    m_runs[block].clear();
    m_texts[block] = content.text;

    if (m_formatting && language == Language::Csv)
    {
        std::size_t total = 0;
        content.cells = ParseCsv(content.text, GuessCsvDelimiter(content.text), kMaxTableRows, total);
        if (!content.cells.empty())
        {
            if (total > content.cells.size())
            {
                const std::size_t more = total - content.cells.size();
                content.cells.push_back({ L"... " + std::to_wstring(more) +
                                          L" more rows; switch Format off to see them all" });
            }
            content.style = ContentBlock::Style::Table;
            m_texts[block] = JoinTable(content.cells);
            return;
        }
    }

    if (m_formatting && (language == Language::Json || language == Language::Xml))
    {
        // Text that is not well formed stays as it is.
        if (std::optional<std::wstring> formatted = language == Language::Json ? FormatJson(content.text)
                                                                               : FormatXml(content.text))
        {
            m_texts[block] = std::move(*formatted);
        }
    }

    if (m_formatting && language == Language::None)
    {
        // One long line of delimited items, e.g. a PATH: one item per line.
        if (std::optional<std::wstring> formatted = FormatDelimitedLine(content.text))
        {
            m_texts[block] = std::move(*formatted);
        }
    }

    // Code reads better in a fixed pitch font, and the italic variant of
    // Consolas has the same advances, so the measured positions still hold.
    content.style = language != Language::None ? ContentBlock::Style::Monospace : content.plainStyle;
    m_runs[block] = Highlight(m_texts[block], language);
}

void ContentView::SetFormatting(bool formatting)
{
    if (m_formatting == formatting)
    {
        return;
    }

    m_formatting = formatting;
    for (std::size_t i = 0; i < m_blocks.size(); ++i)
    {
        ApplyLanguage(i);
    }

    UpdateHostedBlock();
    ClearSelection();
    m_placements.clear();
    m_height = 0;
}

int ContentView::LayoutTable(HDC hdc, std::size_t block, int top, Placement& place) const
{
    const std::vector<std::vector<std::wstring>>& rows = m_blocks[block].cells;

    std::size_t columns = 0;
    for (const auto& row : rows)
    {
        columns = std::max(columns, row.size());
    }
    if (columns == 0)
    {
        return 0;
    }

    TEXTMETRICW metrics{};
    GetTextMetricsW(hdc, &metrics);
    const int minimum = 3 * std::max(1L, metrics.tmAveCharWidth) + 2 * kCellPadding;

    // Natural width: the widest line of any cell in the column, measured like
    // the layout measures it (tabs included). Without word wrap the cells
    // keep this width, so every line has to fit, not just the first one.
    std::vector<int> widths(columns, minimum);
    std::vector<int> xs;
    for (const auto& row : rows)
    {
        for (std::size_t c = 0; c < row.size(); ++c)
        {
            const std::wstring& cell = row[c];
            std::size_t start = 0;
            while (start <= cell.size())
            {
                std::size_t stop = cell.find_first_of(L"\r\n", start);
                if (stop == std::wstring::npos)
                {
                    stop = cell.size();
                }
                if (stop > start)
                {
                    Measure(hdc, cell.data() + start, stop - start, place.tabWidth, INT_MAX, xs);
                    if (!xs.empty())
                    {
                        widths[c] = std::max(widths[c], xs.back() + 2 * kCellPadding);
                    }
                }
                start = stop + ((stop + 1 < cell.size() && cell[stop] == L'\r' && cell[stop + 1] == L'\n') ? 2 : 1);
            }
        }
    }

    // Too wide: narrow columns keep their width, the wide ones share the rest.
    // Without word wrap the table keeps its natural width and scrolls.
    int total = 0;
    for (const int width : widths)
    {
        total += width;
    }
    if (total > m_width && m_wordWrap)
    {
        std::vector<std::size_t> order(columns);
        for (std::size_t c = 0; c < columns; ++c)
        {
            order[c] = c;
        }
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return widths[a] < widths[b]; });

        int remaining = m_width;
        std::size_t left = columns;
        for (const std::size_t c : order)
        {
            const int fair = remaining / static_cast<int>(left);
            widths[c] = std::min(widths[c], std::max(fair, minimum));
            remaining -= widths[c];
            --left;
        }
    }

    place.columns.assign(1, 0);
    for (const int width : widths)
    {
        place.columns.push_back(place.columns.back() + width);
    }

    // Cells in the order of the selectable text: tab between cells, CRLF
    // between rows.
    int y = top;
    std::size_t offset = 0;
    for (const auto& row : rows)
    {
        int bottom = y + place.lineHeight + 2 * kCellVerticalPadding;
        for (std::size_t c = 0; c < row.size(); ++c)
        {
            const std::size_t end = offset + row[c].size();
            const int textBottom = LayoutPiece(hdc, block, offset, end, place.columns[c] + kCellPadding,
                                               widths[c] - 2 * kCellPadding, y + kCellVerticalPadding, place,
                                               m_wordWrap);
            bottom = std::max(bottom, textBottom + kCellVerticalPadding);
            offset = end + 1;
        }
        offset = (row.empty() ? offset : offset - 1) + 2;
        place.rowBottoms.push_back(bottom);
        y = bottom;
    }
    return y - top;
}

void ContentView::SetLanguageOverride(std::optional<Language> language)
{
    m_languageOverride = language;
    for (std::size_t i = 0; i < m_blocks.size(); ++i)
    {
        ApplyLanguage(i);
    }

    UpdateHostedBlock();
    ClearSelection();
    m_placements.clear();
    m_height = 0;
}

void ContentView::SetCodeHosting(bool hosting)
{
    if (m_hosting != hosting)
    {
        m_hosting = hosting;
        UpdateHostedBlock();
        m_placements.clear();
        m_height = 0;
    }
}

void ContentView::UpdateHostedBlock()
{
    m_hosted = kNoBlock;
    if (!m_hosting)
    {
        return;
    }

    // Exactly one text or code block, not shown as a table.
    for (std::size_t i = 0; i < m_blocks.size(); ++i)
    {
        if (m_blocks[i].code && m_blocks[i].style != ContentBlock::Style::Table)
        {
            if (m_hosted != kNoBlock)
            {
                m_hosted = kNoBlock;
                return;
            }
            m_hosted = i;
        }
    }
}

const std::wstring& ContentView::HostedText() const
{
    static const std::wstring empty;
    return m_hosted < m_texts.size() ? m_texts[m_hosted] : empty;
}

Language ContentView::HostedLanguage() const noexcept
{
    return m_hosted < m_blocks.size() ? m_languageOverride.value_or(m_blocks[m_hosted].language) : Language::None;
}

const std::vector<SyntaxRun>& ContentView::HostedRuns() const
{
    static const std::vector<SyntaxRun> empty;
    return m_hosted < m_runs.size() ? m_runs[m_hosted] : empty;
}

bool ContentView::HasVisibleBlocks() const noexcept
{
    return m_blocks.size() > (m_hosted < m_blocks.size() ? 1u : 0u);
}

Language ContentView::DetectedLanguage() const noexcept
{
    for (const ContentBlock& block : m_blocks)
    {
        if (block.code)
        {
            return block.language;
        }
    }
    return Language::None;
}

bool ContentView::HasCode() const noexcept
{
    return std::any_of(m_blocks.begin(), m_blocks.end(), [](const ContentBlock& block) { return block.code; });
}

int ContentView::LayoutPiece(HDC hdc, std::size_t block, std::size_t begin, std::size_t end,
                             int x, int width, int y, Placement& place, bool wrap) const
{
    const std::wstring& text = m_texts[block];
    width = std::max(width, 1);

    // Without wrapping a line takes as much room as it needs.
    const int available = wrap ? width : INT_MAX / 2;

    int lineY = y;
    std::vector<int> xs;
    auto addLine = [&](std::size_t start, std::size_t length)
    {
        int lineWidth = width;
        if (!wrap)
        {
            const int measured = xs.empty() || length == 0 ? 0 : xs[length - 1];
            lineWidth = std::max(width, measured);
            place.right = std::max(place.right, x + measured);
        }
        place.lines.push_back(Line{ start, length, x, lineWidth, lineY });
        lineY += place.lineHeight;
    };

    if (begin >= end)
    {
        addLine(begin, 0);
        return lineY;
    }

    std::size_t position = begin;
    while (position < end)
    {
        std::size_t paragraphEnd = position;
        while (paragraphEnd < end && text[paragraphEnd] != L'\r' && text[paragraphEnd] != L'\n')
        {
            ++paragraphEnd;
        }

        if (paragraphEnd == position)
        {
            addLine(position, 0);
        }

        std::size_t lineStart = position;
        while (lineStart < paragraphEnd)
        {
            const std::size_t fit = Measure(hdc, text.data() + lineStart, paragraphEnd - lineStart,
                                            place.tabWidth, available, xs);
            std::size_t lineEnd = lineStart + fit;

            if (lineEnd < paragraphEnd)
            {
                if (text[lineEnd] == L' ')
                {
                    // Blanks at the break hang beyond the edge.
                    while (lineEnd < paragraphEnd && text[lineEnd] == L' ')
                    {
                        ++lineEnd;
                    }
                }
                else
                {
                    for (std::size_t candidate = lineEnd; candidate > lineStart + 1; --candidate)
                    {
                        if (IsBreakAfter(text[candidate - 1]))
                        {
                            lineEnd = candidate;
                            break;
                        }
                    }
                }
            }

            addLine(lineStart, lineEnd - lineStart);
            lineStart = lineEnd;
        }

        position = paragraphEnd;
        if (position < end)
        {
            position += (text[position] == L'\r' && position + 1 < end && text[position + 1] == L'\n') ? 2 : 1;
        }
    }

    return lineY;
}

void ContentView::Layout(HDC hdc, int width)
{
    m_width = std::max(1, width);
    m_placements.assign(m_blocks.size(), Placement{});

    HGDIOBJ previousFont = SelectObject(hdc, FontFor(ContentBlock::Style::Text));

    TEXTMETRICW metrics{};
    if (GetTextMetricsW(hdc, &metrics))
    {
        m_lineHeight = std::max(1L, metrics.tmHeight + metrics.tmExternalLeading);
    }

    const int blockGap = std::max(4, m_lineHeight / 3);
    const int sectionGap = m_lineHeight + blockGap;

    int y = 0;
    bool first = true;
    for (std::size_t i = 0; i < m_blocks.size(); ++i)
    {
        const ContentBlock& block = m_blocks[i];
        Placement& place = m_placements[i];

        // The block CodeWindow shows takes no room here.
        if (i == m_hosted)
        {
            place.top = y;
            continue;
        }

        if (!first)
        {
            y += block.style == ContentBlock::Style::Heading ? sectionGap : blockGap;
        }
        first = false;
        place.top = y;

        if (block.style == ContentBlock::Style::Image)
        {
            if (m_imageZoom > 0.0 && !block.image.Empty())
            {
                const SIZE size = block.image.Size();
                place.imageSize = { std::max(1L, std::lround(size.cx * m_imageZoom)),
                                    std::max(1L, std::lround(size.cy * m_imageZoom)) };
                place.right = place.imageSize.cx;  // may be wider than the window
            }
            else
            {
                place.imageSize = block.image.FitToWidth(m_width);
            }
            place.height = place.imageSize.cy;
            y += place.height;
            continue;
        }

        SelectObject(hdc, FontFor(block.style));
        TEXTMETRICW blockMetrics{};
        GetTextMetricsW(hdc, &blockMetrics);
        place.lineHeight = std::max(1L, blockMetrics.tmHeight + blockMetrics.tmExternalLeading);
        place.tabWidth = std::max(1L, blockMetrics.tmAveCharWidth) *
                         (block.style == ContentBlock::Style::Monospace ? 4 : 8);

        if (block.style == ContentBlock::Style::Table)
        {
            place.height = LayoutTable(hdc, i, y, place);
        }
        else if (block.style == ContentBlock::Style::Properties)
        {
            // The label column is as wide as the widest label, but never takes
            // more than 40 % of the width away from the values.
            int widest = 0;
            for (const auto& [label, value] : block.properties)
            {
                SIZE extent{};
                GetTextExtentPoint32W(hdc, label.c_str(), static_cast<int>(label.size()), &extent);
                widest = std::max(widest, static_cast<int>(extent.cx));
            }
            const int labelWidth = std::min(widest + kColumnGap, m_width * 2 / 5);

            int rowTop = y;
            std::size_t rowStart = 0;
            for (const auto& [label, value] : block.properties)
            {
                const std::size_t labelEnd = rowStart + label.size();
                const std::size_t valueStart = labelEnd + 1;
                const std::size_t valueEnd = valueStart + value.size();

                const int labelBottom = LayoutPiece(hdc, i, rowStart, labelEnd, 0,
                                                    labelWidth - kColumnGap, rowTop, place);
                const int valueBottom = LayoutPiece(hdc, i, valueStart, valueEnd, labelWidth,
                                                    m_width - labelWidth, rowTop, place);

                rowTop = std::max(labelBottom, valueBottom) + kRowGap;
                rowStart = valueEnd + 2;
            }
            place.height = rowTop - y;
        }
        else
        {
            // Paths in headings always wrap; they are part of the frame.
            const bool wrap = m_wordWrap || block.style == ContentBlock::Style::Heading;
            place.height = LayoutPiece(hdc, i, 0, m_texts[i].size(), 0, m_width, y, place, wrap) - y;
        }

        y += place.height;
    }

    SelectObject(hdc, previousFont);
    m_height = y;

    m_contentWidth = m_width;
    for (const Placement& place : m_placements)
    {
        m_contentWidth = std::max(m_contentWidth, place.right);
        if (!place.columns.empty())
        {
            m_contentWidth = std::max(m_contentWidth, place.columns.back());
        }
    }
}

void ContentView::SetWordWrap(bool wrap)
{
    m_wordWrap = wrap;

    // The text stays the same, so the selection survives.
    m_placements.clear();
    m_height = 0;
}

std::pair<TextPosition, TextPosition> ContentView::Ordered() const noexcept
{
    return m_anchor <= m_caret ? std::pair{ m_anchor, m_caret } : std::pair{ m_caret, m_anchor };
}

std::pair<std::size_t, std::size_t> ContentView::SelectionIn(std::size_t block) const noexcept
{
    const auto [first, last] = Ordered();
    if (first == last || block < first.block || block > last.block)
    {
        return { 0, 0 };
    }

    const std::size_t from = block == first.block ? first.offset : 0;
    // Past the end: the selection continues into the next block.
    const std::size_t to = block == last.block ? last.offset : m_texts[block].size() + 1;
    return { from, to };
}

void ContentView::SetImageZoom(double zoom)
{
    if (!(zoom > 0.0) || !std::isfinite(zoom))
    {
        m_imageZoom = 0.0;
        return;
    }

    double largest = 1.0;
    for (const ContentBlock& block : m_blocks)
    {
        if (block.style == ContentBlock::Style::Image && !block.image.Empty())
        {
            largest = std::max({ largest, static_cast<double>(block.image.Size().cx),
                                 static_cast<double>(block.image.Size().cy) });
        }
    }
    m_imageZoom = std::clamp(zoom, kMinImageZoom, std::max(kMinImageZoom, std::min(kMaxImageZoom, kMaxImageEdge / largest)));
}

bool ContentView::HasImages() const noexcept
{
    return FirstImage() != nullptr;
}

std::optional<std::size_t> ContentView::ImageNear(POINT point) const
{
    std::optional<std::size_t> nearest;
    long distance = LONG_MAX;
    for (std::size_t i = 0; i < m_blocks.size() && i < m_placements.size(); ++i)
    {
        if (m_blocks[i].style != ContentBlock::Style::Image || m_blocks[i].image.Empty() || i == m_hosted)
        {
            continue;
        }
        const RECT display = ImageRect(i);
        const long away = point.y < display.top ? display.top - point.y
                        : point.y >= display.bottom ? point.y - display.bottom + 1
                                                    : 0;
        if (away < distance)
        {
            distance = away;
            nearest = i;
        }
    }
    return nearest;
}

RECT ContentView::ImageBounds(std::size_t block) const
{
    return block < m_placements.size() ? ImageRect(block) : RECT{};
}

double ContentView::DisplayScale(std::size_t block) const
{
    if (block >= m_blocks.size() || block >= m_placements.size() || m_blocks[block].image.Empty())
    {
        return 1.0;
    }
    const LONG width = m_placements[block].imageSize.cx;
    return width > 0 ? static_cast<double>(width) / m_blocks[block].image.Size().cx : 1.0;
}

namespace
{
    /// @brief Size to render a picture from SVG at for a display size: that
    ///        size, or less when it is huge; {0, 0} when the picture as it is fits.
    SIZE SharpSize(const ContentBlock& block, SIZE display) noexcept
    {
        const SIZE base = block.image.Size();
        if (display.cx <= 0 || display.cy <= 0 || (display.cx == base.cx && display.cy == base.cy))
        {
            return {};
        }
        const double pixels = static_cast<double>(display.cx) * display.cy;
        if (pixels > kMaxSharpPixels)
        {
            const double scale = std::sqrt(kMaxSharpPixels / pixels);
            display = { std::max(1L, static_cast<LONG>(display.cx * scale)),
                        std::max(1L, static_cast<LONG>(display.cy * scale)) };
        }
        return display;
    }
}

bool ContentView::NeedsSharpImages() const
{
    for (std::size_t i = 0; i < m_blocks.size() && i < m_placements.size(); ++i)
    {
        const ContentBlock& block = m_blocks[i];
        if (block.style != ContentBlock::Style::Image || block.vector == nullptr)
        {
            continue;
        }
        const SIZE want = SharpSize(block, m_placements[i].imageSize);
        const SIZE have = block.sharp.Size();
        if (want.cx != have.cx || want.cy != have.cy)
        {
            return true;
        }
    }
    return false;
}

bool ContentView::UpdateSharpImages()
{
    bool changed = false;
    for (std::size_t i = 0; i < m_blocks.size() && i < m_placements.size(); ++i)
    {
        ContentBlock& block = m_blocks[i];
        if (block.style != ContentBlock::Style::Image || block.vector == nullptr)
        {
            continue;
        }
        const SIZE want = SharpSize(block, m_placements[i].imageSize);
        const SIZE have = block.sharp.Size();
        if (want.cx == have.cx && want.cy == have.cy)
        {
            continue;
        }
        if (want.cx == 0)
        {
            block.sharp.Reset();
        }
        else
        {
            // Rendered upright, then turned like the picture. On failure
            // (memory) the enlarged picture is shown, which is still correct.
            const bool across = block.quarterTurns % 2 != 0;
            ClipboardImage rendered = block.vector->Render(static_cast<int>(across ? want.cy : want.cx),
                                                           static_cast<int>(across ? want.cx : want.cy));
            block.sharp = block.quarterTurns != 0 && !rendered.Empty() ? rendered.Rotated(block.quarterTurns)
                                                                       : std::move(rendered);
        }
        changed = true;
    }
    return changed;
}

bool ContentView::RotateImage(std::size_t index, int quarterTurns)
{
    const int turns = ((quarterTurns % 4) + 4) % 4;
    if (index >= m_blocks.size() || turns == 0)
    {
        return false;
    }
    ContentBlock& block = m_blocks[index];
    if (block.style != ContentBlock::Style::Image || block.image.Empty())
    {
        return false;
    }

    ClipboardImage turned = block.image.Rotated(turns);
    if (turned.Empty())
    {
        return false;  // out of memory: the picture stays as it is
    }

    // The selection turns with the picture: clockwise, (x, y) in a W x H
    // picture goes to (H - y, x).
    if (index == m_imageBlock && HasImageSelection())
    {
        RECT area = m_imageSelection;
        LONG height = block.image.Size().cy;
        LONG width = block.image.Size().cx;
        for (int turn = 0; turn < turns; ++turn)
        {
            area = RECT{ height - area.bottom, area.left, height - area.top, area.right };
            std::swap(width, height);
        }
        m_imageSelection = area;
    }

    block.image = std::move(turned);
    block.quarterTurns = (block.quarterTurns + turns) % 4;

    // The picture rendered from SVG turns along until UpdateSharpImages
    // renders it anew; dropped if memory runs out.
    if (!block.sharp.Empty())
    {
        block.sharp = block.sharp.Rotated(turns);
    }

    // Stale until the next Layout call, as after Splice.
    m_placements.clear();
    m_height = 0;
    return true;
}

RECT ContentView::ImageRect(std::size_t block) const
{
    const Placement& place = m_placements[block];
    return RECT{ 0, place.top, place.imageSize.cx, place.top + place.imageSize.cy };
}

POINT ContentView::ImagePoint(std::size_t block, POINT point) const
{
    if (block >= m_blocks.size() || block >= m_placements.size())
    {
        return {};
    }

    const RECT display = ImageRect(block);
    const SIZE size = m_blocks[block].image.Size();
    const int displayWidth = display.right - display.left;
    const int displayHeight = display.bottom - display.top;
    if (displayWidth <= 0 || displayHeight <= 0)
    {
        return {};
    }

    const LONG x = MulDiv(point.x - display.left, size.cx, displayWidth);
    const LONG y = MulDiv(point.y - display.top, size.cy, displayHeight);
    return POINT{ std::clamp(x, 0L, size.cx), std::clamp(y, 0L, size.cy) };
}

std::size_t ContentView::OffsetInLine(HDC hdc, std::size_t block, const Line& line, int x) const
{
    const Placement& place = m_placements[block];

    std::vector<int> xs;
    Measure(hdc, m_texts[block].data() + line.start, line.length, place.tabWidth, INT_MAX, xs);

    const int relative = x - line.x;
    for (std::size_t k = 0; k < xs.size(); ++k)
    {
        const int left = k == 0 ? 0 : xs[k - 1];
        if (relative < (left + xs[k]) / 2)
        {
            return line.start + k;
        }
    }
    return line.start + line.length;
}

ContentView::Hit ContentView::HitTest(HDC hdc, POINT point) const
{
    Hit hit;
    if (m_blocks.empty() || m_placements.size() != m_blocks.size())
    {
        return hit;
    }

    // The block whose area, extended to the middle of the gaps, holds the point.
    std::size_t index = 0;
    for (; index < m_blocks.size(); ++index)
    {
        const Placement& place = m_placements[index];
        const int bottom = place.top + place.height;
        const int nextTop = index + 1 < m_blocks.size() ? m_placements[index + 1].top : INT_MAX / 2;
        if (point.y < bottom + (nextTop - bottom) / 2)
        {
            break;
        }
    }
    index = std::min(index, m_blocks.size() - 1);

    const ContentBlock& block = m_blocks[index];
    const Placement& place = m_placements[index];

    if (block.style == ContentBlock::Style::Image)
    {
        const RECT display = ImageRect(index);
        if (PtInRect(&display, point))
        {
            hit.kind = HitKind::Image;
            hit.imageBlock = index;
            hit.imagePoint = ImagePoint(index, point);
        }
        hit.position = { index, 0 };
        return hit;
    }

    if (place.lines.empty())
    {
        hit.position = { index, 0 };
        return hit;
    }

    // Above the first or below the last block: start or end of the text.
    if (point.y < place.top && index == 0)
    {
        hit.position = { index, 0 };
        return hit;
    }
    if (point.y >= place.top + place.height && index + 1 == m_blocks.size())
    {
        hit.position = { index, m_texts[index].size() };
        return hit;
    }

    const Line* best = nullptr;
    if (block.style != ContentBlock::Style::Properties && block.style != ContentBlock::Style::Table)
    {
        // A single column: the lines are sorted by y.
        auto next = std::upper_bound(place.lines.begin(), place.lines.end(), point.y,
                                     [](int y, const Line& line) { return y < line.y; });
        best = next == place.lines.begin() ? &place.lines.front() : &*std::prev(next);
    }
    else
    {
        long long bestScore = LLONG_MAX;
        for (const Line& line : place.lines)
        {
            const int dy = point.y < line.y ? line.y - point.y
                         : point.y >= line.y + place.lineHeight ? point.y - line.y - place.lineHeight + 1 : 0;
            const int dx = point.x < line.x ? line.x - point.x
                         : point.x >= line.x + line.width ? point.x - line.x - line.width + 1 : 0;
            const long long score = static_cast<long long>(dy) * 100000 + dx;
            if (score < bestScore)
            {
                bestScore = score;
                best = &line;
            }
        }
    }

    HGDIOBJ previousFont = SelectObject(hdc, FontFor(block.style));
    hit.position = { index, OffsetInLine(hdc, index, *best, point.x) };
    SelectObject(hdc, previousFont);

    if (point.y >= best->y && point.y < best->y + place.lineHeight &&
        point.x >= best->x && point.x < best->x + best->width)
    {
        hit.kind = HitKind::Text;
    }
    return hit;
}

void ContentView::SetTextSelection(TextPosition anchor, TextPosition caret)
{
    m_imageBlock = kNoBlock;
    m_imageSelection = {};
    m_anchor = anchor;
    m_caret = caret;
}

void ContentView::SelectWord(TextPosition at)
{
    if (at.block >= m_texts.size() || m_texts[at.block].empty())
    {
        return;
    }

    const std::wstring& text = m_texts[at.block];
    const std::size_t offset = std::min(at.offset, text.size() - 1);
    const int kind = CharacterClass(text[offset]);

    std::size_t begin = offset;
    std::size_t end = offset + 1;
    if (kind == 1 || kind == 2)
    {
        while (begin > 0 && CharacterClass(text[begin - 1]) == kind)
        {
            --begin;
        }
        while (end < text.size() && CharacterClass(text[end]) == kind)
        {
            ++end;
        }
    }
    else if (kind == 0)
    {
        end = begin;  // Line break: nothing to select.
    }

    SetTextSelection({ at.block, begin }, { at.block, end });
}

void ContentView::SelectAll()
{
    if (m_blocks.empty())
    {
        ClearSelection();
        return;
    }
    SetTextSelection({ 0, 0 }, { m_blocks.size() - 1, m_texts.back().size() });
}

void ContentView::SetImageSelection(std::size_t block, POINT from, POINT to)
{
    m_anchor = m_caret = {};
    m_imageBlock = block;
    m_imageSelection = RECT{ std::min(from.x, to.x), std::min(from.y, to.y),
                             std::max(from.x, to.x), std::max(from.y, to.y) };
}

void ContentView::ClearSelection()
{
    m_anchor = m_caret = {};
    m_imageBlock = kNoBlock;
    m_imageSelection = {};
}

bool ContentView::HasImageSelection() const noexcept
{
    return m_imageBlock < m_blocks.size() &&
           m_imageSelection.right > m_imageSelection.left &&
           m_imageSelection.bottom > m_imageSelection.top;
}

std::wstring ContentView::SelectedText() const
{
    const auto [first, last] = Ordered();
    if (first == last)
    {
        return {};
    }

    std::wstring result;
    bool any = false;
    for (std::size_t block = first.block; block <= last.block && block < m_texts.size(); ++block)
    {
        const std::wstring& text = m_texts[block];
        const std::size_t from = std::min(block == first.block ? first.offset : 0, text.size());
        const std::size_t to = std::min(block == last.block ? last.offset : text.size(), text.size());
        if (m_blocks[block].style == ContentBlock::Style::Image || block == m_hosted || from >= to)
        {
            continue;
        }

        if (any)
        {
            result += L"\r\n";
        }
        result += text.substr(from, to - from);
        any = true;
    }
    return NormalizeLineEnds(result);
}

ClipboardImage ContentView::SelectedImage() const
{
    if (!HasImageSelection())
    {
        return {};
    }
    return m_blocks[m_imageBlock].image.Crop(m_imageSelection);
}

void ContentView::PaintLine(HDC hdc, std::size_t block, const Placement& place, const Line& line, POINT origin,
                            COLORREF colour, bool active) const
{
    const wchar_t* chars = m_texts[block].data() + line.start;

    std::vector<int> xs;
    Measure(hdc, chars, line.length, place.tabWidth, INT_MAX, xs);

    const int left = origin.x + line.x;
    const int top = origin.y + line.y;

    const std::vector<SyntaxRun>& runs = m_runs[block];
    const bool italicAvailable = m_blocks[block].style == ContentBlock::Style::Monospace &&
                                 m_monospaceItalicFont != nullptr;

    // Segments end at tabs and at highlighting boundaries. Each is drawn at
    // its measured position; the same positions are used again for the
    // selected part, so nothing shifts.
    auto drawRuns = [&](const RECT* clip, bool selected)
    {
        HGDIOBJ baseFont = GetCurrentObject(hdc, OBJ_FONT);

        // First run that ends after the start of the line.
        auto run = std::lower_bound(runs.begin(), runs.end(), line.start,
                                    [](const SyntaxRun& candidate, std::size_t position)
                                    { return candidate.start + candidate.length <= position; });

        std::size_t i = 0;
        while (i < line.length)
        {
            if (chars[i] == L'\t')
            {
                ++i;
                continue;
            }

            const std::size_t absolute = line.start + i;
            while (run != runs.end() && run->start + run->length <= absolute)
            {
                ++run;
            }

            TokenKind kind = TokenKind::Plain;
            std::size_t limit = line.length;
            if (run != runs.end())
            {
                if (run->start <= absolute)
                {
                    kind = run->kind;
                    limit = std::min<std::size_t>(limit, run->start + run->length - line.start);
                }
                else
                {
                    limit = std::min<std::size_t>(limit, run->start - line.start);
                }
            }

            std::size_t end = i;
            while (end < limit && chars[end] != L'\t')
            {
                ++end;
            }

            if (!selected)
            {
                SetTextColor(hdc, kind == TokenKind::Plain ? colour : TokenColour(kind));
            }
            SelectObject(hdc, italicAvailable && TokenItalic(kind) ? m_monospaceItalicFont : baseFont);

            const int x = left + (i == 0 ? 0 : xs[i - 1]);
            ExtTextOutW(hdc, x, top, clip != nullptr ? ETO_CLIPPED : 0, clip, chars + i,
                        static_cast<UINT>(end - i), nullptr);
            i = end;
        }

        SelectObject(hdc, baseFont);
    };

    SetTextColor(hdc, colour);
    drawRuns(nullptr, false);

    const auto [selectionStart, selectionEnd] = SelectionIn(block);
    const std::size_t lineEnd = line.start + line.length;
    if (selectionStart >= selectionEnd || selectionEnd <= line.start || selectionStart > lineEnd)
    {
        return;
    }

    auto caretX = [&](std::size_t offset)
    {
        const std::size_t k = std::clamp(offset, line.start, lineEnd) - line.start;
        return k == 0 ? 0 : xs[k - 1];
    };

    int x0 = caretX(selectionStart);
    int x1 = caretX(selectionEnd);
    if (selectionEnd > lineEnd)
    {
        // The line break is selected as well.
        x1 += std::max(3, place.lineHeight / 4);
    }
    if (x1 <= x0)
    {
        return;
    }

    RECT highlight{ left + x0, top, left + x1, top + place.lineHeight };
    const Palette& colours = Theme::Colors();
    FillRect(hdc, &highlight, Theme::Brush(active ? colours.selection : colours.inactiveSelection));
    SetTextColor(hdc, active ? colours.selectionText : colours.inactiveSelectionText);
    drawRuns(&highlight, true);
}

void ContentView::Paint(HDC hdc, POINT origin, const RECT& clip, bool active) const
{
    if (m_placements.size() != m_blocks.size())
    {
        return;
    }

    const int sectionGap = m_lineHeight + std::max(4, m_lineHeight / 3);

    HGDIOBJ previousFont = SelectObject(hdc, FontFor(ContentBlock::Style::Text));
    const int previousMode = SetBkMode(hdc, TRANSPARENT);
    const Palette& colours = Theme::Colors();
    const COLORREF previousColour = SetTextColor(hdc, colours.text);

    for (std::size_t i = 0; i < m_blocks.size(); ++i)
    {
        const ContentBlock& block = m_blocks[i];
        const Placement& place = m_placements[i];

        const int top = origin.y + place.top;
        const int bottom = top + place.height;

        // The separator above a heading lives in the gap before the block.
        if (bottom < clip.top - sectionGap)
        {
            continue;
        }
        if (top - sectionGap > clip.bottom)
        {
            break;
        }

        if (block.style == ContentBlock::Style::Heading && i > 0)
        {
            RECT line{ origin.x, top - sectionGap / 2, origin.x + m_width, top - sectionGap / 2 + 1 };
            FillRect(hdc, &line, Theme::Brush(colours.shadow));
        }

        if (block.style == ContentBlock::Style::Image)
        {
            if (place.imageSize.cy <= 0)
            {
                continue;
            }

            RECT display = ImageRect(i);
            OffsetRect(&display, origin.x, origin.y);
            // A picture from SVG at the display size if rendered yet; else
            // the picture scaled, raster images enlarged with visible pixels.
            const ClipboardImage& source = block.sharp.Empty() ? block.image : block.sharp;
            const bool pixelated = block.vector == nullptr && display.right - display.left > source.Size().cx;
            source.Draw(hdc, display, pixelated);

            if (i == m_imageBlock && HasImageSelection())
            {
                const SIZE size = block.image.Size();
                const int width = display.right - display.left;
                const int height = display.bottom - display.top;
                RECT frame{ display.left + MulDiv(m_imageSelection.left, width, size.cx),
                            display.top + MulDiv(m_imageSelection.top, height, size.cy),
                            display.left + MulDiv(m_imageSelection.right, width, size.cx),
                            display.top + MulDiv(m_imageSelection.bottom, height, size.cy) };
                frame.right = std::max(frame.right, frame.left + 1);
                frame.bottom = std::max(frame.bottom, frame.top + 1);

                // Black and white dots stay visible on any picture.
                HPEN pen = CreatePen(PS_DOT, 1, RGB(0, 0, 0));
                HGDIOBJ previousPen = SelectObject(hdc, pen);
                HGDIOBJ previousBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
                SetBkMode(hdc, OPAQUE);
                const COLORREF previousBack = SetBkColor(hdc, RGB(255, 255, 255));
                Rectangle(hdc, frame.left, frame.top, frame.right, frame.bottom);
                SetBkColor(hdc, previousBack);
                SetBkMode(hdc, TRANSPARENT);
                SelectObject(hdc, previousBrush);
                SelectObject(hdc, previousPen);
                DeleteObject(pen);

                // Size of the selection in image pixels.
                const std::wstring label = std::to_wstring(m_imageSelection.right - m_imageSelection.left) +
                                           L" \u00D7 " +
                                           std::to_wstring(m_imageSelection.bottom - m_imageSelection.top);
                SelectObject(hdc, FontFor(ContentBlock::Style::Text));
                SIZE extent{};
                GetTextExtentPoint32W(hdc, label.c_str(), static_cast<int>(label.size()), &extent);
                RECT box{ frame.left + 1, frame.top + 1, frame.left + 1 + extent.cx + 6, frame.top + 1 + extent.cy + 2 };
                FillRect(hdc, &box, Theme::Brush(colours.infoBack));
                SetTextColor(hdc, colours.infoText);
                TextOutW(hdc, box.left + 3, box.top + 1, label.c_str(), static_cast<int>(label.size()));
            }
            continue;
        }

        SelectObject(hdc, FontFor(block.style));
        const COLORREF textColour = block.style == ContentBlock::Style::Note ? colours.grayText : colours.text;
        const COLORREF labelColour = colours.grayText;

        auto visible = [&](const Line& line)
        {
            const int lineTop = origin.y + line.y;
            return lineTop + place.lineHeight >= clip.top && lineTop <= clip.bottom;
        };

        if (block.style == ContentBlock::Style::Table && place.columns.size() > 1)
        {
            // Header background and grid, only for the visible rows.
            const COLORREF window = colours.window;
            const COLORREF ink = colours.text;
            HBRUSH gridBrush = CreateSolidBrush(Mix(window, ink, 20));
            HBRUSH headerBrush = CreateSolidBrush(Mix(window, ink, 7));

            const int left = origin.x;
            const int right = origin.x + place.columns.back();
            int rowTop = top;
            for (std::size_t r = 0; r < place.rowBottoms.size(); ++r)
            {
                const int rowBottom = origin.y + place.rowBottoms[r];
                if (rowBottom >= clip.top && rowTop <= clip.bottom)
                {
                    if (r == 0)
                    {
                        RECT header{ left, rowTop, right, rowBottom };
                        FillRect(hdc, &header, headerBrush);
                        RECT border{ left, rowTop, right, rowTop + 1 };
                        FillRect(hdc, &border, gridBrush);
                    }
                    RECT below{ left, rowBottom - 1, right, rowBottom };
                    FillRect(hdc, &below, gridBrush);
                    for (const int x : place.columns)
                    {
                        RECT separator{ origin.x + x, rowTop, origin.x + x + 1, rowBottom };
                        if (x == place.columns.back())
                        {
                            OffsetRect(&separator, -1, 0);
                        }
                        FillRect(hdc, &separator, gridBrush);
                    }
                }
                if (rowTop > clip.bottom)
                {
                    break;
                }
                rowTop = rowBottom;
            }

            DeleteObject(headerBrush);
            DeleteObject(gridBrush);

            for (const Line& line : place.lines)
            {
                if (visible(line))
                {
                    PaintLine(hdc, i, place, line, origin, textColour, active);
                }
            }
        }
        else if (block.style == ContentBlock::Style::Properties)
        {
            for (const Line& line : place.lines)
            {
                if (visible(line))
                {
                    PaintLine(hdc, i, place, line, origin, line.x == 0 ? labelColour : textColour, active);
                }
            }
        }
        else
        {
            // Single column, sorted by y: start at the first visible line.
            auto line = std::lower_bound(place.lines.begin(), place.lines.end(), clip.top - origin.y,
                                         [&](const Line& candidate, int y)
                                         { return candidate.y + place.lineHeight < y; });
            for (; line != place.lines.end() && origin.y + line->y <= clip.bottom; ++line)
            {
                PaintLine(hdc, i, place, *line, origin, textColour, active);
            }
        }
    }

    SetTextColor(hdc, previousColour);
    SetBkMode(hdc, previousMode);
    SelectObject(hdc, previousFont);
}

const ClipboardImage* ContentView::FirstImage() const noexcept
{
    for (const ContentBlock& block : m_blocks)
    {
        if (block.style == ContentBlock::Style::Image && !block.image.Empty())
        {
            return &block.image;
        }
    }
    return nullptr;
}
