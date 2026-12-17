/**
 * @file ClipboardImage.cpp
 * @brief Implementation of ClipboardImage.
 */

#include "pch.h"
#include "ClipboardImage.h"
#include "Log.h"
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "Windowscodecs.lib")

using Microsoft::WRL::ComPtr;

namespace
{
    /// Upper bound for decoded images (256 MB at 32 bpp), against bogus headers.
    constexpr std::uint64_t kMaxPixels = 64ull * 1024 * 1024;

    /// The only alpha layout handled: the high byte of a BGRA pixel.
    constexpr DWORD kAlphaMask = 0xFF000000;

    /**
     * @brief Picks the packed DIB format to read from an open clipboard.
     *
     * Formats are enumerated in the order the owner placed them, synthesized
     * ones last. @c CF_DIBV5 is therefore only taken when it was put there
     * natively; a synthesized one carries no alpha information worth having.
     *
     * @return @c CF_DIBV5, @c CF_DIB or 0 if the clipboard holds no bitmap.
     */
    UINT ChooseFormat()
    {
        for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format))
        {
            switch (format)
            {
            case CF_DIBV5:  return CF_DIBV5;
            case CF_DIB:
            case CF_BITMAP: return CF_DIB;
            default:        break;
            }
        }
        return 0;
    }

    /// Bytes per row of an uncompressed DIB, rows padded to 32 bits.
    constexpr std::uint64_t Stride(std::uint64_t width, unsigned bitCount) noexcept
    {
        return ((width * bitCount + 31) / 32) * 4;
    }

    /**
     * @brief Blends pixels with partial transparency onto a background colour.
     *
     * GDI drops the alpha channel when it converts the source into the DIB
     * section, so the alpha values are taken from the source bits. Straight
     * (non-premultiplied) alpha is assumed, as the clipboard convention is.
     * Source and target may be the same buffer.
     *
     * @param source     First pixel of the 32 bpp source bits.
     * @param bottomUp   @c true if the source rows are stored bottom-up.
     * @param target     First pixel of the top-down BGRA target.
     * @param width      Width in pixels.
     * @param height     Height in pixels.
     * @param background Colour to blend with.
     * @param zeroAlphaIsOpaque @c true for clipboard bitmaps, where an alpha
     *                   channel that is all zero is the classic "unused high
     *                   byte" rather than an invisible image.
     */
    void ApplyAlpha(const std::uint32_t* source, bool bottomUp, std::uint32_t* target,
                    int width, int height, COLORREF background, bool zeroAlphaIsOpaque)
    {
        const std::size_t count = static_cast<std::size_t>(width) * height;

        bool anyNonZero = false;
        bool anyNonOpaque = false;
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::uint32_t alpha = source[i] >> 24;
            anyNonZero   |= alpha != 0;
            anyNonOpaque |= alpha != 0xFF;
        }
        if ((zeroAlphaIsOpaque && !anyNonZero) || !anyNonOpaque)
        {
            return;
        }

        const std::uint32_t bgRed   = GetRValue(background);
        const std::uint32_t bgGreen = GetGValue(background);
        const std::uint32_t bgBlue  = GetBValue(background);

        auto blend = [](std::uint32_t colour, std::uint32_t back, std::uint32_t alpha)
        {
            return (colour * alpha + back * (255 - alpha) + 127) / 255;
        };

        for (int y = 0; y < height; ++y)
        {
            const int sourceRow = bottomUp ? height - 1 - y : y;
            const std::uint32_t* in = source + static_cast<std::size_t>(sourceRow) * width;
            std::uint32_t* out = target + static_cast<std::size_t>(y) * width;

            for (int x = 0; x < width; ++x)
            {
                const std::uint32_t alpha = in[x] >> 24;
                if (alpha == 0xFF)
                {
                    continue;
                }

                const std::uint32_t pixel = out[x];
                const std::uint32_t blue  = blend(pixel         & 0xFF, bgBlue,  alpha);
                const std::uint32_t green = blend((pixel >> 8)  & 0xFF, bgGreen, alpha);
                const std::uint32_t red   = blend((pixel >> 16) & 0xFF, bgRed,   alpha);
                out[x] = 0xFF000000 | (red << 16) | (green << 8) | blue;
            }
        }
    }

    /**
     * @brief Converts a packed DIB into a 32 bpp top-down DIB section.
     *
     * @param data       Start of the packed DIB (header, colour table, bits).
     * @param size       Size of the memory block in bytes.
     * @param background Colour transparent pixels are blended with.
     * @param[out] imageSize Receives the size of the image.
     * @return The bitmap, or @c nullptr if the data is unsupported or invalid.
     */
    HBITMAP DecodePackedDib(const void* data, std::size_t size, COLORREF background, SIZE& imageSize)
    {
        if (size < sizeof(BITMAPINFOHEADER))
        {
            return nullptr;
        }

        const auto* header = static_cast<const BITMAPINFOHEADER*>(data);
        if (header->biSize < sizeof(BITMAPINFOHEADER) || header->biSize > size)
        {
            return nullptr;
        }

        const DWORD compression = header->biCompression;
        const unsigned bitCount = header->biBitCount;
        const bool rle = compression == BI_RLE8 || compression == BI_RLE4;

        // BI_JPEG and BI_PNG are for printers; GDI cannot render them to screen.
        if (compression != BI_RGB && compression != BI_BITFIELDS && !rle)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Unsupported DIB compression",
                                 std::to_wstring(compression));
            return nullptr;
        }

        const LONG width = header->biWidth;
        const bool bottomUp = header->biHeight > 0;
        const LONG height = std::labs(header->biHeight);

        if (width <= 0 || height <= 0 ||
            static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > kMaxPixels)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Clipboard image size rejected",
                                 std::to_wstring(width) + L" x " + std::to_wstring(header->biHeight));
            return nullptr;
        }

        // Locate the pixel bits behind the header, the optional colour masks
        // and the colour table.
        std::uint64_t colours = header->biClrUsed;
        if (colours == 0 && bitCount <= 8)
        {
            colours = 1ull << bitCount;
        }

        std::uint64_t offset = header->biSize + colours * sizeof(RGBQUAD);
        if (compression == BI_BITFIELDS && header->biSize == sizeof(BITMAPINFOHEADER))
        {
            offset += 3 * sizeof(DWORD);
        }

        const std::uint64_t bitsSize = rle ? header->biSizeImage
                                           : Stride(width, bitCount) * height;

        // Some writers declare BI_BITFIELDS with a plain header but omit the
        // three masks. Then the bits start right after the header, and GDI
        // gets a copy of the header with the default masks appended.
        const BITMAPINFO* sourceInfo = static_cast<const BITMAPINFO*>(data);
        std::vector<std::uint8_t> patchedInfo;
        if (compression == BI_BITFIELDS && header->biSize == sizeof(BITMAPINFOHEADER) && colours == 0 &&
            (bitCount == 16 || bitCount == 32) &&
            offset + bitsSize > size && offset - 3 * sizeof(DWORD) + bitsSize <= size)
        {
            offset -= 3 * sizeof(DWORD);

            const DWORD masks[3] = { bitCount == 32 ? 0x00FF0000u : 0xF800u,
                                     bitCount == 32 ? 0x0000FF00u : 0x07E0u,
                                     bitCount == 32 ? 0x000000FFu : 0x001Fu };
            patchedInfo.resize(sizeof(BITMAPINFOHEADER) + sizeof(masks));
            std::memcpy(patchedInfo.data(), header, sizeof(BITMAPINFOHEADER));
            std::memcpy(patchedInfo.data() + sizeof(BITMAPINFOHEADER), masks, sizeof(masks));
            sourceInfo = reinterpret_cast<const BITMAPINFO*>(patchedInfo.data());

            LOG_MESSAGE(Debug, L"BI_BITFIELDS DIB without colour masks, assuming the defaults");
        }

        if (offset >= size || bitsSize == 0 || offset + bitsSize > size)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Clipboard image data is truncated",
                                 L"header " + std::to_wstring(header->biSize) +
                                 L", compression " + std::to_wstring(compression) +
                                 L", " + std::to_wstring(bitCount) + L" bpp, " +
                                 std::to_wstring(width) + L" x " + std::to_wstring(header->biHeight) +
                                 L", bits at " + std::to_wstring(offset) +
                                 L" + " + std::to_wstring(bitsSize) +
                                 L" > block " + std::to_wstring(size));
            return nullptr;
        }

        const auto* bits = static_cast<const std::uint8_t*>(data) + offset;

        // Target: 32 bpp, top-down (negative height), BGRA.
        BITMAPINFO targetInfo{};
        targetInfo.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        targetInfo.bmiHeader.biWidth       = width;
        targetInfo.bmiHeader.biHeight      = -height;
        targetInfo.bmiHeader.biPlanes      = 1;
        targetInfo.bmiHeader.biBitCount    = 32;
        targetInfo.bmiHeader.biCompression = BI_RGB;

        void* targetBits = nullptr;
        HBITMAP bitmap = CreateDIBSection(nullptr, &targetInfo, DIB_RGB_COLORS, &targetBits, nullptr, 0);
        if (bitmap == nullptr)
        {
            LOG_DETAILED_MESSAGE(Error, L"CreateDIBSection failed",
                                 L"GetLastError: " + std::to_wstring(GetLastError()));
            return nullptr;
        }

        // Let GDI do the format conversion: palettes, bit fields, RLE and row
        // order are all handled by SetDIBitsToDevice.
        bool converted = false;
        if (HDC memoryDc = CreateCompatibleDC(nullptr))
        {
            HGDIOBJ previous = SelectObject(memoryDc, bitmap);
            converted = SetDIBitsToDevice(memoryDc, 0, 0, width, height, 0, 0, 0, height,
                                          bits, sourceInfo,
                                          DIB_RGB_COLORS) != 0;
            SelectObject(memoryDc, previous);
            DeleteDC(memoryDc);
        }

        if (!converted)
        {
            LOG_MESSAGE(Warning, L"SetDIBitsToDevice failed for the clipboard image");
            DeleteObject(bitmap);
            return nullptr;
        }

        // The bits must not be touched before GDI has finished writing them.
        GdiFlush();

        if (bitCount == 32 && !rle)
        {
            DWORD alphaMask = 0;
            if (header->biSize >= sizeof(BITMAPV4HEADER))
            {
                alphaMask = reinterpret_cast<const BITMAPV4HEADER*>(header)->bV4AlphaMask;
            }
            if (alphaMask == 0 && compression == BI_RGB)
            {
                // De-facto convention: the unused high byte carries alpha.
                // ApplyAlpha ignores it when it is all zero.
                alphaMask = kAlphaMask;
            }

            if (alphaMask == kAlphaMask)
            {
                ApplyAlpha(reinterpret_cast<const std::uint32_t*>(bits), bottomUp,
                           static_cast<std::uint32_t*>(targetBits), width, height, background, true);
            }
        }

        imageSize = { width, height };
        return bitmap;
    }
}

