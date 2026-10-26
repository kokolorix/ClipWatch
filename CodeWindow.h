/**
 * @file CodeWindow.h
 * @brief Child window that shows text and code with Scintilla.
 *
 * Shown instead of ContentView's own rendering when the content is one text
 * or code block (the clipboard text, the content of one text file):
 *
 * - line numbers, folding of blocks (Lexilla lexers; click the margin, or
 *   fold whole nesting levels, see SetFoldedLevels), brace matching, and the
 *   other occurrences of a selected word are marked;
 * - a minimap on the right: the whole text in tiny print, with the part the
 *   editor shows shaded and the search matches marked; clicking or dragging
 *   on it scrolls the editor;
 * - a search bar (Ctrl+F) above the text: match case, whole word, regular
 *   expression (ECMAScript), all matches marked, "n of m", Enter or F3 for
 *   the next, Shift+Enter or Shift+F3 for the previous match, Escape closes.
 *
 * The text is read only. Copying is the parent's business, like with
 * ContentWindow: Scintilla's own menu and clipboard keys are not used, the
 * window shows a context menu whose commands go to the top level window.
 * Selection changes are reported with @c WM_CODE_SELECTION_CHANGED.
 */

#pragma once

#include "CodeStyles.h"
#include "SyntaxHighlighter.h"
#include <windows.h>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/// Sent to the parent when the selection changed; @c wParam is @c TRUE if
/// something is selected.
constexpr UINT WM_CODE_SELECTION_CHANGED = WM_APP + 21;

/// Sent to the parent when the zoom changed, also by Ctrl+wheel or Scintilla's
/// own keys; @c wParam is the new zoom (see CodeWindow::SetZoom), as an @c int.
constexpr UINT WM_CODE_ZOOM_CHANGED = WM_APP + 22;

/**
 * @brief The code child window; one instance per window handle.
 */
class CodeWindow
{
public:
    /// @brief Registers the window class and Scintilla's; call once at startup.
    static bool Register(HINSTANCE instance);

    /// @brief Frees Scintilla's resources; call once at the end.
    static void Unregister() noexcept;

    /**
     * @brief Creates a code window, initially empty.
     *
     * @param parent   Parent window, receives the notifications.
     * @param id       Child window identifier.
     * @param instance Module instance.
     * @return The window, or @c nullptr on failure.
     */
    static HWND Create(HWND parent, int id, HINSTANCE instance);

    /// @brief The object behind a code window handle, or @c nullptr.
    [[nodiscard]] static CodeWindow* From(HWND hwnd) noexcept;

    /**
     * @brief Shows a text.
     *
     * Nothing happens if text and language are unchanged. A new text is
     * shown from the top; for the same text in another language the first
     * visible line stays. The search matches are marked anew.
     *
     * @param text     The text.
     * @param language Its language; selects the lexer.
     * @param runs     The scanner's runs, used for languages without lexer (CSV).
     */
    void SetContent(const std::wstring& text, Language language, const std::vector<SyntaxRun>& runs);

    /// @brief Removes the text.
    void Clear();

    /// @brief Wraps long lines at the window width, or scrolls sideways.
    void SetWordWrap(bool wrap);

    /// @brief Shows or hides the minimap.
    void SetMiniMap(bool show);

    /// @brief Follows a change of the system font size.
    void UpdateFonts();

    /// @brief Repaints everything in the current Theme colours, after a
    ///        switch between light and dark.
    void ApplyTheme();

    [[nodiscard]] bool HasSelection() const;
    [[nodiscard]] std::wstring SelectedText() const;
    void SelectAll();

    /// @brief @c true if the selection or the caret is within a string literal.
    [[nodiscard]] bool InStringLiteral() const;

    /**
     * @brief Selects the content of the string literal around the selection.
     *
     * For long Base64 strings in JSON and the like, which are tedious to
     * select by hand. The literal is found on the selection's line: double
     * quotes first, then also single quotes; a backslash escapes the next
     * character. A literal that is not closed on the line ends with it.
     *
     * @param expand @c true: if the content is already selected, the quotes
     *               are added.
     * @return @c false if there is no literal, or nothing more to select.
     */
    bool SelectStringLiteral(bool expand);

    /// @brief Opens the search bar, with the selected word as the search text.
    void ShowFind();

    /// @brief Selects the next (or previous) match; opens the bar without search text.
    void FindNext(bool forward);

    /// Nesting levels that can be folded as a whole, 1 to kFoldLevels.
    static constexpr int kFoldLevels = 5;

    /// Bit mask with all of them set.
    static constexpr unsigned kAllFoldLevels = (1u << kFoldLevels) - 1;

