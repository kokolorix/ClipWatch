/**
 * @file Clipboard.cpp
 * @brief Implementation of the clipboard helpers.
 */

#include "pch.h"
#include "Clipboard.h"
#include <oleidl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

namespace
{
    /// Attempts to open the clipboard for writing.
    constexpr int kOpenAttempts = 10;

    /// Pause between two attempts, in milliseconds.
    constexpr DWORD kOpenDelay = 10;

    /// @brief Opens the clipboard, retrying for a moment if another
    ///        application holds it.
    bool OpenClipboardWithRetry(HWND hWnd)
    {
        for (int attempt = 0; attempt < kOpenAttempts; ++attempt)
        {
            if (OpenClipboard(hWnd))
            {
                return true;
            }
            Sleep(kOpenDelay);
        }
        return false;
    }

    /// @brief Copies text into a movable global block with terminating zero.
    HGLOBAL CreateTextBlock(std::wstring_view text)
    {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
        if (memory == nullptr)
        {
            return nullptr;
        }

        auto* buffer = static_cast<wchar_t*>(GlobalLock(memory));
        if (buffer == nullptr)
        {
            GlobalFree(memory);
            return nullptr;
        }
        if (!text.empty())
        {
            std::memcpy(buffer, text.data(), text.size() * sizeof(wchar_t));
        }
        buffer[text.size()] = L'\0';
        GlobalUnlock(memory);
        return memory;
    }

    /// @brief Hands a block to the clipboard, or frees it if that fails.
    bool Place(UINT format, HGLOBAL memory)
    {
        if (memory == nullptr)
        {
            return false;
        }
        // The clipboard owns the block once this succeeds.
        if (SetClipboardData(format, memory) == nullptr)
        {
            GlobalFree(memory);
            return false;
        }
        return true;
    }

    /// @brief Copies a global memory block into a byte vector.
    std::vector<std::byte> CopyBlock(HANDLE data)
    {
        std::vector<std::byte> bytes;
        if (data == nullptr)
        {
            return bytes;
        }
        const SIZE_T size = GlobalSize(data);
        if (const void* source = GlobalLock(data))
        {
            bytes.resize(size);
            std::memcpy(bytes.data(), source, size);
            GlobalUnlock(data);
        }
        return bytes;
    }

    /// @brief Copies a byte range into a new movable global block.
    HGLOBAL CreateBlock(const void* data, SIZE_T size)
    {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
        if (memory == nullptr)
        {
            return nullptr;
        }
        void* target = GlobalLock(memory);
        if (target == nullptr)
        {
            GlobalFree(memory);
            return nullptr;
        }
        std::memcpy(target, data, size);
        GlobalUnlock(memory);
        return memory;
    }

    /**
     * @brief Prefixes a packed DIB with a file header, giving a .bmp file.
     *
     * The pixels start after the header, the colour masks and the colour
     * table; their sizes depend on the header version and compression.
     */
    std::vector<std::byte> PackedDibToBmpFile(const std::vector<std::byte>& dib)
    {
        if (dib.size() < sizeof(BITMAPINFOHEADER))
        {
            return {};
        }
        BITMAPINFOHEADER header{};
        std::memcpy(&header, dib.data(), sizeof(header));
        if (header.biSize < sizeof(BITMAPINFOHEADER) || header.biSize > dib.size())
        {
            return {};
        }

        std::size_t offset = header.biSize;
        // Only the version 1 header is followed by separate colour masks.
        if (header.biSize == sizeof(BITMAPINFOHEADER))
        {
            if (header.biCompression == BI_BITFIELDS)
            {
                offset += 3 * sizeof(DWORD);
            }
            else if (header.biCompression == 6 /* BI_ALPHABITFIELDS */)
            {
                offset += 4 * sizeof(DWORD);
            }
        }
        std::size_t colours = header.biClrUsed;
        if (colours == 0 && header.biBitCount <= 8)
        {
            colours = std::size_t{ 1 } << header.biBitCount;
        }
        offset += colours * sizeof(RGBQUAD);
        if (offset > dib.size())
        {
            return {};
        }

        BITMAPFILEHEADER file{};
        file.bfType = 0x4D42;  // "BM"
        file.bfSize = static_cast<DWORD>(sizeof(file) + dib.size());
        file.bfOffBits = static_cast<DWORD>(sizeof(file) + offset);

        std::vector<std::byte> bmp(sizeof(file) + dib.size());
        std::memcpy(bmp.data(), &file, sizeof(file));
        std::memcpy(bmp.data() + sizeof(file), dib.data(), dib.size());
        return bmp;
    }

