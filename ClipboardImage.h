/**
 * @file ClipboardImage.h
 * @brief Reading images from the clipboard or from files, and drawing them.
 *
 * Images arrive on the clipboard as @c CF_DIB, @c CF_DIBV5 or @c CF_BITMAP,
 * and many applications (browsers, Office, ShareX, Snipping Tool) add the
 * registered format "PNG". PNG is preferred, because it is lossless and
 * carries real transparency. Windows synthesizes the three standard formats
 * from each other, so reading the packed DIB formats covers all of them. The content is converted once into a 32 bpp
 * DIB section, which makes painting independent of the source format
 * (palettes, bit fields, RLE, bottom-up or top-down rows).
 *
 * Pictures rendered elsewhere (SVG, see SvgPreview.h) are taken over as
 * premultiplied BGRA pixels.
 *
 * Image files are decoded with the Windows Imaging Component, so every
 * format with an installed WIC codec works (PNG, JPEG, GIF, BMP, TIFF, ICO,
 * JPEG XR, DDS and, with the store extensions, HEIF, WebP, AVIF and camera
 * RAW formats).
 */

#pragma once

#include <windows.h>
#include <objidl.h>  // IStream; WIN32_LEAN_AND_MEAN leaves it out
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

/**
 * @brief Format details of an image file, as reported by WIC.
 */
struct ImageFileInfo
{
    std::wstring codec;        ///< Friendly name of the decoder, e.g. "PNG Decoder".
    std::wstring mimeTypes;    ///< MIME types of the container format.
    std::wstring pixelFormat;  ///< Friendly name of the stored pixel format.
    SIZE         size{};       ///< Stored size of the first frame in pixels.
    UINT         frames = 0;   ///< Number of frames (pages, animation frames).
    double       dpiX = 0.0;   ///< Horizontal resolution.
    double       dpiY = 0.0;   ///< Vertical resolution.
    UINT         orientation = 1;  ///< EXIF orientation, 1 means upright.
};

/**
 * @brief Owns a copy of the image currently held by the clipboard.
 *
 * Move-only; the bitmap is released when the object is destroyed or reset.
 */
class ClipboardImage
{
public:
    ClipboardImage() noexcept = default;
    ~ClipboardImage();

    ClipboardImage(const ClipboardImage&)            = delete;
    ClipboardImage& operator=(const ClipboardImage&) = delete;
    ClipboardImage(ClipboardImage&& other) noexcept;
    ClipboardImage& operator=(ClipboardImage&& other) noexcept;

    /**
     * @brief Reads the image from the clipboard, which must already be open.
     *
     * Tries the formats in this order, moving on when one cannot be decoded:
     * "PNG" / "image/png" (decoded with WIC), @c CF_DIBV5 when an application
     * placed it natively, @c CF_DIB, and finally @c CF_DIBV5 even when
     * synthesized. Transparent pixels are composited onto @p background, so
     * the result can be drawn with plain GDI. COM must be initialized on the
     * calling thread for the PNG path.
     *
     * @param background Colour transparent areas are blended with.
     * @param[out] source Receives the name of the format that was used; may
     *                   be @c nullptr.
     * @return The image, or an empty object if the clipboard holds none or it
     *         could not be decoded.
     */
    [[nodiscard]] static ClipboardImage FromClipboard(COLORREF background, std::wstring* source = nullptr);

    /**
     * @brief Decodes the first frame of an image file.
     *
     * The EXIF orientation is applied, so photos appear upright. Images
     * larger than the internal pixel limit are scaled down while decoding.
     * COM must be initialized on the calling thread.
     *
     * @param path       File to decode.
     * @param background Colour transparent areas are blended with.
     * @param[out] info  Receives the format details on success; may be
     *                   @c nullptr.
     * @return The image, or an empty object if no installed codec accepts
     *         the file.
     */
    [[nodiscard]] static ClipboardImage FromFile(const std::filesystem::path& path, COLORREF background,
                                                 ImageFileInfo* info = nullptr);

    /**
     * @brief Decodes the first frame of an encoded image held in a stream.
     *
     * Used for pages rendered by the PDF renderer, which arrive as PNG, and
     * for Base64 encoded images. Otherwise like FromFile. COM must be
     * initialized on the calling thread.
     *
     * @param stream     Stream positioned at the start of the image data.
     * @param background Colour transparent areas are blended with.
     * @param[out] info  Receives the format details on success; may be
     *                   @c nullptr.
     * @return The image, or an empty object if no installed codec accepts
     *         the data.
     */
    [[nodiscard]] static ClipboardImage FromStream(IStream* stream, COLORREF background,
                                                   ImageFileInfo* info = nullptr);

