/**
 * @file PdfPreview.h
 * @brief Renders the first pages of a PDF file for the file inspection.
 *
 * Uses the PDF renderer built into Windows (Windows.Data.Pdf, Windows 10 and
 * later) through C++/WinRT, so ClipWatch needs no PDF library of its own.
 * Each page is rendered to PNG in memory and decoded into a ClipboardImage
 * like any other picture.
 */

#pragma once

#include "ContentView.h"
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <stop_token>
#include <vector>

/**
 * @brief "210 x 297 mm (595 x 842 pt), A4 portrait": a page size with the
 *        name of a common paper size, if it is one.
 */
[[nodiscard]] std::wstring FormatPageSize(double widthMm, double heightMm);

/// Upper bound for ViewSettings::pdfPreviewPages: a rendered page takes about 5 MB.
inline constexpr unsigned kMaxPdfPreviewPages = 20;

/**
 * @brief Result of rendering a PDF file.
 */
struct PdfPreview
{
    std::vector<ContentBlock::Property> properties;  ///< Page count, page size, protection; for the file's table.
    std::vector<ContentBlock>           blocks;      ///< Per page a note "Page n of m" and the picture.
};

/**
 * @brief Renders up to @p maxPages pages of a PDF file.
 *
 * The rendering runs on a short-lived thread of its own in the
 * multi-threaded apartment, because the WinRT calls are waited for
 * synchronously, which is not allowed in the single-threaded apartment of
 * the inspection thread. The call blocks until it is done.
 *
 * Password protected or damaged files produce no pages but a note saying
 * why; nothing is thrown.
 *
 * @param path       The PDF file.
 * @param maxPages   Pages to render at most; 0 renders nothing.
 * @param background Colour transparent image areas are blended with.
 * @param stop       Checked between pages; the pages rendered so far are kept.
 * @return Properties and blocks to show.
 */
[[nodiscard]] PdfPreview RenderPdfPreview(const std::filesystem::path& path, unsigned maxPages,
                                          COLORREF background, std::stop_token stop);

/**
 * @brief Renders up to @p maxPages pages of a PDF document held in memory,
 *        e.g. decoded from Base64 text; otherwise like the file variant.
 *
 * @param data The document; copied, so it may go away after the call.
 */
[[nodiscard]] PdfPreview RenderPdfPreview(std::span<const std::uint8_t> data, unsigned maxPages,
                                          COLORREF background, std::stop_token stop);
