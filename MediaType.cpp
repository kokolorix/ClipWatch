/**
 * @file MediaType.cpp
 * @brief Implementation of the format recognition by signature.
 */

#include "pch.h"
#include "MediaType.h"
#include <cstring>
#include <string_view>

namespace
{
    constexpr MediaType kPdf  { MediaKind::Pdf,   L"PDF document", L"application/pdf", L"pdf" };
    constexpr MediaType kPng  { MediaKind::Image, L"PNG image",    L"image/png",       L"png" };
    constexpr MediaType kJpeg { MediaKind::Image, L"JPEG image",   L"image/jpeg",      L"jpg" };
    constexpr MediaType kGif  { MediaKind::Image, L"GIF image",    L"image/gif",       L"gif" };
    constexpr MediaType kBmp  { MediaKind::Image, L"Bitmap image", L"image/bmp",       L"bmp" };
    constexpr MediaType kWebp { MediaKind::Image, L"WebP image",   L"image/webp",      L"webp" };
    constexpr MediaType kTiff { MediaKind::Image, L"TIFF image",   L"image/tiff",      L"tif" };
    constexpr MediaType kIcon { MediaKind::Image, L"Icon",         L"image/x-icon",    L"ico" };
    constexpr MediaType kHeif { MediaKind::Image, L"HEIF image",   L"image/heif",      L"heic" };
    constexpr MediaType kAvif { MediaKind::Image, L"AVIF image",   L"image/avif",      L"avif" };

    bool At(std::span<const std::uint8_t> data, std::size_t offset, std::string_view magic) noexcept
    {
        return offset <= data.size() && data.size() - offset >= magic.size() &&
               std::memcmp(data.data() + offset, magic.data(), magic.size()) == 0;
    }

    std::uint32_t Le32(std::span<const std::uint8_t> data, std::size_t offset) noexcept
    {
        return static_cast<std::uint32_t>(data[offset]) | (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
               (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
               (static_cast<std::uint32_t>(data[offset + 3]) << 24);
    }
}

const MediaType* DetectMediaType(std::span<const std::uint8_t> data) noexcept
{
    using namespace std::string_view_literals;

    if (At(data, 0, "%PDF-"sv))                     return &kPdf;
    if (At(data, 0, "\x89PNG\r\n\x1A\n"sv))          return &kPng;
    if (At(data, 0, "\xFF\xD8\xFF"sv))               return &kJpeg;
    if (At(data, 0, "GIF87a"sv) || At(data, 0, "GIF89a"sv)) return &kGif;
    if (At(data, 0, "RIFF"sv) && At(data, 8, "WEBP"sv))     return &kWebp;
    if (At(data, 0, "II*\0"sv) || At(data, 0, "MM\0*"sv))   return &kTiff;

    // "BM", two reserved words that are zero, a known DIB header size.
    if (At(data, 0, "BM"sv) && data.size() >= 18 && Le32(data, 6) == 0)
    {
        switch (Le32(data, 14))
        {
        case 12: case 40: case 52: case 56: case 64: case 108: case 124:
            return &kBmp;
        default:
            break;
        }
    }

    // ICONDIR: reserved 0, type 1, 1..255 images; the first entry's reserved byte is 0.
    if (At(data, 0, "\0\0\1\0"sv) && data.size() >= 10 && (data[4] != 0 || data[5] != 0) && data[5] == 0 &&
        data[9] == 0)
    {
        return &kIcon;
    }

    // ISO base media file: "ftyp" and the major brand.
    if (At(data, 4, "ftyp"sv))
    {
        for (const std::string_view brand : { "avif"sv, "avis"sv })
        {
            if (At(data, 8, brand))
            {
                return &kAvif;
            }
        }
        for (const std::string_view brand : { "heic"sv, "heix"sv, "hevc"sv, "hevx"sv, "heim"sv, "heis"sv,
                                              "mif1"sv, "msf1"sv })
        {
            if (At(data, 8, brand))
            {
                return &kHeif;
            }
        }
    }
    return nullptr;
}