    /// @brief A clipboard format with the data to place for it.
    struct FormatBlock
    {
        UINT    format = 0;
        HGLOBAL memory = nullptr;
    };

    /**
     * @brief Renders every @c HGLOBAL format of the shell's data object for
     *        the items, as Explorer would put them on the clipboard.
     */
    std::vector<FormatBlock> RenderShellDataObject(std::span<const std::filesystem::path> paths)
    {
        using Microsoft::WRL::ComPtr;

        // Const items, as SHCreateShellItemArrayFromIDLists takes them.
        std::vector<PCIDLIST_ABSOLUTE> items;
        for (const auto& path : paths)
        {
            PIDLIST_ABSOLUTE item = nullptr;
            if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr)))
            {
                break;
            }
            items.push_back(item);
        }

        std::vector<FormatBlock> blocks;
        ComPtr<IShellItemArray> array;
        ComPtr<IDataObject> dataObject;
        ComPtr<IEnumFORMATETC> formats;
        if (items.size() == paths.size() &&
            SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(items.size()),
                                                        items.data(),
                                                        &array)) &&
            SUCCEEDED(array->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&dataObject))) &&
            SUCCEEDED(dataObject->EnumFormatEtc(DATADIR_GET, &formats)))
        {
            FORMATETC format{};
            while (formats->Next(1, &format, nullptr) == S_OK)
            {
                if (format.ptd != nullptr)
                {
                    CoTaskMemFree(format.ptd);
                    format.ptd = nullptr;
                }
                if ((format.tymed & TYMED_HGLOBAL) == 0 || format.dwAspect != DVASPECT_CONTENT)
                {
                    continue;
                }
                format.tymed = TYMED_HGLOBAL;
                format.lindex = -1;

                STGMEDIUM medium{};
                if (FAILED(dataObject->GetData(&format, &medium)))
                {
                    continue;
                }
                // The medium belongs to the data object; the clipboard gets a copy.
                if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal != nullptr)
                {
                    if (const void* source = GlobalLock(medium.hGlobal))
                    {
                        if (HGLOBAL copy = CreateBlock(source, GlobalSize(medium.hGlobal)))
                        {
                            blocks.push_back({ format.cfFormat, copy });
                        }
                        GlobalUnlock(medium.hGlobal);
                    }
                }
                ReleaseStgMedium(&medium);
            }
        }

        for (PCIDLIST_ABSOLUTE item : items)
        {
            CoTaskMemFree(const_cast<PIDLIST_ABSOLUTE>(item));
        }
        return blocks;
    }

    /// @brief Builds a plain @c CF_HDROP block: DROPFILES and a double zero terminated path list.
    HGLOBAL CreateDropFiles(std::span<const std::filesystem::path> paths)
    {
        std::wstring list;
        for (const auto& path : paths)
        {
            list += path.wstring();
            list += L'\0';
        }
        list += L'\0';

        const SIZE_T size = sizeof(DROPFILES) + list.size() * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
        if (memory == nullptr)
        {
            return nullptr;
        }
        auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
        if (drop == nullptr)
        {
            GlobalFree(memory);
            return nullptr;
        }
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        std::memcpy(reinterpret_cast<std::byte*>(drop) + sizeof(DROPFILES), list.data(),
                    list.size() * sizeof(wchar_t));
        GlobalUnlock(memory);
        return memory;
    }
}

std::wstring GetClipboardTextContent()
{
    std::wstring text;

    if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
    {
        return text;
    }

    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData != nullptr)
    {
        LPCWSTR pszText = static_cast<LPCWSTR>(GlobalLock(hData));
        if (pszText != nullptr)
        {
            text = pszText;
            GlobalUnlock(hData);
        }
    }

    return text;
}

