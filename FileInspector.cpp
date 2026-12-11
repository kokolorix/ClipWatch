/**
 * @file FileInspector.cpp
 * @brief Implementation of the clipboard file inspection.
 */

#include "pch.h"
#include "FileInspector.h"
#include "Base64.h"
#include "Log.h"
#include "PdfPreview.h"
#include "RtfPreview.h"
#include "SvgPreview.h"
#include "SyntaxHighlighter.h"
#include <commctrl.h>   // HOTKEYF_*
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <propsys.h>
#include <propvarutil.h>
#include <winioctl.h>  // FSCTL_GET_REPARSE_POINT
#include <winver.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Shlwapi.lib")
#pragma comment(lib, "Propsys.lib")
#pragma comment(lib, "Version.lib")
#pragma comment(lib, "Ole32.lib")

using Microsoft::WRL::ComPtr;
using namespace std::string_view_literals;

namespace fs = std::filesystem;

namespace
{
    /// Bytes read from the start of a file: text preview and signature check.
    constexpr std::size_t kMaxReadBytes = 256 * 1024;

    /// Part of the read bytes the text detection looks at.
    constexpr std::size_t kTextSampleBytes = 64 * 1024;

    /// Bytes from the end of a file, enough for a ZIP end record with comment.
    constexpr std::size_t kTailBytes = 64 * 1024 + 22;

    /// Length of the hex dump of unrecognized files.
    constexpr std::size_t kHexDumpBytes = 256;

    /// Files described in detail; the rest are only listed.
    constexpr std::size_t kMaxDetailedFiles = 20;

    /// Shell property values are cut off after this many characters.
    constexpr std::size_t kMaxPropertyLength = 512;

    /// Entries of a folder and its subfolders read for the folder tree before giving up.
    constexpr std::size_t kMaxDirectoryEntries = 100000;

    /// Time the folder tree may take to read, e.g. on a slow network share.
    constexpr auto kMaxDirectoryScanTime = std::chrono::seconds(5);

    using Bytes = std::vector<std::uint8_t>;
    using Properties = std::vector<ContentBlock::Property>;

    // ------------------------------------------------------------------
    // Small helpers
    // ------------------------------------------------------------------

    /// Closes a file handle when it goes out of scope.
    struct HandleCloser
    {
        void operator()(HANDLE handle) const noexcept
        {
            if (handle != INVALID_HANDLE_VALUE && handle != nullptr)
            {
                CloseHandle(handle);
            }
        }
    };
    using UniqueHandle = std::unique_ptr<void, HandleCloser>;

    /// Frees memory allocated by COM when it goes out of scope.
    struct CoTaskMemDeleter
    {
        void operator()(void* memory) const noexcept { CoTaskMemFree(memory); }
    };
    using CoTaskString = std::unique_ptr<wchar_t, CoTaskMemDeleter>;

    /// @brief Bounds checked read of a little endian value.
    template <typename T>
    bool ReadValue(const Bytes& data, std::size_t offset, T& value) noexcept
    {
        if (offset > data.size() || data.size() - offset < sizeof(T))
        {
            return false;
        }
        std::memcpy(&value, data.data() + offset, sizeof(T));
        return true;
    }

    /// @brief Returns @c true if @p magic is found at @p offset.
    bool Matches(const Bytes& data, std::size_t offset, std::string_view magic) noexcept
    {
        return offset <= data.size() && data.size() - offset >= magic.size() &&
               std::memcmp(data.data() + offset, magic.data(), magic.size()) == 0;
    }

    /// @brief Printable ASCII text taken from the data, for four character codes.
    std::wstring AsciiAt(const Bytes& data, std::size_t offset, std::size_t length)
    {
        std::wstring text;
        for (std::size_t i = offset; i < offset + length && i < data.size(); ++i)
        {
            const auto c = data[i];
            text += (c >= 0x20 && c < 0x7F) ? static_cast<wchar_t>(c) : L'.';
        }
        return text;
    }

    /// @brief System message for a Win32 error code.
    std::wstring ErrorText(DWORD error)
    {
        LPWSTR buffer = nullptr;
        const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                            nullptr, error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
        std::wstring text = length != 0 ? std::wstring(buffer, length) : std::wstring();
        LocalFree(buffer);

        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
        {
            text.pop_back();
        }
        return text.empty() ? std::format(L"Error {}", error) : std::format(L"{} (error {})", text, error);
    }

    /// @brief Number with the user's thousands separator.
    std::wstring GroupDigits(std::uint64_t value)
    {
        wchar_t separator[8] = L",";
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, separator, ARRAYSIZE(separator));

