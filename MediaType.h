/**
 * @file MediaType.h
 * @brief Recognizes PDF documents and image formats by their first bytes.
 *
 * Used where data has no file name to go by: Base64 text on the clipboard,
 * and the MIME type and file extension when data is copied as Base64 or
 * saved.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

/// @brief How ClipWatch shows data of a media type.
enum class MediaKind
{
    Pdf,    ///< Rendered pages, see PdfPreview.h.
    Image,  ///< Decoded with WIC, see ClipboardImage.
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

/// Bytes DetectMediaType needs at most.
inline constexpr std::size_t kMediaSignatureBytes = 32;

/**
 * @brief Recognizes a format by its signature.
 *
 * PDF, PNG, JPEG, GIF, BMP, WebP, TIFF, ICO, HEIF and AVIF. Short
 * signatures (BMP, ICO) are checked together with header fields, so random
 * data is rarely taken for them.
 *
 * @param data The first bytes, kMediaSignatureBytes are enough.
 * @return The format, or @c nullptr if none is recognized. The pointers
 *         refer to a static table and stay valid.
 */
[[nodiscard]] const MediaType* DetectMediaType(std::span<const std::uint8_t> data) noexcept;
