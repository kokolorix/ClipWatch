/**
 * @file Base64.cpp
 * @brief Implementation of the tolerant Base64 decoding.
 */

#include "pch.h"
#include "Base64.h"
#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <limits>

namespace
{
    constexpr bool IsSpace(wchar_t c) noexcept
    {
        return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
    }

    std::wstring_view Trim(std::wstring_view text) noexcept
    {
        while (!text.empty() && IsSpace(text.front()))
        {
            text.remove_prefix(1);
        }
        while (!text.empty() && IsSpace(text.back()))
        {
            text.remove_suffix(1);
        }
        return text;
    }

    /// @brief Value of a character of the standard or URL-safe alphabet, -1 for others.
    constexpr int SymbolValue(wchar_t c) noexcept
    {
        if (c >= L'A' && c <= L'Z') return c - L'A';
        if (c >= L'a' && c <= L'z') return c - L'a' + 26;
        if (c >= L'0' && c <= L'9') return c - L'0' + 52;
        if (c == L'+' || c == L'-') return 62;
        if (c == L'/' || c == L'_') return 63;
        return -1;
    }

    /**
     * @brief Length of an XML character reference for whitespace at @p pos
     *        ("&#13;", "&#xA;" ...), 0 if there is none.
     */
    std::size_t WhitespaceReference(std::wstring_view text, std::size_t pos) noexcept
    {
        constexpr std::size_t kMaxLength = 8;  // "&#x0000;"
        if (pos + 3 >= text.size() || text[pos] != L'&' || text[pos + 1] != L'#')
        {
            return 0;
        }

        std::size_t i = pos + 2;
        const bool hex = text[i] == L'x' || text[i] == L'X';
        if (hex)
        {
            ++i;
        }
        unsigned value = 0;
        const std::size_t digitsStart = i;
        for (; i < text.size() && i - pos < kMaxLength && text[i] != L';'; ++i)
        {
            const wchar_t c = text[i];
            unsigned digit = 0;
            if (c >= L'0' && c <= L'9')
            {
                digit = static_cast<unsigned>(c - L'0');
            }
            else if (hex && std::iswxdigit(c))
            {
                digit = static_cast<unsigned>(std::towlower(c) - L'a' + 10);
            }
            else
            {
                return 0;
            }
            value = value * (hex ? 16u : 10u) + digit;
        }
        if (i == digitsStart || i >= text.size() || text[i] != L';')
        {
            return 0;
        }
        return (value == 9 || value == 10 || value == 13 || value == 32) ? i - pos + 1 : 0;
    }
}

std::wstring_view Base64Payload(std::wstring_view text) noexcept
{
    text = Trim(text);
    if (!text.empty() && (text.back() == L',' || text.back() == L';'))
    {
        text = Trim(text.substr(0, text.size() - 1));
    }
    // Each quote on its own: a selection often misses one of them.
    if (!text.empty() && (text.front() == L'"' || text.front() == L'\''))
    {
        text = Trim(text.substr(1));
    }
    if (!text.empty() && (text.back() == L'"' || text.back() == L'\''))
    {
        text = Trim(text.substr(0, text.size() - 1));
    }

    // data:[<media type>][;parameters];base64,<data>
    constexpr std::wstring_view kData = L"data:";
    constexpr std::wstring_view kBase64 = L";base64,";
    constexpr std::size_t kMaxHeader = 256;
    if (text.size() > kData.size() && _wcsnicmp(text.data(), kData.data(), kData.size()) == 0)
    {
        const std::wstring_view header = text.substr(0, std::min(text.size(), kMaxHeader));
        for (std::size_t i = kData.size(); i + kBase64.size() <= header.size(); ++i)
        {
            if (_wcsnicmp(header.data() + i, kBase64.data(), kBase64.size()) == 0)
            {
                return Trim(text.substr(i + kBase64.size()));
            }
        }
    }
    return text;
}