namespace
{
    /// @brief Creates a top-down 32 bpp DIB section; @p bits receives the pixels.
    HBITMAP CreateTopDownDib(int width, int height, void*& bits)
    {
        BITMAPINFO info{};
        info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth       = width;
        info.bmiHeader.biHeight      = -height;
        info.bmiHeader.biPlanes      = 1;
        info.bmiHeader.biBitCount    = 32;
        info.bmiHeader.biCompression = BI_RGB;
        return CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    }

    /**
     * @brief Reads a string through the usual WIC "ask for the length first"
     *        protocol.
     */
    template <typename Getter>
    std::wstring GetWicString(Getter getter)
    {
        UINT length = 0;
        if (FAILED(getter(0, nullptr, &length)) || length == 0)
        {
            return {};
        }

        std::wstring text(length, L'\0');
        if (FAILED(getter(length, text.data(), &length)))
        {
            return {};
        }
        text.resize(wcsnlen(text.c_str(), text.size()));
        return text;
    }

    /// @brief Friendly name of a WIC component such as a pixel format.
    std::wstring GetComponentName(IWICImagingFactory* factory, REFCLSID component)
    {
        ComPtr<IWICComponentInfo> info;
        if (FAILED(factory->CreateComponentInfo(component, &info)))
        {
            return {};
        }
        return GetWicString([&](UINT size, WCHAR* buffer, UINT* actual)
                            { return info->GetFriendlyName(size, buffer, actual); });
    }

