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
 *   the next, Shift+Enter or Shift+F3 for the previous match, Escape closes;
 *   the line filter (Alt+L) hides all lines without a match, see
 *   UpdateLineFilter; a double-click switches between the filtered and the
 *   whole text at the same place;
 * - a go-to-line bar (Alt+G, ShowGoToLine) below it: the line is shown while
 *   the number is typed, Enter goes there, Escape back;
 * - spaces and tabs, line ends, invisible Unicode and control characters,
 *   indent guides and the wrap symbol can be shown, as in Notepad++
 *   (SetSymbols);
 * - a status bar below the text (SetStatusBar): the caret position, or where
 *   the selection starts and ends with the number of characters and lines it
 *   spans; on the right the tab width, the language and the zoom ("Zoom 120%",
 *   as in LogViewer). A click on the tab width offers the others
 *   (SetTabWidth), one on the language the parent's language menu
 *   (SetLanguageMenu, WM_CODE_LANGUAGE_MENU), one on the zoom a menu with
 *   zoom in/out and fixed factors; a double click on the zoom resets it to
 *   100 %;
 * - touch as in a browser (CodeTouch.cpp): a finger scrolls the text, with
 *   inertia; a tap sets the caret; holding the finger still selects the word
 *   under it, with two large grippers to adjust the selection and a bar above
 *   it to copy, select all, the line, the sentence or the paragraph. Mouse
 *   and pen work as before.
 *
 * The text is read only, unless the parent makes it editable (SetEditable;
 * MainWindow does while its monitoring is paused). Edits stay in the editor:
 * the next SetContent with another text replaces them, Text returns them.
 * Copying is the parent's business, like with ContentWindow: Scintilla's own
 * menu is not used, the window shows a context menu whose commands go to the
 * top level window; only Undo, Cut, Paste and Delete, offered while editable,
 * are handled here. Selection changes are reported with
 * @c WM_CODE_SELECTION_CHANGED.
 */

#pragma once

#include "CodeStyles.h"
#include "SyntaxHighlighter.h"
#include <windows.h>
#include <cstddef>
#include <cstdint>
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

/// Sent to the parent when the user chose a tab width in the status bar;
/// @c wParam is the new width (see CodeWindow::SetTabWidth), as an @c int.
constexpr UINT WM_CODE_TAB_WIDTH_CHANGED = WM_APP + 23;

/// Sent to the top-level owner (GA_ROOTOWNER) when the user dragged the
/// minimap to a new width; @c wParam is the new width (see
/// CodeWindow::SetMiniMapWidth), as an @c int. The owner saves it; the other
/// code windows already show it.
constexpr UINT WM_CODE_MINIMAP_WIDTH_CHANGED = WM_APP + 25;

/// Sent to the parent when the text scrolled up or down, by the user or by
/// the program; see CodeWindow::TopLine. The translation (TranslationWindow.h)
/// and its source follow each other with it.
constexpr UINT WM_CODE_SCROLLED = WM_APP + 26;

/// Sent to the parent when the selection or the caret moved, by the user or
/// by the program, but not to the place SelectLines or SetContent put it
/// (CodeWindow::SelectionPlaced); see CodeWindow::SelectedLines. The
/// translation and its source select the matching lines with it.
constexpr UINT WM_CODE_SELECTION_MOVED = WM_APP + 27;

/// Sent to the parent when the search bar opened or closed (see
/// CodeWindow::FindVisible); @c wParam is @c TRUE while it is open. The
/// main window shows it on the Find button of its toolbar.
constexpr UINT WM_CODE_FIND_CHANGED = WM_APP + 28;

