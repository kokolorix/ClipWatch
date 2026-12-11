/**
 * @file Formatter.h
 * @brief Pretty printing of JSON and XML, splitting of delimited lines, and
 *        parsing of CSV.
 *
 * The formatters only re-indent; they never parse into a document model and
 * write it back. That keeps comments (JSONC), the order of keys, the
 * spelling of numbers and escapes, and single blank lines between groups.
 * Input that is not well formed yields @c std::nullopt, so the caller shows
 * the original text.
 *
 * Output uses CRLF line ends and two spaces per level, like the C#
 * ClipboardViewer (System.Text.Json and XDocument).
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Re-indents JSON, including JSONC with comments and trailing commas.
 *
 * @param text JSON text, minified or formatted.
 * @return The formatted text, or @c std::nullopt if brackets or strings do
 *         not match up.
 */
[[nodiscard]] std::optional<std::wstring> FormatJson(std::wstring_view text);

/**
 * @brief Re-indents XML: one tag per line, simple elements on one line.
 *
 * @param text XML text.
 * @return The formatted text, or @c std::nullopt if the tags do not nest
 *         properly.
 */
[[nodiscard]] std::optional<std::wstring> FormatXml(std::wstring_view text);

/**
 * @brief Breaks a single line of delimited items into one item per line.
 *
 * Meant for plain text such as a Windows @c PATH variable
 * (@c "C:\\a;C:\\b;...") or a list like @c "red|green|blue". The
 * delimiter is chosen heuristically among @c ';', @c '|', and @c ',', taking
 * the one that occurs most often; a comma only counts when the items are
 * short and the text does not read like prose. Delimiters inside double
 * quotes do not split.
 *
 * Each line keeps its delimiter at the end, so joining the lines again gives
 * the original text (less the blanks that followed a delimiter).
 *
 * @param text Plain text. A trailing line break is ignored; text with more
 *             than one line is left alone.
 * @return The text with CRLF line breaks after each delimiter, or
 *         @c std::nullopt if no delimiter separates at least three items.
 */
[[nodiscard]] std::optional<std::wstring> FormatDelimitedLine(std::wstring_view text);

/// Rows of cells, as read from CSV.
using CsvTable = std::vector<std::vector<std::wstring>>;

/**
 * @brief Parses CSV or TSV following RFC 4180.
 *
 * Quoted fields may contain the delimiter, line breaks and doubled quotes.
 *
 * @param text      The data.
 * @param delimiter Field separator, e.g. @c ',', @c ';' or a tab.
 * @param maxRows   Rows to keep; further rows are only counted.
 * @param[out] totalRows Receives the number of rows in the whole text.
 * @return The first @p maxRows rows.
 */
[[nodiscard]] CsvTable ParseCsv(std::wstring_view text, wchar_t delimiter, std::size_t maxRows,
                                std::size_t& totalRows);