    /// @brief EXIF orientation of a frame, 1 if there is none.
    UINT GetOrientation(IWICBitmapFrameDecode* frame)
    {
        ComPtr<IWICMetadataQueryReader> reader;
        if (FAILED(frame->GetMetadataQueryReader(&reader)))
        {
            return 1;
        }

        UINT orientation = 1;
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(reader->GetMetadataByName(L"System.Photo.Orientation", &value)) &&
            value.vt == VT_UI2 && value.uiVal >= 1 && value.uiVal <= 8)
        {
            orientation = value.uiVal;
        }
        PropVariantClear(&value);
        return orientation;
    }

    /**
     * @brief Maps an EXIF orientation onto the WIC transform that undoes it.
     *
     * WIC rotates clockwise first and flips afterwards.
     */
    WICBitmapTransformOptions OrientationTransform(UINT orientation)
    {
        switch (orientation)
        {
        case 2:  return WICBitmapTransformFlipHorizontal;
        case 3:  return WICBitmapTransformRotate180;
        case 4:  return WICBitmapTransformFlipVertical;
        case 5:  return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6:  return WICBitmapTransformRotate90;
        case 7:  return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8:  return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
        }
    }
}

ClipboardImage::~ClipboardImage()
{
    Reset();
}

ClipboardImage::ClipboardImage(ClipboardImage&& other) noexcept
    : m_bitmap(std::exchange(other.m_bitmap, nullptr))
    , m_size(std::exchange(other.m_size, SIZE{}))
{
}

ClipboardImage& ClipboardImage::operator=(ClipboardImage&& other) noexcept
{
    if (this != &other)
    {
        Reset();
        m_bitmap = std::exchange(other.m_bitmap, nullptr);
        m_size   = std::exchange(other.m_size, SIZE{});
    }
    return *this;
}

void ClipboardImage::Reset() noexcept
{
    if (m_bitmap != nullptr)
    {
        DeleteObject(m_bitmap);
        m_bitmap = nullptr;
    }
    m_size = {};
}

