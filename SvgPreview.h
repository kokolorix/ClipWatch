/**
 * @file SvgPreview.h
 * @brief Renders SVG images for the file inspection and for SVG text.
 *
 * Windows has no complete SVG renderer of its own (Direct2D's draws no
 * text and ignores style sheets), so ClipWatch uses lunasvg, built from
 * ThirdParty/LunaSvg.vcxproj. The picture is rendered once into pixels and
 * becomes a ClipboardImage like any other picture.
 *
 * SVG is drawn on white, as browsers show it: most drawings, Graphviz and
 * Doxygen graphs among them, have black lines and text on a transparent
 * background, which would vanish on the dark theme's window colour.
 */

#pragma once

#include "ClipboardImage.h"
#include "ContentView.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace lunasvg { class Document; }

/**
 * @brief A parsed SVG document that can be rendered at any size.
 *
 * Kept with the picture (ContentBlock::vector), so a zoomed picture is
 * rendered anew at its display size instead of being enlarged.
 *
 * Immutable once parsed, but rendering is not safe from several threads at
 * once; ClipWatch renders on the inspection thread first and then only on
 * the UI thread.
 */
class SvgDocument
{
public:
    ~SvgDocument();

    SvgDocument(const SvgDocument&)            = delete;
    SvgDocument& operator=(const SvgDocument&) = delete;

    /**
     * @brief Parses a document.
     *
     * @param utf8 The document as UTF-8 without byte order mark.
     * @return The document, or @c nullptr if it is no SVG lunasvg can parse.
     */
    [[nodiscard]] static std::shared_ptr<const SvgDocument> Parse(const std::string& utf8);

    /// @brief The document's own width in pixels (CSS pixels, 96 per inch).
    [[nodiscard]] double Width() const noexcept;

    /// @brief The document's own height in pixels.
    [[nodiscard]] double Height() const noexcept;

    /// @brief An attribute of the root element as written; empty if absent.
    [[nodiscard]] std::string RootAttribute(const char* name) const;

    /**
     * @brief Renders the whole document scaled to a size, on white.
     *
     * @param width  Width in pixels, at least 1.
     * @param height Height in pixels, at least 1.
     * @return The picture; empty if the bitmap cannot be allocated or the
     *         size exceeds ClipboardImage's pixel limit. Nothing is thrown.
     */
    [[nodiscard]] ClipboardImage Render(int width, int height) const;

private:
    explicit SvgDocument(std::unique_ptr<lunasvg::Document> document) noexcept;

    std::unique_ptr<lunasvg::Document> m_document;
};

/**
 * @brief Result of rendering an SVG document.
 */
struct SvgPreview
{
    std::vector<ContentBlock::Property> properties;  ///< Size, viewBox, rendered size; for the table.
    ClipboardImage                      image;       ///< The picture; empty if it could not be rendered.
    std::shared_ptr<const SvgDocument>  document;    ///< For rendering it again when zoomed; may be null.
    std::wstring                        problem;     ///< Why there is no picture; empty on success.
};

/**
 * @brief Renders an SVG file.
 *
 * Reads at most 64 MB. Compressed SVG (.svgz) is not supported.
 *
 * @param path The file.
 * @return Properties and the picture, or a problem; nothing is thrown.
 */
[[nodiscard]] SvgPreview RenderSvgPreview(const std::filesystem::path& path);

/**
 * @brief Renders an SVG document held in memory.
 *
 * The rendered size follows the document's own size (width and height,
 * else the viewBox) at the system DPI, as a browser at 100 % shows it.
 * Icons are enlarged to at least 256 pixels on the longer edge, huge
 * drawings reduced to the internal pixel limit.
 *
 * Text elements use the fonts in C:\\Windows\\Fonts; families Windows does
 * not have (Helvetica) fall back to Arial. lunasvg reads the font names
 * the first time text is drawn, which takes a moment once per process.
 *
 * @param data The document: UTF-8 (with or without byte order mark) or
 *             UTF-16 with byte order mark.
 * @return Properties and the picture, or a problem; nothing is thrown.
 */
[[nodiscard]] SvgPreview RenderSvgPreview(std::span<const std::uint8_t> data);