        std::wstring digits = std::to_wstring(value);
        std::wstring result;
        for (std::size_t i = 0; i < digits.size(); ++i)
        {
            if (i > 0 && (digits.size() - i) % 3 == 0)
            {
                result += separator;
            }
            result += digits[i];
        }
        return result;
    }

    /// @brief "1'234'567 bytes (1.17 MB)".
    std::wstring FormatSize(std::uint64_t bytes)
    {
        std::wstring text = GroupDigits(bytes) + (bytes == 1 ? L" byte" : L" bytes");
        if (bytes >= 1024)
        {
            wchar_t shortSize[64]{};
            if (SUCCEEDED(StrFormatByteSizeEx(bytes, SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT,
                                              shortSize, ARRAYSIZE(shortSize))))
            {
                text += L" (" + std::wstring(shortSize) + L")";
            }
        }
        return text;
    }

    /// @brief Local date and time in the user's short format; empty for 0.
    std::wstring FormatFileTime(const FILETIME& time)
    {
        if (time.dwLowDateTime == 0 && time.dwHighDateTime == 0)
        {
            return {};
        }

        SYSTEMTIME utc{};
        SYSTEMTIME local{};
        if (!FileTimeToSystemTime(&time, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
        {
            return {};
        }

        wchar_t date[80]{};
        wchar_t clock[80]{};
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, ARRAYSIZE(date), nullptr);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, nullptr, clock, ARRAYSIZE(clock));
        return std::wstring(date) + L" " + clock;
    }

    /// @brief Seconds since 1970 (as in PE headers) in local time.
    std::wstring FormatUnixTime(std::uint32_t seconds)
    {
        const std::uint64_t ticks = (static_cast<std::uint64_t>(seconds) + 11644473600ull) * 10000000ull;
        FILETIME time{ static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32) };
        return FormatFileTime(time);
    }

    /// @brief Names of the set file attributes.
    std::wstring FormatAttributes(DWORD attributes)
    {
        static constexpr std::pair<DWORD, const wchar_t*> kNames[] = {
            { FILE_ATTRIBUTE_READONLY,            L"Read-only" },
            { FILE_ATTRIBUTE_HIDDEN,              L"Hidden" },
            { FILE_ATTRIBUTE_SYSTEM,              L"System" },
            { FILE_ATTRIBUTE_DIRECTORY,           L"Directory" },
            { FILE_ATTRIBUTE_ARCHIVE,             L"Archive" },
            { FILE_ATTRIBUTE_TEMPORARY,           L"Temporary" },
            { FILE_ATTRIBUTE_SPARSE_FILE,         L"Sparse" },
            { FILE_ATTRIBUTE_REPARSE_POINT,       L"Reparse point" },
            { FILE_ATTRIBUTE_COMPRESSED,          L"Compressed" },
            { FILE_ATTRIBUTE_OFFLINE,             L"Offline" },
            { FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, L"Not indexed" },
            { FILE_ATTRIBUTE_ENCRYPTED,           L"Encrypted" },
            { 0x00080000 /* PINNED */,            L"Always keep on this device" },
            { 0x00100000 /* UNPINNED */,          L"Free up space" },
            { 0x00400000 /* RECALL_ON_DATA_ACCESS */, L"Online-only" },
        };

        std::wstring text;
        for (const auto& [flag, name] : kNames)
        {
            if ((attributes & flag) != 0)
            {
                if (!text.empty())
                {
                    text += L", ";
                }
                text += name;
            }
        }
        return text.empty() ? L"Normal" : text;
    }

    /// @brief Appends a property unless the value is empty.
    void Add(Properties& properties, std::wstring label, std::wstring value)
    {
        if (!value.empty())
        {
            properties.emplace_back(std::move(label), std::move(value));
        }
    }

    // ------------------------------------------------------------------
    // File access
    // ------------------------------------------------------------------

    /// @brief Opens a file for reading without locking others out.
    UniqueHandle OpenForReading(const fs::path& path)
    {
        HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        return UniqueHandle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
    }

    /// @brief Reads up to @p count bytes at @p offset; @p error is set on failure.
    bool ReadBytes(HANDLE file, std::uint64_t offset, std::size_t count, Bytes& data, DWORD& error)
    {
        data.assign(count, 0);

        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
        {
            error = GetLastError();
            data.clear();
            return false;
        }

        std::size_t total = 0;
        while (total < count)
        {
            DWORD read = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(count - total, 1 << 20));
            if (!ReadFile(file, data.data() + total, chunk, &read, nullptr))
            {
                error = GetLastError();
                data.resize(total);
                return false;
            }
            if (read == 0)
            {
                break;
            }
            total += read;
        }

        data.resize(total);
        return true;
    }

    // ------------------------------------------------------------------
    // Text detection
    // ------------------------------------------------------------------

    /// Encodings the text detection distinguishes.
    enum class Encoding
    {
        None,     ///< Not text.
        Utf8Bom,
        Utf8,
        Ascii,
        Utf16Le,
        Utf16Be,
        Ansi
    };

    /**
     * @brief Checks for well formed UTF-8.
     *
     * @param data      Bytes to check.
     * @param truncated The data is the start of a longer file, so a sequence
     *                  cut off at the end is not an error.
     * @param[out] ascii Set if all bytes are below 0x80.
     */
    bool IsUtf8(std::span<const std::uint8_t> data, bool truncated, bool& ascii)
    {
        ascii = true;
        std::size_t i = 0;
        while (i < data.size())
        {
            const std::uint8_t lead = data[i];
            if (lead < 0x80)
            {
                ++i;
                continue;
            }
            ascii = false;

            std::size_t length = 0;
            std::uint32_t minimum = 0;
            std::uint32_t code = 0;
            if ((lead & 0xE0) == 0xC0)      { length = 2; minimum = 0x80;    code = lead & 0x1F; }
            else if ((lead & 0xF0) == 0xE0) { length = 3; minimum = 0x800;   code = lead & 0x0F; }
            else if ((lead & 0xF8) == 0xF0) { length = 4; minimum = 0x10000; code = lead & 0x07; }
            else                            { return false; }

            if (i + length > data.size())
            {
                return truncated;
            }

            for (std::size_t k = 1; k < length; ++k)
            {
                if ((data[i + k] & 0xC0) != 0x80)
                {
                    return false;
                }
                code = (code << 6) | (data[i + k] & 0x3F);
            }

            if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            {
                return false;
            }
            i += length;
        }
        return true;
    }

    /// @brief Decides from the content whether a file is text, and how encoded.
    Encoding DetectEncoding(const Bytes& data, bool truncated)
    {
        if (Matches(data, 0, "\xFF\xFE\x00\x00"sv) || Matches(data, 0, "\x00\x00\xFE\xFF"sv))
        {
            return Encoding::None;  // UTF-32, rare enough to be shown as binary.
        }
        if (Matches(data, 0, "\xEF\xBB\xBF"sv)) return Encoding::Utf8Bom;
        if (Matches(data, 0, "\xFF\xFE"sv))     return Encoding::Utf16Le;
        if (Matches(data, 0, "\xFE\xFF"sv))     return Encoding::Utf16Be;

        const std::size_t sample = std::min(data.size(), kTextSampleBytes);
        if (sample == 0)
        {
            return Encoding::Ascii;
        }

        // UTF-16 without BOM: Latin text has a zero in every other byte.
        if (sample >= 4)
        {
            std::size_t evenZeros = 0;
            std::size_t oddZeros = 0;
            for (std::size_t i = 0; i + 1 < sample; i += 2)
            {
                evenZeros += data[i] == 0;
                oddZeros  += data[i + 1] == 0;
            }
            const std::size_t pairs = sample / 2;
            if (oddZeros > pairs * 3 / 10 && evenZeros < pairs / 20) return Encoding::Utf16Le;
            if (evenZeros > pairs * 3 / 10 && oddZeros < pairs / 20) return Encoding::Utf16Be;
        }

        // Binary data has zeros and control characters that text lacks.
        std::size_t controls = 0;
        for (std::size_t i = 0; i < sample; ++i)
        {
            const std::uint8_t c = data[i];
            if (c == 0)
            {
                return Encoding::None;
            }
            if ((c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != '\v' && c != 0x1B) ||
                c == 0x7F)
            {
                ++controls;
            }
        }
        if (controls * 100 > sample)
        {
            return Encoding::None;
        }

        bool ascii = false;
        if (IsUtf8({ data.data(), data.size() }, truncated, ascii))
        {
            return ascii ? Encoding::Ascii : Encoding::Utf8;
        }
        return Encoding::Ansi;
    }

    /// @brief Display name of an encoding.
    std::wstring EncodingName(Encoding encoding)
    {
        switch (encoding)
        {
        case Encoding::Utf8Bom: return L"UTF-8 with BOM";
        case Encoding::Utf8:    return L"UTF-8";
        case Encoding::Ascii:   return L"ASCII (7-bit, also valid UTF-8)";
        case Encoding::Utf16Le: return L"UTF-16 LE";
        case Encoding::Utf16Be: return L"UTF-16 BE";
        case Encoding::Ansi:    return std::format(L"ANSI, code page {}", GetACP());
        default:                return {};
        }
    }

    /// @brief Converts the bytes to UTF-16, dropping a BOM and a cut off tail.
    std::wstring DecodeText(const Bytes& data, Encoding encoding, bool truncated)
    {
        std::size_t begin = 0;
        std::size_t end = data.size();

        switch (encoding)
        {
        case Encoding::Utf16Le:
        case Encoding::Utf16Be:
        {
            if (Matches(data, 0, "\xFF\xFE"sv) || Matches(data, 0, "\xFE\xFF"sv))
            {
                begin = 2;
            }
            end -= (end - begin) % 2;

            std::wstring text;
            text.reserve((end - begin) / 2);
            for (std::size_t i = begin; i < end; i += 2)
            {
                const auto first = static_cast<wchar_t>(data[i]);
                const auto second = static_cast<wchar_t>(data[i + 1]);
                text += encoding == Encoding::Utf16Le ? static_cast<wchar_t>(first | (second << 8))
                                                      : static_cast<wchar_t>((first << 8) | second);
            }
            return text;
        }

        case Encoding::Utf8Bom:
        case Encoding::Utf8:
        case Encoding::Ascii:
        {
            if (encoding == Encoding::Utf8Bom)
            {
                begin = 3;
            }
            if (truncated)
            {
                // Drop a sequence the read limit cut in half.
                std::size_t k = end;
                while (k > begin && end - k < 4 && (data[k - 1] & 0xC0) == 0x80)
                {
                    --k;
                }
                if (k > begin && data[k - 1] >= 0xC0)
                {
                    const std::uint8_t lead = data[k - 1];
                    const std::size_t length = (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : 4;
                    if (end - (k - 1) < length)
                    {
                        end = k - 1;
                    }
                }
            }
            break;
        }

        default:
            break;
        }

        if (end <= begin)
        {
            return {};
        }

        const UINT codePage = encoding == Encoding::Ansi ? CP_ACP : CP_UTF8;
        const auto* bytes = reinterpret_cast<const char*>(data.data() + begin);
        const int size = static_cast<int>(end - begin);

        const int length = MultiByteToWideChar(codePage, 0, bytes, size, nullptr, 0);
        std::wstring text(static_cast<std::size_t>(std::max(0, length)), L'\0');
        if (length > 0)
        {
            MultiByteToWideChar(codePage, 0, bytes, size, text.data(), length);
        }
        return text;
    }

    /// @brief Line count and line ending style of a text.
    void DescribeLines(const std::wstring& text, bool truncated, Properties& properties)
    {
        std::size_t crlf = 0;
        std::size_t lf = 0;
        std::size_t cr = 0;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == L'\r')
            {
                if (i + 1 < text.size() && text[i + 1] == L'\n')
                {
                    ++crlf;
                    ++i;
                }
                else
                {
                    ++cr;
                }
            }
            else if (text[i] == L'\n')
            {
                ++lf;
            }
        }

        std::wstring endings;
        auto append = [&](std::size_t count, const wchar_t* name)
        {
            if (count != 0)
            {
                endings += (endings.empty() ? L"" : L", ") + std::wstring(name) +
                           std::format(L" ({})", GroupDigits(count));
            }
        };
        append(crlf, L"CRLF (Windows)");
        append(lf, L"LF (Unix)");
        append(cr, L"CR (classic Mac)");
        if ((crlf != 0) + (lf != 0) + (cr != 0) > 1)
        {
            endings = L"Mixed: " + endings;
        }

        const std::size_t breaks = crlf + lf + cr;
        const bool endsWithBreak = !text.empty() && (text.back() == L'\n' || text.back() == L'\r');
        const std::size_t lines = text.empty() ? 0 : breaks + (endsWithBreak ? 0 : 1);

        Add(properties, L"Lines", GroupDigits(lines) + (truncated ? L" in the part shown" : L""));
        Add(properties, L"Line endings", endings.empty() ? L"None (single line)" : endings);
    }

    // ------------------------------------------------------------------
    // Format detection from the file signature
    // ------------------------------------------------------------------

    /// A "magic number" identifying a file format.
    struct Signature
    {
        std::size_t      offset;
        std::string_view magic;
        const wchar_t*   description;
    };

    /// Binary formats recognizable by a fixed byte sequence. More specific
    /// entries come first. Formats with a WIC codec never get this far.
    constexpr Signature kSignatures[] = {
        { 0,      "!<arch>\ndebian"sv,                      L"Debian package (.deb)" },
        { 0,      "!<arch>\n"sv,                            L"ar archive / static library (.lib, .a)" },
        { 0,      "7z\xBC\xAF\x27\x1C"sv,                   L"7-Zip archive" },
        { 0,      "Rar!\x1A\x07\x01\x00"sv,                 L"RAR archive (version 5)" },
        { 0,      "Rar!\x1A\x07\x00"sv,                     L"RAR archive (version 4)" },
        { 0,      "\x1F\x8B"sv,                             L"gzip compressed data" },
        { 0,      "BZh"sv,                                  L"bzip2 compressed data" },
        { 0,      "\xFD" "7zXZ\x00"sv,                      L"xz compressed data" },
        { 0,      "\x28\xB5\x2F\xFD"sv,                     L"Zstandard compressed data" },
        { 0,      "\x04\x22\x4D\x18"sv,                     L"LZ4 compressed data" },
        { 0,      "\x1F\x9D"sv,                             L"compress (.Z) data" },
        { 257,    "ustar"sv,                                L"tar archive" },
        { 0,      "MSCF"sv,                                 L"Microsoft Cabinet archive (.cab)" },
        { 0,      "MSWIM\x00\x00\x00"sv,                    L"Windows Imaging Format (.wim)" },
        { 0,      "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1"sv,     L"OLE compound document (legacy Office, MSI, MSG, ...)" },
        { 0,      "%PDF-"sv,                                L"PDF document" },
        { 0,      "AT&TFORM"sv,                             L"DjVu document" },
        { 0,      "ITSF"sv,                                 L"Compiled HTML Help (.chm)" },
        { 0,      "L\x00\x00\x00\x01\x14\x02\x00"sv,        L"Windows shortcut (.lnk)" },
        { 0,      "regf"sv,                                 L"Windows registry hive" },
        { 0,      "Microsoft C/C++ MSF 7.00\r\n\x1A" "DS"sv, L"Program database (.pdb, MSF 7.0)" },
        { 0,      "\xCA\xFE\xBA\xBE"sv,                     L"Java class file or Mach-O universal binary" },
        { 0,      "\xFE\xED\xFA\xCE"sv,                     L"Mach-O binary (32-bit, big endian)" },
        { 0,      "\xCE\xFA\xED\xFE"sv,                     L"Mach-O binary (32-bit)" },
        { 0,      "\xFE\xED\xFA\xCF"sv,                     L"Mach-O binary (64-bit, big endian)" },
        { 0,      "\xCF\xFA\xED\xFE"sv,                     L"Mach-O binary (64-bit)" },
        { 0,      "\x00" "asm"sv,                           L"WebAssembly module" },
        { 0,      "\xED\xAB\xEE\xDB"sv,                     L"RPM package" },
        { 0,      "SQLite format 3\x00"sv,                  L"SQLite 3 database" },
        { 0,      "PAR1"sv,                                 L"Apache Parquet file" },
        { 0,      "ARROW1"sv,                               L"Apache Arrow file" },
        { 0,      "ID3"sv,                                  L"MP3 audio (with ID3 tag)" },
        { 0,      "\xFF\xFB"sv,                             L"MPEG audio layer III (MP3)" },
        { 0,      "\xFF\xF3"sv,                             L"MPEG audio layer III (MP3)" },
        { 0,      "\xFF\xF1"sv,                             L"AAC audio (ADTS)" },
        { 0,      "fLaC"sv,                                 L"FLAC audio" },
        { 0,      "OggS"sv,                                 L"Ogg container (Vorbis, Opus, Theora)" },
        { 0,      "MThd"sv,                                 L"MIDI file" },
        { 0,      "\x1A\x45\xDF\xA3"sv,                     L"Matroska / WebM video" },
        { 0,      "\x00\x00\x01\xBA"sv,                     L"MPEG program stream video" },
        { 0,      "FLV\x01"sv,                              L"Flash video (.flv)" },
        { 0,      "FWS"sv,                                  L"Flash (.swf, uncompressed)" },
        { 0,      "CWS"sv,                                  L"Flash (.swf, zlib)" },
        { 0,      "8BPS"sv,                                 L"Adobe Photoshop image (.psd)" },
        { 0,      "gimp xcf"sv,                             L"GIMP image (.xcf)" },
        { 128,    "DICM"sv,                                 L"DICOM medical image" },
        { 0,      "glTF"sv,                                 L"glTF binary 3D model (.glb)" },
        { 0,      "wOFF"sv,                                 L"WOFF web font" },
        { 0,      "wOF2"sv,                                 L"WOFF2 web font" },
        { 0,      "OTTO"sv,                                 L"OpenType font (CFF outlines)" },
        { 0,      "ttcf"sv,                                 L"TrueType font collection" },
        { 0,      "\x00\x01\x00\x00\x00"sv,                 L"TrueType font" },
        { 0,      "vhdxfile"sv,                             L"Hyper-V virtual disk (.vhdx)" },
        { 0,      "conectix"sv,                             L"Virtual PC disk (.vhd)" },
        { 0,      "KDMV"sv,                                 L"VMware virtual disk (.vmdk)" },
        { 0x8001, "CD001"sv,                                L"ISO 9660 CD/DVD image" },
    };

    /// @brief Name of a PE machine type.
    std::wstring MachineName(WORD machine)
    {
        switch (machine)
        {
        case 0x014C: return L"x86";
        case 0x8664: return L"x64";
        case 0xAA64: return L"ARM64";
        case 0xA641: return L"ARM64EC";
        case 0xA64E: return L"ARM64X";
        case 0x01C4: return L"ARM (Thumb-2)";
        case 0x01C0: return L"ARM";
        case 0x0200: return L"Itanium";
        case 0x5064: return L"RISC-V 64";
        default:     return std::format(L"0x{:04X}", machine);
        }
    }

    /// @brief Name of a PE subsystem.
    std::wstring SubsystemName(WORD subsystem)
    {
        switch (subsystem)
        {
        case 1:  return L"Native (driver or boot-time)";
        case 2:  return L"Windows GUI";
        case 3:  return L"Windows console";
        case 5:  return L"OS/2 console";
        case 7:  return L"POSIX console";
        case 9:  return L"Windows CE GUI";
        case 10: return L"EFI application";
        case 11: return L"EFI boot service driver";
        case 12: return L"EFI runtime driver";
        case 13: return L"EFI ROM";
        case 14: return L"Xbox";
        case 16: return L"Windows boot application";
        default: return std::format(L"{}", subsystem);
        }
    }

    /**
     * @brief Describes a Windows PE image (EXE, DLL, SYS, ...).
     *
     * @return The format description, or empty if it is no MZ file.
     */
    std::wstring AnalyzePe(const Bytes& data, Properties& details)
    {
        IMAGE_DOS_HEADER dos{};
        if (!ReadValue(data, 0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE)
        {
            return {};
        }

        const std::size_t peOffset = static_cast<std::size_t>(static_cast<std::uint32_t>(dos.e_lfanew));
        DWORD signature = 0;
        IMAGE_FILE_HEADER file{};
        WORD magic = 0;
        const std::size_t optionalOffset = peOffset + 4 + sizeof(IMAGE_FILE_HEADER);
        if (!ReadValue(data, peOffset, signature) || signature != IMAGE_NT_SIGNATURE ||
            !ReadValue(data, peOffset + 4, file) || !ReadValue(data, optionalOffset, magic))
        {
            if (Matches(data, peOffset, "NE"sv)) return L"16-bit Windows executable (NE)";
            if (Matches(data, peOffset, "LE"sv)) return L"Linear executable (LE, VxD)";
            return L"MS-DOS executable";
        }

        WORD subsystem = 0;
        WORD dllCharacteristics = 0;
        bool managed = false;
        std::wstring format;
        std::wstring linker;
        std::wstring minimumOs;

        auto readOptional = [&](const auto& optional)
        {
            subsystem = optional.Subsystem;
            dllCharacteristics = optional.DllCharacteristics;
            managed = optional.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR &&
                      optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].VirtualAddress != 0;
            linker = std::format(L"{}.{}", optional.MajorLinkerVersion, optional.MinorLinkerVersion);
            minimumOs = std::format(L"{}.{}", optional.MajorOperatingSystemVersion,
                                    optional.MinorOperatingSystemVersion);
            Add(details, L"Image base", std::format(L"0x{:X}", static_cast<std::uint64_t>(optional.ImageBase)));
            Add(details, L"Entry point (RVA)", std::format(L"0x{:X}", optional.AddressOfEntryPoint));
        };

        if (IMAGE_OPTIONAL_HEADER64 optional64{}; magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
                                                  ReadValue(data, optionalOffset, optional64))
        {
            format = L"PE32+";
            readOptional(optional64);
        }
        else if (IMAGE_OPTIONAL_HEADER32 optional32{}; magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
                                                       ReadValue(data, optionalOffset, optional32))
        {
            format = L"PE32";
            readOptional(optional32);
        }
        else
        {
            format = L"PE";
        }

        const bool dll = (file.Characteristics & IMAGE_FILE_DLL) != 0;
        const std::wstring kind = subsystem == 1 ? L"driver" : dll ? L"DLL" : L"executable";

        std::wstring flags;
        static constexpr std::pair<WORD, const wchar_t*> kDllFlags[] = {
            { 0x0040, L"ASLR" },
            { 0x0020, L"High entropy ASLR" },
            { 0x0100, L"DEP" },
            { 0x4000, L"Control Flow Guard" },
            { 0x0080, L"Integrity check" },
            { 0x1000, L"AppContainer" },
            { 0x0400, L"No SEH" },
            { 0x8000, L"Terminal Server aware" },
        };
        for (const auto& [flag, name] : kDllFlags)
        {
            if ((dllCharacteristics & flag) != 0)
            {
                flags += (flags.empty() ? L"" : L", ") + std::wstring(name);
            }
        }
        if ((file.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0)
        {
            flags += (flags.empty() ? L"" : L", ") + std::wstring(L"Large address aware");
        }

        Add(details, L"Machine", MachineName(file.Machine));
        Add(details, L"Subsystem", SubsystemName(subsystem));
        Add(details, L"Managed code", managed ? L"Yes (.NET assembly)" : L"No");
        Add(details, L"Sections", std::to_wstring(file.NumberOfSections));
        // Reproducible builds (the MSVC default nowadays) store a hash here.
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        const std::uint64_t nowSeconds =
            ((static_cast<std::uint64_t>(now.dwHighDateTime) << 32 | now.dwLowDateTime) / 10000000ull) - 11644473600ull;
        const bool plausible = file.TimeDateStamp >= 631152000u /* 1990 */ && file.TimeDateStamp <= nowSeconds;
        Add(details, L"Linker timestamp",
            std::format(L"0x{:08X}  {}", file.TimeDateStamp,
                        plausible ? FormatUnixTime(file.TimeDateStamp) : L"(no date, reproducible build hash)"));
        Add(details, L"Linker version", linker);
        Add(details, L"Minimum OS version", minimumOs);
        Add(details, L"Security features", flags);

        return std::format(L"Windows {} {}, {}{}", format, kind, MachineName(file.Machine),
                           managed ? L", .NET" : L"");
    }

    /// @brief Describes an ELF binary (Linux, Android, ...).
    std::wstring AnalyzeElf(const Bytes& data, Properties& details)
    {
        if (!Matches(data, 0, "\x7F" "ELF"sv) || data.size() < 20)
        {
            return {};
        }

        const bool bigEndian = data[5] == 2;
        auto read16 = [&](std::size_t offset) -> std::uint16_t
        {
            return bigEndian ? static_cast<std::uint16_t>((data[offset] << 8) | data[offset + 1])
                             : static_cast<std::uint16_t>(data[offset] | (data[offset + 1] << 8));
        };

        const std::uint16_t type = read16(16);
        const std::uint16_t machine = read16(18);

        std::wstring typeName;
        switch (type)
        {
        case 1:  typeName = L"relocatable object"; break;
        case 2:  typeName = L"executable"; break;
        case 3:  typeName = L"shared object or PIE executable"; break;
        case 4:  typeName = L"core dump"; break;
        default: typeName = std::format(L"type {}", type); break;
        }

        std::wstring machineName;
        switch (machine)
        {
        case 0x03: machineName = L"x86"; break;
        case 0x3E: machineName = L"x86-64"; break;
        case 0x28: machineName = L"ARM"; break;
        case 0xB7: machineName = L"AArch64"; break;
        case 0xF3: machineName = L"RISC-V"; break;
        case 0x08: machineName = L"MIPS"; break;
        case 0x14: machineName = L"PowerPC"; break;
        case 0x15: machineName = L"PowerPC 64"; break;
        default:   machineName = std::format(L"0x{:X}", machine); break;
        }

        Add(details, L"Class", data[4] == 2 ? L"64-bit" : L"32-bit");
        Add(details, L"Byte order", bigEndian ? L"Big endian" : L"Little endian");
        Add(details, L"Machine", machineName);
        return L"ELF " + typeName + L", " + machineName;
    }

    /**
     * @brief Describes ZIP based formats from the first entry and the end record.
     *
     * Office Open XML, OpenDocument, EPUB, JAR and APK files are all ZIP
     * archives; the first entry usually tells them apart.
     */
    std::wstring AnalyzeZip(const Bytes& data, const Bytes& tail, Properties& details)
    {
        if (!Matches(data, 0, "PK\x03\x04"sv))
        {
            return Matches(data, 0, "PK\x05\x06"sv) ? L"ZIP archive (empty)" : L"";
        }

        std::uint16_t method = 0;
        std::uint32_t compressed = 0;
        std::uint16_t nameLength = 0;
        std::uint16_t extraLength = 0;
        ReadValue(data, 8, method);
        ReadValue(data, 18, compressed);
        ReadValue(data, 26, nameLength);
        ReadValue(data, 28, extraLength);

        std::string name;
        if (30 + static_cast<std::size_t>(nameLength) <= data.size())
        {
            name.assign(reinterpret_cast<const char*>(data.data()) + 30, nameLength);
        }
        Add(details, L"First entry", std::wstring(name.begin(), name.end()));

        // Total entry count from the end of central directory record, which
        // sits in front of an optional comment of up to 64 KB.
        for (std::size_t i = tail.size() >= 22 ? tail.size() - 21 : 0; i-- > 0;)
        {
            if (Matches(tail, i, "PK\x05\x06"sv))
            {
                std::uint16_t entries = 0;
                std::uint16_t commentLength = 0;
                ReadValue(tail, i + 10, entries);
                ReadValue(tail, i + 20, commentLength);
                Add(details, L"Entries", entries == 0xFFFF ? L"65535 or more (ZIP64)" : GroupDigits(entries));
                if (commentLength != 0 && i + 22 + commentLength <= tail.size())
                {
                    Add(details, L"Archive comment", AsciiAt(tail, i + 22, std::min<std::size_t>(commentLength, 200)));
                }
                break;
            }
        }

        if (name == "mimetype" && method == 0)
        {
            const std::size_t offset = 30 + static_cast<std::size_t>(nameLength) + extraLength;
            const std::wstring mime = AsciiAt(data, offset, std::min<std::uint32_t>(compressed, 100));
            Add(details, L"Package MIME type", mime);
            if (mime == L"application/epub+zip")
            {
                return L"EPUB e-book (ZIP)";
            }
            if (mime.starts_with(L"application/vnd.oasis.opendocument."))
            {
                return L"OpenDocument file (ZIP)";
            }
            return L"ZIP based package";
        }
        if (name == "[Content_Types].xml" || name.starts_with("_rels/"))
        {
            return L"Office Open XML / OPC package (ZIP: docx, xlsx, pptx, nupkg, vsix, ...)";
        }
        if (name.starts_with("META-INF/"))
        {
            return L"Java archive (JAR) or other ZIP with manifest";
        }
        if (name == "AndroidManifest.xml" || name == "classes.dex")
        {
            return L"Android package (APK)";
        }
        return L"ZIP archive";
    }

    /// @brief Describes RIFF containers: WAV, AVI, WebP, ...
    std::wstring AnalyzeRiff(const Bytes& data, Properties& details)
    {
        if (!Matches(data, 0, "RIFF"sv) || data.size() < 12)
        {
            return {};
        }

        const std::wstring form = AsciiAt(data, 8, 4);
        if (form == L"AVI ") return L"AVI video";
        if (form == L"WEBP") return L"WebP image (no WIC codec installed)";
        if (form == L"ACON") return L"Animated cursor (.ani)";
        if (form != L"WAVE") return L"RIFF container, form " + form;

        // Walk the chunks to the format description.
        std::size_t offset = 12;
        while (offset + 8 <= data.size())
        {
            std::uint32_t size = 0;
            ReadValue(data, offset + 4, size);
            if (Matches(data, offset, "fmt "sv))
            {
                std::uint16_t tag = 0;
                std::uint16_t channels = 0;
                std::uint32_t rate = 0;
                std::uint32_t byteRate = 0;
                std::uint16_t bits = 0;
                ReadValue(data, offset + 8, tag);
                ReadValue(data, offset + 10, channels);
                ReadValue(data, offset + 12, rate);
                ReadValue(data, offset + 16, byteRate);
                ReadValue(data, offset + 22, bits);

                std::wstring codec;
                switch (tag)
                {
                case 0x0001: codec = L"PCM"; break;
                case 0x0002: codec = L"Microsoft ADPCM"; break;
                case 0x0003: codec = L"IEEE float"; break;
                case 0x0006: codec = L"A-law"; break;
                case 0x0007: codec = L"mu-law"; break;
                case 0x0055: codec = L"MP3"; break;
                case 0xFFFE: codec = L"Extensible"; break;
                default:     codec = std::format(L"0x{:04X}", tag); break;
                }

                Add(details, L"Audio format", codec);
                Add(details, L"Channels", std::to_wstring(channels));
                Add(details, L"Sample rate", GroupDigits(rate) + L" Hz");
                Add(details, L"Bits per sample", std::to_wstring(bits));
                Add(details, L"Bit rate", GroupDigits(static_cast<std::uint64_t>(byteRate) * 8 / 1000) + L" kbit/s");
                break;
            }
            offset += 8 + size + (size & 1);
        }
        return L"WAV audio";
    }

    /// @brief Describes ISO base media files (MP4, MOV, HEIF, ...) by brand.
    std::wstring AnalyzeFtyp(const Bytes& data, Properties& details)
    {
        if (!Matches(data, 4, "ftyp"sv) || data.size() < 12)
        {
            return {};
        }

        const std::wstring brand = AsciiAt(data, 8, 4);
        Add(details, L"Major brand", brand);

        if (brand == L"qt  ")                                        return L"QuickTime movie";
        if (brand == L"M4A " || brand == L"M4B ")                    return L"MPEG-4 audio";
        if (brand == L"M4V ")                                        return L"MPEG-4 video (iTunes)";
        if (brand.starts_with(L"3g"))                                return L"3GPP multimedia";
        if (brand == L"heic" || brand == L"heix" || brand == L"mif1" ||
            brand == L"msf1" || brand == L"hevc")                    return L"HEIF image (no WIC codec installed)";
        if (brand == L"avif" || brand == L"avis")                    return L"AVIF image (no WIC codec installed)";
        if (brand == L"crx ")                                        return L"Canon RAW 3 image";
        return L"MPEG-4 / ISO base media file";
    }

    /**
     * @brief Recognizes the format of binary data.
     *
     * @param head    Start of the file.
     * @param tail    End of the file, for formats with trailing records.
     * @param details Receives format specific properties.
     * @return Description of the format, empty if unknown.
     */
    std::wstring DetectFormat(const Bytes& head, const Bytes& tail, Properties& details)
    {
        for (auto analyze : { AnalyzePe, AnalyzeElf, AnalyzeRiff, AnalyzeFtyp })
        {
            if (std::wstring format = analyze(head, details); !format.empty())
            {
                return format;
            }
        }

        if (std::wstring format = AnalyzeZip(head, tail, details); !format.empty())
        {
            return format;
        }

        if (Matches(head, 0, "%PDF-"sv))
        {
            Add(details, L"PDF version", AsciiAt(head, 5, 3));
        }

        for (const Signature& signature : kSignatures)
        {
            if (Matches(head, signature.offset, signature.magic))
            {
                return signature.description;
            }
        }
        return {};
    }

    /// @brief Classic hex dump: offset, 16 bytes, ASCII column.
    std::wstring HexDump(const Bytes& data, std::size_t count)
    {
        count = std::min(count, data.size());

        std::wstring dump;
        for (std::size_t line = 0; line < count; line += 16)
        {
            dump += std::format(L"{:08X}  ", line);
            for (std::size_t i = 0; i < 16; ++i)
            {
                dump += line + i < count ? std::format(L"{:02X} ", data[line + i]) : L"   ";
                if (i == 7)
                {
                    dump += L' ';
                }
            }
            dump += L" |" + AsciiAt(data, line, std::min<std::size_t>(16, count - line)) + L"|\n";
        }
        if (!dump.empty())
        {
            dump.pop_back();
        }
        return dump;
    }

    // ------------------------------------------------------------------
    // Links (reparse points)
    // ------------------------------------------------------------------

    /// @brief Reads an unsigned value of type @p T at @p offset; 0 when out of range.
    template <typename T>
    T ReadAt(const Bytes& bytes, std::size_t offset)
    {
        T value{};
        if (offset + sizeof(T) <= bytes.size())
        {
            std::memcpy(&value, bytes.data() + offset, sizeof(T));
        }
        return value;
    }

    /// @brief A UTF-16 name from a reparse buffer, @p offset and @p length in bytes.
    std::wstring ReadName(const Bytes& bytes, std::size_t offset, std::size_t length)
    {
        if (offset + length > bytes.size())
        {
            return {};
        }
        std::wstring name(length / sizeof(wchar_t), L'\0');
        std::memcpy(name.data(), bytes.data() + offset, name.size() * sizeof(wchar_t));
        while (!name.empty() && name.back() == L'\0')
        {
            name.pop_back();
        }
        return name;
    }

    /// @brief An NT path ("\??\C:\x", "\??\UNC\server\share") as a Win32 path.
    std::wstring FromNtPath(std::wstring path)
    {
        if (path.starts_with(L"\\??\\UNC\\"))
        {
            return L"\\\\" + path.substr(8);
        }
        if (path.starts_with(L"\\??\\") || path.starts_with(L"\\\\?\\"))
        {
            return path.substr(4);
        }
        return path;
    }

    /// @brief The drive letters and folders a volume ("Volume{GUID}\") is mounted at.
    std::wstring VolumeMountPaths(const std::wstring& volume)
    {
        const std::wstring name = L"\\\\?\\" + volume + (volume.ends_with(L'\\') ? L"" : L"\\");
        std::vector<wchar_t> buffer(1024);
        DWORD length = 0;
        if (!GetVolumePathNamesForVolumeNameW(name.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()),
                                              &length))
        {
            return {};
        }
        std::wstring paths;
        for (const wchar_t* path = buffer.data(); *path != L'\0'; path += wcslen(path) + 1)
        {
            if (!paths.empty())
            {
                paths += L", ";
            }
            paths += path;
        }
        return paths;
    }

    // Reparse tags not every SDK's user mode headers declare (some live only
    // in ntifs.h), so they are spelled out here.
    constexpr DWORD kTagAppExecLink = 0x8000001B;  ///< IO_REPARSE_TAG_APPEXECLINK
    constexpr DWORD kTagLxSymlink = 0xA000001D;    ///< IO_REPARSE_TAG_LX_SYMLINK
    constexpr DWORD kTagAfUnix = 0x80000023;       ///< IO_REPARSE_TAG_AF_UNIX
    constexpr DWORD kTagCloud = 0x9000001A;        ///< IO_REPARSE_TAG_CLOUD (with mask 0xFFFF0FFF)
    constexpr DWORD kTagDedup = 0x80000013;        ///< IO_REPARSE_TAG_DEDUP
    constexpr DWORD kTagWof = 0x80000017;          ///< IO_REPARSE_TAG_WOF

    /**
     * @brief Link type and target of a junction, symbolic link, volume mount
     *        point or app execution alias; the kind of other reparse points.
     *
     * The reparse data is read with FSCTL_GET_REPARSE_POINT on the link
     * itself (FILE_FLAG_OPEN_REPARSE_POINT), so the link is not followed and
     * a missing target or an offline share costs no time. The shell
     * properties do not carry any of this.
     */
    void AddLinkDetails(const fs::path& path, DWORD attributes, Properties& properties)
    {
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
        {
            return;
        }

        const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                          OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                          nullptr);
        if (handle == INVALID_HANDLE_VALUE)
        {
            Add(properties, L"Link type", L"Reparse point (" + ErrorText(GetLastError()) + L")");
            return;
        }
        const UniqueHandle link(handle);

        Bytes buffer(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
        DWORD returned = 0;
        if (!DeviceIoControl(link.get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, buffer.data(),
                             static_cast<DWORD>(buffer.size()), &returned, nullptr))
        {
            Add(properties, L"Link type", L"Reparse point (" + ErrorText(GetLastError()) + L")");
            return;
        }
        buffer.resize(returned);

        // REPARSE_DATA_BUFFER (ntifs.h): tag, data length, reserved, then the
        // tag specific data from offset 8.
        constexpr std::size_t kData = 8;
        const DWORD tag = ReadAt<DWORD>(buffer, 0);
        const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

        // Substitute and print name as in the mount point and symlink layouts.
        auto names = [&](std::size_t pathBuffer)
        {
            const std::wstring substitute = ReadName(buffer, pathBuffer + ReadAt<USHORT>(buffer, kData),
                                                     ReadAt<USHORT>(buffer, kData + 2));
            const std::wstring print = ReadName(buffer, pathBuffer + ReadAt<USHORT>(buffer, kData + 4),
                                                ReadAt<USHORT>(buffer, kData + 6));
            return std::pair{substitute, print};
        };

        switch (tag)
        {
        case IO_REPARSE_TAG_MOUNT_POINT:
        {
            const auto [substitute, print] = names(kData + 8);
            const std::wstring target = FromNtPath(substitute);
            if (target.starts_with(L"Volume{"))
            {
                Add(properties, L"Link type", L"Volume mount point");
                Add(properties, L"Link target", L"\\\\?\\" + target);
                Add(properties, L"Volume mounted at", VolumeMountPaths(target));
            }
            else
            {
                Add(properties, L"Link type", L"Junction");
                Add(properties, L"Link target", print.empty() ? target : print);
            }
            break;
        }
        case IO_REPARSE_TAG_SYMLINK:
        {
            constexpr ULONG kSymlinkRelative = 0x00000001;  // SYMLINK_FLAG_RELATIVE
            const auto [substitute, print] = names(kData + 12);
            const bool relative = (ReadAt<ULONG>(buffer, kData + 8) & kSymlinkRelative) != 0;
            const std::wstring target = print.empty() ? FromNtPath(substitute) : print;
            Add(properties, L"Link type", directory ? L"Symbolic link (folder)" : L"Symbolic link (file)");
            Add(properties, L"Link target", target);
            if (relative)
            {
                Add(properties, L"Resolves to", (path.parent_path() / target).lexically_normal().wstring());
            }
            break;
        }
        case kTagAppExecLink:
        {
            // Version, then package id, app user model id and target path,
            // each null terminated.
            Add(properties, L"Link type", L"App execution alias");
            std::size_t offset = kData + 4;
            std::wstring fields[3];
            for (std::wstring& field : fields)
            {
                while (offset + sizeof(wchar_t) <= buffer.size())
                {
                    const wchar_t c = ReadAt<wchar_t>(buffer, offset);
                    offset += sizeof(wchar_t);
                    if (c == L'\0')
                    {
                        break;
                    }
                    field += c;
                }
            }
            Add(properties, L"Link target", fields[2]);
            Add(properties, L"Package", fields[0]);
            Add(properties, L"App ID", fields[1]);
            break;
        }
        case kTagLxSymlink:
        {
            // Version, then the UTF-8 target without terminator.
            Add(properties, L"Link type", L"WSL symbolic link");
            if (buffer.size() > kData + 4)
            {
                const auto* text = reinterpret_cast<const char*>(buffer.data() + kData + 4);
                const int length = static_cast<int>(buffer.size() - kData - 4);
                std::wstring target(MultiByteToWideChar(CP_UTF8, 0, text, length, nullptr, 0), L'\0');
                MultiByteToWideChar(CP_UTF8, 0, text, length, target.data(), static_cast<int>(target.size()));
                Add(properties, L"Link target", target);
            }
            break;
        }
        default:
        {
            std::wstring kind;
            if ((tag & 0xFFFF0FFF) == kTagCloud)
            {
                kind = L"cloud file placeholder";
            }
            else if (tag == kTagDedup)
            {
                kind = L"deduplicated file";
            }
            else if (tag == kTagWof)
            {
                kind = L"compressed by Windows (WOF)";
            }
            else if (tag == kTagAfUnix)
            {
                kind = L"Unix domain socket";
            }
            Add(properties, L"Link type", kind.empty() ? std::format(L"Reparse point (tag 0x{:08X})", tag)
                                                       : std::format(L"Reparse point, {}", kind));
            break;
        }
        }
    }

    // ------------------------------------------------------------------
    // Shell and version information
    // ------------------------------------------------------------------

    /// @brief Explorer's type name, link type and target, associated program and MIME type.
    void AddShellType(const fs::path& path, DWORD attributes, Properties& properties)
    {
        SHFILEINFOW info{};
        if (SHGetFileInfoW(path.c_str(), attributes, &info, sizeof(info), SHGFI_TYPENAME) != 0)
        {
            Add(properties, L"Type", info.szTypeName);
        }
        AddLinkDetails(path, attributes, properties);

        const std::wstring extension = path.extension().wstring();
        if (extension.empty() || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            return;
        }

        auto query = [&](ASSOCSTR what)
        {
            wchar_t buffer[MAX_PATH * 2]{};
            DWORD length = ARRAYSIZE(buffer);
            const HRESULT hr = AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN | ASSOCF_NOTRUNCATE, what,
                                                 extension.c_str(), nullptr, buffer, &length);
            return hr == S_OK ? std::wstring(buffer) : std::wstring();
        };

        const std::wstring lower = [&]
        {
            std::wstring text = extension;
            CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
            return text;
        }();

        // Programs open themselves; asking for their association is noise.
        if (lower != L".exe" && lower != L".com" && lower != L".scr")
        {
            Add(properties, L"Opens with", query(ASSOCSTR_FRIENDLYAPPNAME));
            Add(properties, L"Program", query(ASSOCSTR_EXECUTABLE));
        }
        Add(properties, L"MIME type", query(ASSOCSTR_CONTENTTYPE));

        PERCEIVED perceived = PERCEIVED_TYPE_UNSPECIFIED;
        PERCEIVEDFLAG flags = 0;
        PWSTR name = nullptr;
        if (SUCCEEDED(AssocGetPerceivedType(extension.c_str(), &perceived, &flags, &name)) && name != nullptr)
        {
            Add(properties, L"Perceived type", name);
        }
        CoTaskMemFree(name);
    }

    /// @brief Version resource of PE files: description, company, versions.
    void AddVersionInfo(const fs::path& path, Properties& properties)
    {
        DWORD handle = 0;
        const DWORD size = GetFileVersionInfoSizeExW(FILE_VER_GET_NEUTRAL, path.c_str(), &handle);
        if (size == 0)
        {
            return;
        }

        std::vector<std::uint8_t> buffer(size);
        if (!GetFileVersionInfoExW(FILE_VER_GET_NEUTRAL, path.c_str(), 0, size, buffer.data()))
        {
            return;
        }

        // Language and code page pairs; the common defaults as fallback.
        struct Translation { WORD language; WORD codePage; };
        std::vector<Translation> translations;
        Translation* listed = nullptr;
        UINT length = 0;
        if (VerQueryValueW(buffer.data(), LR"(\VarFileInfo\Translation)", reinterpret_cast<void**>(&listed), &length))
        {
            translations.assign(listed, listed + length / sizeof(Translation));
        }
        translations.push_back({ 0x0409, 0x04B0 });
        translations.push_back({ 0x0409, 0x04E4 });
        translations.push_back({ 0x0000, 0x04B0 });

        static constexpr std::pair<const wchar_t*, const wchar_t*> kFields[] = {
            { L"FileDescription",  L"Description" },
            { L"CompanyName",      L"Company" },
            { L"ProductName",      L"Product" },
            { L"FileVersion",      L"File version" },
            { L"ProductVersion",   L"Product version" },
            { L"OriginalFilename", L"Original file name" },
            { L"InternalName",     L"Internal name" },
            { L"LegalCopyright",   L"Copyright" },
            { L"LegalTrademarks",  L"Trademarks" },
            { L"Comments",         L"Comments" },
            { L"PrivateBuild",     L"Private build" },
            { L"SpecialBuild",     L"Special build" },
        };

        for (const auto& [field, label] : kFields)
        {
            for (const Translation& translation : translations)
            {
                const std::wstring key = std::format(LR"(\StringFileInfo\{:04x}{:04x}\{})",
                                                     translation.language, translation.codePage, field);
                wchar_t* value = nullptr;
                UINT valueLength = 0;
                if (VerQueryValueW(buffer.data(), key.c_str(), reinterpret_cast<void**>(&value), &valueLength) &&
                    value != nullptr && valueLength > 1)
                {
                    Add(properties, label, value);
                    break;
                }
            }
        }

        VS_FIXEDFILEINFO* fixed = nullptr;
        if (VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<void**>(&fixed), &length) &&
            fixed != nullptr && length >= sizeof(VS_FIXEDFILEINFO))
        {
            Add(properties, L"Binary file version",
                std::format(L"{}.{}.{}.{}", HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS),
                            HIWORD(fixed->dwFileVersionLS), LOWORD(fixed->dwFileVersionLS)));
        }
    }

    /// @brief "Ctrl+Alt+K" for the hotkey word of a shell link (virtual key low, HOTKEYF_* high).
    std::wstring FormatHotkey(WORD hotkey)
    {
        const UINT key = LOBYTE(hotkey);
        const BYTE modifiers = HIBYTE(hotkey);
        if (key == 0)
        {
            return {};
        }

        std::wstring text;
        if ((modifiers & HOTKEYF_CONTROL) != 0) text += L"Ctrl+";
        if ((modifiers & HOTKEYF_ALT) != 0)     text += L"Alt+";
        if ((modifiers & HOTKEYF_SHIFT) != 0)   text += L"Shift+";

        LONG scanCode = static_cast<LONG>(MapVirtualKeyW(key, MAPVK_VK_TO_VSC)) << 16;
        if ((modifiers & HOTKEYF_EXT) != 0)
        {
            scanCode |= 1L << 24;
        }
        wchar_t name[64]{};
        if (scanCode != 0 && GetKeyNameTextW(scanCode, name, ARRAYSIZE(name)) > 0)
        {
            text += name;
        }
        else
        {
            text += std::format(L"VK 0x{:02X}", key);
        }
        return text;
    }

    /// @brief The "Run" setting of a shell link.
    std::wstring ShowCommandName(int showCommand)
    {
        switch (showCommand)
        {
        case SW_SHOWNORMAL:      return L"Normal window";
        case SW_SHOWMINNOACTIVE:
        case SW_SHOWMINIMIZED:
        case SW_MINIMIZE:        return L"Minimized";
        case SW_SHOWMAXIMIZED:   return L"Maximized";
        default:                 return std::format(L"Show command {}", showCommand);
        }
    }

    /**
     * @brief What a Windows shortcut (.lnk) holds: target, arguments, start
     *        folder, comment, hotkey, window mode and icon.
     *
     * The shell properties only carry the target, so the link is loaded
     * through IShellLinkW. It is not resolved, so a missing target or an
     * offline share costs no time.
     */
    void AddShortcutDetails(const fs::path& path, Properties& properties)
    {
        ComPtr<IShellLinkW> link;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))))
        {
            return;
        }
        ComPtr<IPersistFile> file;
        if (FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)))
        {
            return;
        }

        // Arguments may be far longer than MAX_PATH (up to the command line limit).
        std::vector<wchar_t> buffer(32768);
        auto text = [&](auto get) -> std::wstring
        {
            buffer[0] = L'\0';
            return get(buffer.data(), static_cast<int>(buffer.size())) == S_OK ? std::wstring(buffer.data())
                                                                               : std::wstring();
        };

        std::wstring target = text([&](wchar_t* out, int size) { return link->GetPath(out, size, nullptr, SLGP_RAWPATH); });
        if (target.empty())
        {
            // Links to shell items without a file path (control panel, libraries, ...).
            PIDLIST_ABSOLUTE idList = nullptr;
            if (link->GetIDList(&idList) == S_OK && idList != nullptr)
            {
                PWSTR name = nullptr;
                if (SUCCEEDED(SHGetNameFromIDList(idList, SIGDN_DESKTOPABSOLUTEEDITING, &name)) && name != nullptr)
                {
                    target = name;
                }
                CoTaskMemFree(name);
                CoTaskMemFree(idList);
            }
        }
        Add(properties, L"Shortcut target", target);
        Add(properties, L"Arguments", text([&](wchar_t* out, int size) { return link->GetArguments(out, size); }));
        Add(properties, L"Start in", text([&](wchar_t* out, int size) { return link->GetWorkingDirectory(out, size); }));
        Add(properties, L"Comment", text([&](wchar_t* out, int size) { return link->GetDescription(out, size); }));

        WORD hotkey = 0;
        if (SUCCEEDED(link->GetHotkey(&hotkey)))
        {
            Add(properties, L"Shortcut key", FormatHotkey(hotkey));
        }

        int showCommand = SW_SHOWNORMAL;
        if (SUCCEEDED(link->GetShowCmd(&showCommand)))
        {
            Add(properties, L"Run", ShowCommandName(showCommand));
        }

        int iconIndex = 0;
        const std::wstring icon = text([&](wchar_t* out, int size) { return link->GetIconLocation(out, size, &iconIndex); });
        if (!icon.empty())
        {
            Add(properties, L"Icon", std::format(L"{},{}", icon, iconIndex));
        }

        ComPtr<IShellLinkDataList> data;
        DWORD flags = 0;
        if (SUCCEEDED(link.As(&data)) && SUCCEEDED(data->GetFlags(&flags)) && (flags & SLDF_RUNAS_USER) != 0)
        {
            Add(properties, L"Run as administrator", L"Yes");
        }
    }

    /**
     * @brief All viewable properties the shell knows for a file.
     *
     * These come from the installed property handlers, so they cover Office
     * documents (author, pages, ...), media (duration, bit rate, ...),
     * photos (camera, exposure, ...) and much more.
     */
    Properties ShellProperties(const fs::path& path, const std::stop_token& stop)
    {
        Properties properties;

        ComPtr<IPropertyStore> store;
        if (FAILED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_BESTEFFORT, IID_PPV_ARGS(&store))))
        {
            return properties;
        }

        DWORD count = 0;
        store->GetCount(&count);

        for (DWORD i = 0; i < count && !stop.stop_requested(); ++i)
        {
            PROPERTYKEY key{};
            if (FAILED(store->GetAt(i, &key)))
            {
                continue;
            }

            PROPVARIANT value;
            PropVariantInit(&value);
            if (FAILED(store->GetValue(key, &value)) || value.vt == VT_EMPTY || value.vt == VT_NULL)
            {
                PropVariantClear(&value);
                continue;
            }

            std::wstring label;
            ComPtr<IPropertyDescription> description;
            if (SUCCEEDED(PSGetPropertyDescription(key, IID_PPV_ARGS(&description))))
            {
                PROPDESC_TYPE_FLAGS flags = PDTF_DEFAULT;
                if (SUCCEEDED(description->GetTypeFlags(PDTF_ISVIEWABLE, &flags)) && (flags & PDTF_ISVIEWABLE) == 0)
                {
                    PropVariantClear(&value);
                    continue;
                }

                PWSTR name = nullptr;
                if (SUCCEEDED(description->GetDisplayName(&name)) && name != nullptr)
                {
                    label = name;
                }
                CoTaskMemFree(name);
            }
            if (label.empty())
            {
                PWSTR name = nullptr;
                if (SUCCEEDED(PSGetNameFromPropertyKey(key, &name)) && name != nullptr)
                {
                    label = name;
                }
                CoTaskMemFree(name);
            }

            PWSTR text = nullptr;
            if (FAILED(PSFormatForDisplayAlloc(key, value, PDFF_DEFAULT, &text)))
            {
                text = nullptr;
                PropVariantToStringAlloc(value, &text);
            }
            const CoTaskString owned(text);
            PropVariantClear(&value);

            if (label.empty() || text == nullptr || *text == L'\0')
            {
                continue;
            }

            std::wstring shown = text;
            if (shown.size() > kMaxPropertyLength)
            {
                shown.resize(kMaxPropertyLength);
                shown += L" [...]";
            }
            properties.emplace_back(std::move(label), std::move(shown));
        }

        std::stable_sort(properties.begin(), properties.end(), [](const auto& left, const auto& right)
        {
            return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, left.first.c_str(), -1,
                                   right.first.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
        });
        properties.erase(std::unique(properties.begin(), properties.end()), properties.end());
        return properties;
    }

    // ------------------------------------------------------------------
    // Per item descriptions
    // ------------------------------------------------------------------

    /// @brief Size, timestamps and attributes shared by all descriptions.
    void AddBasics(const WIN32_FILE_ATTRIBUTE_DATA& data, bool timestampsInFull, Properties& properties)
    {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            Add(properties, L"Size", FormatSize(size));
        }
        Add(properties, L"Modified", FormatFileTime(data.ftLastWriteTime));
        if (timestampsInFull)
        {
            Add(properties, L"Created", FormatFileTime(data.ftCreationTime));
            Add(properties, L"Accessed", FormatFileTime(data.ftLastAccessTime));
            Add(properties, L"Attributes", FormatAttributes(data.dwFileAttributes));
        }
    }

    /// @brief Size on disk and hard link count of a file.
    void AddStorageDetails(const fs::path& path, HANDLE file, DWORD attributes, Properties& properties)
    {
        if ((attributes & (FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_SPARSE_FILE)) != 0)
        {
            DWORD high = 0;
            const DWORD low = GetCompressedFileSizeW(path.c_str(), &high);
            if (low != INVALID_FILE_SIZE || GetLastError() == NO_ERROR)
            {
                Add(properties, L"Size on disk", FormatSize((static_cast<std::uint64_t>(high) << 32) | low));
            }
        }

        BY_HANDLE_FILE_INFORMATION info{};
        if (file != nullptr && GetFileInformationByHandle(file, &info) && info.nNumberOfLinks > 1)
        {
            Add(properties, L"Hard links", std::to_wstring(info.nNumberOfLinks));
        }
    }

    /// @brief Describes one file or folder in full.
    // ------------------------------------------------------------------
    // ZIP contents
    // ------------------------------------------------------------------

    /// Bytes of a ZIP central directory read at most (about 200'000 entries).
    constexpr std::size_t kMaxZipDirectoryBytes = 16 * 1024 * 1024;

    /// Files listed per folder of a tree (ZIP or folder); the rest of a folder is
    /// summarized in one line, so the folder structure stays complete.
    constexpr std::size_t kMaxTreeFilesPerFolder = 100;

    /// Lines of a tree in total, a safety limit for huge folder structures.
    constexpr std::size_t kMaxTreeLines = 5000;

    /// @brief One file or folder entry of a ZIP central directory.
    struct ZipEntry
    {
        std::wstring  name;       ///< Path inside the archive, '/' separated.
        std::uint64_t size = 0;   ///< Uncompressed size.
        std::uint64_t packed = 0; ///< Compressed size.
        bool          encrypted = false;
    };

    /// @brief "12.3 KB", without the exact byte count.
    std::wstring ShortSize(std::uint64_t bytes)
    {
        wchar_t text[64]{};
        if (SUCCEEDED(StrFormatByteSizeEx(bytes, SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT, text, ARRAYSIZE(text))))
        {
            return text;
        }
        return GroupDigits(bytes) + L" bytes";
    }

    /// @brief Entry names: UTF-8 if flagged (bit 11), otherwise code page 437 as PKZIP wrote them.
    std::wstring DecodeZipName(const std::uint8_t* bytes, std::size_t length, bool utf8)
    {
        if (length == 0)
        {
            return {};
        }
        const UINT codePage = utf8 ? CP_UTF8 : 437;
        const auto* text = reinterpret_cast<const char*>(bytes);
        const int count = MultiByteToWideChar(codePage, 0, text, static_cast<int>(length), nullptr, 0);
        std::wstring name(static_cast<std::size_t>(std::max(count, 0)), L'\0');
        MultiByteToWideChar(codePage, 0, text, static_cast<int>(length), name.data(), count);
        return name;
    }

    /**
     * @brief Reads the central directory of a ZIP archive.
     *
     * Finds the end record in @p tail, follows a ZIP64 locator if the counts
     * or offsets overflow 32 bits, and tolerates data in front of the archive
     * (self-extracting stubs) by locating the directory relative to the end
     * record. Nothing is decompressed.
     *
     * @param file       Open file.
     * @param fileSize   Size of the file.
     * @param tail       The last bytes of the file.
     * @param tailOffset File offset of @p tail.
     * @param stop       Aborts the parsing.
     * @param[out] entries Receives the entries.
     * @param[out] total   Number of entries the archive declares.
     * @return Empty on success, otherwise why the directory could not be read.
     */
    std::wstring ReadZipDirectory(HANDLE file, std::uint64_t fileSize, const Bytes& tail, std::uint64_t tailOffset,
                                  const std::stop_token& stop, std::vector<ZipEntry>& entries, std::uint64_t& total)
    {
        // The end record sits in front of an optional comment of up to 64 KB.
        std::size_t end = static_cast<std::size_t>(-1);
        for (std::size_t i = tail.size() >= 22 ? tail.size() - 21 : 0; i-- > 0;)
        {
            if (Matches(tail, i, "PK\x05\x06"sv))
            {
                end = i;
                break;
            }
        }
        if (end == static_cast<std::size_t>(-1))
        {
            return L"No end of central directory record found; the archive may be damaged or cut off.";
        }

        std::uint16_t count16 = 0;
        std::uint32_t size32 = 0;
        std::uint32_t offset32 = 0;
        ReadValue(tail, end + 10, count16);
        ReadValue(tail, end + 12, size32);
        ReadValue(tail, end + 16, offset32);
        total = count16;
        std::uint64_t directorySize = size32;
        std::uint64_t directoryOffset = offset32;
        const std::uint64_t endPosition = tailOffset + end;
        std::uint64_t directoryEnd = endPosition;

        if (count16 == 0xFFFF || size32 == 0xFFFFFFFF || offset32 == 0xFFFFFFFF)
        {
            // ZIP64: the locator right in front of the end record points to
            // the ZIP64 end record with the real values.
            std::uint64_t zip64End = 0;
            if (end < 20 || !Matches(tail, end - 20, "PK\x06\x07"sv) || !ReadValue(tail, end - 20 + 8, zip64End))
            {
                return L"The ZIP64 end record could not be found.";
            }
            Bytes record;
            DWORD error = NO_ERROR;
            if (!ReadBytes(file, zip64End, 56, record, error) || !Matches(record, 0, "PK\x06\x06"sv))
            {
                return L"The ZIP64 end record could not be read.";
            }
            ReadValue(record, 32, total);
            ReadValue(record, 40, directorySize);
            ReadValue(record, 48, directoryOffset);
            directoryEnd = zip64End;
        }
        else if (directorySize <= directoryEnd && directoryOffset != directoryEnd - directorySize)
        {
            // Data in front of the archive shifts all offsets.
            directoryOffset = directoryEnd - directorySize;
        }

        if (directoryOffset >= fileSize || directorySize > fileSize - directoryOffset)
        {
            return L"The central directory lies outside the file.";
        }

        Bytes directory;
        DWORD error = NO_ERROR;
        if (!ReadBytes(file, directoryOffset,
                       static_cast<std::size_t>(std::min<std::uint64_t>(directorySize, kMaxZipDirectoryBytes)),
                       directory, error))
        {
            return L"The central directory could not be read: " + ErrorText(error);
        }

        std::size_t position = 0;
        while (position + 46 <= directory.size() && Matches(directory, position, "PK\x01\x02"sv))
        {
            if ((entries.size() & 0x3FF) == 0 && stop.stop_requested())
            {
                break;
            }

            std::uint16_t flags = 0, nameLength = 0, extraLength = 0, commentLength = 0;
            std::uint32_t packed32 = 0, size32Entry = 0;
            ReadValue(directory, position + 8, flags);
            ReadValue(directory, position + 20, packed32);
            ReadValue(directory, position + 24, size32Entry);
            ReadValue(directory, position + 28, nameLength);
            ReadValue(directory, position + 30, extraLength);
            ReadValue(directory, position + 32, commentLength);

            const std::size_t nameStart = position + 46;
            const std::size_t extraStart = nameStart + nameLength;
            const std::size_t next = extraStart + extraLength + commentLength;
            if (next > directory.size())
            {
                break;  // cut off by the read limit
            }

            ZipEntry entry;
            entry.name = DecodeZipName(directory.data() + nameStart, nameLength, (flags & 0x0800) != 0);
            entry.size = size32Entry;
            entry.packed = packed32;
            entry.encrypted = (flags & 0x0001) != 0;

            // ZIP64 extended information: the 64-bit sizes of the fields that overflowed, in this order.
            for (std::size_t extra = extraStart; extra + 4 <= extraStart + extraLength;)
            {
                std::uint16_t id = 0, length = 0;
                ReadValue(directory, extra, id);
                ReadValue(directory, extra + 2, length);
                if (id == 0x0001)
                {
                    std::size_t field = extra + 4;
                    if (size32Entry == 0xFFFFFFFF && ReadValue(directory, field, entry.size))
                    {
                        field += 8;
                    }
                    if (packed32 == 0xFFFFFFFF)
                    {
                        ReadValue(directory, field, entry.packed);
                    }
                    break;
                }
                extra += 4 + static_cast<std::size_t>(length);
            }

            entries.push_back(std::move(entry));
            position = next;
        }
        return {};
    }

    /// @brief A file of a tree: a leaf of its folder.
    struct TreeFile
    {
        std::uint64_t size = 0;  ///< Uncompressed size for ZIP entries.
        std::wstring  note;      ///< Shown after the size, e.g. "encrypted".
    };

    /// @brief A folder of a tree (ZIP archive or folder on disk).
    struct TreeFolder
    {
        /// Sorted as Explorer does: case-insensitive, numbers by value.
        struct NameLess
        {
            bool operator()(const std::wstring& a, const std::wstring& b) const noexcept
            {
                return StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
            }
        };

        std::map<std::wstring, TreeFolder, NameLess> folders;
        std::map<std::wstring, TreeFile, NameLess> files;
        std::uint64_t fileCount = 0;  ///< Files in this folder and below.
        std::uint64_t size = 0;       ///< Their (uncompressed) size.
        std::wstring  note;           ///< Why the folder is not listed in full, e.g. "access denied".
    };

    /// @brief Builds the folder tree from the entry paths; folders without an entry of their own are added.
    void AddToTree(TreeFolder& root, const ZipEntry& entry)
    {
        std::vector<std::wstring> parts;
        std::wstring part;
        for (const wchar_t c : entry.name)
        {
            if (c == L'/' || c == L'\\')
            {
                if (!part.empty())
                {
                    parts.push_back(std::move(part));
                    part.clear();
                }
            }
            else
            {
                part += c;
            }
        }
        const bool isFolder = part.empty();  // folder entries end with '/'
        if (!isFolder)
        {
            parts.push_back(std::move(part));
        }
        if (parts.empty())
        {
            return;
        }

        TreeFolder* folder = &root;
        const std::size_t folderParts = isFolder ? parts.size() : parts.size() - 1;
        for (std::size_t i = 0; i < folderParts; ++i)
        {
            if (!isFolder)
            {
                folder->fileCount += 1;
                folder->size += entry.size;
            }
            folder = &folder->folders[parts[i]];
        }
        if (!isFolder)
        {
            folder->fileCount += 1;
            folder->size += entry.size;
            folder->files[parts.back()] = TreeFile{ entry.size, entry.encrypted ? L"encrypted" : L"" };
        }
    }

    /// @brief One line of the tree: indentation with box drawing characters, name, size column.
    struct TreeLine
    {
        std::wstring prefix;  ///< e.g. "│   ├── "
        std::wstring name;
        std::wstring size;
    };

    void CollectTreeLines(const TreeFolder& folder, const std::wstring& indent, std::vector<TreeLine>& lines,
                          std::size_t& omitted)
    {
        const std::size_t count = folder.folders.size() + folder.files.size();
        std::size_t index = 0;
        auto prefixFor = [&](bool last) { return indent + (last ? L"└── " : L"├── "); };
        auto childIndent = [&](bool last) { return indent + (last ? L"    " : L"│   "); };

        for (const auto& [name, child] : folder.folders)
        {
            const bool last = ++index == count;
            if (lines.size() >= kMaxTreeLines)
            {
                omitted += 1 + child.fileCount;
                continue;
            }
            std::wstring size = child.fileCount == 0 ? std::wstring()
                                                     : std::format(L"{} ({} {})", ShortSize(child.size),
                                                                   GroupDigits(child.fileCount),
                                                                   child.fileCount == 1 ? L"file" : L"files");
            if (!child.note.empty())
            {
                size += (size.empty() ? L"" : L", ") + child.note;
            }
            lines.push_back({ prefixFor(last), name + L"/", std::move(size) });
            CollectTreeLines(child, childIndent(last), lines, omitted);
        }
        std::size_t listed = 0;
        for (auto file = folder.files.begin(); file != folder.files.end(); ++file)
        {
            const bool last = ++index == count;
            if (lines.size() >= kMaxTreeLines)
            {
                ++omitted;
                continue;
            }
            if (listed == kMaxTreeFilesPerFolder)
            {
                // One line for the rest of this folder.
                std::uint64_t rest = 0;
                std::uint64_t restSize = 0;
                for (auto other = file; other != folder.files.end(); ++other)
                {
                    ++rest;
                    restSize += other->second.size;
                }
                lines.push_back({ prefixFor(true), std::format(L"... {} more files", GroupDigits(rest)),
                                  ShortSize(restSize) });
                break;
            }
            ++listed;
            const TreeFile& leaf = file->second;
            lines.push_back({ prefixFor(last), file->first,
                              ShortSize(leaf.size) + (leaf.note.empty() ? L"" : L", " + leaf.note) });
        }
    }

    /// @brief Number of folders below @p folder, at any depth.
    std::uint64_t CountFolders(const TreeFolder& folder)
    {
        std::uint64_t count = folder.folders.size();
        for (const auto& [name, child] : folder.folders)
        {
            count += CountFolders(child);
        }
        return count;
    }

    /// @brief The tree as text, one line per entry, sizes in a column.
    std::wstring RenderTree(const TreeFolder& root)
    {
        std::vector<TreeLine> lines;
        std::size_t omitted = 0;
        CollectTreeLines(root, L"", lines, omitted);

        // Sizes in a column after the longest name, up to a sensible width.
        std::size_t width = 0;
        for (const TreeLine& line : lines)
        {
            width = std::max(width, line.prefix.size() + line.name.size());
        }
        width = std::min<std::size_t>(width, 72);

        std::wstring tree;
        for (const TreeLine& line : lines)
        {
            std::wstring text = line.prefix + line.name;
            if (!line.size.empty())
            {
                text.append(text.size() < width ? width - text.size() : 0, L' ');
                text += L"   " + line.size;
            }
            tree += text + L'\n';
        }
        if (omitted > 0)
        {
            tree += std::format(L"... and {} more entries\n", GroupDigits(omitted));
        }
        if (!tree.empty())
        {
            tree.pop_back();
        }
        return tree;
    }

    /**
     * @brief Adds the folders and files of a ZIP archive as a tree, with a
     *        summary: counts, unpacked size, compression ratio.
     */
    void DescribeZipContents(HANDLE file, std::uint64_t fileSize, const Bytes& tail, std::uint64_t tailOffset,
                             const std::stop_token& stop, std::vector<ContentBlock>& blocks)
    {
        std::vector<ZipEntry> entries;
        std::uint64_t declared = 0;
        const std::wstring problem = ReadZipDirectory(file, fileSize, tail, tailOffset, stop, entries, declared);
        if (!problem.empty())
        {
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, L"Contents: " + problem));
            return;
        }
        if (entries.empty())
        {
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, L"Contents: the archive is empty."));
            return;
        }

        TreeFolder root;
        std::uint64_t packed = 0;
        std::uint64_t encrypted = 0;
        for (const ZipEntry& entry : entries)
        {
            AddToTree(root, entry);
            packed += entry.packed;
            encrypted += entry.encrypted ? 1 : 0;
        }

        const std::uint64_t folders = CountFolders(root);

        std::wstring summary = std::format(L"Contents: {} {} in {} {}, {} unpacked", GroupDigits(root.fileCount),
                                           root.fileCount == 1 ? L"file" : L"files", GroupDigits(folders),
                                           folders == 1 ? L"folder" : L"folders", ShortSize(root.size));
        if (root.size > 0)
        {
            summary += std::format(L", packed to {}%", packed * 100 / root.size);
        }
        if (encrypted > 0)
        {
            summary += std::format(L", {} encrypted", GroupDigits(encrypted));
        }
        if (entries.size() < declared)
        {
            summary += std::format(L" (only the first {} of {} entries were read)", GroupDigits(entries.size()),
                                   GroupDigits(declared));
        }
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, summary));
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Monospace, RenderTree(root)));
    }

    // ------------------------------------------------------------------
    // Folder contents
    // ------------------------------------------------------------------

    /// @brief Outcome of reading a folder tree from disk.
    struct DirectoryScan
    {
        DWORD         rootError = NO_ERROR;  ///< The folder itself could not be read.
        std::uint64_t entries = 0;           ///< Files and folders read.
        std::uint64_t unreadable = 0;        ///< Subfolders that could not be read.
        const wchar_t* limit = nullptr;      ///< Limit that ended the scan early, @c nullptr if complete.
    };

    /// @brief Fills in the file counts and sizes of each folder from its files and subfolders.
    void SumTree(TreeFolder& folder)
    {
        folder.fileCount = folder.files.size();
        folder.size = 0;
        for (const auto& [name, file] : folder.files)
        {
            folder.size += file.size;
        }
        for (auto& [name, child] : folder.folders)
        {
            SumTree(child);
            folder.fileCount += child.fileCount;
            folder.size += child.size;
        }
    }

    /**
     * @brief Reads a folder and its subfolders into a tree.
     *
     * Breadth first, so when a limit is hit the upper levels are complete and
     * only deeper ones are missing. Symbolic links and junctions are listed
     * but not followed (no cycles, no detours to other drives); cloud
     * placeholders (OneDrive) are reparse points too, but no name surrogates,
     * so they are read like normal folders without downloading anything.
     */
    TreeFolder ScanDirectory(const fs::path& path, const std::stop_token& stop, DirectoryScan& scan)
    {
        TreeFolder root;
        const auto deadline = std::chrono::steady_clock::now() + kMaxDirectoryScanTime;
        std::deque<std::pair<TreeFolder*, fs::path>> pending;  // map nodes do not move
        pending.emplace_back(&root, path);

        while (!pending.empty())
        {
            auto [folder, folderPath] = std::move(pending.front());
            pending.pop_front();
            if (scan.limit != nullptr)
            {
                folder->note = L"not read";
                continue;
            }

            WIN32_FIND_DATAW entry{};
            HANDLE find = FindFirstFileExW((folderPath / L"*").c_str(), FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (find == INVALID_HANDLE_VALUE)
            {
                const DWORD error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND)
                {
                    continue;  // nothing at all, not even "." (root of an empty drive)
                }
                if (folder == &root)
                {
                    scan.rootError = error;
                    break;
                }
                folder->note = error == ERROR_ACCESS_DENIED ? L"access denied" : ErrorText(error);
                ++scan.unreadable;
                continue;
            }

            do
            {
                if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0)
                {
                    continue;
                }
                const bool link = (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
                                  IsReparseTagNameSurrogate(entry.dwReserved0);
                if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                {
                    TreeFolder& child = folder->folders[entry.cFileName];
                    if (link)
                    {
                        child.note = L"link, not followed";
                    }
                    else
                    {
                        pending.emplace_back(&child, folderPath / entry.cFileName);
                    }
                }
                else
                {
                    const std::uint64_t size =
                        (static_cast<std::uint64_t>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
                    folder->files[entry.cFileName] = TreeFile{ size, link ? L"link" : L"" };
                }

                ++scan.entries;
                if (scan.entries >= kMaxDirectoryEntries)
                {
                    scan.limit = L"entry limit";
                }
                else if (stop.stop_requested())
                {
                    scan.limit = L"cancelled";
                }
                else if (scan.entries % 256 == 0 && std::chrono::steady_clock::now() > deadline)
                {
                    scan.limit = L"time limit";
                }
                if (scan.limit != nullptr)
                {
                    folder->note = L"partly read";
                    break;
                }
            } while (FindNextFileW(find, &entry));
            FindClose(find);
        }

        SumTree(root);
        return root;
    }

    /// @brief Describes a folder: entry counts, total size and the tree of its folders and files.
    void DescribeDirectory(const fs::path& path, const WIN32_FILE_ATTRIBUTE_DATA& data,
                           const std::stop_token& stop, std::vector<ContentBlock>& blocks)
    {
        Properties properties;
        AddShellType(path, data.dwFileAttributes, properties);

        DirectoryScan scan;
        const TreeFolder root = ScanDirectory(path, stop, scan);
        const std::uint64_t folders = CountFolders(root);

        if (scan.rootError != NO_ERROR)
        {
            Add(properties, L"Contents", ErrorText(scan.rootError));
        }
        else
        {
            const std::wstring more = root.note.empty() ? L"" : L" or more";
            const std::size_t directFiles = root.files.size();
            const std::size_t directFolders = root.folders.size();
            Add(properties, L"Contains",
                std::format(L"{}{} {}, {}{} {}", GroupDigits(directFiles), more,
                            directFiles == 1 ? L"file" : L"files", GroupDigits(directFolders), more,
                            directFolders == 1 ? L"folder" : L"folders"));
            Add(properties, L"Total size",
                FormatSize(root.size) + (scan.limit != nullptr ? L" or more (incomplete)" : L""));
        }

        AddBasics(data, true, properties);
        blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));

        // The shell properties above the contents: a large tree pushes
        // anything below it out of sight.
        if (Properties shell = ShellProperties(path, stop); !shell.empty())
        {
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, L"Shell properties"));
            blocks.push_back(ContentBlock::MakeProperties(std::move(shell)));
        }

        if (scan.rootError == NO_ERROR)
        {
            if (root.files.empty() && root.folders.empty())
            {
                blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, L"Contents: the folder is empty."));
            }
            else
            {
                std::wstring summary = std::format(L"Contents: {} {} in {} {}, {}", GroupDigits(root.fileCount),
                                                   root.fileCount == 1 ? L"file" : L"files", GroupDigits(folders),
                                                   folders == 1 ? L"folder" : L"folders", ShortSize(root.size));
                if (scan.unreadable > 0)
                {
                    summary += std::format(L", {} {} not readable", GroupDigits(scan.unreadable),
                                           scan.unreadable == 1 ? L"folder" : L"folders");
                }
                if (scan.limit != nullptr)
                {
                    summary += std::format(L" (stopped after {} entries: {})", GroupDigits(scan.entries), scan.limit);
                }
                blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, summary));
                blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Monospace, RenderTree(root)));
            }
        }
    }

    /// @brief Dimensions, pixel format, codec ... of a decoded image.
    void AddImageProperties(const ImageFileInfo& imageInfo, const ClipboardImage& image, Properties& properties)
    {
        Add(properties, L"Dimensions", std::format(L"{} x {} pixels", imageInfo.size.cx, imageInfo.size.cy));
        if (static_cast<std::int64_t>(image.Size().cx) * image.Size().cy !=
            static_cast<std::int64_t>(imageInfo.size.cx) * imageInfo.size.cy)
        {
            Add(properties, L"Shown at", std::format(L"{} x {} pixels (reduced, too large)",
                                                     image.Size().cx, image.Size().cy));
        }
        if (imageInfo.orientation != 1)
        {
            Add(properties, L"Orientation", std::format(L"EXIF {}, shown upright", imageInfo.orientation));
        }
        Add(properties, L"Pixel format", imageInfo.pixelFormat);
        if (imageInfo.dpiX > 0.0)
        {
            Add(properties, L"Resolution", std::format(L"{:.0f} x {:.0f} dpi", imageInfo.dpiX, imageInfo.dpiY));
        }
        if (imageInfo.frames > 1)
        {
            Add(properties, L"Frames", std::format(L"{} (the first is shown)", imageInfo.frames));
        }
        Add(properties, L"Codec", imageInfo.codec);
        Add(properties, L"Codec MIME types", imageInfo.mimeTypes);
    }

    void DescribeItem(const fs::path& path, const std::wstring& title, COLORREF background, unsigned pdfPreviewPages,
                      const std::stop_token& stop, std::vector<ContentBlock>& blocks)
    {
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Heading, title.empty() ? path.wstring() : title));

        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        {
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, ErrorText(GetLastError())));
            return;
        }

        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            DescribeDirectory(path, data, stop, blocks);
            return;
        }

        // A symbolic link to a file reports size 0; the content is the target's.
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && data.nFileSizeHigh == 0 &&
            data.nFileSizeLow == 0)
        {
            const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                              OPEN_EXISTING, 0, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
            {
                const DWORD error = GetLastError();
                Properties properties;
                AddShellType(path, data.dwFileAttributes, properties);
                AddBasics(data, true, properties);
                blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
                blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note,
                                                        L"The link target cannot be opened: " + ErrorText(error)));
                return;
            }
            const UniqueHandle target(handle);
            LARGE_INTEGER targetSize{};
            if (GetFileSizeEx(target.get(), &targetSize))
            {
                data.nFileSizeLow = targetSize.LowPart;
                data.nFileSizeHigh = static_cast<DWORD>(targetSize.HighPart);
            }
        }

        const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;

        // 1. Images: whatever an installed WIC codec decodes.
        ImageFileInfo imageInfo;
        if (ClipboardImage image = ClipboardImage::FromFile(path, background, &imageInfo); !image.Empty())
        {
            Properties properties;
            AddShellType(path, data.dwFileAttributes, properties);
            AddBasics(data, false, properties);
            AddImageProperties(imageInfo, image, properties);

            blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
            blocks.push_back(ContentBlock::MakeImage(std::move(image)));
            return;
        }

        if (size == 0)
        {
            Properties properties;
            AddShellType(path, data.dwFileAttributes, properties);
            AddBasics(data, true, properties);
            blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, L"The file is empty."));
            return;
        }

        // Read the start (and for archives the end) of the file.
        Bytes head;
        Bytes tail;
        std::uint64_t tailOffset = 0;  ///< File offset of tail; 0 while it is the head.
        DWORD readError = NO_ERROR;
        UniqueHandle file = OpenForReading(path);
        if (file == nullptr)
        {
            readError = GetLastError();
        }
        else if (ReadBytes(file.get(), 0, static_cast<std::size_t>(std::min<std::uint64_t>(size, kMaxReadBytes)),
                           head, readError) &&
                 size > head.size())
        {
            // The tail only refines archive details; failing to read it is no error.
            const std::uint64_t tailSize = std::min<std::uint64_t>(size, kTailBytes);
            DWORD tailError = NO_ERROR;
            if (ReadBytes(file.get(), size - tailSize, static_cast<std::size_t>(tailSize), tail, tailError))
            {
                tailOffset = size - tail.size();
            }
            else
            {
                tail.clear();
            }
        }
        if (tail.empty())
        {
            tail = head;
        }

        Properties details;
        const std::wstring format = DetectFormat(head, tail, details);
        const bool truncated = size > head.size();

        // RTF: the pages, like a PDF; the markup is rarely what is wanted.
        // With the page preview off, it is shown as text below.
        constexpr std::uint64_t kMaxRtfBytes = 64ull * 1024 * 1024;
        if (pdfPreviewPages > 0 && readError == NO_ERROR && file != nullptr && Matches(head, 0, "{\\rtf"sv) &&
            size <= kMaxRtfBytes)
        {
            Bytes rtf = head;
            DWORD rtfError = NO_ERROR;
            if (size > head.size() && !ReadBytes(file.get(), 0, static_cast<std::size_t>(size), rtf, rtfError))
            {
                rtf.clear();
            }
            if (!rtf.empty())
            {
                file.reset();
                Properties properties;
                AddShellType(path, data.dwFileAttributes, properties);
                Add(properties, L"Detected format", L"Rich Text Format (RTF)");
                AddBasics(data, false, properties);
                Add(properties, L"MIME type", RtfMediaType().mime);

                PdfPreview preview = RenderRtfPreview(rtf, pdfPreviewPages, stop);
                properties.insert(properties.end(), std::make_move_iterator(preview.properties.begin()),
                                  std::make_move_iterator(preview.properties.end()));
                blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
                blocks.insert(blocks.end(), std::make_move_iterator(preview.blocks.begin()),
                              std::make_move_iterator(preview.blocks.end()));
                return;
            }
        }

        // 2. Text: no known binary signature and text-like content.
        if (format.empty() && readError == NO_ERROR)
        {
            if (const Encoding encoding = DetectEncoding(head, truncated); encoding != Encoding::None)
            {
                const std::wstring text = DecodeText(head, encoding, truncated);

                Properties properties;
                AddShellType(path, data.dwFileAttributes, properties);
                AddBasics(data, false, properties);
                Add(properties, L"Encoding", EncodingName(encoding));

                // The extension is more reliable than guessing from the content.
                Language language = LanguageFromExtension(path);
                const bool fromExtension = language != Language::None;
                if (!fromExtension)
                {
                    language = DetectLanguage(text);
                }
                if (language != Language::None)
                {
                    Add(properties, L"Syntax", std::wstring(LanguageName(language)) +
                                               (fromExtension ? L" (from the extension)" : L" (detected)"));
                }
                DescribeLines(text, truncated, properties);

                // SVG: the picture right below the name, so it shows above
                // the source, which the code pane takes.
                if (CheckSvgMarkup(text) == SvgCheck::Yes)
                {
                    SvgPreview svg = RenderSvgPreview(path);
                    properties.insert(properties.end(), std::make_move_iterator(svg.properties.begin()),
                                      std::make_move_iterator(svg.properties.end()));
                    if (!svg.image.Empty())
                    {
                        blocks.push_back(ContentBlock::MakeImage(std::move(svg.image), std::move(svg.document)));
                    }
                    blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
                    if (!svg.problem.empty())
                    {
                        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, std::move(svg.problem)));
                    }
                }
                else
                {
                    blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
                }

                if (truncated)
                {
                    blocks.push_back(ContentBlock::MakeText(
                        ContentBlock::Style::Note,
                        L"Showing the first " + FormatSize(head.size()) + L" of " + FormatSize(size) + L"."));
                }
                blocks.push_back(text.empty()
                                     ? ContentBlock::MakeText(ContentBlock::Style::Note, L"Only a byte order mark.")
                                     : ContentBlock::MakeCode(ContentBlock::Style::Monospace, text, language));
                return;
            }
        }

        // 3. Anything else: as much as can be found out.
        Properties properties;
        AddShellType(path, data.dwFileAttributes, properties);
        Add(properties, L"Detected format", format.empty() ? L"Unknown binary data" : format);
        AddBasics(data, true, properties);
        AddStorageDetails(path, file.get(), data.dwFileAttributes, properties);
        properties.insert(properties.end(), details.begin(), details.end());
        if (Matches(head, 0, "MZ"sv))
        {
            AddVersionInfo(path, properties);
        }
        if (Matches(head, 0, "L\x00\x00\x00\x01\x14\x02\x00"sv))
        {
            AddShortcutDetails(path, properties);
        }
        if (readError != NO_ERROR)
        {
            Add(properties, L"Read error", ErrorText(readError));
        }

        // PDF: the first pages as pictures, right below the table.
        PdfPreview pdf;
        if (pdfPreviewPages > 0 && readError == NO_ERROR && Matches(head, 0, "%PDF-"sv))
        {
            file.reset();  // the renderer opens the file itself
            pdf = RenderPdfPreview(path, pdfPreviewPages, background, stop);
            properties.insert(properties.end(), std::make_move_iterator(pdf.properties.begin()),
                              std::make_move_iterator(pdf.properties.end()));
        }

        blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
        // The shell properties go here, right below the table and above the
        // contents (pages, archive tree, hex dump). They are read once the
        // file is closed, see below.
        const std::size_t shellAt = blocks.size();
        blocks.insert(blocks.end(), std::make_move_iterator(pdf.blocks.begin()),
                      std::make_move_iterator(pdf.blocks.end()));

        // ZIP and ZIP based packages (docx, xlsx, jar, nupkg, ...): the folder tree.
        if (file != nullptr && (Matches(head, 0, "PK\x03\x04"sv) || Matches(head, 0, "PK\x05\x06"sv)))
        {
            DescribeZipContents(file.get(), size, tail, tailOffset, stop, blocks);
        }

        file.reset();

        if (Properties shell = ShellProperties(path, stop); !shell.empty())
        {
            ContentBlock section[] = {ContentBlock::MakeText(ContentBlock::Style::Note, L"Shell properties"),
                                      ContentBlock::MakeProperties(std::move(shell))};
            blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(shellAt),
                          std::make_move_iterator(std::begin(section)), std::make_move_iterator(std::end(section)));
        }

        if (!head.empty())
        {
            blocks.push_back(ContentBlock::MakeText(
                ContentBlock::Style::Note,
                std::format(L"First {} bytes", std::min(kHexDumpBytes, head.size()))));
            blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Monospace, HexDump(head, kHexDumpBytes)));
        }
    }
}