namespace
{
    /// @brief Creates the WIC factory; requires COM on the calling thread.
    ComPtr<IWICImagingFactory> CreateWicFactory()
    {
        ComPtr<IWICImagingFactory> factory;
        const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_PPV_ARGS(&factory));
        if (FAILED(hr))
        {
            LOG_DETAILED_MESSAGE(Error, L"WIC imaging factory not available",
                                 L"HRESULT " + std::to_wstring(static_cast<unsigned long>(hr)));
        }
        return factory;
    }

    /**
     * @brief Decodes the first frame of a WIC decoder into a DIB section.
     *
     * Shared by image files and the clipboard's PNG format.
     *
     * @param factory    WIC factory.
     * @param decoder    Decoder positioned on the image data.
     * @param background Colour transparent pixels are blended with.
     * @param[out] info  Receives the format details; may be @c nullptr.
     * @param[out] size  Receives the size of the decoded bitmap.
     * @return The bitmap, or @c nullptr on failure.
     */
    HBITMAP DecodeWithWic(IWICImagingFactory* factory, IWICBitmapDecoder* decoder, COLORREF background,
                          ImageFileInfo* info, SIZE& size)
    {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0;
        UINT height = 0;
        if (FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
            width == 0 || height == 0)
        {
            return nullptr;
        }

        const UINT orientation = GetOrientation(frame.Get());

        if (info != nullptr)
        {
            *info = {};
            info->size = { static_cast<LONG>(width), static_cast<LONG>(height) };
            info->orientation = orientation;
            decoder->GetFrameCount(&info->frames);
            frame->GetResolution(&info->dpiX, &info->dpiY);

            ComPtr<IWICBitmapDecoderInfo> decoderInfo;
            if (SUCCEEDED(decoder->GetDecoderInfo(&decoderInfo)))
            {
                info->codec = GetWicString([&](UINT length, WCHAR* buffer, UINT* actual)
                                           { return decoderInfo->GetFriendlyName(length, buffer, actual); });
                info->mimeTypes = GetWicString([&](UINT length, WCHAR* buffer, UINT* actual)
                                               { return decoderInfo->GetMimeTypes(length, buffer, actual); });
            }

            WICPixelFormatGUID pixelFormat{};
            if (SUCCEEDED(frame->GetPixelFormat(&pixelFormat)))
            {
                info->pixelFormat = GetComponentName(factory, pixelFormat);
            }
        }

        ComPtr<IWICBitmapSource> source = frame;

        // Huge images are reduced while decoding instead of being rejected.
        const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
        if (pixels > kMaxPixels)
        {
            const double scale = std::sqrt(static_cast<double>(kMaxPixels) / static_cast<double>(pixels));
            const UINT scaledWidth  = std::max(1u, static_cast<UINT>(width * scale));
            const UINT scaledHeight = std::max(1u, static_cast<UINT>(height * scale));

            ComPtr<IWICBitmapScaler> scaler;
            if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(source.Get(), scaledWidth, scaledHeight, WICBitmapInterpolationModeFant)))
            {
                return nullptr;
            }
            source = scaler;
        }

        if (const WICBitmapTransformOptions transform = OrientationTransform(orientation);
            transform != WICBitmapTransformRotate0)
        {
            // The flip rotator pulls its source pixel by pixel, a codec
            // delivers whole scanlines: on the decoder directly, a rotation
            // by 90 or 270 degrees decodes the image again for every output
            // row and takes minutes for a photo (see the remarks on
            // IWICBitmapFlipRotator). So the pixels are decoded into memory
            // once and rotated there.
            ComPtr<IWICBitmap> buffered;
            ComPtr<IWICBitmapFlipRotator> rotator;
            if (SUCCEEDED(factory->CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad, &buffered)) &&
                SUCCEEDED(factory->CreateBitmapFlipRotator(&rotator)) &&
                SUCCEEDED(rotator->Initialize(buffered.Get(), transform)))
            {
                source = rotator;
            }
        }

        // Straight (not premultiplied) BGRA, the layout ApplyAlpha expects.
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
            FAILED(converter->GetSize(&width, &height)))
        {
            return nullptr;
        }

        void* bits = nullptr;
        HBITMAP bitmap = CreateTopDownDib(static_cast<int>(width), static_cast<int>(height), bits);
        if (bitmap == nullptr)
        {
            LOG_DETAILED_MESSAGE(Error, L"CreateDIBSection failed",
                                 L"GetLastError: " + std::to_wstring(GetLastError()));
            return nullptr;
        }

        const UINT stride = width * 4;
        const HRESULT hr = converter->CopyPixels(nullptr, stride, stride * height, static_cast<BYTE*>(bits));
        if (FAILED(hr))
        {
            LOG_DETAILED_MESSAGE(Warning, L"WIC could not decode the image",
                                 L"HRESULT " + std::to_wstring(static_cast<unsigned long>(hr)));
            DeleteObject(bitmap);
            return nullptr;
        }

        auto* pixelsOut = static_cast<std::uint32_t*>(bits);
        ApplyAlpha(pixelsOut, false, pixelsOut, static_cast<int>(width), static_cast<int>(height),
                   background, false);

        size = { static_cast<LONG>(width), static_cast<LONG>(height) };
        return bitmap;
    }

    /// @brief Decodes an encoded image (PNG, ...) held in a clipboard format.
    HBITMAP DecodeEncodedFormat(UINT format, COLORREF background, SIZE& size)
    {
        HANDLE data = GetClipboardData(format);
        if (data == nullptr)
        {
            LOG_DETAILED_MESSAGE(Warning, L"GetClipboardData failed for an encoded image",
                                 L"GetLastError: " + std::to_wstring(GetLastError()));
            return nullptr;
        }

        const SIZE_T length = GlobalSize(data);
        auto* bytes = static_cast<BYTE*>(GlobalLock(data));
        if (bytes == nullptr || length == 0 || length > MAXDWORD)
        {
            if (bytes != nullptr)
            {
                GlobalUnlock(data);
            }
            return nullptr;
        }

        HBITMAP bitmap = nullptr;
        ComPtr<IWICImagingFactory> factory = CreateWicFactory();
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        if (factory &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(bytes, static_cast<DWORD>(length))) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                       &decoder)))
        {
            bitmap = DecodeWithWic(factory.Get(), decoder.Get(), background, nullptr, size);
        }

        // The decoder reads from the locked memory, so it must be gone first.
        decoder.Reset();
        stream.Reset();
        GlobalUnlock(data);
        return bitmap;
    }

    /// @brief Decodes a packed DIB clipboard format (CF_DIB, CF_DIBV5).
    HBITMAP DecodeDibFormat(UINT format, COLORREF background, SIZE& size)
    {
        HANDLE data = GetClipboardData(format);
        if (data == nullptr)
        {
            LOG_DETAILED_MESSAGE(Warning, L"GetClipboardData failed for a DIB",
                                 L"format " + std::to_wstring(format) +
                                 L", GetLastError: " + std::to_wstring(GetLastError()));
            return nullptr;
        }

        HBITMAP bitmap = nullptr;
        if (const void* bytes = GlobalLock(data))
        {
            bitmap = DecodePackedDib(bytes, GlobalSize(data), background, size);
            GlobalUnlock(data);
        }
        return bitmap;
    }
}

