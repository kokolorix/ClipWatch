/**
 * @file Base64.h
 * @brief Tolerant Base64 decoding of text copied from wherever it was embedded.
 *
 * Base64 data reaches the clipboard from JSON, XML, e-mail sources, data
 * URIs, debugger watch windows or log files. The decoder therefore accepts
 * what such sources wrap around and into the data:
 *
 * - whitespace and line breaks anywhere (MIME wraps after 76 characters);
 * - escape sequences of string literals, written out as characters:
 *   @c \\r, @c \\n, @c \\t (also with doubled backslashes) and JSON's @c \\/;
 * - XML character references for whitespace, e.g. @c &#13; or @c &#xA;;
 * - surrounding quotes, a trailing comma or semicolon;
 * - a data URI prefix such as @c data:application/pdf;base64, ;
 * - the URL-safe alphabet (@c - and @c _) and missing padding.
 *
 * Anything else that is not part of the Base64 alphabet makes the text
 * "not Base64".
 *
 * Encoding writes the standard alphabet with padding and without line
 * breaks.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Strips what surrounds the Base64 data: whitespace, quotes, a
 *        trailing comma or semicolon and a data URI prefix.
 *
 * @param text Text as copied.
 * @return The part that should be the encoded data.
 */
[[nodiscard]] std::wstring_view Base64Payload(std::wstring_view text) noexcept;

/**
 * @brief Decodes Base64 text, see the file description for what is accepted.
 *
 * @param text Text as copied.
 * @return The decoded bytes, or @c std::nullopt if the text is not Base64
 *         or holds no data.
 */
[[nodiscard]] std::optional<std::vector<std::uint8_t>> DecodeBase64(std::wstring_view text);

/**
 * @brief Decodes only the start of Base64 text, to look at a signature.
 *
 * Stops after @p maxBytes bytes, so it is cheap for any text, however long.
 *
 * @param text     Text as copied.
 * @param maxBytes Bytes to decode at most.
 * @return The first bytes; empty if the text does not start like Base64.
 */
[[nodiscard]] std::vector<std::uint8_t> DecodeBase64Head(std::wstring_view text, std::size_t maxBytes);

/**
 * @brief Encodes data as Base64: standard alphabet, padded, on one line.
 *
 * @param data The bytes.
 * @return The text.
 */
[[nodiscard]] std::wstring EncodeBase64(std::span<const std::uint8_t> data);
