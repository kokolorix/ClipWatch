/**
 * @file CodeStyles.h
 * @brief Scintilla set-up for CodeWindow: lexers, colours, margins, markers.
 *
 * The colours follow the scheme of the own scanners (SyntaxHighlighter.h):
 * every lexer style of Lexilla is mapped onto a TokenKind, so a text looks
 * the same whether ContentView or CodeWindow shows it. Languages without a
 * Lexilla lexer (CSV) are styled from the scanner's runs instead.
 *
 * Only the lexers ClipWatch needs are linked: C++ (also C# and JavaScript),
 * JSON, HTML and XML, SQL, PowerShell, Python, properties (INI), Batch,
 * Markdown, YAML, Pascal and CSS; see
 * ThirdParty/README.md for how to add one. Delphi forms (DFM) have an own
 * lexer, DfmLexer.h.
 */

#pragma once

#include "SyntaxHighlighter.h"
#include <windows.h>
#include <Scintilla.h>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Calls one Scintilla window through its direct function.
 *
 * Faster than @c SendMessage and the documented way for heavy use; the
 * window must belong to the calling thread.
 */
class Sci
{
public:
    Sci() = default;

    /// @brief Binds to a Scintilla window.
    explicit Sci(HWND hwnd) noexcept;

    /// @brief Sends @p message with the given parameters.
    sptr_t operator()(unsigned int message, uptr_t wParam = 0, sptr_t lParam = 0) const noexcept;

    /// @brief Overload for pointer arguments such as strings; a literal 0 stays a number.
    template <typename T>
    sptr_t operator()(unsigned int message, uptr_t wParam, T* lParam) const noexcept
    {
        return (*this)(message, wParam, reinterpret_cast<sptr_t>(lParam));
    }

    [[nodiscard]] HWND Window() const noexcept { return m_hwnd; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_hwnd != nullptr; }

private:
    HWND        m_hwnd = nullptr;
    SciFnDirect m_function = nullptr;
    sptr_t      m_pointer = 0;
};

/// Indicator marking all matches of the search.
constexpr int kFindIndicator = INDICATOR_CONTAINER;

/// Indicator marking the other occurrences of the selected word.
constexpr int kWordIndicator = INDICATOR_CONTAINER + 1;

/// Marker that shades the lines visible in the editor, on the minimap.
constexpr int kViewMarker = 1;

/// @brief Converts UTF-16 to the UTF-8 Scintilla works with.
[[nodiscard]] std::string ToUtf8(std::wstring_view text);

/// @brief Converts UTF-8 from Scintilla to UTF-16.
[[nodiscard]] std::wstring FromUtf8(std::string_view text);

/**
 * @brief Base set-up of the main editor: read only, UTF-8, fonts, margins
 *        for line numbers and folding, fold markers, indicators, colours.
 *
 * @param sci       The editor.
 * @param pointSize Size of the text font in points.
 */
void ConfigureEditor(const Sci& sci, int pointSize);

/**
 * @brief Base set-up of a minimap: same styles, tiny, no margins or caret,
 *        a marker that shades the lines visible in the editor.
 */
void ConfigureMiniMap(const Sci& sci, int pointSize);

/**
 * @brief The theme colours of the editor that ApplyLanguage does not reset:
 *        caret line, selection, margins, fold markers, indicators.
 *
 * Called by ConfigureEditor and again after a switch between light and dark.
 */
void ApplyEditorColours(const Sci& sci);

/// @brief The theme colours of a minimap; see ApplyEditorColours.
void ApplyMiniMapColours(const Sci& sci);

/**
 * @brief What the editor shows of characters that are otherwise invisible
 *        (View > Show symbol), as in Notepad++.
 *
 * The defaults are what the editor showed before the options existed.
 */
struct SymbolOptions
{
    bool spaceTab = false;      ///< Spaces as dots, tabs as arrows.
    bool endOfLine = false;     ///< Line ends as CR, LF, CRLF blobs.
    bool nonPrinting = false;   ///< Invisible Unicode characters (NBSP, ZWSP, LRM, BOM...) as blobs with their abbreviation.
    bool controlChars = true;   ///< C0 and C1 control characters, LS and PS as blobs; hidden (zero width) when off.
    bool indentGuide = false;   ///< Dotted lines at the indentation levels.
    bool wrapSymbol = true;     ///< An arrow at the end of lines wrapped by word wrap.

    /// @brief "Show all characters": the four character options are all on.
    [[nodiscard]] bool AllCharacters() const noexcept
    {
        return spaceTab && endOfLine && nonPrinting && controlChars;
    }

    /// @brief Switches the four character options together.
    void SetAllCharacters(bool on) noexcept
    {
        spaceTab = endOfLine = nonPrinting = controlChars = on;
    }

    friend bool operator==(const SymbolOptions&, const SymbolOptions&) = default;
};

/**
 * @brief Shows or hides spaces, tabs, line ends, invisible and control
 *        characters, indent guides and the wrap symbol in the theme colours.
 *
 * Sets the character representations anew each time, so it is also called
 * after a switch between light and dark. Only for the editor: the minimap
 * shows the text without symbols.
 */
void ApplySymbols(const Sci& sci, const SymbolOptions& options);

/**
 * @brief Sets the lexer, its keywords and properties and the colours.
 *
 * Resets all styles to the default first, so switching languages leaves no
 * colours behind. CSV and plain text get no lexer.
 */
void ApplyLanguage(const Sci& sci, Language language, int pointSize);

/**
 * @brief Styles a document without lexer from the scanner's runs.
 *
 * @param sci     The window; its document must hold @p text as UTF-8.
 * @param text    The text the runs refer to (UTF-16 offsets).
 * @param runs    Runs from Highlight().
 */
void StyleFromRuns(const Sci& sci, std::wstring_view text, const std::vector<SyntaxRun>& runs);

/// @brief @c true if Scintilla uses a lexer for @p language.
[[nodiscard]] bool HasLexer(Language language) noexcept;
