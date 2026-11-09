/**
 * @file MediaType.h
 * @brief Recognizes PDF and RTF documents, image formats and SVG by their first bytes.
 *
 * Used where data has no file name to go by: Base64 text on the clipboard,
 * and the MIME type and file extension when data is copied as Base64 or
 * saved.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

/// @brief How ClipWatch shows data of a media type.
enum class MediaKind
{
    Pdf,    ///< Rendered pages, see PdfPreview.h.
    Image,  ///< Decoded with WIC, see ClipboardImage.
    Svg,    ///< Rendered with lunasvg, see SvgPreview.h.
    Rtf,    ///< Rendered pages, see RtfPreview.h.
    Markdown,  ///< Rendered text, see MarkdownPreview.h; recognized as text, not by a signature.
};

/**
 * @brief A recognized format.
 */
struct MediaType
{
    MediaKind      kind;       ///< How it is shown.
    const wchar_t* name;       ///< "PNG image", "PDF document", ...
    const wchar_t* mime;       ///< "image/png", "application/pdf", ...
    const wchar_t* extension;  ///< File extension without the dot.
};

/// Bytes DetectMediaType needs at most for the binary formats. SVG may need
/// more: the XML declaration, comments and a DOCTYPE come before the root
/// element; see CheckSvgMarkup.
inline constexpr std::size_t kMediaSignatureBytes = 32;

/**
 * @brief Recognizes a format by its signature.
 *
 * PDF, RTF, PNG, JPEG, GIF, BMP, WebP, TIFF, ICO, HEIF and AVIF. Short
 * signatures (BMP, ICO) are checked together with header fields, so random
 * data is rarely taken for them. SVG (UTF-8 or ASCII) is recognized when
 * the data reaches its root element, see CheckSvgMarkup.
 *
 * @param data The first bytes, kMediaSignatureBytes are enough.
 * @return The format, or @c nullptr if none is recognized. The pointers
 *         refer to a static table and stay valid.
 */
[[nodiscard]] const MediaType* DetectMediaType(std::span<const std::uint8_t> data) noexcept;

/// @brief Result of CheckSvgMarkup.
enum class SvgCheck
{
    No,        ///< Not SVG: no markup, or another root element.
    Yes,       ///< The root element is <svg>.
    NeedMore,  ///< The text ends before the root element; more may decide.
};

/**
 * @brief Looks whether text is an SVG document.
 *
 * Skips a byte order mark, white space, the XML declaration, processing
 * instructions, comments and a DOCTYPE (with an internal subset), then
 * compares the name of the root element with "svg", also with a namespace
 * prefix ("svg:svg"). Nothing else is parsed, so this is cheap for every
 * clipboard change; HTML with an inline <svg> is no SVG document.
 *
 * @param text The start of the text or the whole text.
 * @return Whether the root element is <svg>.
 */
[[nodiscard]] SvgCheck CheckSvgMarkup(std::string_view text) noexcept;

/// @brief CheckSvgMarkup for UTF-16 text.
[[nodiscard]] SvgCheck CheckSvgMarkup(std::wstring_view text) noexcept;

/// @brief The SVG entry of the format table, for SVG found as text.
[[nodiscard]] const MediaType& SvgMediaType() noexcept;

/// @brief The Markdown entry of the format table, for Markdown found as text.
[[nodiscard]] const MediaType& MarkdownMediaType() noexcept;

/// @brief The RTF entry of the format table, for the clipboard's "Rich Text Format".
[[nodiscard]] const MediaType& RtfMediaType() noexcept;
