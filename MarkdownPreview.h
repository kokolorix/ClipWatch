/**
 * @file MarkdownPreview.h
 * @brief Renders Markdown for the preview of clipboard text and .md files.
 *
 * The Markdown is converted to RTF here and laid out by the RichEdit control,
 * like the RTF preview (RtfPreview.h): one continuous page of a fixed width,
 * cut into pictures, black on white like a printout. So ClipWatch needs no
 * Markdown or HTML library and no browser engine.
 *
 * The conversion understands CommonMark with the GitHub extensions people
 * actually write: ATX and Setext headings, paragraphs with hard line breaks,
 * emphasis, strong emphasis and strikethrough, code spans, fenced and
 * indented code blocks, block quotes, nested bullet, ordered and task lists,
 * thematic breaks, tables with column alignment, inline and reference
 * links, autolinks, images (their alt text), HTML entities and a YAML front
 * matter. Raw HTML is not rendered: tags are dropped, their text is kept,
 * @c <br> breaks the line.
 */

#pragma once

#include "PdfPreview.h"
#include <cstddef>
#include <stop_token>
#include <string>
#include <string_view>

/// @brief What MarkdownToRtf found, for the property table.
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
 * Pure text processing without Windows calls. The RTF is plain ASCII;
 * other characters are written as @c \\uN escapes.
 *
 * @param markdown  The Markdown text.
 * @param textWidth Width of the text in twips; table columns and code
 *                  boxes are laid out to fill it.
 * @param[out] stats Receives counts of what was found; may be @c nullptr.
 * @return The RTF document.
 */
[[nodiscard]] std::string MarkdownToRtf(std::wstring_view markdown, long textWidth, MarkdownStats* stats = nullptr);

/**
 * @brief Renders Markdown as pictures of the formatted text.
 *
 * Creates a hidden RichEdit window like RenderRtfPreview, so it must run on
 * a thread that may own windows. The call blocks until it is done.
 *
 * @param markdown The Markdown text.
 * @param stop     Checked between the pictures; those rendered are kept.
 * @return Title and counts for the table; the pictures, or a note why
 *         there are none.
 */
[[nodiscard]] PdfPreview RenderMarkdownPreview(std::wstring_view markdown, std::stop_token stop);