ClipboardImage ClipboardImage::FromClipboard(COLORREF background, std::wstring* source)
{
    ClipboardImage image;

    struct Candidate
    {
        UINT           format;
        bool           encoded;
        const wchar_t* name;
    };
    std::vector<Candidate> candidates;

    static const UINT pngFormat = RegisterClipboardFormatW(L"PNG");
    static const UINT mimePngFormat = RegisterClipboardFormatW(L"image/png");
    for (const UINT format : { pngFormat, mimePngFormat })
    {
        if (format != 0 && IsClipboardFormatAvailable(format))
        {
            candidates.push_back({ format, true, format == pngFormat ? L"PNG" : L"image/png" });
        }
    }

    // A native CF_DIBV5 first, then CF_DIB; a synthesized CF_DIBV5 is the
    // last resort, in case the conversion to CF_DIB is what failed.
    const UINT preferred = ChooseFormat();
    if (preferred == CF_DIBV5)
    {
        candidates.push_back({ CF_DIBV5, false, L"CF_DIBV5" });
    }
    if (preferred != 0)
    {
        candidates.push_back({ CF_DIB, false, L"CF_DIB" });
        if (preferred != CF_DIBV5)
        {
            candidates.push_back({ CF_DIBV5, false, L"CF_DIBV5 (synthesized)" });
        }
    }

    for (const Candidate& candidate : candidates)
    {
        SIZE size{};
        HBITMAP bitmap = candidate.encoded ? DecodeEncodedFormat(candidate.format, background, size)
                                           : DecodeDibFormat(candidate.format, background, size);
        if (bitmap != nullptr)
        {
            image.m_bitmap = bitmap;
            image.m_size = size;
            if (source != nullptr)
            {
                *source = candidate.name;
            }
            return image;
        }
        LOG_DETAILED_MESSAGE(Warning, L"Clipboard image format could not be decoded", candidate.name);
    }

    return image;
}

ClipboardImage ClipboardImage::FromFile(const std::filesystem::path& path, COLORREF background,
                                        ImageFileInfo* info)
{
    ClipboardImage image;

    ComPtr<IWICImagingFactory> factory = CreateWicFactory();
    if (!factory)
    {
        return image;
    }

    // Fails quickly with WINCODEC_ERR_COMPONENTNOTFOUND for anything that is
    // not an image, which makes this the image detection as well.
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)))
    {
        return image;
    }

    image.m_bitmap = DecodeWithWic(factory.Get(), decoder.Get(), background, info, image.m_size);
    if (image.m_bitmap == nullptr)
    {
        image.m_size = {};
        LOG_DETAILED_MESSAGE(Warning, L"Image file could not be decoded", path.wstring());
    }
    return image;
}

ClipboardImage ClipboardImage::FromStream(IStream* stream, COLORREF background, ImageFileInfo* info)
{
    ClipboardImage image;
    if (stream == nullptr)
    {
        return image;
    }

    ComPtr<IWICImagingFactory> factory = CreateWicFactory();
    ComPtr<IWICBitmapDecoder> decoder;
    if (!factory || FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad,
                                                            &decoder)))
    {
        return image;
    }

    image.m_bitmap = DecodeWithWic(factory.Get(), decoder.Get(), background, info, image.m_size);
    if (image.m_bitmap == nullptr)
    {
        image.m_size = {};
        LOG_MESSAGE(Warning, L"Image stream could not be decoded");
    }
    return image;
}

