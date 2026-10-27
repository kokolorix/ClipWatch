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
#include <span>
#include <string>
#include <vector>

/**
 * @brief Result of rendering an SVG document.
 */
struct SvgPreview
{
    std::vector<ContentBlock::Property> properties;  ///< Size, viewBox, rendered size; for the table.
    ClipboardImage                      image;       ///< The picture; empty if it could not be rendered.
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
