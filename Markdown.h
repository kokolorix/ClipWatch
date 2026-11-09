/**
 * @file Markdown.h
 * @brief Converts Markdown to HTML for the preview (WebPreview.h).
 *
 * The conversion understands CommonMark with the GitHub extensions people
 * actually write: ATX and Setext headings, paragraphs with hard line breaks,
 * emphasis, strong emphasis and strikethrough, code spans, fenced and
 * indented code blocks, block quotes, nested bullet, ordered and task lists,
 * thematic breaks, tables with column alignment, inline and reference
 * links, autolinks, images, HTML entities and a YAML front matter. HTML
 * blocks and inline tags are passed through as written, so a README's
 * centred logo looks as on GitHub.
 *
 * The output is the body of a document, structured as GitHub's renderer
 * does it, so GitHub's style sheet fits. Pure text processing without
 * Windows calls.
 */

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

/// @brief What MarkdownToHtml found.
struct MarkdownStats
{
    std::wstring title;            ///< Text of the first heading of level 1, else of the first heading.
    std::size_t  headings = 0;     ///< Headings of any level.
    std::size_t  codeBlocks = 0;   ///< Fenced and indented code blocks.
    std::size_t  tables = 0;       ///< GFM tables.
    std::size_t  links = 0;        ///< Inline, reference and autolinks.
    std::size_t  images = 0;       ///< Images.
    std::size_t  tasks = 0;        ///< Task list items.
    std::size_t  tasksDone = 0;    ///< Task list items that are checked.
};

/**
 * @brief Highlights a code block: returns its HTML (escaped, with spans), or
 *        an empty string to have it escaped as plain text.
 *
 * Arguments: the code, and the language named after the opening fence
 * ("cpp", "json" ...), empty if none.
 */
using MarkdownHighlighter = std::function<std::wstring(std::wstring_view code, std::wstring_view language)>;

/**
 * @brief Converts Markdown to an HTML fragment.
 *
 * @param markdown  The Markdown text.
 * @param highlight Colours code blocks; may be empty.
 * @param[out] stats Receives counts of what was found; may be @c nullptr.
 * @return The HTML for the document's body.
 */
[[nodiscard]] std::wstring MarkdownToHtml(std::wstring_view markdown, const MarkdownHighlighter& highlight = {},
                                          MarkdownStats* stats = nullptr);