namespace
{
    /// @brief How the entries of a file list format are written.
    enum class ListKind
    {
        Paths,     ///< DROPFILES with plain paths (Explorer).
        Projrefs,  ///< DROPFILES with "{GUID}|project|item" (Visual Studio).
        Uris,      ///< UTF-8 text, one file:// URI per line (VS Code, Electron).
    };

    /// @brief A file list format: Explorer's, then Visual Studio's and VS Code's.
    struct FileListFormat
    {
        UINT           id;
        const wchar_t* name;
        ListKind       kind;
    };

    /// @brief The formats GetClipboardFiles reads, in order of preference.
    const std::vector<FileListFormat>& FileListFormats()
    {
        static const std::vector<FileListFormat> formats = [] {
            std::vector<FileListFormat> list{ { CF_HDROP, L"CF_HDROP", ListKind::Paths } };
            const std::pair<const wchar_t*, ListKind> registered[] = {
                { L"CF_VSSTGPROJECTITEMS", ListKind::Projrefs },
                { L"CF_VSREFPROJECTITEMS", ListKind::Projrefs },
                { L"CF_VSSTGPROJECTS", ListKind::Projrefs },
                { L"CF_VSREFPROJECTS", ListKind::Projrefs },
                { L"code/file-list", ListKind::Uris },  // VS Code's Explorer
                { L"text/uri-list", ListKind::Uris },
            };
            for (const auto& [name, kind] : registered)
            {
                if (const UINT id = RegisterClipboardFormatW(name))
                {
                    list.push_back({ id, name, kind });
                }
            }
            return list;
        }();
        return formats;
    }