    /**
     * @brief Copies pixels a renderer produced, e.g. lunasvg for SVG.
     *
     * The pixels are 32 bpp, B, G, R, A in memory (ARGB32 on little endian),
     * with premultiplied alpha, rows top-down. They are blended onto
     * @p background like the other sources.
     *
     * @param pixels     First pixel.
     * @param width      Width in pixels.
     * @param height     Height in pixels.
     * @param stride     Bytes per row, at least 4 * width.
     * @param background Colour transparent areas are blended with.
     * @return The image, or an empty object if the size is invalid, beyond
     *         the internal pixel limit, or the bitmap cannot be created.
     */
    [[nodiscard]] static ClipboardImage FromPremultipliedBgra(const std::uint8_t* pixels, int width, int height,
                                                              int stride, COLORREF background);

    /**
     * @brief Encodes the image as PNG.
     *
     * Transparency has already been blended away, so the PNG is opaque.
     * COM must be initialized on the calling thread.
     *
     * @return The PNG file data; empty on failure or if the image is empty.
     */
    [[nodiscard]] std::vector<std::uint8_t> EncodePng() const;

    /// @brief Releases the bitmap.
    void Reset() noexcept;

    /// @brief Returns @c true if no image is held.
    [[nodiscard]] bool Empty() const noexcept { return m_bitmap == nullptr; }

    /// @brief Original size of the image in pixels.
    [[nodiscard]] SIZE Size() const noexcept { return m_size; }

    /**
     * @brief Size the image is displayed at within a given width.
     *
     * Large images are scaled down proportionally, small ones are never
     * enlarged.
     *
     * @param maxWidth Available width in pixels.
     * @return The display size; {0, 0} if empty.
     */
    [[nodiscard]] SIZE FitToWidth(int maxWidth) const noexcept;

    /**
     * @brief Copies a part of the image into a new one.
     *
     * @param area Rectangle in image pixels; clipped to the image.
     * @return The part, or an empty object if the area is empty.
     */
    [[nodiscard]] ClipboardImage Crop(const RECT& area) const;

    /**
     * @brief Copies the image scaled down so that its longer edge is at most @p maxEdge pixels.
     *
     * Smaller images are copied as they are. For sending an image to the
     * Claude API, which takes at most 8000 pixels per edge and scales large
     * images down anyway.
     *
     * @return The scaled image, or an empty object on failure.
     */
    [[nodiscard]] ClipboardImage ScaledToFit(int maxEdge) const;

    /**
     * @brief Copies the image turned by quarter turns.
     *
     * Lossless: the pixels are only rearranged. One turn of a W x H image
     * gives an H x W image.
     *
     * @param quarterTurns Quarter turns clockwise; negative values turn
     *                     counter-clockwise. Taken modulo 4.
     * @return The turned image, or an empty object if the image is empty or
     *         the bitmap cannot be created.
     */
    [[nodiscard]] ClipboardImage Rotated(int quarterTurns) const;

    /**
     * @brief Encodes the image as a packed 24 bpp DIB for @c CF_DIB.
     *
     * 24 bpp because transparency has already been blended away, and readers
     * disagree about how to treat the unused byte of 32 bpp DIBs.
     *
     * @return A movable global memory block; the caller owns it until
     *         @c SetClipboardData succeeds. @c nullptr on failure.
     */
    [[nodiscard]] HGLOBAL CreatePackedDib() const;

    /**
     * @brief Draws the image scaled into a rectangle.
     *
     * Only the part within the device context's clip box is drawn, so a
     * zoomed image much larger than the window costs no more than its
     * visible part.
     *
     * @param hdc       Target device context.
     * @param dest      Destination rectangle.
     * @param pixelated @c true to enlarge without smoothing (each pixel a
     *                  sharp square); shrinking always averages.
     */
    void Draw(HDC hdc, const RECT& dest, bool pixelated = false) const;

private:
    HBITMAP m_bitmap = nullptr;  ///< 32 bpp top-down DIB section.
    SIZE    m_size{};            ///< Size of @c m_bitmap in pixels.
};