ClipboardImage ClipboardImage::FromPremultipliedBgra(const std::uint8_t* pixels, int width, int height, int stride,
                                                     COLORREF background)
{
    ClipboardImage image;
    if (pixels == nullptr || width <= 0 || height <= 0 || stride < width * 4 ||
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > kMaxPixels)
    {
        return image;
    }

    void* bits = nullptr;
    HBITMAP bitmap = CreateTopDownDib(width, height, bits);
    if (bitmap == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"CreateDIBSection failed",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return image;
    }

    // Premultiplied: colour + background * (1 - alpha), no division by alpha.
    const std::uint32_t bgRed   = GetRValue(background);
    const std::uint32_t bgGreen = GetGValue(background);
    const std::uint32_t bgBlue  = GetBValue(background);
    auto over = [](std::uint32_t colour, std::uint32_t back, std::uint32_t alpha)
    {
        return std::min<std::uint32_t>(255, colour + (back * (255 - alpha) + 127) / 255);
    };

    auto* out = static_cast<std::uint32_t*>(bits);
    for (int y = 0; y < height; ++y)
    {
        const std::uint8_t* row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        for (int x = 0; x < width; ++x, ++out)
        {
            std::uint32_t pixel;
            std::memcpy(&pixel, row + static_cast<std::size_t>(x) * 4, sizeof(pixel));
            const std::uint32_t alpha = pixel >> 24;
            if (alpha != 0xFF)
            {
                const std::uint32_t blue  = over(pixel         & 0xFF, bgBlue,  alpha);
                const std::uint32_t green = over((pixel >> 8)  & 0xFF, bgGreen, alpha);
                const std::uint32_t red   = over((pixel >> 16) & 0xFF, bgRed,   alpha);
                pixel = (red << 16) | (green << 8) | blue;
            }
            *out = 0xFF000000 | pixel;
        }
    }

    image.m_bitmap = bitmap;
    image.m_size = { width, height };
    return image;
}

std::vector<std::uint8_t> ClipboardImage::EncodePng() const
{
    std::vector<std::uint8_t> png;
    DIBSECTION section{};
    if (Empty() || GetObjectW(m_bitmap, sizeof(section), &section) != sizeof(section) ||
        section.dsBm.bmBits == nullptr)
    {
        return png;
    }
    GdiFlush();  // the bits may still be drawn to

    const UINT width = static_cast<UINT>(m_size.cx);
    const UINT height = static_cast<UINT>(m_size.cy);
    const UINT stride = width * 4;

    ComPtr<IWICImagingFactory> factory = CreateWicFactory();
    ComPtr<IWICBitmap> source;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    // 32 bpp without alpha: transparency is blended in; the encoder writes 24 bpp.
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (!factory ||
        FAILED(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGR, stride, stride * height,
                                               static_cast<BYTE*>(section.dsBm.bmBits), &source)) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(width, height)) ||
        FAILED(frame->SetPixelFormat(&format)) ||
        FAILED(frame->WriteSource(source.Get(), nullptr)) ||  // converts to the format agreed on
        FAILED(frame->Commit()) ||
        FAILED(encoder->Commit()))
    {
        LOG_MESSAGE(Warning, L"Image could not be encoded as PNG");
        return png;
    }

    HGLOBAL memory = nullptr;
    if (SUCCEEDED(GetHGlobalFromStream(stream.Get(), &memory)))
    {
        STATSTG stat{};
        if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart <= GlobalSize(memory))
        {
            if (const auto* bytes = static_cast<const std::uint8_t*>(GlobalLock(memory)))
            {
                png.assign(bytes, bytes + static_cast<std::size_t>(stat.cbSize.QuadPart));
                GlobalUnlock(memory);
            }
        }
    }
    return png;
}

SIZE ClipboardImage::FitToWidth(int maxWidth) const noexcept
{
    if (Empty() || maxWidth <= 0)
    {
        return {};
    }

    if (m_size.cx <= maxWidth)
    {
        return m_size;
    }

    const LONG height = static_cast<LONG>(
        (static_cast<std::int64_t>(m_size.cy) * maxWidth + m_size.cx / 2) / m_size.cx);
    return { maxWidth, std::max(1L, height) };
}

ClipboardImage ClipboardImage::Crop(const RECT& area) const
{
    ClipboardImage part;

    RECT bounds{ 0, 0, m_size.cx, m_size.cy };
    RECT clipped{};
    if (Empty() || !IntersectRect(&clipped, &area, &bounds))
    {
        return part;
    }

    const int width = clipped.right - clipped.left;
    const int height = clipped.bottom - clipped.top;

    void* bits = nullptr;
    HBITMAP bitmap = CreateTopDownDib(width, height, bits);
    if (bitmap == nullptr)
    {
        return part;
    }

    HDC sourceDc = CreateCompatibleDC(nullptr);
    HDC targetDc = CreateCompatibleDC(nullptr);
    if (sourceDc != nullptr && targetDc != nullptr)
    {
        HGDIOBJ previousSource = SelectObject(sourceDc, m_bitmap);
        HGDIOBJ previousTarget = SelectObject(targetDc, bitmap);
        BitBlt(targetDc, 0, 0, width, height, sourceDc, clipped.left, clipped.top, SRCCOPY);
        SelectObject(targetDc, previousTarget);
        SelectObject(sourceDc, previousSource);
    }
    if (sourceDc != nullptr)
    {
        DeleteDC(sourceDc);
    }
    if (targetDc != nullptr)
    {
        DeleteDC(targetDc);
    }

    part.m_bitmap = bitmap;
    part.m_size = { width, height };
    return part;
}