/// Sent to the parent when the user clicked the language in the status bar,
/// if CodeWindow::SetLanguageMenu enabled it; @c lParam points to a @c POINT in
/// screen coordinates, the top left corner of the field, where the menu's
/// bottom left corner goes. The parent shows its language menu and sets the
/// chosen language with SetContent as usual.
constexpr UINT WM_CODE_LANGUAGE_MENU = WM_APP + 29;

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

    /**
     * @brief Lets the user edit the text, or makes it read only again.
     *
     * Edits are kept when the text becomes read only again; undo is collected
     * only while editable. The minimap follows the edits shortly after.
     */
    void SetEditable(bool editable);

    /// @brief @c true while the user may edit the text.
    [[nodiscard]] bool Editable() const noexcept { return m_editable; }

    /// @brief @c true if the user changed the text since the last SetContent.
    [[nodiscard]] bool Edited() const noexcept { return m_edited; }

    /// @brief The text as the editor has it now, with the user's edits.
    [[nodiscard]] std::wstring Text() const;

    /// @brief Wraps long lines at the window width, or scrolls sideways.
    void SetWordWrap(bool wrap);

    /// @brief Shows or hides the minimap.
    void SetMiniMap(bool show);

    /// Narrowest, default and widest minimap, at 96 DPI.
    static constexpr int kMinMiniMapWidth = 30;
    static constexpr int kDefaultMiniMapWidth = 60;
    static constexpr int kMaxMiniMapWidth = 600;

    /**
     * @brief Width of the minimap at 96 DPI, for all code windows.
     *
     * As in Notepad++'s document map the user drags the border between the
     * text and the minimap; every code window shows the same width. The value
     * is clamped to kMinMiniMapWidth..kMaxMiniMapWidth.
     */
    static void SetMiniMapWidth(int width);

    /// @brief See SetMiniMapWidth.
    [[nodiscard]] static int MiniMapWidth() noexcept;

    /// @brief Shows or hides the status bar.
    void SetStatusBar(bool show);

    /**
     * @brief Shows or hides spaces and tabs, line ends, invisible and control
     *        characters, indent guides and the wrap symbol (View > Show symbol).
     *
     * Only in the editor; the minimap shows the text as it is.
     */
    void SetSymbols(const SymbolOptions& options);

    /// @brief What SetSymbols set last.
    [[nodiscard]] const SymbolOptions& Symbols() const noexcept { return m_symbols; }

    /// Smallest, largest and initial tab width, in columns.
    static constexpr int kMinTabWidth = 1;
    static constexpr int kMaxTabWidth = 8;
    static constexpr int kDefaultTabWidth = 3;

    /// @brief Columns a tab advances to; clamped to kMinTabWidth..kMaxTabWidth.
    void SetTabWidth(int columns);

    /// @brief The tab width in columns.
    [[nodiscard]] int TabWidth() const;

    /// @brief Follows a change of the system font size.
    void UpdateFonts();

    /// @brief Repaints everything in the current Theme colours, after a
    ///        switch between light and dark.
    void ApplyTheme();

    /**
     * @brief Where the view is: the line (of the text, counted from 0) at the
     *        top, plus the part of it scrolled out, from 0 to below 1, for
     *        lines that wrap.
     */
    [[nodiscard]] double TopLine() const;

    /// @brief Scrolls so that TopLine is @p line, as far as the text allows.
    void ScrollTopTo(double line);

    /// @brief Lines of the text, at least 1.
    [[nodiscard]] std::size_t LineCount() const;

    /// @brief The line (from 0) the selection starts in, or the caret's.
    [[nodiscard]] std::size_t SelectionStartLine() const;

    /// @brief The lines the selection spans, first and last; a selection ending at a line start ends before it.
    [[nodiscard]] std::pair<std::size_t, std::size_t> SelectedLines() const;

    /// @brief Anchor and caret, to tell a selection made here from one made by the user.
    [[nodiscard]] std::pair<sptr_t, sptr_t> SelectionPositions() const;

    /**
     * @brief Selects the lines @p first to @p last whole, without scrolling;
     *        with @p caretOnly just puts the caret at the start of @p first.
     */
    void SelectLines(std::size_t first, std::size_t last, bool caretOnly);

    /**
     * @brief @c true while the selection is still where SelectLines or SetContent put it.
     *
     * A click or a key in the view ends that, even if it leaves the selection
     * where it was, so the user's selection always counts as the user's.
     */
    [[nodiscard]] bool SelectionPlaced() const;

    /// @brief Changes with each new text and each edit, not with a new language or styling of the same
    ///        text: whether the text is still the one it was.
    [[nodiscard]] unsigned ContentVersion() const noexcept { return m_contentVersion; }

    [[nodiscard]] bool HasSelection() const;
    [[nodiscard]] std::wstring SelectedText() const;
    void SelectAll();

    /// @brief What SelectContent selects around the selection.
    enum class ContentKind : std::uint8_t
    {
        None,
        String,   ///< A string literal; in XML and HTML an attribute value.
        Element,  ///< An XML or HTML element.
    };

    /// @brief What the selection or the caret is within, see SelectContent.
    [[nodiscard]] ContentKind ContentAtSelection() const;

    /**
     * @brief Selects the content of the string literal or element around the selection.
     *
     * For long Base64 strings in JSON and the like, which are tedious to
     * select by hand. The literal is found on the selection's line: double
     * quotes first, then also single quotes; a backslash escapes the next
     * character. A literal that is not closed on the line ends with it.
     *
     * In XML and HTML, quotes count only within a tag (attribute values);
     * otherwise the content of the element around the selection is taken,
     * between its start and end tag. A caret in a tag takes that tag's
     * element. An element without content (@c <a/>, @c <a></a>) is taken
     * as a whole.
     *
     * @param expand @c true: if the content is already selected, the next
     *               larger range: the literal with its quotes, then the
     *               element of its tag; the element with its tags, then the
     *               parent's content, and so on to the root.
     * @return @c false if there is nothing around the selection, or nothing
     *         more to select.
     */
    bool SelectContent(bool expand);

    /// @brief Selects the lines the selection touches, without the last line end.
    void SelectLine();

    /**
     * @brief Selects the sentence(s) around the selection.
     *
     * A sentence ends with '.', '!' or '?' followed by white space (so
     * @c 3.14 or @c a.b do not end one), or with its paragraph; the white
     * space before it is left out.
     */
    void SelectSentence();

    /// @brief Selects the paragraph(s) around the selection: the lines
    ///        between blank lines (only white space), without the last line end.
    void SelectParagraph();

    /// An XPath to the element or value at the caret, see XPathAtSelection.
    struct ElementPath
    {
        std::wstring expression;  ///< XPath 3.1.
        bool json = false;        ///< For JSON (lookups from the parsed value), otherwise for XML.
    };

    /**
     * @brief XML or JSON: an XPath 3.1 expression for the element or value at the caret.
     *
     * XML: the path of element names from the root, e.g.
     * @c /catalog/book[2]/title; a position only where siblings have the
     * same name. A caret on an attribute of a start tag adds @c /@name. The
     * elements are found as by SelectContent; names keep their prefixes.
     *
     * JSON: lookups from the parsed value, as the XPath filter takes JSON,
     * e.g. @c ?store?book?2?title (arrays count from 1); a key that is no
     * NCName as a string literal, @c ?("first name"). The caret on a key
     * stands for its value; @c . is the whole value.
     *
     * @return @c std::nullopt for other languages, several selections, or
     *         XML outside the root element.
     */
    [[nodiscard]] std::optional<ElementPath> XPathAtSelection() const;

    /// @brief Offers "XPath of element to filter" (IDM_XPATH_OF_ELEMENT) in the context menu.
    void SetXPathCommand(bool enabled) noexcept { m_xpathCommand = enabled; }

    /// @brief A click on the language in the status bar sends WM_CODE_LANGUAGE_MENU; MainWindow does for its text.
    void SetLanguageMenu(bool enabled) noexcept { m_languageMenu = enabled; }

    /// @brief Offers Translate with Claude (IDM_TRANSLATE) in the context menu; MainWindow does for its text.
    void SetTranslateCommand(bool enabled) noexcept { m_translateCommand = enabled; }

    /// @brief Opens the search bar, with the selected word as the search text.
    void ShowFind();

    /// @brief Closes the search bar and gives the focus back to the text.
    void HideFind();

    /// @brief @c true while the search bar is open.
    [[nodiscard]] bool FindVisible() const noexcept { return m_findVisible; }

    /**
     * @brief Gives the search and go-to-line bars of all code windows the
     *        size for the current mode (TouchMenu::TouchMode): larger text
     *        and taller rows for the finger.
     */
    static void ApplyTouchMode();

    /// @brief Selects the next (or previous) match; opens the bar without search text.
    void FindNext(bool forward);

    /**
     * @brief Opens the go-to-line bar with the caret's line number selected.
     *
     * Typing scrolls to the line; Enter puts the caret at its start, opens
     * the folds around it and, if the line filter hides it, shows the whole
     * text (as a double-click does); Escape goes back to where it was.
     */
    void ShowGoToLine();

    /**
     * @brief Selects a match the explorer's search found (ExplorerReveal) and scrolls to it.
     *
     * Where the file had it: @p column (UTF-16 code units) of @p line (from 0),
     * if @p text is there. Otherwise, for a text shown re-indented, the
     * @p occurrence-th occurrence of @p text (from 0), or else the start of
     * the line. Folds around it open.
     */
    void Reveal(std::size_t line, std::size_t column, std::size_t length, const std::wstring& text,
                std::size_t occurrence);

    /// Nesting levels that can be folded as a whole, 1 to kFoldLevels.
    static constexpr int kFoldLevels = 9;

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
    static LRESULT CALLBACK GoToEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR id, DWORD_PTR data);
    static LRESULT CALLBACK EditorProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR id, DWORD_PTR data);

    bool OnCreate();
    void OnDestroy();
    void Layout();
    void OnNotify(const SCNotification& notification);
    void OnTextEdited();
    void SyncMiniMap();
    void OnContextMenu(POINT screen);
    void OnStatusBarClick(POINT client);
    /// @brief Zoom in, out, and the factors 50 to 200 %, above the zoom field.
    void ShowZoomMenu();
    void CreateFindBar();
    /// @brief Gives the existing search and go-to-line controls the current message font (larger in touch mode).
    void UpdateFindFont();
    /// @brief The message font of Windows at @p percent of its size; the caller deletes it.
    [[nodiscard]] HFONT CreateMessageFont(int percent = 100) const;
    /// @brief The font of the search and go-to-line controls: the message font, larger in touch mode.
    [[nodiscard]] HFONT CreateBarFont() const;
    void ApplyFindBarTheme();
    void DeleteFindFont() noexcept;
    [[nodiscard]] int PointSize() const;

    void UpdateLineNumberWidth();
    void ApplyFoldedLevels();
    void UpdateMiniMapView();
    void ScrollToMiniMapPoint(POINT client);
    [[nodiscard]] bool OnSplitter(POINT client) const noexcept;
    void BeginSplitterDrag(POINT client);
    void DragSplitter(POINT client);
    void EndSplitterDrag();
    void HighlightBraces();
    void HighlightSelectedWord();

    // --- Touch (CodeTouch.cpp) -------------------------------------------------

    /// What the finger followed (m_touchPointer) is doing.
    enum class TouchState : std::uint8_t
    {
        None,
        Pending,         ///< Down, not moved yet: a tap, a pan or a long press.
        Panning,         ///< Moved: scrolls the text.
        Selecting,       ///< Held still, the word selected: moving extends by words.
        DraggingHandle,  ///< On a gripper: moves that end of the selection.
        Pinching,        ///< A second finger (m_pinchPointer) came down: the distance zooms.
    };

    /**
     * @brief Handles a WM_POINTER message of the editor.
     * @return @c true if consumed: touch, which Windows then does not turn
     *         into mouse messages. Mouse and pen are left to Scintilla.
     */
    bool OnPointer(UINT message, WPARAM wParam, LPARAM lParam);
    void OnLongPress();
    void OnTouchTimer();
    void OnTouchTap(POINT point);

    /// @brief Scrolls by pixels, @p dx to the right, @p dy down.
    /// @return Bit 0: the sideways scroll hit an end, bit 1: the vertical one.
    unsigned PanBy(double dx, double dy);
    void StopInertia();

    /// @brief Pinch: zoom by the fingers' distance, the line between them kept in place.
    void PinchTo(POINT first, POINT second);

    /// @brief Long press drag: the selection by words from the pressed word to @p point.
    void ExtendSelectionTo(POINT point);

    /// @brief Gripper drag: the dragged end of the selection to @p point (the finger).
    void DragHandleTo(POINT point);

    /// @brief -1 if @p point is near the top edge, 1 near the bottom edge, else 0.
    [[nodiscard]] int EdgeDirection(POINT point) const;

    /// @brief Selecting near an edge: scrolls a line and moves the selection along;
    ///        @return @c false once the finger left the edge.
    bool AutoScroll();

    /// @brief Width of the margins left of the text, in pixels.
    [[nodiscard]] int TextLeft() const;

    /// Timers of the code window for touch; 1 is the minimap's.
    static constexpr UINT_PTR kLongPressTimer = 2;
    static constexpr UINT_PTR kTouchTimer = 3;  ///< Inertia, or scrolling at the edge.
    /// A click on the zoom field: its menu opens once no double click followed.
    static constexpr UINT_PTR kZoomMenuTimer = 4;

    /// @brief Shows the grippers and the touch bar for the selection.
    void EnterTouchSelection();

    /// @brief Hides the grippers and the touch bar.
    void ExitTouchSelection();

    /// @brief After a selection change or scrolling: moves the grippers and the bar.
    void UpdateTouchHandles();

    /// @brief Where the gripper of @p position is, in editor client coordinates.
    /// @return An empty rectangle if the position is not on screen.
    [[nodiscard]] RECT HandleRect(sptr_t position) const;

    /// @brief The gripper (0 start, 1 end) at @p point, or -1.
    [[nodiscard]] int HandleAt(POINT point) const;

    /// @brief Draws the grippers over what Scintilla painted.
    void PaintTouchHandles() const;

    /// @brief Turns Windows' own press-and-hold feedback off and creates the touch bar.
    void InitTouch();
    void ShowTouchBar();
    void HideTouchBar();
    void PlaceTouchBar();
    void PaintTouchBar(HDC hdc) const;
    [[nodiscard]] int TouchBarItemAt(POINT client) const;
    void OnTouchBarCommand(UINT id);
    static LRESULT CALLBACK TouchBarProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    void Search(bool selectMatch);
    void SelectMatch(std::size_t index);
    void UpdateFindStatus();

    /**
     * @brief Shows only the lines with matches while the filter toggle is on,
     *        the search bar open and the search text valid; else all lines.
     *
     * Folds and hidden lines share Scintilla's line visibility, so while
     * filtered all folds are open, the fold margin is hidden and the folded
     * levels (SetFoldedLevels) wait until the filter ends. The editor is read
     * only meanwhile: a selection may span hidden lines. SelectedText leaves
     * the hidden lines out. The minimap keeps showing the whole text.
     */
    void UpdateLineFilter();

    /// @brief Closes the go-to-line bar; @p goBack restores the selection and scroll position.
    void HideGoToLine(bool goBack);

    /// @brief The line (0-based) the go-to-line field names, if it is one of the text.
    [[nodiscard]] std::optional<sptr_t> GoToTarget() const;

    /// @brief Scrolls @p line (0-based) to the middle of the window.
    void ScrollToLine(sptr_t line);

    void PreviewGoToLine();
    void CommitGoToLine();
    void UpdateGoToStatus();

    /// @brief The filter toggle is on, the search bar open, the search text valid.
    [[nodiscard]] bool FilterWanted() const;

    /**
     * @brief Double-click in the text: filtered, shows the whole text; whole
     *        after such a click, filters again.
     *
     * @p line, the clicked line, keeps its row in the window. A new search
     * text, the filter toggle and closing the search bar end the pause.
     */
    void ToggleFilterSuspended(sptr_t line);

    /// @brief Hides the lines without a match in m_matches, shows the others.
    void HideUnmatchedLines();

    /// @brief Fold margin: shown with a lexer, hidden while filtered.
    void UpdateFoldMargin();

    /// @brief Read only unless editable (SetEditable) and not filtered.
    void UpdateReadOnly();
    [[nodiscard]] int SearchFlags() const;
    void ToggleOption(int id);
    void ShowFindControls(bool show);
    void NotifySelection();

    /// @brief Height of a line of text in @p font, in pixels.
    [[nodiscard]] int TextHeight(HFONT font) const;

    /// @brief The status bar's part of the client area; empty before the first layout.
    [[nodiscard]] RECT StatusBarRect() const;

    /// @brief Puts the caret or selection, the tab width and the language in
    ///        the status bar; repaints it if anything changed.
    void UpdateStatusBar();

    void PaintStatusBar(HDC hdc) const;

    /// @brief Characters (Unicode code points) before @p position in the document.
    [[nodiscard]] sptr_t CharacterIndex(sptr_t position) const;

    /// @brief Positions of a string literal or element: with and without its quotes or tags.
    struct Enclosure
    {
        sptr_t start = 0;         ///< The opening quote, or the '<' of the start tag.
        sptr_t end = 0;           ///< After the closing quote (or the line end), or after the end tag.
        sptr_t contentStart = 0;  ///< After the opening quote or the start tag.
        sptr_t contentEnd = 0;    ///< The closing quote (or the line end), or the end tag.
    };
    [[nodiscard]] std::optional<Enclosure> StringLiteralAtSelection() const;

    /**
     * @brief XML or HTML: the elements around the selection, the innermost first.
     * @param[out] inTag @c true if the selection is within a tag.
     */
    [[nodiscard]] std::vector<Enclosure> ElementsAtSelection(bool& inTag) const;

    /// @brief Selects [@p from, @p to) with the caret at the start, and shows it.
    void SelectRange(sptr_t from, sptr_t to);

    HWND m_hwnd = nullptr;
    Sci  m_editor;
    Sci  m_miniMap;

    HWND  m_findEdit = nullptr;    ///< Search text; the other search controls follow it.
    HWND  m_findStatus = nullptr;
    HWND  m_findTips = nullptr;
    HFONT m_findFont = nullptr;    ///< Font of the status bar and the touch bar.
    HFONT m_barFont = nullptr;     ///< Font of the search and go-to-line controls; larger in touch mode.
    bool  m_barTouch = false;      ///< The bars have the touch size, see ApplyTouchMode.
    bool  m_findVisible = false;
    HWND  m_gotoEdit = nullptr;    ///< Line number of the go-to-line bar.
    HWND  m_gotoStatus = nullptr;
    bool  m_gotoVisible = false;
    bool  m_gotoLoading = false;   ///< ShowGoToLine fills the field; not typed.
    bool  m_gotoInvalid = false;   ///< The field holds no line of the text.
    sptr_t m_gotoAnchor = 0;       ///< Selection and scroll position before, for Escape.
    sptr_t m_gotoCaret = 0;
    sptr_t m_gotoFirstLine = 0;
    bool  m_miniMapVisible = true;
    bool  m_statusBarVisible = true;
    SymbolOptions m_symbols;       ///< See SetSymbols.
    bool  m_matchCase = false;
    bool  m_wholeWord = false;
    bool  m_regex = false;
    bool  m_invalidRegex = false;
    bool  m_filterLines = false;   ///< The line filter toggle is on.
    bool  m_linesFiltered = false; ///< Lines are hidden by the filter now; see UpdateLineFilter.
    bool  m_filterSuspended = false; ///< Whole text shown by a double-click; see ToggleFilterSuspended.
    bool  m_dragging = false;      ///< The minimap is being dragged.
    bool  m_resizing = false;      ///< The border before the minimap is being dragged.
    int   m_resizeWidth = 0;       ///< Minimap width in pixels while resizing.
    int   m_resizeGrab = 0;        ///< Mouse x minus the border's x at the start of the drag.
    RECT  m_splitter{};            ///< The border before the minimap, plus the grip on the minimap; client coordinates.

    bool  m_hadSelection = false;  ///< Last reported selection state.
    bool  m_editable = false;      ///< See SetEditable.
    bool  m_edited = false;        ///< See Edited.
    bool  m_loading = false;       ///< SetContent is replacing the text; not an edit.
    bool  m_xpathCommand = false;  ///< See SetXPathCommand.
    bool  m_languageMenu = false;  ///< See SetLanguageMenu.
    bool  m_translateCommand = false;  ///< See SetTranslateCommand.
    unsigned m_contentVersion = 1; ///< See ContentVersion.
    std::pair<sptr_t, sptr_t> m_placedSelection{ -1, -1 };  ///< Anchor and caret as SelectLines or SetContent put them.

    int          m_statusHeight = 0;   ///< Height of the status bar, set by Layout.
    std::wstring m_statusPosition;     ///< Left: caret or selection.
    std::wstring m_statusTabWidth;     ///< Right: "Tab size: 4".
    std::wstring m_statusLanguage;     ///< Right of the tab width: the language's name.
    std::wstring m_statusZoom;         ///< Far right: "Zoom 120%".
    bool         m_statusZoomed = false;  ///< The zoom is not 100 %; drawn in the normal text colour.
    mutable RECT m_tabWidthField{};    ///< Where the tab width was painted; clicks there open its menu.
    mutable RECT m_languageField{};    ///< Where the language was painted; see SetLanguageMenu.
    mutable RECT m_zoomField{};        ///< Where the zoom was painted; a click opens its menu, a double click resets it.

    std::vector<Match> m_matches;  ///< All matches of the search, sorted.
    std::size_t m_current = static_cast<std::size_t>(-1);  ///< Selected match.
    sptr_t      m_shownLines = 0;  ///< Lines left by the filter.

    std::wstring m_text;           ///< Text of the last SetContent, to skip identical updates; without the edits.
    Language     m_language = Language::None;
    std::vector<SyntaxRun> m_runs; ///< CSV only: the scanner's runs, to style again after a theme switch.
    unsigned     m_foldedLevels = 0;     ///< See SetFoldedLevels.
    unsigned     m_foldableLevels = 0;   ///< See FoldableLevels.
    sptr_t       m_viewFirst = -1; ///< Editor lines shaded on the minimap.
    sptr_t       m_viewLast = -1;

    // Touch, see CodeTouch.cpp; positions in editor client coordinates.
    TouchState m_touch = TouchState::None;
    UINT32     m_touchPointer = 0;     ///< The finger followed; others are ignored.
    POINT      m_touchStart{};         ///< Where it came down.
    POINT      m_touchLast{};          ///< Where it was at the last update.
    double     m_touchTime = 0;        ///< Milliseconds (performance counter) of the last update or inertia step.
    double     m_panLine = 0;          ///< First visible (display) line, with the fraction a pan moved.
    double     m_panX = 0;             ///< Horizontal scroll position while panning.
    int        m_panAxis = 0;          ///< 0 both, 1 sideways only, 2 vertical only.
    double     m_velocityX = 0;        ///< Pixels per millisecond, for the inertia.
    double     m_velocityY = 0;
    bool       m_inertia = false;      ///< The text glides on after the finger left.
    bool       m_autoScrolling = false;///< Selecting near the edge scrolls on a timer.
    bool       m_touchSelection = false; ///< The grippers are shown.
    sptr_t     m_touchFixed = 0;       ///< The end of the selection that stays while dragging.
    sptr_t     m_wordStart = 0;        ///< The word the long press selected.
    sptr_t     m_wordEnd = 0;
    POINT      m_handleGrab{};         ///< Finger minus the gripped position's point.
    UINT32     m_pinchPointer = 0;     ///< The second finger while pinching.
    POINT      m_pinchLast{};          ///< Where it was at the last update.
    double     m_pinchDistance = 0;    ///< Between the fingers when the pinch began, pixels.
    double     m_pinchSize = 0;        ///< Zoomed font size in points then.
    double     m_pinchLine = 0;        ///< Display line (with fraction) under the midpoint then; stays there.
    POINT      m_lastTap{};            ///< Where the last tap clicked, for double taps.
    double     m_lastTapTime = -1e9;   ///< When (see m_touchTime).
    RECT       m_handleRects[2]{};     ///< The grippers as painted last.
    HWND       m_touchBar = nullptr;   ///< Copy, select all, line, sentence, paragraph ...
    std::vector<std::pair<UINT, std::wstring>> m_touchBarItems;  ///< Command and label, as shown.
    std::vector<RECT> m_touchBarRects; ///< Their places, bar client coordinates.
    int        m_touchBarPressed = -1; ///< Item under the pressed finger or button.
    bool       m_touchBarArmed = false;///< Pressed and still over it.
};