    /// @brief The lines of a UTF-8 text block, without CR and empty lines.
    std::vector<std::string> ReadUtf8Lines(HANDLE data)
    {
        std::vector<std::string> lines;
        const auto* text = static_cast<const char*>(GlobalLock(data));
        if (text == nullptr)
        {
            return lines;
        }
        // The block may be larger than the text, padded with zeros.
        const std::size_t size = GlobalSize(data);
        const std::string_view all(text, std::find(text, text + size, '\0') - text);
        std::size_t start = 0;
        while (start < all.size())
        {
            std::size_t end = all.find('\n', start);
            if (end == std::string_view::npos)
            {
                end = all.size();
            }
            std::string_view line = all.substr(start, end - start);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            {
                line.remove_suffix(1);
            }
            if (!line.empty())
            {
                lines.emplace_back(line);
            }
            start = end + 1;
        }
        GlobalUnlock(data);
        return lines;
    }

    /// @brief UTF-8 to UTF-16.
    std::wstring FromUtf8(std::string_view text)
    {
        std::wstring wide;
        if (text.empty())
        {
            return wide;
        }
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (length > 0)
        {
            wide.resize(static_cast<std::size_t>(length));
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
        }
        return wide;
    }

    /// @brief Resolves %XX escapes; they stand for UTF-8 bytes.
    std::string PercentDecode(std::string_view text)
    {
        auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        std::string decoded;
        decoded.reserve(text.size());
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '%' && i + 2 < text.size() &&
                hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0)
            {
                decoded += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
                i += 2;
            }
            else
            {
                decoded += text[i];
            }
        }
        return decoded;
    }

    /**
     * @brief The local path of a file URI, as VS Code writes them, e.g.
     *        "file:///d%3A/Projects/App/main.cpp" or "file://server/share/a.txt".
     *
     * @return The path, or empty for other schemes (e.g. "vscode-remote:").
     */
    std::filesystem::path PathOfFileUri(std::string_view uri)
    {
        constexpr std::string_view scheme = "file:";
        if (uri.size() < scheme.size() || _strnicmp(uri.data(), scheme.data(), scheme.size()) != 0)
        {
            return {};
        }
        uri.remove_prefix(scheme.size());

        std::string authority;
        if (uri.starts_with("//"))
        {
            uri.remove_prefix(2);
            const std::size_t slash = uri.find('/');
            authority = PercentDecode(uri.substr(0, slash));
            uri = slash == std::string_view::npos ? std::string_view() : uri.substr(slash);
        }
        // Query and fragment are no part of the path.
        uri = uri.substr(0, uri.find_first_of("?#"));

        std::string path = PercentDecode(uri);
        std::replace(path.begin(), path.end(), '/', '\\');
        if (!authority.empty() && _stricmp(authority.c_str(), "localhost") != 0)
        {
            path = "\\\\" + authority + path;  // UNC
        }
        else if (path.size() >= 3 && path[0] == '\\' && path[2] == ':')
        {
            path.erase(0, 1);  // "\d:\x" -> "d:\x"
        }
        if (path.size() >= 2 && path[1] == ':' && path[0] >= 'a' && path[0] <= 'z')
        {
            path[0] = static_cast<char>(path[0] - 'a' + 'A');  // as Explorer shows drives
        }
        return FromUtf8(path);
    }

    /// @brief The entries of a @c DROPFILES block (CF_HDROP or a VS format).
    std::vector<std::wstring> ReadDropList(HANDLE data)
    {
        std::vector<std::wstring> entries;
        auto* drop = static_cast<HDROP>(data);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i)
        {
            const UINT length = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring entry(length, L'\0');
            if (length != 0 && DragQueryFileW(drop, i, entry.data(), length + 1) != 0)
            {
                entries.push_back(std::move(entry));
            }
        }
        return entries;
    }

    /**
     * @brief The file a projref stands for, e.g. for
     *        "{8BC9CEB8-...}|App\App.vcxproj|D:\Src\App\main.cpp" the last part.
     *
     * Parts are tried from the end, so an item without a path (a filter or
     * virtual folder) falls back to its project if that path is absolute.
     *
     * @return The path, or empty if no part is an existing absolute path.
     */
    std::filesystem::path PathOfProjref(std::wstring_view projref)
    {
        while (!projref.empty())
        {
            const std::size_t bar = projref.find_last_of(L'|');
            const std::wstring part(bar == std::wstring_view::npos ? projref : projref.substr(bar + 1));
            if (!part.empty() && !PathIsRelativeW(part.c_str()) &&
                GetFileAttributesW(part.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                return part;
            }
            if (bar == std::wstring_view::npos)
            {
                break;
            }
            projref = projref.substr(0, bar);
        }
        return {};
    }
}