std::wstring ListClipboardFormats()
{
    static constexpr std::pair<UINT, const wchar_t*> kStandard[] = {
        { CF_TEXT, L"CF_TEXT" }, { CF_BITMAP, L"CF_BITMAP" }, { CF_METAFILEPICT, L"CF_METAFILEPICT" },
        { CF_SYLK, L"CF_SYLK" }, { CF_DIF, L"CF_DIF" }, { CF_TIFF, L"CF_TIFF" },
        { CF_OEMTEXT, L"CF_OEMTEXT" }, { CF_DIB, L"CF_DIB" }, { CF_PALETTE, L"CF_PALETTE" },
        { CF_PENDATA, L"CF_PENDATA" }, { CF_RIFF, L"CF_RIFF" }, { CF_WAVE, L"CF_WAVE" },
        { CF_UNICODETEXT, L"CF_UNICODETEXT" }, { CF_ENHMETAFILE, L"CF_ENHMETAFILE" },
        { CF_HDROP, L"CF_HDROP" }, { CF_LOCALE, L"CF_LOCALE" }, { CF_DIBV5, L"CF_DIBV5" },
    };

    std::wstring list;
    for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format))
    {
        std::wstring name;
        for (const auto& [id, standard] : kStandard)
        {
            if (id == format)
            {
                name = standard;
            }
        }
        if (name.empty())
        {
            wchar_t buffer[128]{};
            name = GetClipboardFormatNameW(format, buffer, ARRAYSIZE(buffer)) > 0 ? buffer : L"?";
        }

        if (!list.empty())
        {
            list += L", ";
        }
        list += name + L" (" + std::to_wstring(format) + L")";
    }
    return list.empty() ? L"(empty)" : list;
}

std::wstring DescribeClipboardBlocker()
{
    HWND holder = GetOpenClipboardWindow();
    if (holder == nullptr)
    {
        return L"no window holds the clipboard";
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(holder, &processId);

    std::wstring name = L"unknown process";
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId))
    {
        wchar_t path[MAX_PATH]{};
        DWORD length = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(process, 0, path, &length))
        {
            name = path;
            if (const auto slash = name.find_last_of(L'\\'); slash != std::wstring::npos)
            {
                name.erase(0, slash + 1);
            }
        }
        CloseHandle(process);
    }
    return name + L" (PID " + std::to_wstring(processId) + L")";
}

namespace
{
    /**
     * @brief Wraps an HTML fragment in the clipboard's "HTML Format": a
     *        header with the byte offsets of the document and the fragment.
     */
    std::string MakeClipboardHtml(std::wstring_view fragment)
    {
        std::string utf8;
        if (const int length = WideCharToMultiByte(CP_UTF8, 0, fragment.data(), static_cast<int>(fragment.size()),
                                                   nullptr, 0, nullptr, nullptr);
            length > 0)
        {
            utf8.resize(static_cast<std::size_t>(length));
            WideCharToMultiByte(CP_UTF8, 0, fragment.data(), static_cast<int>(fragment.size()), utf8.data(), length,
                                nullptr, nullptr);
        }
        constexpr char kHeader[] =
            "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n";
        constexpr std::string_view kBefore = "<html><head><meta charset=\"utf-8\"></head><body>\r\n<!--StartFragment-->";
        constexpr std::string_view kAfter = "<!--EndFragment-->\r\n</body></html>";
        char header[160]{};
        const int headerLength = std::snprintf(header, sizeof(header), kHeader, std::size_t{}, std::size_t{},
                                               std::size_t{}, std::size_t{});
        const std::size_t startHtml = static_cast<std::size_t>(std::max(headerLength, 0));
        const std::size_t startFragment = startHtml + kBefore.size();
        const std::size_t endFragment = startFragment + utf8.size();
        const std::size_t endHtml = endFragment + kAfter.size();
        std::snprintf(header, sizeof(header), kHeader, startHtml, endHtml, startFragment, endFragment);

        std::string result(header);
        result.reserve(endHtml + 1);
        result += kBefore;
        result += utf8;
        result += kAfter;
        return result;
    }
}

