/**
 * @file ContentView.cpp
 * @brief Implementation of ContentView.
 */

#include "pch.h"
#include "ContentView.h"
#include <algorithm>
#include <climits>
#include <cwctype>
#include <string>

namespace
{
    /// Space between the label and the value column of a property table.
    constexpr int kColumnGap = 16;

    /// Space between two rows of a property table.
    constexpr int kRowGap = 2;

    /// Characters measured per GetTextExtentExPointW call.
    constexpr std::size_t kMeasureChunk = 1024;

    /// "No image selected".
    constexpr std::size_t kNoBlock = static_cast<std::size_t>(-1);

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

ContentBlock ContentBlock::MakeProperties(std::vector<Property> properties)
{
    ContentBlock block;
    block.style = Style::Properties;
    block.properties = std::move(properties);
    return block;
}

ContentBlock ContentBlock::MakeImage(ClipboardImage image)
{
    ContentBlock block;
    block.style = Style::Image;
    block.image = std::move(image);
    return block;
}

ContentView::~ContentView()
{
    DeleteFonts();
}

void ContentView::DeleteFonts() noexcept
{
    for (HFONT* font : { &m_textFont, &m_headingFont, &m_noteFont, &m_monospaceFont })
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
    first = std::min(first, m_blocks.size());
    m_blocks.erase(m_blocks.begin() + static_cast<std::ptrdiff_t>(first), m_blocks.end());
    m_texts.resize(first);

    for (ContentBlock& block : blocks)
    {
        m_blocks.push_back(std::move(block));
        m_texts.emplace_back();
        BuildText(m_blocks.size() - 1);
    }
    blocks.clear();

    ClearSelection();

    // Stale until the next Layout call; painting checks the sizes match.
    m_placements.clear();
    m_height = 0;
}

int ContentView::LayoutPiece(HDC hdc, std::size_t block, std::size_t begin, std::size_t end,
                             int x, int width, int y, Placement& place) const
{
    const std::wstring& text = m_texts[block];
    width = std::max(width, 1);

    int lineY = y;
    auto addLine = [&](std::size_t start, std::size_t length)
    {
        place.lines.push_back(Line{ start, length, x, width, lineY });
        lineY += place.lineHeight;
    };

    if (begin >= end)
    {
        addLine(begin, 0);
        return lineY;
    }

    std::vector<int> xs;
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
                                            place.tabWidth, width, xs);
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
    for (std::size_t i = 0; i < m_blocks.size(); ++i)
    {
        const ContentBlock& block = m_blocks[i];
        Placement& place = m_placements[i];

        if (i > 0)
        {
            y += block.style == ContentBlock::Style::Heading ? sectionGap : blockGap;
        }
        place.top = y;

        if (block.style == ContentBlock::Style::Image)
        {
            place.imageSize = block.image.FitToWidth(m_width);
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

        if (block.style == ContentBlock::Style::Properties)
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
            place.height = LayoutPiece(hdc, i, 0, m_texts[i].size(), 0, m_width, y, place) - y;
        }

        y += place.height;
    }

    SelectObject(hdc, previousFont);
    m_height = y;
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
    if (block.style != ContentBlock::Style::Properties)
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
        if (m_blocks[block].style == ContentBlock::Style::Image || from >= to)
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

    // Runs between tabs are drawn at their measured positions; the same
    // positions are used again for the selected part, so nothing shifts.
    auto drawRuns = [&](const RECT* clip)
    {
        std::size_t i = 0;
        while (i < line.length)
        {
            if (chars[i] == L'\t')
            {
                ++i;
                continue;
            }
            std::size_t end = i;
            while (end < line.length && chars[end] != L'\t')
            {
                ++end;
            }
            const int x = left + (i == 0 ? 0 : xs[i - 1]);
            ExtTextOutW(hdc, x, top, clip != nullptr ? ETO_CLIPPED : 0, clip, chars + i,
                        static_cast<UINT>(end - i), nullptr);
            i = end;
        }
    };

    SetTextColor(hdc, colour);
    drawRuns(nullptr);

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
    FillRect(hdc, &highlight, GetSysColorBrush(active ? COLOR_HIGHLIGHT : COLOR_BTNFACE));
    SetTextColor(hdc, GetSysColor(active ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT));
    drawRuns(&highlight);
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
    const COLORREF previousColour = SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));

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
            FillRect(hdc, &line, GetSysColorBrush(COLOR_3DSHADOW));
        }

        if (block.style == ContentBlock::Style::Image)
        {
            if (place.imageSize.cy <= 0)
            {
                continue;
            }

            RECT display = ImageRect(i);
            OffsetRect(&display, origin.x, origin.y);
            block.image.Draw(hdc, display);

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
                FillRect(hdc, &box, GetSysColorBrush(COLOR_INFOBK));
                SetTextColor(hdc, GetSysColor(COLOR_INFOTEXT));
                TextOutW(hdc, box.left + 3, box.top + 1, label.c_str(), static_cast<int>(label.size()));
            }
            continue;
        }

        SelectObject(hdc, FontFor(block.style));
        const COLORREF textColour = GetSysColor(block.style == ContentBlock::Style::Note ? COLOR_GRAYTEXT
                                                                                          : COLOR_WINDOWTEXT);
        const COLORREF labelColour = GetSysColor(COLOR_GRAYTEXT);

        auto visible = [&](const Line& line)
        {
            const int lineTop = origin.y + line.y;
            return lineTop + place.lineHeight >= clip.top && lineTop <= clip.bottom;
        };

        if (block.style == ContentBlock::Style::Properties)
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