bool ClipboardHasFiles() noexcept
{
    try
    {
        for (const FileListFormat& format : FileListFormats())
        {
            if (IsClipboardFormatAvailable(format.id))
            {
                return true;
            }
        }
    }
    catch (...)
    {
    }
    return false;
}

ClipboardFiles GetClipboardFiles()
{
    ClipboardFiles files;

    for (const FileListFormat& format : FileListFormats())
    {
        if (!IsClipboardFormatAvailable(format.id))
        {
            continue;
        }
        HANDLE data = GetClipboardData(format.id);
        if (data == nullptr)
        {
            continue;
        }

        files.source = format.name;
        auto add = [&files](std::filesystem::path path)
        {
            // Selecting a file and its project lists the file twice in VS.
            if (std::find(files.paths.begin(), files.paths.end(), path) == files.paths.end())
            {
                files.paths.push_back(std::move(path));
            }
        };

        switch (format.kind)
        {
        case ListKind::Paths:
            for (std::wstring& entry : ReadDropList(data))
            {
                files.paths.emplace_back(std::move(entry));
            }
            break;
        case ListKind::Projrefs:
            for (std::wstring& entry : ReadDropList(data))
            {
                if (std::filesystem::path path = PathOfProjref(entry); !path.empty())
                {
                    add(std::move(path));
                }
                else
                {
                    files.unresolved.push_back(std::move(entry));
                }
            }
            break;
        case ListKind::Uris:
            for (const std::string& line : ReadUtf8Lines(data))
            {
                std::filesystem::path path = PathOfFileUri(line);
                std::error_code error;
                if (!path.empty() && std::filesystem::exists(path, error))
                {
                    add(std::move(path));
                }
                else
                {
                    files.unresolved.push_back(FromUtf8(line));  // e.g. a remote or deleted file
                }
            }
            break;
        }
        if (!files.unresolved.empty())
        {
            LOG_DETAILED_MESSAGE(Info, std::wstring(L"Clipboard items without a local file, from ") + format.name,
                                 std::to_wstring(files.unresolved.size()) + L", first: " + files.unresolved.front());
        }
        break;
    }

    // Explorer marks cut files with DROPEFFECT_MOVE.
    static const UINT dropEffectFormat = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (HANDLE effect = GetClipboardData(dropEffectFormat))
    {
        if (const auto* value = static_cast<const DWORD*>(GlobalLock(effect)))
        {
            files.cut = (*value & DROPEFFECT_MOVE) != 0;
            GlobalUnlock(effect);
        }
    }

    return files;
}