ClipboardImage ClipboardImage::ScaledToFit(int maxEdge) const
{
    ClipboardImage scaled;
    if (Empty() || maxEdge <= 0)
    {
        return scaled;
    }
    const int longer = std::max(m_size.cx, m_size.cy);
    if (longer <= maxEdge)
    {
        return Crop(RECT{ 0, 0, m_size.cx, m_size.cy });
    }
    const int width = std::max(1, MulDiv(m_size.cx, maxEdge, longer));
    const int height = std::max(1, MulDiv(m_size.cy, maxEdge, longer));

    void* bits = nullptr;
    HBITMAP bitmap = CreateTopDownDib(width, height, bits);
    if (bitmap == nullptr)
    {
        return scaled;
    }
    HDC sourceDc = CreateCompatibleDC(nullptr);
    HDC targetDc = CreateCompatibleDC(nullptr);
    if (sourceDc != nullptr && targetDc != nullptr)
    {
        HGDIOBJ previousSource = SelectObject(sourceDc, m_bitmap);
        HGDIOBJ previousTarget = SelectObject(targetDc, bitmap);
        // HALFTONE averages the pixels, so small print stays readable.
        SetStretchBltMode(targetDc, HALFTONE);
        SetBrushOrgEx(targetDc, 0, 0, nullptr);
        StretchBlt(targetDc, 0, 0, width, height, sourceDc, 0, 0, m_size.cx, m_size.cy, SRCCOPY);
        SelectObject(targetDc, previousTarget);
        SelectObject(sourceDc, previousSource);
    }
    if (sourceDc != nullptr)
    {
        DeleteDC(sourceDc);
    }
    if (targetDc != nullptr)
    {
        DeleteDC(targetDc);
    }
    scaled.m_bitmap = bitmap;
    scaled.m_size = { width, height };
    return scaled;
}

ClipboardImage ClipboardImage::Rotated(int quarterTurns) const
{
    ClipboardImage turned;
    const int turns = ((quarterTurns % 4) + 4) % 4;
    if (Empty())
    {
        return turned;
    }
    if (turns == 0)
    {
        return Crop(RECT{ 0, 0, m_size.cx, m_size.cy });
    }

    DIBSECTION section{};
    if (GetObjectW(m_bitmap, sizeof(section), &section) != sizeof(section) || section.dsBm.bmBits == nullptr)
    {
        return turned;
    }

    const int width = m_size.cx;
    const int height = m_size.cy;
    const int targetWidth = turns == 2 ? width : height;
    const int targetHeight = turns == 2 ? height : width;

    void* bits = nullptr;
    HBITMAP bitmap = CreateTopDownDib(targetWidth, targetHeight, bits);
    if (bitmap == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"CreateDIBSection failed",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return turned;
    }

    GdiFlush();  // GDI may still be writing into the source

    // 32 bpp top-down rows without padding. Copied in tiles, so the
    // column-wise writes of a quarter turn stay in the cache.
    const auto* source = static_cast<const std::uint32_t*>(section.dsBm.bmBits);
    auto* target = static_cast<std::uint32_t*>(bits);
    const auto sourceStride = static_cast<std::size_t>(width);
    const auto targetStride = static_cast<std::size_t>(targetWidth);
    constexpr int kTile = 64;
    for (int tileY = 0; tileY < height; tileY += kTile)
    {
        const int endY = std::min(height, tileY + kTile);
        for (int tileX = 0; tileX < width; tileX += kTile)
        {
            const int endX = std::min(width, tileX + kTile);
            for (int y = tileY; y < endY; ++y)
            {
                const std::uint32_t* row = source + static_cast<std::size_t>(y) * sourceStride;
                for (int x = tileX; x < endX; ++x)
                {
                    std::size_t at = 0;
                    switch (turns)
                    {
                    case 1:  // clockwise: (x, y) -> (height - 1 - y, x)
                        at = static_cast<std::size_t>(x) * targetStride + static_cast<std::size_t>(height - 1 - y);
                        break;
                    case 2:  // half turn: (x, y) -> (width - 1 - x, height - 1 - y)
                        at = static_cast<std::size_t>(height - 1 - y) * targetStride +
                             static_cast<std::size_t>(width - 1 - x);
                        break;
                    default:  // counter-clockwise: (x, y) -> (y, width - 1 - x)
                        at = static_cast<std::size_t>(width - 1 - x) * targetStride + static_cast<std::size_t>(y);
                        break;
                    }
                    target[at] = row[x];
                }
            }
        }
    }

    turned.m_bitmap = bitmap;
    turned.m_size = { targetWidth, targetHeight };
    return turned;
}

