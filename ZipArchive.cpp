/**
 * @file ZipArchive.cpp
 * @brief Implementation of the ZIP reader and of inflate (RFC 1951).
 */

#include "pch.h"  // first: MSVC skips everything before the precompiled header
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
#include "ZipArchive.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace
{
    /// Bytes from the end of a file searched for the end record (its comment may be 64 KB).
    constexpr std::size_t kTailBytes = 64 * 1024 + 22;

    /// Bytes of a central directory read at most (about 200'000 entries).
    constexpr std::uint64_t kMaxDirectoryBytes = 32ull * 1024 * 1024;

    using Bytes = std::vector<std::uint8_t>;

    template <typename T>
    bool ReadValue(const Bytes& data, std::size_t offset, T& value) noexcept
    {
        if (offset > data.size() || data.size() - offset < sizeof(T))
        {
            return false;
        }
        // Little endian, whatever the host is.
        std::uint64_t result = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
        {
            result |= static_cast<std::uint64_t>(data[offset + i]) << (8 * i);
        }
        value = static_cast<T>(result);
        return true;
    }

    bool Matches(const Bytes& data, std::size_t offset, std::string_view magic) noexcept
    {
        return offset <= data.size() && data.size() - offset >= magic.size() &&
               std::memcmp(data.data() + offset, magic.data(), magic.size()) == 0;
    }

    bool ReadAt(std::ifstream& file, std::uint64_t offset, std::size_t size, Bytes& data)
    {
        data.resize(size);
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset));
        if (!file)
        {
            return false;
        }
        file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
        return static_cast<std::size_t>(file.gcount()) == size;
    }

    /// @brief Names are UTF-8 if flagged (bit 11), otherwise code page 437 as PKZIP wrote them.
    std::wstring DecodeName(const std::uint8_t* bytes, std::size_t length, bool utf8)
    {
        std::wstring name;
        if (length == 0)
        {
            return name;
        }
#ifdef _WIN32
        const UINT codePage = utf8 ? CP_UTF8 : 437;
        const auto* text = reinterpret_cast<const char*>(bytes);
        const int count = MultiByteToWideChar(codePage, 0, text, static_cast<int>(length), nullptr, 0);
        name.resize(static_cast<std::size_t>(std::max(count, 0)));
        MultiByteToWideChar(codePage, 0, text, static_cast<int>(length), name.data(), count);
#else
        (void)utf8;
        name.assign(bytes, bytes + length);  // good enough for the tests on other systems
#endif
        std::replace(name.begin(), name.end(), L'\\', L'/');
        return name;
    }

    [[nodiscard]] bool LessIgnoringCase(const std::wstring& a, const std::wstring& b)
    {
#ifdef _WIN32
        const int result = CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(),
                                                static_cast<int>(b.size()), TRUE);
        if (result != CSTR_EQUAL)
        {
            return result == CSTR_LESS_THAN;
        }
#else
        const auto lower = [](wchar_t c) { return std::towlower(static_cast<wint_t>(c)); };
        const auto mismatch = std::mismatch(a.begin(), a.end(), b.begin(), b.end(),
                                            [&](wchar_t x, wchar_t y) { return lower(x) == lower(y); });
        if (mismatch.first != a.end() || mismatch.second != b.end())
        {
            if (mismatch.first == a.end())
            {
                return true;
            }
            if (mismatch.second == b.end())
            {
                return false;
            }
            if (lower(*mismatch.first) != lower(*mismatch.second))
            {
                return lower(*mismatch.first) < lower(*mismatch.second);
            }
        }