std::vector<ContentBlock> InspectFiles(const ClipboardFiles& files, COLORREF background, unsigned pdfPreviewPages,
                                       std::stop_token stop)
{
    std::vector<ContentBlock> blocks;

    const std::size_t count = files.paths.size();
    if (count > 1)
    {
        blocks.push_back(ContentBlock::MakeText(
            ContentBlock::Style::Note,
            std::format(L"{} items {}", count, files.selected ? L"selected" : files.cut ? L"cut" : L"copied")));
    }
    else if (files.cut)
    {
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, L"Cut, not copied"));
    }

    for (std::size_t i = 0; i < count && i < kMaxDetailedFiles; ++i)
    {
        if (stop.stop_requested())
        {
            return blocks;
        }
        LOG_DETAILED_MESSAGE(Debug, L"Inspecting file", files.paths[i].wstring());
        DescribeItem(files.paths[i], i < files.titles.size() ? files.titles[i] : std::wstring(), background,
                     pdfPreviewPages, stop, blocks);
    }

    if (count > kMaxDetailedFiles)
    {
        std::wstring rest;
        for (std::size_t i = kMaxDetailedFiles; i < count; ++i)
        {
            rest += (i < files.titles.size() && !files.titles[i].empty() ? files.titles[i] : files.paths[i].wstring()) + L"\n";
        }
        rest.pop_back();

        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Heading,
                                                std::format(L"{} more items", count - kMaxDetailedFiles)));
        blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Text, std::move(rest)));
    }

    return blocks;
}

