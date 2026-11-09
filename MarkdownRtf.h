/**
 * @file MarkdownRtf.h
 * @brief Converts Markdown to RTF for the Markdown view (MarkdownView.h).
 *
 * The RichEdit control built into Windows shows the result, so ClipWatch
 * needs no Markdown or HTML library and no browser engine, and the rendered
 * text can be selected and copied like in a browser.
 *
 * The conversion understands CommonMark with the GitHub extensions people
 * actually write: ATX and Setext headings, paragraphs with hard line breaks,
 * emphasis, strong emphasis and strikethrough, code spans, fenced and
 * indented code blocks, block quotes, nested bullet, ordered and task lists,
 * thematic breaks, tables with column alignment, inline and reference
 * links, autolinks, images (their alt text), HTML entities and a YAML front
 * matter. Raw HTML is not rendered: tags are dropped, their text is kept,
 * @c <br> breaks the line.
 *
 * Pure text processing without Windows calls.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

/// @brief Layout and colours of the RTF; colours as COLORREF (0x00BBGGRR).
struct MarkdownStyle
{
    long          textWidth = 9360;      ///< Width of the text in twips; tables, code boxes and rules fill it.
    std::uint32_t text = 0x28231F;       ///< Body text; quotes, code and rules get shades between it and the background.
    std::uint32_t background = 0xFFFFFF; ///< The background the text is shown on.
    std::uint32_t link = 0xDA6909;       ///< Links.
};

/// @brief What MarkdownToRtf found.
struct MarkdownStats
{
    std::wstring title;            ///< Text of the first heading of level 1, else of the first heading.
    std::size_t  headings = 0;     ///< Headings of any level.
    std::size_t  codeBlocks = 0;   ///< Fenced and indented code blocks.
    std::size_t  tables = 0;       ///< GFM tables.
    std::size_t  links = 0;        ///< Inline, reference and autolinks.
    std::size_t  images = 0;       ///< Images, shown by their alt text.
    std::size_t  tasks = 0;        ///< Task list items.
    std::size_t  tasksDone = 0;    ///< Task list items that are checked.
};

/**
 * @brief Converts Markdown to an RTF document for RichEdit.
 *
 * The RTF is plain ASCII; other characters are written as @c \\uN escapes.
 * Links become HYPERLINK fields, which RichEdit shows as links.
 *
 * @param markdown The Markdown text.
 * @param style    Width and colours.
 * @param[out] stats Receives counts of what was found; may be @c nullptr.
 * @return The RTF document.
 */
[[nodiscard]] std::string MarkdownToRtf(std::wstring_view markdown, const MarkdownStyle& style,
                                        MarkdownStats* stats = nullptr);
