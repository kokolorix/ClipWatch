/**
 * @file PdfPreview.cpp
 * @brief Implementation of the PDF preview with Windows.Data.Pdf.
 */

#include "pch.h"
#include "PdfPreview.h"
#include "ClipboardImage.h"
#include "Log.h"

// Before the C++/WinRT headers, so they support classic COM interfaces
// (winrt::get_unknown, winrt::com_ptr<IStream>); WIN32_LEAN_AND_MEAN leaves it out.
#include <unknwn.h>
#include <shcore.h>
#include <shlwapi.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <functional>
#include <limits>
#include <string>
#include <thread>

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "Shcore.lib")
#pragma comment(lib, "Shlwapi.lib")

namespace
{
    using winrt::Windows::Data::Pdf::PdfDocument;
    using winrt::Windows::Data::Pdf::PdfPage;
    using winrt::Windows::Data::Pdf::PdfPageRenderOptions;
    using winrt::Windows::Storage::Streams::InMemoryRandomAccessStream;
    using winrt::Windows::Storage::Streams::IRandomAccessStream;

    /// Longer edge of a rendered page in pixels: about 120 dpi for A4, sharp
    /// at usual window widths, and some 5 MB per page as a 32 bpp bitmap.
    constexpr double kLongEdgePixels = 1400.0;

    /// Value of Windows::Storage::FileAccessMode::Read for CreateRandomAccessStreamOnFile.
    constexpr DWORD kFileAccessRead = 0;

    /// Device independent pixels (1/96 inch), the unit of PdfPage::Size.
    constexpr double kDipsPerInch = 96.0;

    void Add(std::vector<ContentBlock::Property>& properties, std::wstring label, std::wstring value)
    {
        properties.emplace_back(std::move(label), std::move(value));
    }

    /// @brief Name of a common paper size, with the orientation, or empty.
    std::wstring PaperName(double widthMm, double heightMm)
    {
        struct Paper
        {
            const wchar_t* name;
            double shortMm;
            double longMm;
        };
        static constexpr Paper kPapers[] = {
            { L"A3", 297.0, 420.0 },
            { L"A4", 210.0, 297.0 },
            { L"A5", 148.0, 210.0 },
            { L"A6", 105.0, 148.0 },
            { L"Letter", 215.9, 279.4 },
            { L"Legal", 215.9, 355.6 },
            { L"Tabloid", 279.4, 431.8 },
        };
        constexpr double kToleranceMm = 2.0;

        const double shortSide = std::min(widthMm, heightMm);
        const double longSide = std::max(widthMm, heightMm);
        for (const Paper& paper : kPapers)
        {
            if (std::abs(shortSide - paper.shortMm) <= kToleranceMm && std::abs(longSide - paper.longMm) <= kToleranceMm)
            {
                return std::wstring(paper.name) + (widthMm > heightMm ? L" landscape" : L" portrait");
            }
        }
        return {};
    }

    /// @brief "210 x 297 mm (595 x 842 pt), A4 portrait" for a size in DIPs.
    std::wstring FormatPageSize(float widthDips, float heightDips)
    {
        const double widthMm = widthDips * 25.4 / kDipsPerInch;
        const double heightMm = heightDips * 25.4 / kDipsPerInch;
        std::wstring text = std::format(L"{:.0f} x {:.0f} mm ({:.0f} x {:.0f} pt)", widthMm, heightMm,
                                        widthDips * 72.0 / kDipsPerInch, heightDips * 72.0 / kDipsPerInch);
        if (const std::wstring paper = PaperName(widthMm, heightMm); !paper.empty())
        {
            text += L", " + paper;
        }
        return text;
    }

    /// @brief Opens the file as a WinRT stream, without the StorageFile broker.
    IRandomAccessStream OpenFile(const std::filesystem::path& path)
    {
        IRandomAccessStream stream{ nullptr };
        const winrt::guid iid = winrt::guid_of<IRandomAccessStream>();
        winrt::check_hresult(CreateRandomAccessStreamOnFile(path.c_str(), kFileAccessRead,
                                                            reinterpret_cast<const GUID&>(iid),
                                                            winrt::put_abi(stream)));
        return stream;
    }

    /// @brief Wraps a copy of a document in memory as a WinRT stream.
    IRandomAccessStream OpenMemory(std::span<const std::uint8_t> data)
    {
        if (data.size() > std::numeric_limits<UINT>::max())
        {
            winrt::throw_hresult(E_OUTOFMEMORY);
        }
        winrt::com_ptr<IStream> memory;
        memory.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
        if (!memory)
        {
            winrt::throw_hresult(E_OUTOFMEMORY);
        }

        IRandomAccessStream stream{ nullptr };
        const winrt::guid iid = winrt::guid_of<IRandomAccessStream>();
        winrt::check_hresult(CreateRandomAccessStreamOverStream(memory.get(), BSOS_DEFAULT,
                                                                reinterpret_cast<const GUID&>(iid),
                                                                winrt::put_abi(stream)));
        return stream;
    }