HGLOBAL ClipboardImage::CreatePackedDib() const
{
    if (Empty())
    {
        return nullptr;
    }

    BITMAPINFOHEADER header{};
    header.biSize        = sizeof(header);
    header.biWidth       = m_size.cx;
    header.biHeight      = m_size.cy;  // bottom-up, the most compatible layout
    header.biPlanes      = 1;
    header.biBitCount    = 24;
    header.biCompression = BI_RGB;

    const std::uint64_t stride = Stride(static_cast<std::uint64_t>(m_size.cx), 24);
    const std::uint64_t bitsSize = stride * static_cast<std::uint64_t>(m_size.cy);
    header.biSizeImage = static_cast<DWORD>(bitsSize);

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(sizeof(header) + bitsSize));
    if (memory == nullptr)
    {
        return nullptr;
    }

    bool converted = false;
    if (auto* bytes = static_cast<std::uint8_t*>(GlobalLock(memory)))
    {
        std::memcpy(bytes, &header, sizeof(header));
        if (HDC screen = GetDC(nullptr))
        {
            converted = GetDIBits(screen, m_bitmap, 0, static_cast<UINT>(m_size.cy), bytes + sizeof(header),
                                  reinterpret_cast<BITMAPINFO*>(bytes), DIB_RGB_COLORS) != 0;
            ReleaseDC(nullptr, screen);
        }
        GlobalUnlock(memory);
    }

    if (!converted)
    {
        GlobalFree(memory);
        return nullptr;
    }
    return memory;
}

void ClipboardImage::Draw(HDC hdc, const RECT& dest, bool pixelated) const
{
    if (Empty())
    {
        return;
    }

    const int width  = dest.right - dest.left;
    const int height = dest.bottom - dest.top;
    if (width <= 0 || height <= 0)
    {
        return;
    }

    // Only the part that can show: a zoomed image may be far larger than
    // the window, and stretching all of it would be slow.
    RECT clip{};
    RECT visible = dest;
    if (GetClipBox(hdc, &clip) != ERROR && !IntersectRect(&visible, &dest, &clip))
    {
        return;
    }

    // The source pixels behind the visible part, and exactly where they go,
    // so neighbouring paints line up.
    auto toSource = [](LONG offset, LONG imageSize, int displaySize, bool up)
    {
        const std::int64_t scaled = static_cast<std::int64_t>(offset) * imageSize;
        const std::int64_t value = up ? (scaled + displaySize - 1) / displaySize : scaled / displaySize;
        return static_cast<LONG>(std::clamp<std::int64_t>(value, 0, imageSize));
    };
    auto toDest = [](LONG pixel, LONG imageSize, int displaySize)
    {
        return static_cast<LONG>(static_cast<std::int64_t>(pixel) * displaySize / imageSize);
    };
    const LONG sourceLeft   = toSource(visible.left - dest.left, m_size.cx, width, false);
    const LONG sourceRight  = toSource(visible.right - dest.left, m_size.cx, width, true);
    const LONG sourceTop    = toSource(visible.top - dest.top, m_size.cy, height, false);
    const LONG sourceBottom = toSource(visible.bottom - dest.top, m_size.cy, height, true);
    if (sourceRight <= sourceLeft || sourceBottom <= sourceTop)
    {
        return;
    }
    const RECT target{ dest.left + toDest(sourceLeft, m_size.cx, width), dest.top + toDest(sourceTop, m_size.cy, height),
                       dest.left + toDest(sourceRight, m_size.cx, width),
                       dest.top + toDest(sourceBottom, m_size.cy, height) };

    HDC memoryDc = CreateCompatibleDC(hdc);
    if (memoryDc == nullptr)
    {
        return;
    }

    HGDIOBJ previous = SelectObject(memoryDc, m_bitmap);

    const int sourceWidth  = sourceRight - sourceLeft;
    const int sourceHeight = sourceBottom - sourceTop;
    const int targetWidth  = target.right - target.left;
    const int targetHeight = target.bottom - target.top;

    if (targetWidth == sourceWidth && targetHeight == sourceHeight)
    {
        BitBlt(hdc, target.left, target.top, targetWidth, targetHeight, memoryDc, sourceLeft, sourceTop, SRCCOPY);
    }
    else
    {
        // HALFTONE averages the source pixels, which keeps downscaled
        // screenshots and text legible. Enlarged, COLORONCOLOR shows each
        // pixel as a sharp square, as image viewers do. The brush origin has
        // to be set after switching to HALFTONE, otherwise the pattern is
        // misaligned.
        const int previousMode = SetStretchBltMode(hdc, pixelated ? COLORONCOLOR : HALFTONE);
        POINT previousOrigin{};
        SetBrushOrgEx(hdc, 0, 0, &previousOrigin);

        StretchBlt(hdc, target.left, target.top, targetWidth, targetHeight,
                   memoryDc, sourceLeft, sourceTop, sourceWidth, sourceHeight, SRCCOPY);

        SetBrushOrgEx(hdc, previousOrigin.x, previousOrigin.y, nullptr);
        SetStretchBltMode(hdc, previousMode);
    }

    SelectObject(memoryDc, previous);
    DeleteDC(memoryDc);
}
