/**
 * @file MediaType.cpp
 * @brief Implementation of the format recognition by signature.
 */

#include "pch.h"
#include "MediaType.h"
#include <algorithm>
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
    constexpr MediaType kSvg  { MediaKind::Svg,   L"SVG image",    L"image/svg+xml",   L"svg" };
    constexpr MediaType kRtf  { MediaKind::Rtf,   L"RTF document", L"application/rtf", L"rtf" };
    constexpr MediaType kMarkdown { MediaKind::Markdown, L"Markdown document", L"text/markdown", L"md" };

    bool At(std::span<const std::uint8_t> data, std::size_t offset, std::string_view magic) noexcept
    {
        return offset <= data.size() && data.size() - offset >= magic.size() &&
               std::memcmp(data.data() + offset, magic.data(), magic.size()) == 0;
    }

    /**
     * @brief CheckSvgMarkup for any character type; only ASCII is compared.
     */
    template <typename Char>
    SvgCheck CheckSvg(std::basic_string_view<Char> text) noexcept
    {
        using View = std::basic_string_view<Char>;
        auto isSpace = [](Char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        // ASCII literal against the text, character by character.
        auto startsWith = [&](std::size_t pos, std::string_view ascii)
        {
            if (text.size() - pos < ascii.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < ascii.size(); ++i)
            {
                if (text[pos + i] != static_cast<Char>(static_cast<unsigned char>(ascii[i])))
                {
                    return false;
                }
            }
            return true;
        };
        // Like startsWith, but true too when the text ends within the literal.
        auto couldStartWith = [&](std::size_t pos, std::string_view ascii)
        {
            const std::size_t length = std::min(ascii.size(), text.size() - pos);
            return startsWith(pos, ascii.substr(0, length));
        };
        auto find = [&](std::size_t pos, std::string_view ascii) -> std::size_t
        {
            for (; pos < text.size(); ++pos)
            {
                if (startsWith(pos, ascii))
                {
                    return pos;
                }
            }
            return View::npos;
        };

        std::size_t pos = 0;
        if constexpr (sizeof(Char) == 1)
        {
            if (startsWith(0, "\xEF\xBB\xBF"))
            {
                pos = 3;
            }
        }
        else
        {
            if (!text.empty() && text[0] == static_cast<Char>(0xFEFF))
            {
                pos = 1;
            }
        }

        for (;;)
        {
            while (pos < text.size() && isSpace(text[pos]))
            {
                ++pos;
            }
            if (pos == text.size())
            {
                return SvgCheck::NeedMore;
            }
            if (text[pos] != '<')
            {
                return SvgCheck::No;
            }

            if (couldStartWith(pos, "<?"))
            {
                if (text.size() - pos < 2)
                {
                    return SvgCheck::NeedMore;
                }
                const std::size_t end = find(pos + 2, "?>");
                if (end == View::npos)
                {
                    return SvgCheck::NeedMore;
                }
                pos = end + 2;
                continue;
            }
            if (couldStartWith(pos, "<!--"))
            {
                if (text.size() - pos < 4)
                {
                    return SvgCheck::NeedMore;
                }
                const std::size_t end = find(pos + 4, "-->");
                if (end == View::npos)
                {
                    return SvgCheck::NeedMore;
                }
                pos = end + 3;
                continue;
            }
            if (startsWith(pos, "<!"))
            {
                // <!DOCTYPE svg PUBLIC "..." "..." [ <!ENTITY ...> ]>: the
                // internal subset may contain '>', the quoted ids do not.
                std::size_t i = pos + 2;
                bool subset = false;
                for (; i < text.size(); ++i)
                {
                    if (text[i] == '[')
                    {
                        subset = true;
                    }
                    else if (text[i] == ']')
                    {
                        subset = false;
                    }
                    else if (text[i] == '>' && !subset)
                    {
                        break;
                    }
                }
                if (i == text.size())
                {
                    return SvgCheck::NeedMore;
                }
                pos = i + 1;
                continue;
            }

            // The root element: its name ends at white space, '/' or '>'.
            const std::size_t nameStart = pos + 1;
            std::size_t nameEnd = nameStart;
            while (nameEnd < text.size() && !isSpace(text[nameEnd]) && text[nameEnd] != '/' && text[nameEnd] != '>')
            {
                ++nameEnd;
            }
            const std::size_t length = nameEnd - nameStart;
            if (nameEnd == text.size())
            {
                // "<sv" may still become "<svg ...", "<svgx" never will.
                return length <= 3 && couldStartWith(nameStart, "svg") ? SvgCheck::NeedMore : SvgCheck::No;
            }
            const bool svg = (length == 3 && startsWith(nameStart, "svg")) ||
                             (length > 4 && startsWith(nameEnd - 4, ":svg"));
            return svg ? SvgCheck::Yes : SvgCheck::No;
        }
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
    if (At(data, 0, "{\\rtf"sv))                    return &kRtf;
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

    // Text: only when the data reaches the root element.
    if (CheckSvgMarkup(std::string_view(reinterpret_cast<const char*>(data.data()), data.size())) == SvgCheck::Yes)
    {
        return &kSvg;
    }
    return nullptr;
}

SvgCheck CheckSvgMarkup(std::string_view text) noexcept
{
    return CheckSvg(text);
}

SvgCheck CheckSvgMarkup(std::wstring_view text) noexcept
{
    return CheckSvg(text);
}

const MediaType& SvgMediaType() noexcept
{
    return kSvg;
}

const MediaType& RtfMediaType() noexcept
{
    return kRtf;
}

const MediaType& MarkdownMediaType() noexcept
{
    return kMarkdown;
}