    /// @brief Renders one page to PNG and decodes it.
    ClipboardImage RenderPage(const PdfPage& page, COLORREF background)
    {
        const auto size = page.Size();  // DIPs, crop box and rotation applied
        const double longEdge = std::max(size.Width, size.Height);
        if (!(longEdge > 0.0))
        {
            return {};
        }

        // Only the width: the renderer keeps the aspect ratio. The background
        // stays the default white, as on paper.
        PdfPageRenderOptions options;
        const double scale = kLongEdgePixels / longEdge;
        options.DestinationWidth(static_cast<std::uint32_t>(std::max(1.0, std::round(size.Width * scale))));

        InMemoryRandomAccessStream png;
        page.RenderToStreamAsync(png, options).get();  // PNG is the default encoder
        png.Seek(0);

        winrt::com_ptr<IStream> stream;
        winrt::check_hresult(CreateStreamOverRandomAccessStream(winrt::get_unknown(png), __uuidof(IStream),
                                                                stream.put_void()));
        return ClipboardImage::FromStream(stream.get(), background);
    }

    /// @brief Does the work of RenderPdfPreview; throws on WinRT errors.
    void Render(const std::function<IRandomAccessStream()>& open, unsigned maxPages, COLORREF background,
                const std::stop_token& stop, PdfPreview& preview)
    {
        const PdfDocument document = PdfDocument::LoadFromStreamAsync(open()).get();
        const std::uint32_t pageCount = document.PageCount();

        Add(preview.properties, L"Pages", std::to_wstring(pageCount));
        if (document.IsPasswordProtected())
        {
            // Opened without a password, so only permissions are restricted.
            Add(preview.properties, L"Protection", L"Owner password (restricted permissions)");
        }

        const std::uint32_t shown = std::min<std::uint32_t>(pageCount, maxPages);
        for (std::uint32_t index = 0; index < shown; ++index)
        {
            if (stop.stop_requested())
            {
                return;
            }

            const PdfPage page = document.GetPage(index);
            if (index == 0)
            {
                Add(preview.properties, L"Page size", FormatPageSize(page.Size().Width, page.Size().Height));
            }

            ClipboardImage image = RenderPage(page, background);
            preview.blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note,
                                                            std::format(L"Page {} of {}", index + 1, pageCount)));
            if (image.Empty())
            {
                preview.blocks.push_back(
                    ContentBlock::MakeText(ContentBlock::Style::Note, L"The page could not be rendered."));
            }
            else
            {
                preview.blocks.push_back(ContentBlock::MakeImage(std::move(image)));
            }
        }

        if (pageCount > shown)
        {
            const std::uint32_t rest = pageCount - shown;
            preview.blocks.push_back(ContentBlock::MakeText(
                ContentBlock::Style::Note,
                std::format(L"{} more page{} not shown (View > PDF preview).", rest, rest == 1 ? L"" : L"s")));
        }
    }

    /**
     * @brief Runs Render on a thread in the multi-threaded apartment and
     *        turns errors into a note.
     *
     * @param open   Opens the document; called on that thread.
     * @param source Names the document in the log.
     */
    PdfPreview RenderOnMtaThread(const std::function<IRandomAccessStream()>& open, const std::wstring& source,
                                 unsigned maxPages, COLORREF background, const std::stop_token& stop)
    {
        PdfPreview preview;
        if (maxPages == 0)
        {
            return preview;
        }

        std::thread worker([&]
        {
            Log::NameCurrentThread(L"PdfPreview");
            bool initialized = false;
            std::wstring problem;
            try
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                initialized = true;
                Render(open, maxPages, background, stop, preview);
            }
            catch (const winrt::hresult_error& error)
            {
                if (error.code() == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD))
                {
                    Add(preview.properties, L"Protection", L"Password required to open");
                    problem = L"No preview: the document is password protected.";
                }
                else
                {
                    problem = std::format(L"No preview: {} (0x{:08X})", std::wstring(error.message()),
                                          static_cast<std::uint32_t>(error.code().value));
                }
            }
            catch (const std::exception& error)
            {
                problem = L"No preview: " + std::wstring(error.what(), error.what() + std::strlen(error.what()));
            }
            catch (...)
            {
                problem = L"No preview: unexpected error.";
            }

            if (!problem.empty())
            {
                LOG_DETAILED_MESSAGE(Warning, L"PDF preview failed", source + L": " + problem);
                preview.blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, std::move(problem)));
            }
            if (initialized)
            {
                winrt::uninit_apartment();
            }
        });
        worker.join();

        return preview;
    }
}

PdfPreview RenderPdfPreview(const std::filesystem::path& path, unsigned maxPages, COLORREF background,
                            std::stop_token stop)
{
    return RenderOnMtaThread([&] { return OpenFile(path); }, path.wstring(), maxPages, background, stop);
}

PdfPreview RenderPdfPreview(std::span<const std::uint8_t> data, unsigned maxPages, COLORREF background,
                            std::stop_token stop)
{
    return RenderOnMtaThread([&] { return OpenMemory(data); },
                             std::format(L"document in memory, {} bytes", data.size()), maxPages, background, stop);
}
