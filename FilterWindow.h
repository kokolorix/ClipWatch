/**
 * @file FilterWindow.h
 * @brief Window that filters the text of a ClipWatch window with XPath 3.1.
 *
 * Opened from a MainWindow (Edit > XPath filter, Ctrl+Shift+Q) in a
 * DockPane (DockPane.h): docked to the left, top, right or bottom edge of
 * that window like a panel in Visual Studio Code, with a splitter to size
 * it, or floating in a window of its own that stays in front of the main
 * window, is minimized and hidden with it and closes with it. Where it is
 * and how big is kept in the settings (XPathSettings::dock) for the next
 * one. Docked to an edge that holds the explorer (ExplorerWindow.h) as
 * well, both are tabs of one pane (DockManager.h). Each MainWindow has at
 * most one.
 *
 * - At the top the expression, a combo box whose list holds the last
 *   expressions; the input (Auto, XML, JSON, Text); and "Any namespace"
 *   (unprefixed names match elements in any namespace, see XPathEngine.h).
 * - Below a status line: how many items, what the source was parsed as and
 *   how long it took, or the error of the expression in red.
 * - The rest is a CodeWindow with the result: highlighted, foldable,
 *   searchable (Ctrl+F) like the text in the main window.
 *
 * Ctrl+Space in the expression lists what may come at the caret: names
 * of elements, attributes or JSON keys of the text that fit there,
 * axes, functions, operators (see XPathCompletion.h). Typing narrows the
 * list; Enter or Tab inserts the selected item, Escape closes the list.
 * A single match is inserted at once.
 *
 * The expression is evaluated while typing, a moment after the last key;
 * Enter evaluates at once and keeps the expression in the list. The filter
 * follows its window: when that shows new text (it follows the clipboard,
 * or Format was switched), the expression is evaluated again on the new
 * text. An expression with an error keeps the last result on the screen.
 *
 * MainWindow puts the XPath of the element at its caret into the
 * expression with SetExpression (Edit > XPath of element to filter,
 * Ctrl+Shift+X).
 *
 * Copying a selection of the result (Ctrl+C) behaves as in the main
 * window: the source window pauses, so it keeps the text the filter works
 * on, and another window shows the copy. Commands the filter does not
 * handle itself (Ctrl+M, Ctrl+H, ...) go to its main window. The keyboard
 * shortcuts reach the filter through its main window (or the floating
 * window), which passes them on with HandleCommand while the focus is in
 * the filter.
 *
 * Escape in the expression gives the focus back to the main window's text
 * while docked, and closes the filter while it floats.
 */

#pragma once

#include "CodeStyles.h"
#include "SyntaxHighlighter.h"
#include "XPathCompletion.h"
#include "WindowState.h"
#include "XPathEngine.h"
#include <windows.h>
#include <memory>
#include <string>
#include <vector>

class CodeWindow;

/// Sent to the MainWindow when its filter closes; @c wParam is the filter's handle.
constexpr UINT WM_FILTER_CLOSED = WM_APP + 41;

/// Options of the result view, taken over from the main window.
struct FilterViewOptions
{
    bool wordWrap = true;
    bool miniMap = true;
    bool statusBar = true;
    SymbolOptions symbols;     ///< See CodeWindow::SetSymbols.
    int  tabWidth = 3;         ///< See CodeWindow::SetTabWidth.
    int  zoom = 0;             ///< See CodeWindow::SetZoom.
    unsigned foldedLevels = 0; ///< See CodeWindow::SetFoldedLevels.
};

/**
 * @brief The filter window; owned by its window handle.
 */
class FilterWindow
{
public:
    /// @brief Registers the window class; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates the filter as a child of @p parent, its DockPane.
     *
     * @param parent  The pane it is shown in; the filter sets its title.
     * @param main    The MainWindow whose text is filtered; gets WM_FILTER_CLOSED.
     * @param options Word wrap, minimap and zoom of the result view.
     * @return The window, or @c nullptr on failure.
     */
    static HWND Create(HWND parent, HWND main, const FilterViewOptions& options);

    /// @brief Where the last filter pane was (XPathSettings::dock); read from the settings the first time.
    [[nodiscard]] static DockState Dock();

    /// @brief Keeps @p state for the next filter pane and saves it.
    static void SaveDock(const DockState& state);

    /**
     * @brief Carries out a menu command or shortcut meant for the filter.
     *
     * The MainWindow calls it while the focus is in the filter.
     *
     * @return @c true if the filter handled @p id, @c false if it is the main window's.
     */
    bool HandleCommand(int id);

    /// @brief The object behind a filter window handle, or @c nullptr.
    [[nodiscard]] static FilterWindow* From(HWND hwnd) noexcept;