namespace
{
    /**
     * @brief Decodes a payload (see Base64Payload) into @p bytes.
     *
     * @param maxBytes Stops once this many bytes are there; the rest of the
     *                 text is then not checked.
     * @return @c false if the text is not Base64, as far as it was read.
     */
    bool DecodeInto(std::wstring_view text, std::size_t maxBytes, std::vector<std::uint8_t>& bytes)
    {
        std::uint32_t accumulator = 0;
        int bits = 0;
        std::size_t symbols = 0;
        std::size_t padding = 0;

        for (std::size_t i = 0; i < text.size(); ++i)
        {
            wchar_t c = text[i];
            if (IsSpace(c))
            {
                continue;
            }
            if (c == L'\\')
            {
                // A string literal's escape, written out: \r \n \t \/, possibly
                // with the backslash itself escaped once or more.
                while (i + 1 < text.size() && text[i + 1] == L'\\')
                {
                    ++i;
                }
                if (i + 1 >= text.size())
                {
                    return false;
                }
                const wchar_t escaped = text[++i];
                if (escaped == L'r' || escaped == L'n' || escaped == L't')
                {
                    continue;
                }
                if (escaped != L'/')
                {
                    return false;
                }
                c = L'/';
            }
            else if (c == L'&')
            {
                const std::size_t length = WhitespaceReference(text, i);
                if (length == 0)
                {
                    return false;
                }
                i += length - 1;
                continue;
            }

            if (c == L'=')
            {
                ++padding;
                continue;
            }
            const int value = SymbolValue(c);
            if (value < 0 || padding > 0)  // a foreign character, or data after the padding
            {
                return false;
            }

            accumulator = ((accumulator << 6) | static_cast<std::uint32_t>(value)) & 0xFFFFFFu;
            bits += 6;
            ++symbols;
            if (bits >= 8)
            {
                bits -= 8;
                bytes.push_back(static_cast<std::uint8_t>(accumulator >> bits));
                if (bytes.size() >= maxBytes)
                {
                    return true;
                }
            }
        }

        // A single symbol in the last group cannot encode a byte.
        return symbols != 0 && symbols % 4 != 1 && padding <= 2;
    }
}

std::optional<std::vector<std::uint8_t>> DecodeBase64(std::wstring_view text)
{
    text = Base64Payload(text);

    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size() / 4 * 3 + 3);
    if (!DecodeInto(text, std::numeric_limits<std::size_t>::max(), bytes) || bytes.empty())
    {
        return std::nullopt;
    }
    return bytes;
}

std::vector<std::uint8_t> DecodeBase64Head(std::wstring_view text, std::size_t maxBytes)
{
    std::vector<std::uint8_t> bytes;
    bytes.reserve(maxBytes);
    if (!DecodeInto(Base64Payload(text), maxBytes, bytes))
    {
        bytes.clear();
    }
    return bytes;
}

std::wstring EncodeBase64(std::span<const std::uint8_t> data)
{
    static constexpr wchar_t kAlphabet[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::wstring text;
    text.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 3 <= data.size(); i += 3)
    {
        const std::uint32_t group = (static_cast<std::uint32_t>(data[i]) << 16) |
                                    (static_cast<std::uint32_t>(data[i + 1]) << 8) | data[i + 2];
        text += kAlphabet[(group >> 18) & 0x3F];
        text += kAlphabet[(group >> 12) & 0x3F];
        text += kAlphabet[(group >> 6) & 0x3F];
        text += kAlphabet[group & 0x3F];
    }
    if (const std::size_t rest = data.size() - i; rest > 0)
    {
        std::uint32_t group = static_cast<std::uint32_t>(data[i]) << 16;
        if (rest == 2)
        {
            group |= static_cast<std::uint32_t>(data[i + 1]) << 8;
        }
        text += kAlphabet[(group >> 18) & 0x3F];
        text += kAlphabet[(group >> 12) & 0x3F];
        text += rest == 2 ? kAlphabet[(group >> 6) & 0x3F] : L'=';
        text += L'=';
    }
    return text;
}