bool SetClipboardContent(HWND hWnd, std::wstring_view text, const ClipboardImage* image, std::wstring_view html)
{
    const bool withImage = image != nullptr && !image->Empty();
    if (text.empty() && !withImage)
    {
        return false;
    }

    if (!OpenClipboardWithRetry(hWnd))
    {
        return false;
    }

    bool succeeded = EmptyClipboard() != FALSE;
    if (succeeded && !text.empty())
    {
        succeeded = Place(CF_UNICODETEXT, CreateTextBlock(text));
    }
    if (succeeded && withImage)
    {
        succeeded = Place(CF_DIB, image->CreatePackedDib());
    }
    static const UINT htmlFormat = RegisterClipboardFormatW(L"HTML Format");
    if (succeeded && !html.empty() && htmlFormat != 0)
    {
        const std::string document = MakeClipboardHtml(html);
        succeeded = Place(htmlFormat, CreateBlock(document.c_str(), document.size() + 1));  // zero terminated
    }

    CloseClipboard();
    return succeeded;
}

bool SetClipboardTextContent(HWND hWnd, std::wstring_view text)
{
    return SetClipboardContent(hWnd, text, nullptr);
}

std::vector<std::uint8_t> GetClipboardRtf()
{
    std::vector<std::uint8_t> rtf;
    static const UINT rtfFormat = RegisterClipboardFormatW(L"Rich Text Format");
    if (rtfFormat == 0 || !IsClipboardFormatAvailable(rtfFormat))
    {
        return rtf;
    }
    const std::vector<std::byte> block = CopyBlock(GetClipboardData(rtfFormat));
    if (block.empty())
    {
        return rtf;
    }
    rtf.resize(block.size());
    std::memcpy(rtf.data(), block.data(), block.size());
    // The block is a zero terminated string, often padded further.
    while (!rtf.empty() && rtf.back() == 0)
    {
        rtf.pop_back();
    }
    return rtf;
}

namespace
{
    /// Larger blocks are not taken for text: no configuration is that big.
    constexpr std::size_t kMaxCustomTextBytes = 16 * 1024 * 1024;

    /// @brief @c true if the text has no control characters but tab, line
    ///        breaks and form feed, and is not only white space.
    bool LooksLikeText(std::wstring_view text) noexcept
    {
        bool visible = false;
        for (const wchar_t c : text)
        {
            if (c < 0x20 || c == 0x7F)
            {
                if (c != L'\t' && c != L'\r' && c != L'\n' && c != L'\f')
                {
                    return false;
                }
            }
            else if (c != L' ')
            {
                visible = true;
            }
        }
        return visible;
    }

    /// @brief Converts 8 bit text with the code page; empty if invalid.
    std::wstring DecodeMultiByte(UINT codePage, DWORD flags, const std::byte* data, std::size_t size)
    {
        std::wstring text;
        if (size == 0 || size > static_cast<std::size_t>(INT_MAX))
        {
            return text;
        }
        const char* source = reinterpret_cast<const char*>(data);
        const int length = MultiByteToWideChar(codePage, flags, source, static_cast<int>(size), nullptr, 0);
        if (length <= 0)
        {
            return text;
        }
        text.resize(static_cast<std::size_t>(length));
        MultiByteToWideChar(codePage, flags, source, static_cast<int>(size), text.data(), length);
        return text;
    }

    /// @brief Decodes a clipboard block as text, up to its terminating zero.
    ///
    /// @return The text, or empty if the block does not look like text.
    std::wstring DecodeCustomText(const std::vector<std::byte>& block)
    {
        const auto byte = [&block](std::size_t i) { return std::to_integer<unsigned>(block[i]); };
        std::size_t size = block.size();
        std::size_t start = 0;

        // UTF-16: a BOM, or a first character from ASCII with its zero high
        // byte, as JSON and XML begin.
        const bool utf16Bom = size >= 2 && byte(0) == 0xFF && byte(1) == 0xFE;
        if (utf16Bom || (size >= 2 && byte(0) != 0 && byte(0) < 0x80 && byte(1) == 0))
        {
            start = utf16Bom ? 2 : 0;
            std::wstring text;
            text.reserve((size - start) / 2);
            for (std::size_t i = start; i + 1 < size; i += 2)
            {
                const wchar_t c = static_cast<wchar_t>(byte(i) | (byte(i + 1) << 8));
                if (c == L'\0')
                {
                    break;
                }
                text.push_back(c);
            }
            return LooksLikeText(text) ? text : std::wstring();
        }

        // 8 bit: up to the zero, which also cuts off the block's padding.
        if (size >= 3 && byte(0) == 0xEF && byte(1) == 0xBB && byte(2) == 0xBF)
        {
            start = 3;
        }
        const auto zero = std::find(block.begin() + static_cast<std::ptrdiff_t>(start), block.end(), std::byte{ 0 });
        size = static_cast<std::size_t>(zero - block.begin()) - start;
        std::wstring text = DecodeMultiByte(CP_UTF8, MB_ERR_INVALID_CHARS, block.data() + start, size);
        if (text.empty() && start == 0)
        {
            text = DecodeMultiByte(CP_ACP, 0, block.data(), size);
        }
        return LooksLikeText(text) ? text : std::wstring();
    }
}