namespace
{
    /// @brief Text as UTF-8, for SVG markup handed to the renderer.
    std::vector<std::uint8_t> Utf8Bytes(std::wstring_view text)
    {
        std::vector<std::uint8_t> utf8;
        if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        {
            return utf8;
        }
        const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                               nullptr, nullptr);
        if (length > 0)
        {
            utf8.resize(static_cast<std::size_t>(length));
            WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                reinterpret_cast<char*>(utf8.data()), length, nullptr, nullptr);
        }
        return utf8;
    }
}

TextData FindDataInText(std::wstring_view text)
{
    // SVG markup: the text is the document. Only its prolog is looked at.
    if (CheckSvgMarkup(text) == SvgCheck::Yes)
    {
        TextData result;
        result.type = &SvgMediaType();
        result.data = Utf8Bytes(text);
        result.textLength = text.size();
        result.excerpt = std::wstring(text);
        result.base64 = false;
        if (result.data.empty())
        {
            return {};
        }
        return result;
    }

    // A few symbols decide; most text fails at its first non-Base64 character.
    const std::vector<std::uint8_t> head = DecodeBase64Head(text, kMediaSignatureBytes);
    const MediaType* type = DetectMediaType(head);
    if (type == nullptr &&
        CheckSvgMarkup(std::string_view(reinterpret_cast<const char*>(head.data()), head.size())) == SvgCheck::NeedMore)
    {
        // Encoded markup: the XML declaration, comments and a DOCTYPE may
        // come before the root element.
        constexpr std::size_t kSvgPrologBytes = 4096;
        type = DetectMediaType(DecodeBase64Head(text, kSvgPrologBytes));
    }
    if (type == nullptr)
    {
        return {};
    }

    // Anything shorter is a word that happens to look like a signature.
    constexpr std::size_t kMinBytes = 24;
    std::optional<std::vector<std::uint8_t>> data = DecodeBase64(text);
    if (!data || data->size() < kMinBytes || DetectMediaType(*data) != type)
    {
        LOG_DETAILED_MESSAGE(Debug, L"Clipboard text starts like Base64 data but is none", type->name);
        return {};
    }

    constexpr std::size_t kExcerptLength = 600;
    TextData result;
    result.type = type;
    result.data = std::move(*data);
    result.textLength = text.size();
    result.excerpt = std::wstring(text.substr(0, kExcerptLength));
    return result;
}

