/**
 * @file SyntaxHighlighter.h
 * @brief Language detection and syntax highlighting of text content.
 *
 * Small hand-written scanners, one linear pass per text, no regular
 * expressions. They split a text into runs of token kinds; ContentView paints
 * the runs. The colours follow the classic FastColoredTextBox scheme:
 * comments green italic, strings brown, numbers magenta, keywords blue; for
 * markup blue brackets, maroon tag names, red attribute names and blue
 * attribute values.
 *
 * Supported: JSON (with comments and trailing commas, i.e. JSONC), XML,
 * HTML (with JavaScript inside script elements), C and C++, C#, JavaScript
 * and TypeScript, SQL (T-SQL and ANSI), PowerShell, Python, INI files,
 * CSV/TSV, whose columns get alternating colours, Delphi form files (DFM
 * in text form, also Lazarus LFM and FireMonkey FMX), Windows batch files,
 * Markdown, YAML, Pascal (Delphi) and CSS.
 */

#pragma once

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

/// @brief Languages the highlighter knows; @c None is plain text.
enum class Language : std::uint8_t
{
    None,
    Json,
    Xml,
    Html,
    Cpp,
    CSharp,
    JavaScript,
    Sql,
    PowerShell,
    Python,
    Ini,
    Csv,    ///< Also TSV, as Excel puts it on the clipboard.
    Dfm,    ///< Delphi form in text form; also LFM and FMX.
    Batch,  ///< Windows batch files (.bat, .cmd).
    Markdown,
    Yaml,
    Pascal, ///< Object Pascal as Delphi and Free Pascal write it.
    Css,
    Count   ///< Number of entries, not a language.
};

/// @brief What a run of characters is.
enum class TokenKind : std::uint8_t
{
    Plain,
    Comment,
    String,
    Number,
    Keyword,
    Key,             ///< JSON property name, INI key, DFM property.
    Preprocessor,    ///< #include, Python decorators.
    Variable,        ///< $name in PowerShell, @name in SQL.
    Function,        ///< PowerShell cmdlet names, SQL functions, DFM class names.
    TagBracket,      ///< < </ > /> <? ?>
    TagName,
    AttributeName,
    AttributeValue,
    Entity,          ///< &amp; and friends.
    CData,
    Column0,         ///< CSV columns, cycling through six colours.
    Column1,
    Column2,
    Column3,
    Column4,
    Column5
};

/// @brief A highlighted range of a text; gaps between runs are plain.
struct SyntaxRun
{
    std::uint32_t start = 0;   ///< Offset of the first character.
    std::uint32_t length = 0;  ///< Number of characters.
    TokenKind     kind = TokenKind::Plain;
};

/// @brief Display name, e.g. "C#".
[[nodiscard]] const wchar_t* LanguageName(Language language) noexcept;

/// @brief Colour a token kind is drawn in.
[[nodiscard]] COLORREF TokenColour(TokenKind kind) noexcept;

/// @brief @c true for kinds drawn in italics (comments and strings).
[[nodiscard]] bool TokenItalic(TokenKind kind) noexcept;

/**
 * @brief Guesses the language of a text from its content.
 *
 * JSON and markup are recognised by their first character, like the C#
 * ClipboardViewer does; programming languages by characteristic lines
 * (e.g. @c #include, @c using @c System;, @c SELECT ... @c FROM), a Delphi
 * form by its first line (@c object @c Name: @c TClass). Ordinary
 * prose yields @c Language::None, so it stays plain text.
 *
 * @param text Text to inspect; only the beginning is looked at.
 */
[[nodiscard]] Language DetectLanguage(std::wstring_view text);

/**
 * @brief Finds the field separator of CSV data.
 *
 * Tries tab, semicolon and comma in that order: the separator must occur
 * equally often (outside quotes) in at least 80 % of the first lines, the
 * header included. Commas need more evidence, since prose has them too.
 *
 * @param text The data.
 * @return The separator, or 0 if the text does not look like CSV.
 */
[[nodiscard]] wchar_t DetectCsvDelimiter(std::wstring_view text);

/**
 * @brief Separator to use for text the user declared as CSV.
 *
 * DetectCsvDelimiter if that finds one, otherwise the most frequent of tab,
 * semicolon and comma in the first line.
 */
[[nodiscard]] wchar_t GuessCsvDelimiter(std::wstring_view text);

/// @brief Language implied by a file name extension, @c None if unknown.
[[nodiscard]] Language LanguageFromExtension(const std::filesystem::path& path);

/**
 * @brief Splits a text into highlighted runs.
 *
 * @param text     Text to highlight.
 * @param language Its language; @c None yields no runs.
 * @return Runs sorted by start, not overlapping.
 */
[[nodiscard]] std::vector<SyntaxRun> Highlight(std::wstring_view text, Language language);

/**
 * @brief The keywords the scanner knows for @p language, for other lexers.
 *
 * Sorted and separated by spaces, as Scintilla's SCI_SETKEYWORDS expects;
 * so the Lexilla lexers in CodeWindow colour the same words as the
 * scanners here. For HTML these are the JavaScript keywords, for JSON the
 * literals true, false and null, for YAML its literals (true, null, yes,
 * ...). For Pascal the list also holds the words Delphi treats as keywords
 * only in property and export declarations (read, write, index, ...);
 * Lexilla's "smart highlighting" colours them only there, the scanner here
 * never.
 *
 * @return The list, empty for languages without keywords.
 */
[[nodiscard]] std::string KeywordList(Language language);

/**
 * @brief The built-in functions the scanner knows for @p language, like KeywordList.
 *
 * Only SQL has them (COUNT, ISNULL, GETDATE, ...); they are drawn as
 * TokenKind::Function.
 */
[[nodiscard]] std::string FunctionList(Language language);