    /**
     * @brief Sets the text to filter and evaluates the expression on it.
     *
     * Nothing happens if text and language are unchanged.
     *
     * @param text     The text the main window shows.
     * @param language Its language, for XPathInput::Auto.
     * @param origin   Where it comes from, for the title, e.g. "ClipWatch 2".
     */
    void SetSource(const std::wstring& text, Language language, const std::wstring& origin);

    /// @brief Repaints in the current Theme colours after a switch between light and dark.
    void ApplyTheme();

    /// @brief Puts the keyboard focus into the expression.
    void FocusExpression() const;

    /**
     * @brief Replaces the expression with @p expression and evaluates it, the caret at its end.
     *
     * If the input is set to something other than Auto or @p input, it
     * becomes @p input. The expression goes into the list only with Enter.
     */
    void SetExpression(const std::wstring& expression, XPathInput input);

private:
    FilterWindow(HWND hwnd, HWND main) noexcept : m_hwnd(hwnd), m_main(main) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    static LRESULT CALLBACK ExpressionEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                               UINT_PTR id, DWORD_PTR data);

    static LRESULT CALLBACK CompletionProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK CompletionListProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                               UINT_PTR id, DWORD_PTR data);

    bool OnCreate(const FilterViewOptions& options);
    void OnDestroy();
    void OnCommand(int id, int code, HWND control);
    void CreateControls();
    void DeleteFont() noexcept;
    void Layout();
    void UpdateTitle();

    /// @brief Starts an evaluation of the current expression, or clears the result if it is empty.
    void Evaluate();

    /// @brief Takes a result of XPathEngine.
    void OnResult(std::unique_ptr<XPathResult> result);

    void SetStatus(std::wstring text, bool error);

    /// @brief Moves @p expression to the top of the history and the combo box list, and saves it.
    void Remember(const std::wstring& expression);
    void FillHistory();

    [[nodiscard]] std::wstring Expression() const;
    [[nodiscard]] XPathInput Input() const;
    [[nodiscard]] bool AnyNamespace() const;

    /// @brief Copies the selected result text, as MainWindow does with its own selection.
    void CopySelection();

    /**
     * @brief Shows the suggestions for the caret in the expression (Ctrl+Space), or updates them.
     *
     * @param invoked @c true for Ctrl+Space: a single match is inserted at
     *                once, and no match beeps. @c false after typing: the
     *                list closes when the word it completes is left.
     */
    void ShowCompletion(bool invoked);
    void HideCompletion() noexcept;
    void DestroyCompletion() noexcept;
    [[nodiscard]] bool CompletionVisible() const noexcept;
    /// @brief Replaces the word before the caret with suggestion @p index.
    void AcceptCompletion(std::size_t index);
    void MoveCompletionSelection(int delta);
    bool CreateCompletion();
    void DrawCompletionItem(const DRAWITEMSTRUCT& item) const;
    /// @brief The names of the text, scanned again only when text or input changed.
    [[nodiscard]] const XPathCompletion::Names& DocumentNames();

    HWND        m_hwnd = nullptr;
    HWND        m_main = nullptr;        ///< The MainWindow whose text is filtered.
    HWND        m_label = nullptr;       ///< "XPath 3.1".
    HWND        m_expression = nullptr;  ///< Combo box with edit field.
    HWND        m_input = nullptr;       ///< Combo box: Auto, XML, JSON, Text.
    HWND        m_anyNamespace = nullptr;///< Push-like check box.
    HWND        m_status = nullptr;
    HWND        m_tips = nullptr;
    HWND        m_codeWindow = nullptr;
    CodeWindow* m_code = nullptr;
    HFONT       m_font = nullptr;
    HWND        m_expressionEdit = nullptr;  ///< The edit field of m_expression.

    HWND        m_completion = nullptr;      ///< Popup with the suggestions; created on first use.
    HWND        m_completionList = nullptr;  ///< Its list box (owner-drawn, no data).
    int         m_completionItemHeight = 0;
    XPathCompletion::Result m_completionResult;  ///< What the list shows.
    bool        m_swallowSpace = false;      ///< The WM_CHAR of Ctrl+Space is still to come.
    bool        m_inserting = false;         ///< AcceptCompletion is changing the text.
    std::unique_ptr<XPathCompletion::Names> m_names;  ///< Names of m_namesSource.
    std::shared_ptr<const std::wstring>     m_namesSource;
    XPathInput  m_namesInput = XPathInput::Auto;

    std::shared_ptr<const std::wstring> m_source;  ///< Text to filter.
    Language     m_sourceLanguage = Language::None;
    std::wstring m_origin;              ///< E.g. "ClipWatch 2".

    unsigned     m_generation = 0;      ///< Id of the newest query.
    bool         m_pending = false;     ///< A query is out.
    bool         m_statusError = false; ///< The status line shows an error.
    bool         m_hasResult = false;   ///< The code window shows a result.
    std::wstring m_lastGood;            ///< Last expression that gave a result.
    unsigned     m_foldedLevels = 0;
};
