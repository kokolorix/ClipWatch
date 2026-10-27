/**
 * @file SvgPreview.cpp
 * @brief Implementation of the SVG preview with lunasvg.
 */

#include "pch.h"
#include "SvgPreview.h"
#include "Log.h"

#include <lunasvg.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

namespace
{
    /// Larger files are not rendered; the inspection reads them in part anyway.
    constexpr std::uintmax_t kMaxFileBytes = 64ull * 1024 * 1024;

    /// Small drawings (icons) are enlarged to this longer edge in pixels.
    constexpr double kMinLongEdge = 256.0;

    /// Upper bounds for the rendered picture: 64 MB as a 32 bpp bitmap.
    constexpr double kMaxLongEdge = 16384.0;
    constexpr double kMaxPixels = 16.0 * 1024 * 1024;

    /// Background of the picture, see the file description.
    constexpr COLORREF kPaper = RGB(255, 255, 255);

    void Add(std::vector<ContentBlock::Property>& properties, std::wstring label, std::wstring value)
    {
        properties.emplace_back(std::move(label), std::move(value));
    }

    std::wstring Widen(std::string_view utf8)
    {
        if (utf8.empty() || utf8.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        {
            return {};
        }
        const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        std::wstring text(static_cast<std::size_t>(std::max(0, length)), L'\0');
        if (length > 0)
        {
            MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text.data(), length);
        }
        return text;
    }

    /// @brief UTF-16 (from a file with byte order mark) to the UTF-8 lunasvg reads.
    std::string Narrow(std::wstring_view text)
    {
        if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        {
            return {};
        }
        const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                               nullptr, nullptr);
        std::string utf8(static_cast<std::size_t>(std::max(0, length)), '\0');
        if (length > 0)
        {
            WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), length,
                                nullptr, nullptr);
        }
        return utf8;
    }

    /// @brief "203", "202.7": one decimal, none for whole numbers.
    std::wstring FormatNumber(double value)
    {
        std::wstring text = std::format(L"{:.1f}", value);
        if (text.ends_with(L".0"))
        {
            text.resize(text.size() - 2);
        }
        return text;
    }

    /// @brief The document as UTF-8 without byte order mark; empty if it is
    ///        neither UTF-8 nor UTF-16 with byte order mark.
    std::string ToUtf8(std::span<const std::uint8_t> data)
    {
        const auto* bytes = data.data();
        const std::size_t size = data.size();
        if (size >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF)))
        {
            const bool bigEndian = bytes[0] == 0xFE;
            std::wstring text((size - 2) / 2, L'\0');
            for (std::size_t i = 0; i < text.size(); ++i)
            {
                const std::uint8_t first = bytes[2 + 2 * i];
                const std::uint8_t second = bytes[3 + 2 * i];
                text[i] = static_cast<wchar_t>(bigEndian ? (first << 8) | second : (second << 8) | first);
            }
            return Narrow(text);
        }

        std::size_t start = 0;
        if (size >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        {
            start = 3;
        }
        return std::string(reinterpret_cast<const char*>(bytes) + start, size - start);
    }

    /**
     * @brief Scale from the document's size to the rendered picture.
     *
     * The system DPI, as a browser at 100 % on that display; then the
     * bounds from the top of the file.
     */
    double ChooseScale(double width, double height)
    {
        const UINT dpi = GetDpiForSystem();
        double scale = (dpi > 0 ? dpi : USER_DEFAULT_SCREEN_DPI) / static_cast<double>(USER_DEFAULT_SCREEN_DPI);

        const double longEdge = std::max(width, height);
        if (longEdge * scale < kMinLongEdge)
        {
            scale = kMinLongEdge / longEdge;
        }
        scale = std::min(scale, kMaxLongEdge / longEdge);
        scale = std::min(scale, std::sqrt(kMaxPixels / (width * height)));
        return scale;
    }

    /// @brief Does the work of RenderSvgPreview; may throw (allocation).
    void Render(const std::string& utf8, SvgPreview& preview)
    {
        std::shared_ptr<const SvgDocument> svg = SvgDocument::Parse(utf8);
        if (!svg)
        {
            preview.problem = L"No preview: the SVG could not be parsed.";
            return;
        }
        const double width = svg->Width();
        const double height = svg->Height();

        // The size as written, with its units, and what it means in pixels.
        const std::wstring widthText = Widen(svg->RootAttribute("width"));
        const std::wstring heightText = Widen(svg->RootAttribute("height"));
        const std::wstring viewBox = Widen(svg->RootAttribute("viewBox"));
        std::wstring size = FormatNumber(width) + L" x " + FormatNumber(height) + L" px";
        if (!widthText.empty() && !heightText.empty())
        {
            size = widthText + L" x " + heightText + L" (" + size + L")";
        }
        else if (!viewBox.empty())
        {
            size += L" (from the viewBox)";
        }
        Add(preview.properties, L"SVG size", std::move(size));
        if (!viewBox.empty())
        {
            Add(preview.properties, L"viewBox", viewBox);
        }

        if (!(width > 0.0) || !(height > 0.0) || !std::isfinite(width) || !std::isfinite(height))
        {
            preview.problem = L"No preview: the SVG has no size and draws nothing.";
            return;
        }

        const double scale = ChooseScale(width, height);
        const int pixelWidth = std::max(1, static_cast<int>(std::lround(width * scale)));
        const int pixelHeight = std::max(1, static_cast<int>(std::lround(height * scale)));

        preview.image = svg->Render(pixelWidth, pixelHeight);
        if (preview.image.Empty())
        {
            preview.problem = std::format(L"No preview: {} x {} pixels could not be allocated.", pixelWidth,
                                          pixelHeight);
            return;
        }
        preview.document = std::move(svg);
        Add(preview.properties, L"Rendered at",
            std::format(L"{} x {} pixels ({:.0f} %)", pixelWidth, pixelHeight, scale * 100.0));
    }

    SvgPreview RenderUtf8(const std::string& utf8, const std::wstring& source)
    {
        SvgPreview preview;
        try
        {
            Render(utf8, preview);
        }
        catch (const std::exception& error)
        {
            preview.image.Reset();
            preview.problem = L"No preview: " + Widen(error.what());
        }
        catch (...)
        {
            preview.image.Reset();
            preview.problem = L"No preview: unexpected error.";
        }

        if (!preview.problem.empty())
        {
            LOG_DETAILED_MESSAGE(Warning, L"SVG preview failed", source + L": " + preview.problem);
        }
        return preview;
    }
}

