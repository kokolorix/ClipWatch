/**
 * @file FileInspector.h
 * @brief Describes files copied to the clipboard, e.g. in Explorer.
 *
 * Explorer puts copied or cut files on the clipboard as @c CF_HDROP, a list
 * of paths. For each of them the inspector produces content blocks:
 *
 * - Image files (anything an installed WIC codec decodes): the picture,
 *   plus dimensions, pixel format, codec and resolution.
 * - Text files (detected by content, not by extension): the text, plus
 *   encoding and line endings. Long files are shown in part.
 * - RTF files (detected by "{\\rtf", not by extension): the first pages as
 *   pictures (RtfPreview.h), page count and size; as text with the page
 *   preview off.
 * - SVG files (detected by the root element, not by extension): the
 *   rendered picture (SvgPreview.h), its size, then the source as text.
 * - Markdown files (by the extension, or detected for text files without
 *   a known one): the rendered text (MarkdownPreview.h), then the source.
 * - PDF files: in addition to what follows, the page count, the page size
 *   and the first pages as pictures (PdfPreview.h).
 * - Everything else: path, shell type, timestamps, attributes, the format
 *   recognized from the file signature (with details for executables,
 *   ELF, ZIP based formats, WAV and MP4/HEIF containers), version resources,
 *   for ZIP archives (also docx, xlsx, jar, ...) the tree of folders and files,
 *   all viewable shell properties and a hex dump of the first bytes.
 * - Folders: path, timestamps, attributes, the number of entries, the total
 *   size and the tree of subfolders and files (links are not followed).
 */

#pragma once

#include "ContentView.h"
#include "MediaType.h"
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Files currently on the clipboard.
 */
struct ClipboardFiles
{
    std::vector<std::filesystem::path> paths;  ///< Files and folders, in clipboard order.
    bool cut = false;                          ///< @c true if they were cut rather than copied.
    const wchar_t* source = L"CF_HDROP";       ///< Format the list came from, for the log.

    /// Entries without a local file, as they were on the clipboard: Visual
    /// Studio projrefs without a path (a project relative to the solution, a
    /// virtual folder), or VS Code URIs of remote or deleted files.
    std::vector<std::wstring> unresolved;

    /// @brief Returns @c true if the clipboard holds no files.
    [[nodiscard]] bool Empty() const noexcept { return paths.empty(); }
};

/**
 * @brief Returns @c true if the clipboard offers a file list that
 *        GetClipboardFiles reads; does not open the clipboard.
 */
[[nodiscard]] bool ClipboardHasFiles() noexcept;

/**
 * @brief Reads the file list from the clipboard, which must already be open.
 *
 * Explorer's @c CF_HDROP is preferred. Without it, the formats Visual
 * Studio's Solution Explorer puts there are read: CF_VSREFPROJECTITEMS and
 * CF_VSSTGPROJECTITEMS for files, CF_VSREFPROJECTS and CF_VSSTGPROJECTS for
 * whole projects. They hold a @c DROPFILES list of projrefs,
 * "{project GUID}|project file|item"; the last part that is an absolute
 * path of an existing file or folder is taken. Finally VS Code's Explorer
 * format "code/file-list" (and "text/uri-list"): UTF-8 text with one
 * file:// URI per line.
 *
 * Quick enough for the UI thread: only the paths are read, the files are not
 * touched.
 *
 * @return The files, empty if the clipboard holds none.
 */
[[nodiscard]] ClipboardFiles GetClipboardFiles();

/**
 * @brief Inspects files and turns the findings into content blocks.
 *
 * Reads the files, so it belongs on a worker thread; COM must be initialized
 * there (apartment threaded, for the shell property handlers). The first
 * twenty files are described in detail, any further ones only by path.
 *
 * @param files      Files to inspect.
 * @param background      Colour transparent image areas are blended with.
 * @param pdfPreviewPages Pages of a PDF file shown as pictures at most;
 *                        0 shows none.
 * @param stop            Aborts the inspection between files and in long
 *                        loops; the partial result is returned.
 * @return The blocks to display.
 */
[[nodiscard]] std::vector<ContentBlock> InspectFiles(const ClipboardFiles& files, COLORREF background,
                                                     unsigned pdfPreviewPages, std::stop_token stop);

/**
 * @brief A PDF document or an image found Base64 encoded in the clipboard
 *        text, or clipboard text that is an SVG or Markdown document itself.
 */
struct TextData
{
    const MediaType*          type = nullptr;  ///< The recognized format; @c nullptr if none was found.
    std::vector<std::uint8_t> data;            ///< The decoded data; for SVG text the text as UTF-8; RTF as on the clipboard.
    std::size_t               textLength = 0;  ///< Characters of the clipboard text.
    std::wstring              excerpt;         ///< Start of the text, for display; for SVG text all of it.
    bool                      base64 = true;   ///< @c false if the text is the document (SVG markup).

    /// @brief Returns @c true if nothing was found.
    [[nodiscard]] bool Empty() const noexcept { return type == nullptr || data.empty(); }
};

/**
 * @brief Decodes clipboard text that is a Base64 encoded PDF or image, or
 *        takes text that is SVG markup.
 *
 * Only the first characters are decoded and compared with the signatures of
 * MediaType.h before the whole text is, so this is cheap enough for every
 * clipboard change. What the decoder tolerates is described in Base64.h.
 * Base64 encoded SVG is recognized too (data:image/svg+xml;base64,...).
 * SVG markup is recognized by its root element, see CheckSvgMarkup.
 *
 * @param text The clipboard text.
 * @return The data, empty if the text is neither.
 */
[[nodiscard]] TextData FindDataInText(std::wstring_view text);

/**
 * @brief Takes clipboard text that is Markdown for the preview.
 *
 * Markdown is recognized by DetectLanguage (headings, fenced code, lists,
 * links, tables ...), so ordinary prose stays text.
 *
 * @param text The clipboard text.
 * @return The text (base64 @c false; data as UTF-8, excerpt all of it),
 *         empty if it is no Markdown.
 */
[[nodiscard]] TextData MarkdownFromText(std::wstring_view text);

/**
 * @brief Takes the clipboard's "Rich Text Format" for the preview.
 *
 * @param rtf  The format's data, as GetClipboardRtf returns it.
 * @param text The clipboard text, the same content as plain text; its start
 *             is shown below the pages.
 * @return The document (base64 @c false), empty if @p rtf is no RTF.
 */
[[nodiscard]] TextData RtfFromClipboard(std::vector<std::uint8_t> rtf, std::wstring_view text);

/**
 * @brief Describes data found by FindDataInText: sizes, format details, the
 *        first pages or the picture, and the start of the text. For SVG
 *        markup and Markdown the picture comes first and the whole text
 *        follows as code.
 *
 * Renders PDF pages, so it belongs on a worker thread like InspectFiles; COM
 * must be initialized there.
 *
 * @param data            The data.
 * @param background      Colour transparent image areas are blended with.
 * @param pdfPreviewPages Pages of a PDF shown as pictures at most.
 * @param stop            Checked between pages.
 * @return The blocks to display.
 */
[[nodiscard]] std::vector<ContentBlock> InspectTextData(const TextData& data, COLORREF background,
                                                        unsigned pdfPreviewPages, std::stop_token stop);
