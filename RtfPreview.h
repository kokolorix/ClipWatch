/**
 * @file RtfPreview.h
 * @brief Renders the first pages of an RTF document for the inspection.
 *
 * Uses the RichEdit control built into Windows (Msftedit.dll, the one
 * WordPad uses), so ClipWatch needs no RTF library of its own. The document
 * is laid out on the paper size and margins it sets (\\paperw, \\margl ...),
 * A4 with Word's default margins otherwise, and each page is drawn with
 * EM_FORMATRANGE at the screen's resolution, like a print preview.
 *
 * RenderRtfContinuous lays a document out without pages instead, for RTF
 * that ClipWatch writes itself (the Markdown preview, MarkdownPreview.h).
 */

#pragma once

#include "PdfPreview.h"
#include <cstdint>
#include <span>
#include <stop_token>

/**
 * @brief Renders up to @p maxPages pages of an RTF document.
 *
 * Creates a hidden RichEdit window, so it must run on a thread that may own
 * windows; it needs no message loop. The call blocks until it is done.
 * A document RichEdit cannot read produces a note instead of pages.
 *
 * @param rtf      The document, as on the clipboard or in the file.
 * @param maxPages Pages to render at most; 0 renders nothing.
 * @param stop     Checked between pages; the pages rendered so far are kept.
 * @return Page count, page size and generator for the table; per page a
 *         note "Page n of m" and the picture (the PdfPreview layout).
 */
[[nodiscard]] PdfPreview RenderRtfPreview(std::span<const std::uint8_t> rtf, unsigned maxPages,
                                          std::stop_token stop);

/**
 * @brief Renders an RTF document as one continuous page of a given width.
 *
 * Like RenderRtfPreview, but without page breaks: the text runs on in
 * pictures of at most a few thousand pixels, each cut off below its last
 * line, so they read as one page. Black on white, at the screen's
 * resolution.
 *
 * @param rtf    The document.
 * @param width  Width of the page in twips, margins included.
 * @param margin Margin around the text in twips.
 * @param stop   Checked between the pictures; those rendered are kept.
 * @return The pictures, or a note why there are none; no properties.
 */
[[nodiscard]] PdfPreview RenderRtfContinuous(std::span<const std::uint8_t> rtf, long width, long margin,
                                             std::stop_token stop);