SvgDocument::SvgDocument(std::unique_ptr<lunasvg::Document> document) noexcept
    : m_document(std::move(document))
{
}

SvgDocument::~SvgDocument() = default;

std::shared_ptr<const SvgDocument> SvgDocument::Parse(const std::string& utf8)
{
    try
    {
        std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(utf8.data(), utf8.size());
        if (!document)
        {
            return nullptr;
        }
        return std::shared_ptr<const SvgDocument>(new SvgDocument(std::move(document)));
    }
    catch (...)
    {
        return nullptr;
    }
}

double SvgDocument::Width() const noexcept
{
    return m_document->width();
}

double SvgDocument::Height() const noexcept
{
    return m_document->height();
}

std::string SvgDocument::RootAttribute(const char* name) const
{
    const lunasvg::Element root = m_document->documentElement();
    return root.hasAttribute(name) ? root.getAttribute(name) : std::string();
}

ClipboardImage SvgDocument::Render(int width, int height) const
{
    if (width <= 0 || height <= 0 || static_cast<double>(width) * height > kMaxPixels)
    {
        return {};
    }
    try
    {
        // Transparent, so the paper colour is blended in one place.
        const lunasvg::Bitmap bitmap = m_document->renderToBitmap(width, height, 0x00000000);
        if (bitmap.isNull())
        {
            return {};
        }
        return ClipboardImage::FromPremultipliedBgra(bitmap.data(), bitmap.width(), bitmap.height(),
                                                     bitmap.stride(), kPaper);
    }
    catch (...)
    {
        return {};
    }
}

SvgPreview RenderSvgPreview(const std::filesystem::path& path)
{
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error)
    {
        SvgPreview preview;
        preview.problem = L"No preview: the file could not be read.";
        return preview;
    }
    if (size > kMaxFileBytes)
    {
        SvgPreview preview;
        preview.problem = L"No preview: the file is larger than 64 MB.";
        return preview;
    }

    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
    {
        SvgPreview preview;
        preview.problem = L"No preview: the file could not be read.";
        return preview;
    }
    return RenderUtf8(ToUtf8(data), path.wstring());
}

SvgPreview RenderSvgPreview(std::span<const std::uint8_t> data)
{
    return RenderUtf8(ToUtf8(data), std::format(L"SVG in memory, {} bytes", data.size()));
}
