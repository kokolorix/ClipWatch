/**
 * @file Theme.h
 * @brief Light and dark appearance, optionally following Windows.
 *
 * The user chooses System, Light or Dark (View > Theme); System follows
 * "Choose your app mode" in the Windows settings and switches live when it
 * changes (@c WM_SETTINGCHANGE with "ImmersiveColorSet"). With a high
 * contrast theme active, ClipWatch always uses the system colours.
 *
 * All drawing code takes its colours from Theme::Colors(), never from
 * @c GetSysColor directly, so one switch repaints everything consistently.
 *
 * Windows has no complete public API for dark Win32 applications. The parts
 * used here are what Explorer, Notepad++ and the Windows Terminal rely on:
 *
 * - the documented DWM attribute for a dark title bar,
 * - the "DarkMode_Explorer" and "DarkMode_CFD" visual style classes for
 *   scroll bars, buttons, edits, list views and tooltips,
 * - the uxtheme exports by ordinal SetPreferredAppMode (135),
 *   AllowDarkModeForWindow (133) and FlushMenuThemes (136) for dark popup
 *   menus, available since Windows 10 1809,
 * - the undocumented @c WM_UAHDRAWMENU messages to paint the menu bar.
 *
 * Each of them is optional: if Windows lacks one, that part simply stays
 * light.
 */

#pragma once

#include <windows.h>
#include <cstdint>
#include <string_view>

/// @brief The appearance the user chose.
enum class ThemeMode : std::uint8_t
{
    System,  ///< Follows the Windows app mode.
    Light,
    Dark,
};

/// @brief All colours ClipWatch draws with.
struct Palette
{
    // Content
    COLORREF window;                 ///< Background of text and code.
    COLORREF text;                   ///< Normal text.
    COLORREF grayText;               ///< Notes and labels.
    COLORREF shadow;                 ///< Separator lines.
    COLORREF selection;              ///< Selected text, focused.
    COLORREF selectionText;
    COLORREF inactiveSelection;      ///< Selected text without focus.
    COLORREF inactiveSelectionText;
    COLORREF infoBack;               ///< Small labels on images.
    COLORREF infoText;
    COLORREF error;                  ///< Warnings such as "no match".
    COLORREF accent;                 ///< Group headings in list views.

    // Frame: toolbar, menu bar, search bar, dialogs
    COLORREF face;
    COLORREF faceText;
    COLORREF faceHot;                ///< Button or menu item under the mouse.
    COLORREF facePressed;            ///< Button while pressed, open menu.
    COLORREF faceChecked;            ///< Toggle button that is on.

    // Code view (Scintilla)
    COLORREF marginBack;             ///< Line numbers and fold margin.
    COLORREF lineNumber;
    COLORREF foldFore;               ///< Fold box sign.
    COLORREF foldBack;               ///< Fold box and tree lines.
    COLORREF caretLine;              ///< The line with the caret.
    COLORREF codeInactiveSelection;  ///< Selection while the editor has no focus.
    COLORREF viewBack;               ///< Minimap: lines the editor shows.
    COLORREF braceLight;             ///< Background of matching braces.
    COLORREF braceBad;               ///< Unmatched brace.
    COLORREF findMatch;              ///< Search matches.
    COLORREF wordMatch;              ///< Other occurrences of the selected word.
    COLORREF symbol;                 ///< Shown spaces, tabs, line ends and invisible characters.
    COLORREF indentGuide;            ///< Indent guides, when shown.
};

namespace Theme
{
    /**
     * @brief Sets the mode at startup, before the first window exists.
     *
     * Also opts the process into dark popup menus where Windows allows it.
     */
    void Initialize(ThemeMode mode);

    /// @brief The mode the user chose.
    [[nodiscard]] ThemeMode Mode() noexcept;

    /**
     * @brief Changes the mode.
     *
     * @return @c true if the effective appearance changed; the windows must
     *         then be re-themed (MainWindow does that for all of them).
     */
    bool SetMode(ThemeMode mode);

    /**
     * @brief Re-reads the Windows app mode, high contrast and system colours.
     *
     * Call on @c WM_SETTINGCHANGE and @c WM_SYSCOLORCHANGE.
     *
     * @return @c true if the effective appearance or a colour changed.
     */
    bool Update();

    /// @brief @c true if ClipWatch currently draws dark. Safe on any thread.
    [[nodiscard]] bool IsDark() noexcept;

    /// @brief The current colours; UI thread only.
    [[nodiscard]] const Palette& Colors() noexcept;

    /// @brief A solid brush of @p colour, owned by the theme; never delete it.
    [[nodiscard]] HBRUSH Brush(COLORREF colour);

    /// @brief "system", "light" or "dark", as stored in the settings file.
    [[nodiscard]] const char* ModeName(ThemeMode mode) noexcept;

    /// @brief The mode for a stored name; @p fallback for anything else.
    [[nodiscard]] ThemeMode ModeFromName(std::string_view name, ThemeMode fallback) noexcept;

    /// @brief @c true if a @c WM_SETTINGCHANGE is about the app mode.
    [[nodiscard]] bool IsColorSetChange(LPARAM lParam) noexcept;

    /**
     * @brief Title bar and popup menus of a top level window or dialog.
     *
     * Repaints the frame, so it can be called again after a switch.
     */
    void ApplyToTopLevel(HWND hwnd);

    /**
     * @brief Visual style of a control: scroll bars, buttons, edits, list
     *        views (with their header) and tooltips.
     */
    void ApplyToControl(HWND hwnd);

    /// @brief ApplyToTopLevel for a dialog and ApplyToControl for all its controls.
    void ApplyToDialog(HWND dialog);

    /**
     * @brief Colours for @c WM_CTLCOLORDLG, @c WM_CTLCOLORSTATIC,
     *        @c WM_CTLCOLORBTN and @c WM_CTLCOLOREDIT in dark mode.
     *
     * @param[out] result The brush to return from the window procedure.
     * @return @c false in light mode, where the defaults are right.
     */
    bool HandleCtlColor(UINT message, WPARAM wParam, LRESULT& result);

    /**
     * @brief Group headings of a list view in dark mode.
     *
     * Windows draws them in a dark blue that is unreadable on a dark
     * background. Call from the parent's @c WM_NOTIFY; a dialog procedure
     * returns @p result through @c DWLP_MSGRESULT.
     *
     * @return @c true if @p lParam was a list view's @c NM_CUSTOMDRAW that
     *         was handled; @c false in light mode.
     */
    bool HandleListViewCustomDraw(LPARAM lParam, LRESULT& result);

    /**
     * @brief Paints the menu bar of @p hwnd dark.
     *
     * Call first in the window procedure; handles the undocumented
     * @c WM_UAHDRAWMENU and @c WM_UAHDRAWMENUITEM and the light line
     * Windows draws below the menu bar on @c WM_NCPAINT and @c WM_NCACTIVATE.
     *
     * @param[out] result Value to return if the message was handled.
     * @return @c true if the message was handled.
     */
    bool HandleMenuBar(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result);
}