TextData RtfFromClipboard(std::vector<std::uint8_t> rtf, std::wstring_view text)
{
    // The clipboard block may be padded with zeros after the document.
    while (!rtf.empty() && rtf.back() == 0)
    {
        rtf.pop_back();
    }
    if (DetectMediaType(rtf) != &RtfMediaType())
    {
        return {};
    }

    constexpr std::size_t kExcerptLength = 600;
    TextData result;
    result.type = &RtfMediaType();
    result.data = std::move(rtf);
    result.textLength = text.size();
    result.excerpt = std::wstring(text.substr(0, kExcerptLength));
    result.base64 = false;
    return result;
}

std::vector<ContentBlock> InspectTextData(const TextData& data, COLORREF background, unsigned pdfPreviewPages,
                                          std::stop_token stop)
{
    std::vector<ContentBlock> blocks;
    if (data.Empty())
    {
        return blocks;
    }
    const bool clipboardRtf = !data.base64 && data.type->kind == MediaKind::Rtf;
    blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Heading,
                                            data.base64    ? std::wstring(L"Base64 encoded ") + data.type->name
                                            : clipboardRtf ? std::wstring(L"Rich text (RTF)")
                                                           : std::wstring(data.type->name)));

    Properties properties;
    if (clipboardRtf)
    {
        Add(properties, L"Source", L"Clipboard format \"Rich Text Format\"");
        Add(properties, L"RTF size", FormatSize(data.data.size()));
    }
    else
    {
        Add(properties, L"Source", L"Clipboard text, " + GroupDigits(data.textLength) + L" characters");
        Add(properties, data.base64 ? L"Decoded size" : L"Size as UTF-8", FormatSize(data.data.size()));
    }
    Add(properties, L"MIME type", data.type->mime);

    std::vector<ContentBlock> shown;
    if (data.type->kind == MediaKind::Svg)
    {
        SvgPreview svg = RenderSvgPreview(data.data);
        properties.insert(properties.end(), std::make_move_iterator(svg.properties.begin()),
                          std::make_move_iterator(svg.properties.end()));
        if (!svg.image.Empty())
        {
            shown.push_back(ContentBlock::MakeImage(std::move(svg.image), std::move(svg.document)));
        }
        if (!svg.problem.empty())
        {
            shown.push_back(ContentBlock::MakeText(ContentBlock::Style::Note, std::move(svg.problem)));
        }

        // The text is the document: the picture above the table, as for SVG
        // files, and the whole text as code below, for the code pane.
        if (!data.base64)
        {
            std::vector<ContentBlock> markup;
            markup.push_back(std::move(blocks.front()));
            markup.insert(markup.end(), std::make_move_iterator(shown.begin()), std::make_move_iterator(shown.end()));
            markup.push_back(ContentBlock::MakeProperties(std::move(properties)));
            markup.push_back(ContentBlock::MakeCode(ContentBlock::Style::Text, data.excerpt, Language::Xml));
            return markup;
        }
    }
    else if (data.type->kind == MediaKind::Rtf)
    {
        PdfPreview preview = RenderRtfPreview(data.data, pdfPreviewPages, stop);
        properties.insert(properties.end(), std::make_move_iterator(preview.properties.begin()),
                          std::make_move_iterator(preview.properties.end()));
        shown = std::move(preview.blocks);
    }
    else if (data.type->kind == MediaKind::Pdf)
    {
        Add(properties, L"PDF version", AsciiAt(data.data, 5, 3));
        PdfPreview preview = RenderPdfPreview(data.data, pdfPreviewPages, background, stop);
        properties.insert(properties.end(), std::make_move_iterator(preview.properties.begin()),
                          std::make_move_iterator(preview.properties.end()));
        shown = std::move(preview.blocks);
    }
    else
    {
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(data.data.data(), static_cast<UINT>(data.data.size())));
        ImageFileInfo info;
        ClipboardImage image = ClipboardImage::FromStream(stream.Get(), background, &info);
        if (image.Empty())
        {
            shown.push_back(ContentBlock::MakeText(ContentBlock::Style::Note,
                                                   L"No installed codec decodes this image."));
        }
        else
        {
            AddImageProperties(info, image, properties);
            shown.push_back(ContentBlock::MakeImage(std::move(image)));
        }
    }
    blocks.push_back(ContentBlock::MakeProperties(std::move(properties)));
    blocks.insert(blocks.end(), std::make_move_iterator(shown.begin()), std::make_move_iterator(shown.end()));

    if (data.excerpt.empty())
    {
        return blocks;
    }
    const bool cut = data.excerpt.size() < data.textLength;
    blocks.push_back(ContentBlock::MakeText(
        ContentBlock::Style::Note,
        cut ? L"Clipboard text, the first " + GroupDigits(data.excerpt.size()) + L" of " +
                  GroupDigits(data.textLength) + L" characters (Ctrl+Shift+F shows all)"
            : std::wstring(L"Clipboard text (Ctrl+Shift+F shows it as text)")));
    blocks.push_back(ContentBlock::MakeText(ContentBlock::Style::Monospace,
                                            cut ? data.excerpt + L"…" : data.excerpt));
    return blocks;
}