#endif
        return a < b;
    }

    // ------------------------------------------------------------------ inflate

    constexpr int kMaxBits = 15;

    /// Reads the bit stream, least significant bit first.
    struct BitReader
    {
        const std::uint8_t* data = nullptr;
        std::size_t size = 0;
        std::size_t position = 0;
        std::uint32_t buffer = 0;
        int count = 0;
        bool failed = false;

        int Bits(int needed) noexcept
        {
            std::uint32_t value = buffer;
            while (count < needed)
            {
                if (position >= size)
                {
                    failed = true;
                    return 0;
                }
                value |= static_cast<std::uint32_t>(data[position++]) << count;
                count += 8;
            }
            buffer = needed < 32 ? value >> needed : 0;
            count -= needed;
            return static_cast<int>(value & ((1u << needed) - 1u));
        }
    };

    /// Canonical Huffman code: the number of codes of each length and the symbols in code order.
    struct Huffman
    {
        std::array<short, kMaxBits + 1> count{};
        std::vector<short> symbol;
    };

    /// @return 0 for a complete code, > 0 for an incomplete one, < 0 for an over-subscribed one.
    int Construct(Huffman& code, const short* length, int symbols)
    {
        code.count.fill(0);
        for (int symbol = 0; symbol < symbols; ++symbol)
        {
            ++code.count[static_cast<std::size_t>(length[symbol])];
        }
        if (code.count[0] == symbols)
        {
            code.symbol.clear();
            return 0;  // no codes: complete, but decoding fails
        }
        int left = 1;
        for (int bits = 1; bits <= kMaxBits; ++bits)
        {
            left <<= 1;
            left -= code.count[static_cast<std::size_t>(bits)];
            if (left < 0)
            {
                return left;
            }
        }
        std::array<short, kMaxBits + 1> offsets{};
        for (int bits = 1; bits < kMaxBits; ++bits)
        {
            offsets[static_cast<std::size_t>(bits) + 1] =
                static_cast<short>(offsets[static_cast<std::size_t>(bits)] + code.count[static_cast<std::size_t>(bits)]);
        }
        code.symbol.assign(static_cast<std::size_t>(symbols), 0);
        for (int symbol = 0; symbol < symbols; ++symbol)
        {
            if (length[symbol] != 0)
            {
                code.symbol[static_cast<std::size_t>(offsets[static_cast<std::size_t>(length[symbol])]++)] =
                    static_cast<short>(symbol);
            }
        }
        return left;
    }

    int Decode(BitReader& in, const Huffman& code)
    {
        int bits = 0;   // the code read so far
        int first = 0;  // first code of the current length
        int index = 0;  // index of the first code of that length in symbol
        for (int length = 1; length <= kMaxBits; ++length)
        {
            bits |= in.Bits(1);
            if (in.failed)
            {
                return -1;
            }
            const int count = code.count[static_cast<std::size_t>(length)];
            if (bits - count < first)
            {
                return code.symbol[static_cast<std::size_t>(index + (bits - first))];
            }
            index += count;
            first += count;
            first <<= 1;
            bits <<= 1;
        }
        return -1;
    }

    bool Codes(BitReader& in, Bytes& out, const Huffman& lengths, const Huffman& distances, std::uint64_t limit)
    {
        static constexpr short kLengthBase[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        static constexpr short kLengthExtra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                    2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        static constexpr short kDistanceBase[30] = { 1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                                     33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                                     1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
        static constexpr short kDistanceExtra[30] = { 0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
        for (;;)
        {
            int symbol = Decode(in, lengths);
            if (symbol < 0)
            {
                return false;
            }
            if (symbol < 256)
            {
                if (out.size() >= limit)
                {
                    return false;
                }
                out.push_back(static_cast<std::uint8_t>(symbol));
                continue;
            }
            if (symbol == 256)
            {
                return true;
            }
            symbol -= 257;
            if (symbol >= 29)
            {
                return false;
            }
            const std::size_t length =
                static_cast<std::size_t>(kLengthBase[symbol]) + static_cast<std::size_t>(in.Bits(kLengthExtra[symbol]));
            symbol = Decode(in, distances);
            if (symbol < 0 || symbol >= 30)
            {
                return false;
            }
            const std::size_t distance = static_cast<std::size_t>(kDistanceBase[symbol]) +
                                         static_cast<std::size_t>(in.Bits(kDistanceExtra[symbol]));
            if (in.failed || distance > out.size() || out.size() + length > limit)
            {
                return false;
            }
            const std::size_t from = out.size() - distance;
            for (std::size_t i = 0; i < length; ++i)
            {
                out.push_back(out[from + i]);  // may overlap: byte by byte
            }
        }
    }

    bool Stored(BitReader& in, Bytes& out, std::uint64_t limit)
    {
        in.buffer = 0;  // the rest of the current byte
        in.count = 0;
        if (in.size - in.position < 4)
        {
            return false;
        }
        const std::size_t length = in.data[in.position] | (static_cast<std::size_t>(in.data[in.position + 1]) << 8);
        const std::size_t complement =
            in.data[in.position + 2] | (static_cast<std::size_t>(in.data[in.position + 3]) << 8);
        in.position += 4;
        if (length != (~complement & 0xFFFF) || in.size - in.position < length || out.size() + length > limit)
        {
            return false;
        }
        out.insert(out.end(), in.data + in.position, in.data + in.position + length);
        in.position += length;
        return true;
    }

    bool Fixed(BitReader& in, Bytes& out, std::uint64_t limit)
    {
        static const auto codes = []
        {
            std::array<short, 288 + 30> length{};
            int symbol = 0;
            for (; symbol < 144; ++symbol) length[static_cast<std::size_t>(symbol)] = 8;
            for (; symbol < 256; ++symbol) length[static_cast<std::size_t>(symbol)] = 9;
            for (; symbol < 280; ++symbol) length[static_cast<std::size_t>(symbol)] = 7;
            for (; symbol < 288; ++symbol) length[static_cast<std::size_t>(symbol)] = 8;
            for (std::size_t i = 288; i < length.size(); ++i) length[i] = 5;
            std::pair<Huffman, Huffman> result;
            Construct(result.first, length.data(), 288);
            Construct(result.second, length.data() + 288, 30);
            return result;
        }();
        return Codes(in, out, codes.first, codes.second, limit);
    }

    bool Dynamic(BitReader& in, Bytes& out, std::uint64_t limit)
    {
        static constexpr short kOrder[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        const int lengthCount = in.Bits(5) + 257;
        const int distanceCount = in.Bits(5) + 1;
        const int codeCount = in.Bits(4) + 4;
        if (in.failed || lengthCount > 286 || distanceCount > 30)
        {
            return false;
        }

        std::array<short, 320> length{};
        int index = 0;
        for (; index < codeCount; ++index)
        {
            length[static_cast<std::size_t>(kOrder[index])] = static_cast<short>(in.Bits(3));
        }
        for (; index < 19; ++index)
        {
            length[static_cast<std::size_t>(kOrder[index])] = 0;
        }
        Huffman lengthCode;
        if (in.failed || Construct(lengthCode, length.data(), 19) != 0)
        {
            return false;  // the code length code must be complete
        }

        index = 0;
        while (index < lengthCount + distanceCount)
        {
            int symbol = Decode(in, lengthCode);
            if (symbol < 0)
            {
                return false;
            }
            if (symbol < 16)
            {
                length[static_cast<std::size_t>(index++)] = static_cast<short>(symbol);
                continue;
            }
            short repeated = 0;
            int times = 0;
            if (symbol == 16)
            {
                if (index == 0)
                {
                    return false;
                }
                repeated = length[static_cast<std::size_t>(index) - 1];
                times = 3 + in.Bits(2);
            }
            else if (symbol == 17)
            {
                times = 3 + in.Bits(3);
            }
            else
            {
                times = 11 + in.Bits(7);
            }
            if (in.failed || index + times > lengthCount + distanceCount)
            {
                return false;
            }
            while (times-- > 0)
            {
                length[static_cast<std::size_t>(index++)] = repeated;
            }
        }
        if (length[256] == 0)
        {
            return false;  // no end of block code
        }

        Huffman lengths;
        Huffman distances;
        int error = Construct(lengths, length.data(), lengthCount);
        if (error < 0 || (error > 0 && lengthCount - lengths.count[0] != 1))
        {
            return false;  // incomplete only with a single code
        }
        error = Construct(distances, length.data() + lengthCount, distanceCount);
        if (error < 0 || (error > 0 && distanceCount - distances.count[0] != 1))
        {
            return false;
        }
        return Codes(in, out, lengths, distances, limit);
    }

    // ------------------------------------------------------------------ temporary files

    std::uint32_t ProcessId() noexcept
    {
#ifdef _WIN32
        return GetCurrentProcessId();
#else
        return static_cast<std::uint32_t>(getpid());
#endif
    }

    bool ProcessRunning(std::uint32_t id) noexcept
    {
#ifdef _WIN32
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
        if (process == nullptr)
        {
            return GetLastError() == ERROR_ACCESS_DENIED;  // someone else's: not ours to delete
        }
        DWORD code = 0;
        const bool running = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
        CloseHandle(process);
        return running;
#else
        return id == ProcessId();
#endif
    }

    /// @brief FNV-1a of the archive's path, size and time: one folder per version of an archive.
    std::wstring ArchiveKey(const fs::path& archive)
    {
        std::error_code error;
        const fs::path absolute = fs::absolute(archive, error);
        std::uint64_t hash = 14695981039346656037ull;
        auto add = [&hash](std::uint64_t value)
        {
            for (int i = 0; i < 8; ++i)
            {
                hash ^= (value >> (8 * i)) & 0xFF;
                hash *= 1099511628211ull;
            }
        };
        for (const wchar_t c : (error ? archive : absolute).wstring())
        {
            add(static_cast<std::uint64_t>(std::towlower(static_cast<wint_t>(c))));
        }
        add(fs::file_size(archive, error));
        add(static_cast<std::uint64_t>(fs::last_write_time(archive, error).time_since_epoch().count()));
        wchar_t text[17]{};
        static constexpr wchar_t kDigits[] = L"0123456789abcdef";
        for (int i = 0; i < 16; ++i)
        {
            text[15 - i] = kDigits[(hash >> (4 * i)) & 0xF];
        }
        return std::wstring(archive.stem().wstring().substr(0, 40)) + L"-" + std::wstring(text, 16);
    }

    /// @brief @p entry as a relative path, each part made a valid file name; empty if it would leave the folder.
    fs::path SafeRelativePath(const std::wstring& entry)
    {
        fs::path result;
        std::size_t start = 0;
        while (start <= entry.size())
        {
            const std::size_t end = std::min(entry.find(L'/', start), entry.size());
            std::wstring part = entry.substr(start, end - start);
            start = end + 1;
            if (part.empty() || part == L".")
            {
                continue;
            }
            if (part == L"..")
            {
                return {};
            }
            for (wchar_t& c : part)
            {
                if (c < 32 || std::wcschr(L"<>:\"\\|?*", c) != nullptr)
                {
                    c = L'_';
                }
            }
            while (!part.empty() && (part.back() == L' ' || part.back() == L'.'))
            {
                part.back() = L'_';
            }
            result /= part;
        }
        return result;
    }

    bool WriteFile(const fs::path& path, const Bytes& data)
    {
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return static_cast<bool>(file);
    }
}

namespace Zip
{
    bool HasArchiveExtension(const fs::path& path)
    {
        static constexpr const wchar_t* kExtensions[] = {
            L".zip", L".jar", L".war", L".ear", L".apk", L".aar", L".nupkg", L".snupkg", L".vsix", L".whl",
            L".docx", L".docm", L".xlsx", L".xlsm", L".pptx", L".pptm", L".odt", L".ods", L".odp", L".epub",
            L".appx", L".msix", L".xpi", L".kmz", L".ipa",
        };
        std::wstring extension = path.extension().wstring();
        for (wchar_t& c : extension)
        {
            c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
        }
        return std::any_of(std::begin(kExtensions), std::end(kExtensions),
                           [&](const wchar_t* known) { return extension == known; });
    }

    Directory ReadDirectory(const fs::path& archive, std::stop_token stop)
    {
        Directory result;
        std::ifstream file(archive, std::ios::binary);
        std::error_code sizeError;
        const std::uint64_t fileSize = fs::file_size(archive, sizeError);
        if (!file || sizeError)
        {
            result.problem = L"The archive could not be opened.";
            return result;
        }

        Bytes tail;
        const std::uint64_t tailOffset = fileSize > kTailBytes ? fileSize - kTailBytes : 0;
        if (!ReadAt(file, tailOffset, static_cast<std::size_t>(fileSize - tailOffset), tail))
        {
            result.problem = L"The archive could not be read.";
            return result;
        }

        std::size_t end = static_cast<std::size_t>(-1);
        for (std::size_t i = tail.size() >= 22 ? tail.size() - 21 : 0; i-- > 0;)
        {
            if (Matches(tail, i, "PK\x05\x06"))
            {
                end = i;
                break;
            }
        }
        if (end == static_cast<std::size_t>(-1))
        {
            result.problem = L"No end of central directory record found; this is no ZIP archive, or it is damaged.";
            return result;
        }

        std::uint16_t count16 = 0;
        std::uint32_t size32 = 0;
        std::uint32_t offset32 = 0;
        ReadValue(tail, end + 10, count16);
        ReadValue(tail, end + 12, size32);
        ReadValue(tail, end + 16, offset32);
        std::uint64_t directorySize = size32;
        std::uint64_t storedOffset = offset32;
        std::uint64_t directoryEnd = tailOffset + end;

        if (count16 == 0xFFFF || size32 == 0xFFFFFFFF || offset32 == 0xFFFFFFFF)
        {
            std::uint64_t zip64End = 0;
            Bytes record;
            if (end < 20 || !Matches(tail, end - 20, "PK\x06\x07") || !ReadValue(tail, end - 20 + 8, zip64End) ||
                !ReadAt(file, zip64End, 56, record) || !Matches(record, 0, "PK\x06\x06"))
            {
                result.problem = L"The ZIP64 end record could not be read.";
                return result;
            }
            ReadValue(record, 40, directorySize);
            ReadValue(record, 48, storedOffset);
            directoryEnd = zip64End;
        }
        if (directorySize > directoryEnd)
        {
            result.problem = L"The central directory lies outside the file.";
            return result;
        }
        // Data in front of the archive shifts all offsets.
        const std::uint64_t directoryOffset = directoryEnd - directorySize;
        result.offset = directoryOffset - std::min(storedOffset, directoryOffset);

        Bytes directory;
        if (!ReadAt(file, directoryOffset, static_cast<std::size_t>(std::min(directorySize, kMaxDirectoryBytes)),
                    directory))
        {
            result.problem = L"The central directory could not be read.";
            return result;
        }

        std::size_t position = 0;
        while (position + 46 <= directory.size() && Matches(directory, position, "PK\x01\x02"))
        {
            if ((result.entries.size() & 0x3FF) == 0 && stop.stop_requested())
            {
                result.problem = L"Reading was cancelled.";
                break;
            }
            std::uint16_t flags = 0, method = 0, time = 0, date = 0, nameLength = 0, extraLength = 0, commentLength = 0;
            std::uint32_t crc = 0, packed32 = 0, sizeEntry32 = 0, local32 = 0;
            ReadValue(directory, position + 8, flags);
            ReadValue(directory, position + 10, method);
            ReadValue(directory, position + 12, time);
            ReadValue(directory, position + 14, date);
            ReadValue(directory, position + 16, crc);
            ReadValue(directory, position + 20, packed32);
            ReadValue(directory, position + 24, sizeEntry32);
            ReadValue(directory, position + 28, nameLength);
            ReadValue(directory, position + 30, extraLength);
            ReadValue(directory, position + 32, commentLength);
            ReadValue(directory, position + 42, local32);

            const std::size_t nameStart = position + 46;
            const std::size_t extraStart = nameStart + nameLength;
            const std::size_t next = extraStart + extraLength + commentLength;
            if (next > directory.size())
            {
                result.problem = L"The central directory is cut off.";
                break;
            }

            Entry entry;
            entry.name = DecodeName(directory.data() + nameStart, nameLength, (flags & 0x0800) != 0);
            entry.size = sizeEntry32;
            entry.packed = packed32;
            entry.localHeader = local32;
            entry.crc = crc;
            entry.method = method;
            entry.dosTime = time;
            entry.dosDate = date;
            entry.encrypted = (flags & 0x0001) != 0;

            // ZIP64 extended information: the 64-bit values of the fields that overflowed, in this order.
            for (std::size_t extra = extraStart; extra + 4 <= extraStart + extraLength;)
            {
                std::uint16_t id = 0, length = 0;
                ReadValue(directory, extra, id);
                ReadValue(directory, extra + 2, length);
                if (id == 0x0001)
                {
                    std::size_t field = extra + 4;
                    if (sizeEntry32 == 0xFFFFFFFF && ReadValue(directory, field, entry.size))
                    {
                        field += 8;
                    }
                    if (packed32 == 0xFFFFFFFF && ReadValue(directory, field, entry.packed))
                    {
                        field += 8;
                    }
                    if (local32 == 0xFFFFFFFF)
                    {
                        ReadValue(directory, field, entry.localHeader);
                    }
                    break;
                }
                extra += 4 + static_cast<std::size_t>(length);
            }

            if (!entry.name.empty())
            {
                result.entries.push_back(std::move(entry));
            }
            position = next;
        }
        return result;
    }

    bool Read(const fs::path& archive, const Directory& directory, const Entry& entry, std::uint64_t maxSize,
              std::vector<std::uint8_t>& data, std::wstring& problem)
    {
        data.clear();
        if (entry.Directory())
        {
            problem = L"A folder has no content.";
            return false;
        }
        if (entry.encrypted)
        {
            problem = L"The entry is encrypted.";
            return false;
        }
        if (entry.method != 0 && entry.method != 8)
        {
            problem = L"The entry is compressed with method " + std::to_wstring(entry.method) +
                      L", which ClipWatch cannot unpack (only stored and deflated).";
            return false;
        }
        if (entry.size > maxSize || entry.packed > maxSize + maxSize / 8 + 1024)
        {
            problem = L"The entry is too large to unpack here.";
            return false;
        }

        std::ifstream file(archive, std::ios::binary);
        Bytes header;
        const std::uint64_t local = entry.localHeader + directory.offset;
        if (!file || !ReadAt(file, local, 30, header) || !Matches(header, 0, "PK\x03\x04"))
        {
            problem = L"The local header of the entry could not be read.";
            return false;
        }
        std::uint16_t nameLength = 0, extraLength = 0;
        ReadValue(header, 26, nameLength);
        ReadValue(header, 28, extraLength);
        Bytes packed;
        if (!ReadAt(file, local + 30 + nameLength + extraLength, static_cast<std::size_t>(entry.packed), packed))
        {
            problem = L"The entry is cut off.";
            return false;
        }

        if (entry.method == 0)
        {
            if (packed.size() != entry.size)
            {
                problem = L"The stored entry has the wrong size.";
                return false;
            }
            data = std::move(packed);
        }
        else if (!Inflate(std::string_view(reinterpret_cast<const char*>(packed.data()), packed.size()), entry.size,
                          data) ||
                 data.size() != entry.size)
        {
            problem = L"The entry could not be unpacked; the archive may be damaged.";
            data.clear();
            return false;
        }
        if (Crc32(data.data(), data.size()) != entry.crc)
        {
            problem = L"The checksum of the unpacked entry is wrong; the archive may be damaged.";
            data.clear();
            return false;
        }
        return true;
    }

    bool Inflate(std::string_view input, std::uint64_t expected, std::vector<std::uint8_t>& output)
    {
        output.clear();
        output.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(expected, 256ull * 1024 * 1024)));
        BitReader in;
        in.data = reinterpret_cast<const std::uint8_t*>(input.data());
        in.size = input.size();
        int last = 0;
        do
        {
            last = in.Bits(1);
            const int type = in.Bits(2);
            if (in.failed)
            {
                return false;
            }
            bool ok = false;
            switch (type)
            {
            case 0: ok = Stored(in, output, expected); break;
            case 1: ok = Fixed(in, output, expected); break;
            case 2: ok = Dynamic(in, output, expected); break;
            default: ok = false; break;
            }
            if (!ok)
            {
                return false;
            }
        } while (last == 0);
        return true;
    }

    std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) noexcept
    {
        static const auto table = []
        {
            std::array<std::uint32_t, 256> result{};
            for (std::uint32_t n = 0; n < 256; ++n)
            {
                std::uint32_t c = n;
                for (int k = 0; k < 8; ++k)
                {
                    c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                }
                result[n] = c;
            }
            return result;
        }();
        std::uint32_t crc = 0xFFFFFFFFu;
        for (std::size_t i = 0; i < size; ++i)
        {
            crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        }
        return crc ^ 0xFFFFFFFFu;
    }

    int Tree::Find(std::wstring_view path) const
    {
        std::wstring_view trimmed = path;
        while (!trimmed.empty() && trimmed.back() == L'/')
        {
            trimmed.remove_suffix(1);
        }
        if (trimmed.empty())
        {
            return nodes.empty() ? -1 : 0;
        }
        int current = 0;
        std::size_t start = 0;
        while (start <= trimmed.size() && current >= 0)
        {
            const std::size_t end = std::min(trimmed.find(L'/', start), trimmed.size());
            const std::wstring_view part = trimmed.substr(start, end - start);
            start = end + 1;
            if (part.empty())
            {
                continue;
            }
            int found = -1;
            for (const int child : nodes[static_cast<std::size_t>(current)].children)
            {
                if (nodes[static_cast<std::size_t>(child)].name == part)
                {
                    found = child;
                    break;
                }
            }
            current = found;
        }
        return current;
    }

    Tree BuildTree(const Directory& directory)
    {
        Tree tree;
        tree.nodes.emplace_back();
        tree.nodes[0].folder = true;
        std::unordered_map<std::wstring, int> folders{ { L"", 0 } };

        // The folder for "a/b/", made with its parents as needed.
        auto folder = [&](const std::wstring& path) -> int
        {
            std::size_t start = 0;
            int parent = 0;
            std::wstring prefix;
            while (start < path.size())
            {
                const std::size_t end = path.find(L'/', start);
                if (end == std::wstring::npos)
                {
                    break;
                }
                const std::wstring part = path.substr(start, end - start);
                start = end + 1;
                if (part.empty())
                {
                    continue;
                }
                prefix += part + L"/";
                const auto found = folders.find(prefix);
                if (found != folders.end())
                {
                    parent = found->second;
                    continue;
                }
                Tree::Node node;
                node.name = part;
                node.path = prefix;
                node.folder = true;
                const int index = static_cast<int>(tree.nodes.size());
                tree.nodes.push_back(std::move(node));
                tree.nodes[static_cast<std::size_t>(parent)].children.push_back(index);
                folders.emplace(prefix, index);
                parent = index;
            }
            return parent;
        };

        for (std::size_t i = 0; i < directory.entries.size(); ++i)
        {
            const Entry& entry = directory.entries[i];
            if (entry.Directory())
            {
                const int index = folder(entry.name);
                tree.nodes[static_cast<std::size_t>(index)].entry = static_cast<int>(i);
                continue;
            }
            const std::size_t slash = entry.name.rfind(L'/');
            const int parent = folder(slash == std::wstring::npos ? std::wstring() : entry.name.substr(0, slash + 1));
            Tree::Node node;
            node.name = slash == std::wstring::npos ? entry.name : entry.name.substr(slash + 1);
            node.path = entry.name;
            node.entry = static_cast<int>(i);
            const int index = static_cast<int>(tree.nodes.size());
            tree.nodes.push_back(std::move(node));
            tree.nodes[static_cast<std::size_t>(parent)].children.push_back(index);
        }

        for (Tree::Node& node : tree.nodes)
        {
            std::stable_sort(node.children.begin(), node.children.end(),
                             [&tree](int a, int b)
                             {
                                 const Tree::Node& x = tree.nodes[static_cast<std::size_t>(a)];
                                 const Tree::Node& y = tree.nodes[static_cast<std::size_t>(b)];
                                 if (x.folder != y.folder)
                                 {
                                     return x.folder;
                                 }
                                 return LessIgnoringCase(x.name, y.name);
                             });
        }
        return tree;
    }

    fs::path TempRoot()
    {
        std::error_code error;
        const fs::path temp = fs::temp_directory_path(error);
        if (error)
        {
            return {};
        }
        return temp / L"ClipWatch" / std::to_wstring(ProcessId());
    }

    fs::path ExtractToTemp(const fs::path& archive, const std::wstring& entry, std::uint64_t maxSize,
                           std::stop_token stop, std::wstring& problem)
    {
        const fs::path root = TempRoot();
        const fs::path relative = SafeRelativePath(entry);
        if (root.empty() || relative.empty())
        {
            problem = root.empty() ? L"No temporary folder." : L"The entry's name is not usable as a file name.";
            return {};
        }
        const fs::path base = root / ArchiveKey(archive);
        const fs::path target = base / relative;

        const Directory directory = ReadDirectory(archive, stop);
        if (directory.entries.empty())
        {
            problem = directory.problem.empty() ? L"The archive is empty." : directory.problem;
            return {};
        }

        const bool folder = !entry.empty() && entry.back() == L'/';
        std::uint64_t total = 0;
        bool found = false;
        for (const Entry& item : directory.entries)
        {
            if (stop.stop_requested())
            {
                problem = L"Cancelled.";
                return {};
            }
            const bool inside = folder ? item.name.size() > entry.size() && item.name.compare(0, entry.size(), entry) == 0
                                       : item.name == entry;
            if (!inside && !(folder && item.name == entry))
            {
                continue;
            }
            found = true;
            const fs::path itemPath = base / SafeRelativePath(item.name);
            std::error_code error;
            if (item.Directory())
            {
                fs::create_directories(itemPath, error);
                continue;
            }
            total += item.size;
            if (total > maxSize)
            {
                problem = L"Too large to unpack here (more than " + std::to_wstring(maxSize / (1024 * 1024)) + L" MB).";
                return {};
            }
            // Unpacked before: the folder name changes with the archive.
            if (fs::is_regular_file(itemPath, error) && fs::file_size(itemPath, error) == item.size)
            {
                continue;
            }
            Bytes data;
            if (!item.Readable())
            {
                if (!folder)
                {
                    Read(archive, directory, item, maxSize, data, problem);
                    return {};
                }
                continue;  // the rest of the folder is still worth showing
            }
            std::wstring itemProblem;
            if (!Read(archive, directory, item, maxSize, data, itemProblem))
            {
                if (!folder)
                {
                    problem = itemProblem;
                    return {};
                }
                continue;
            }
            if (!WriteFile(itemPath, data))
            {
                problem = L"The entry could not be written to the temporary folder.";
                return {};
            }
        }
        if (!found)
        {
            if (folder)
            {
                // A folder without entries of its own, e.g. in an archive that lists only files.
                std::error_code error;
                fs::create_directories(target, error);
                return target;
            }
            problem = L"The entry is not in the archive (any more).";
            return {};
        }
        return target;
    }

    void RemoveTempFiles(bool currentOnly)
    {
        std::error_code error;
        const fs::path root = TempRoot();
        if (root.empty())
        {
            return;
        }
        fs::remove_all(root, error);
        if (currentOnly)
        {
            return;
        }
        for (fs::directory_iterator it(root.parent_path(), error), end; !error && it != end; it.increment(error))
        {
            const std::wstring name = it->path().filename().wstring();
            if (name.empty() || !std::all_of(name.begin(), name.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }) ||
                name.size() > 10)
            {
                continue;
            }
            const auto id = static_cast<std::uint32_t>(std::stoull(name));
            if (!ProcessRunning(id))
            {
                std::error_code ignored;
                fs::remove_all(it->path(), ignored);
            }
        }
    }
}