ClipboardCustomText GetClipboardCustomText()
{
    ClipboardCustomText result;

    // Standard formats mean an ordinary application, which brings its text,
    // image or files the usual way; CF_LOCALE comes along with anything.
    std::vector<UINT> registered;
    for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format))
    {
        if (format >= 0xC000 && format <= 0xFFFF)
        {
            registered.push_back(format);
        }
        else if (format != CF_LOCALE)
        {
            return result;
        }
    }

    for (const UINT format : registered)
    {
        HANDLE data = GetClipboardData(format);
        if (data == nullptr)
        {
            continue;
        }
        const SIZE_T size = GlobalSize(data);
        if (size == 0 || size > kMaxCustomTextBytes)
        {
            continue;
        }
        std::wstring text = DecodeCustomText(CopyBlock(data));
        if (text.empty())
        {
            continue;
        }
        wchar_t name[128]{};
        result.format = (GetClipboardFormatNameW(format, name, ARRAYSIZE(name)) > 0 ? std::wstring(name) : L"?") +
                        L" (" + std::to_wstring(format) + L")";
        result.text = std::move(text);
        break;
    }
    return result;
}

ClipboardFileContent GetClipboardFileContent()
{
    ClipboardFileContent content;
    content.text = GetClipboardTextContent();
    content.rtf = GetClipboardRtf();

    // As ClipboardImage::FromClipboard: the PNG formats keep transparency.
    static const UINT pngFormat = RegisterClipboardFormatW(L"PNG");
    static const UINT mimePngFormat = RegisterClipboardFormatW(L"image/png");
    for (const UINT format : { pngFormat, mimePngFormat })
    {
        if (content.png.empty() && format != 0 && IsClipboardFormatAvailable(format))
        {
            content.png = CopyBlock(GetClipboardData(format));
        }
    }

    if (IsClipboardFormatAvailable(CF_DIB))
    {
        content.bitmap = PackedDibToBmpFile(CopyBlock(GetClipboardData(CF_DIB)));
    }
    return content;
}

bool SetClipboardFiles(HWND hWnd, std::span<const std::filesystem::path> paths)
{
    if (paths.empty())
    {
        return false;
    }

    // Rendered before the clipboard is opened: the shell may take a moment.
    std::vector<FormatBlock> blocks = RenderShellDataObject(paths);
    const bool hasDrop = std::any_of(blocks.begin(), blocks.end(),
                                     [](const FormatBlock& block) { return block.format == CF_HDROP; });
    if (!hasDrop)
    {
        blocks.push_back({ CF_HDROP, CreateDropFiles(paths) });
    }

    // Explorer marks Copy with this; without it, a paste may move the files.
    static const UINT dropEffectFormat = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    const DWORD dropEffect = DROPEFFECT_COPY;
    std::erase_if(blocks, [](const FormatBlock& block)
    {
        if (block.format == dropEffectFormat)
        {
            GlobalFree(block.memory);
            return true;
        }
        return false;
    });
    blocks.push_back({ dropEffectFormat, CreateBlock(&dropEffect, sizeof(dropEffect)) });

    if (!OpenClipboardWithRetry(hWnd))
    {
        for (const FormatBlock& block : blocks)
        {
            if (block.memory != nullptr)
            {
                GlobalFree(block.memory);
            }
        }
        return false;
    }

    bool succeeded = EmptyClipboard() != FALSE;
    for (const FormatBlock& block : blocks)
    {
        // Place frees the block itself if it fails; the drop list must be there.
        const bool placed = succeeded && Place(block.format, block.memory);
        if (!succeeded && block.memory != nullptr)
        {
            GlobalFree(block.memory);
        }
        if (block.format == CF_HDROP && !placed)
        {
            succeeded = false;
        }
    }

    CloseClipboard();
    return succeeded;
}