    /**
     * @brief Folds the blocks of whole nesting levels.
     *
     * Bit @c n-1 of @p levels stands for level @c n: the blocks that start
     * at that depth (the outermost blocks are depth 1) are folded, those of
     * the other levels unfolded. Blocks folded by hand are reset. The levels
     * are applied again to every new text, so a choice survives clipboard
     * changes.
     */
    void SetFoldedLevels(unsigned levels);

    /// @brief Levels the current text has blocks at, as a bit mask like SetFoldedLevels.
    [[nodiscard]] unsigned FoldableLevels() const noexcept { return m_foldableLevels; }

    /// Smallest and largest zoom, in points; Scintilla's limits for its own keys.
    static constexpr int kMinZoom = -10;
    static constexpr int kMaxZoom = 60;

    /**
     * @brief Enlarges (positive) or shrinks the text by @p points.
     *
     * Scintilla adds the zoom to the size of every style; the minimap keeps
     * its own. The value is clamped to kMinZoom..kMaxZoom.
     */
    void SetZoom(int points);

    /// @brief The zoom in points, 0 for the normal size.
    [[nodiscard]] int Zoom() const;

    /// @brief The zoom as the size of the text relative to normal, in percent.
    [[nodiscard]] int ZoomPercent() const;

    /// @brief Gives the editor the keyboard focus.
    void Focus() const;

    /// @brief @c true if @p hwnd is this window or one of its children.
    [[nodiscard]] bool Contains(HWND hwnd) const noexcept;

private:
    /// A match of the search, in UTF-8 positions.
    using Match = std::pair<sptr_t, sptr_t>;

    explicit CodeWindow(HWND hwnd) noexcept : m_hwnd(hwnd) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    static LRESULT CALLBACK MiniMapProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                        UINT_PTR id, DWORD_PTR data);
    static LRESULT CALLBACK FindEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR id, DWORD_PTR data);
    static LRESULT CALLBACK EditorProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR id, DWORD_PTR data);

    bool OnCreate();
    void OnDestroy();
    void Layout();
    void OnNotify(const SCNotification& notification);
    void OnContextMenu(POINT screen);
    void CreateFindBar();
    void ApplyFindBarTheme();
    void DeleteFindFont() noexcept;
    [[nodiscard]] int PointSize() const;

    void UpdateLineNumberWidth();
    void ApplyFoldedLevels();
    void UpdateMiniMapView();
    void ScrollToMiniMapPoint(POINT client);
    void HighlightBraces();
    void HighlightSelectedWord();

    void HideFind();
    void Search(bool selectMatch);
    void SelectMatch(std::size_t index);
    void UpdateFindStatus();
    [[nodiscard]] int SearchFlags() const;
    void ToggleOption(int id);
    void ShowFindControls(bool show);
    void NotifySelection();

    /// @brief Positions of a string literal: with and without its quotes.
    struct StringLiteral
    {
        sptr_t start = 0;         ///< The opening quote.
        sptr_t end = 0;           ///< After the closing quote, or the line end.
        sptr_t contentStart = 0;  ///< After the opening quote.
        sptr_t contentEnd = 0;    ///< The closing quote, or the line end.
    };
    [[nodiscard]] std::optional<StringLiteral> StringLiteralAtSelection() const;

    HWND m_hwnd = nullptr;
    Sci  m_editor;
    Sci  m_miniMap;

    HWND  m_findEdit = nullptr;    ///< Search text; the other search controls follow it.
    HWND  m_findStatus = nullptr;
    HWND  m_findTips = nullptr;
    HFONT m_findFont = nullptr;
    bool  m_findVisible = false;
    bool  m_miniMapVisible = true;
    bool  m_matchCase = false;
    bool  m_wholeWord = false;
    bool  m_regex = false;
    bool  m_invalidRegex = false;
    bool  m_dragging = false;      ///< The minimap is being dragged.

    bool  m_hadSelection = false;  ///< Last reported selection state.

    std::vector<Match> m_matches;  ///< All matches of the search, sorted.
    std::size_t m_current = static_cast<std::size_t>(-1);  ///< Selected match.

    std::wstring m_text;           ///< Shown text, to skip identical updates.
    Language     m_language = Language::None;
    std::vector<SyntaxRun> m_runs; ///< CSV only: the scanner's runs, to style again after a theme switch.
    unsigned     m_foldedLevels = 0;     ///< See SetFoldedLevels.
    unsigned     m_foldableLevels = 0;   ///< See FoldableLevels.
    sptr_t       m_viewFirst = -1; ///< Editor lines shaded on the minimap.
    sptr_t       m_viewLast = -1;
};
