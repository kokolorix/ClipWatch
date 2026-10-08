/**
 * @file ContentView.cpp
 * @brief Implementation of ContentView.
 */

#include "pch.h"
#include "ContentView.h"
#include <algorithm>

namespace
{
    /// Flags shared by all word wrapped text styles.
    constexpr UINT kWrapFlags = DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS;

    /// Flags of a heading: one line, a long path loses its middle part.
    constexpr UINT kHeadingFlags = DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_PATH_ELLIPSIS;

    /// Space between the label and the value column of a property table.
    constexpr int kColumnGap = 16;

    /// Space between two rows of a property table.
    constexpr int kRowGap = 2;

    /// Tab width in average characters, per style.
    int TabLength(ContentBlock::Style style)
    {
        return style == ContentBlock::Style::Monospace ? 4 : 8;
    }

    /**
     * @brief Draws or measures text with DrawTextExW.
     *
     * @param hdc   Device context with the font selected.
     * @param text  Text to draw.
     * @param rect  Target; with @c DT_CALCRECT it receives the needed size.
     * @param flags DrawText flags.
     * @param tab   Tab width in average characters.
     */
    void DrawTextBlock(HDC hdc, const std::wstring& text, RECT& rect, UINT flags, int tab)
    {
        DRAWTEXTPARAMS params{};
        params.cbSize     = sizeof(params);
        params.iTabLength = tab;

        // Without DT_MODIFYSTRING the buffer is only read.
        DrawTextExW(hdc, const_cast<LPWSTR>(text.c_str()), static_cast<int>(text.size()),
                    &rect, flags, &params);
    }

    /// @brief Height of @p text word wrapped at @p width.
    int MeasureWrapped(HDC hdc, const std::wstring& text, int width, UINT flags, int tab)
    {
        if (text.empty())
        {
            return 0;
        }

        RECT rect{ 0, 0, std::max(1, width), 0 };
        DrawTextBlock(hdc, text, rect, flags | DT_CALCRECT, tab);
        return rect.bottom - rect.top;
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

void ContentView::Replace(std::size_t first, std::vector<ContentBlock>&& blocks)
{
    m_blocks.erase(m_blocks.begin() + static_cast<std::ptrdiff_t>(std::min(first, m_blocks.size())),
                   m_blocks.end());
    for (ContentBlock& block : blocks)
    {
        m_blocks.push_back(std::move(block));
    }
    blocks.clear();

    // Stale until the next Layout call; painting checks the sizes match.
    m_placements.clear();
    m_height = 0;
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

        SelectObject(hdc, FontFor(block.style));

        switch (block.style)
        {
        case ContentBlock::Style::Heading:
            place.height = MeasureWrapped(hdc, block.text, m_width, kHeadingFlags, 8);
            break;

        case ContentBlock::Style::Image:
            place.imageSize = block.image.FitToWidth(m_width);
            place.height = place.imageSize.cy;
            break;

        case ContentBlock::Style::Properties:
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
            place.labelWidth = std::min(widest + kColumnGap, m_width * 2 / 5);

            const int labelWidth = place.labelWidth - kColumnGap;
            const int valueWidth = m_width - place.labelWidth;

            place.rowHeights.reserve(block.properties.size());
            for (const auto& [label, value] : block.properties)
            {
                const int rowHeight = std::max({ m_lineHeight,
                                                 MeasureWrapped(hdc, label, labelWidth, kWrapFlags, 8),
                                                 MeasureWrapped(hdc, value, valueWidth, kWrapFlags, 8) });
                place.rowHeights.push_back(rowHeight);
                place.height += rowHeight + kRowGap;
            }
            break;
        }

        default:
            place.height = MeasureWrapped(hdc, block.text, m_width, kWrapFlags, TabLength(block.style));
            break;
        }

        y += place.height;
    }

    SelectObject(hdc, previousFont);
    m_height = y;
}

void ContentView::Paint(HDC hdc, POINT origin, const RECT& clip) const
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

        SelectObject(hdc, FontFor(block.style));
        SetTextColor(hdc, GetSysColor(block.style == ContentBlock::Style::Note ? COLOR_GRAYTEXT
                                                                                : COLOR_WINDOWTEXT));

        RECT rect{ origin.x, top, origin.x + m_width, bottom };

        switch (block.style)
        {
        case ContentBlock::Style::Heading:
            if (i > 0)
            {
                RECT line{ origin.x, top - sectionGap / 2, origin.x + m_width, top - sectionGap / 2 + 1 };
                FillRect(hdc, &line, GetSysColorBrush(COLOR_3DSHADOW));
            }
            DrawTextBlock(hdc, block.text, rect, kHeadingFlags, 8);
            break;

        case ContentBlock::Style::Image:
            if (place.imageSize.cy > 0)
            {
                RECT image{ origin.x, top, origin.x + place.imageSize.cx, top + place.imageSize.cy };
                block.image.Draw(hdc, image);
            }
            break;

        case ContentBlock::Style::Properties:
        {
            int rowTop = top;
            for (std::size_t row = 0; row < block.properties.size() && row < place.rowHeights.size(); ++row)
            {
                const int rowBottom = rowTop + place.rowHeights[row];
                if (rowBottom >= clip.top && rowTop <= clip.bottom)
                {
                    const auto& [label, value] = block.properties[row];

                    RECT labelRect{ origin.x, rowTop, origin.x + place.labelWidth - kColumnGap, rowBottom };
                    SetTextColor(hdc, GetSysColor(COLOR_GRAYTEXT));
                    DrawTextBlock(hdc, label, labelRect, kWrapFlags, 8);

                    RECT valueRect{ origin.x + place.labelWidth, rowTop, origin.x + m_width, rowBottom };
                    SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
                    DrawTextBlock(hdc, value, valueRect, kWrapFlags, 8);
                }
                rowTop = rowBottom + kRowGap;
            }
            break;
        }

        default:
            DrawTextBlock(hdc, block.text, rect, kWrapFlags, TabLength(block.style));
            break;
        }
    }

    SetTextColor(hdc, previousColour);
    SetBkMode(hdc, previousMode);
    SelectObject(hdc, previousFont);
}
