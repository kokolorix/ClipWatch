/**
 * @file TouchMenu.h
 * @brief Menus for the finger: the menu panel that replaces the menu bar in
 *        touch mode, and flyouts in place of drop-down and context menus.
 *
 * Both show an ordinary @c HMENU, the window's own menu bar or a popup menu
 * built for the occasion, with rows of 44 to 48 pixels (at 96 DPI) instead
 * of the small items of a Windows menu:
 *
 * - the panel (ShowPanel) slides in from the left over the window, as the
 *   navigation pane of the Windows calculator: the menus of the menu bar as
 *   rows with an icon, fixed items (Settings, Exit) at the bottom, always in
 *   reach however long a menu is. A row with a
 *   submenu opens it in place, its header leads back; a tap on the header's
 *   menu button closes the panel;
 * - a flyout (ShowFlyout, TrackPopup) opens below or above a button or at
 *   a point, as a menu would, and shows submenus in place too.
 *
 * Checked items have a check mark, radio items a dot, greyed items cannot be
 * chosen. A finger that moves scrolls a long list; the wheel scrolls too;
 * the keys work as in a menu (arrows, Enter, Esc, Left for back).
 *
 * Like @c TrackPopupMenu with @c TPM_RETURNCMD, the calls are modal and
 * return the chosen command, 0 if none was chosen: Esc, a click or tap
 * elsewhere, or another window activated.
 *
 * TrackPopup is the replacement for @c TrackPopupMenu at the places that
 * show context menus: in touch mode (SetTouchMode) it shows a flyout, else
 * the Windows menu as before.
 */

#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace TouchMenu
{
    /// @brief Switches TrackPopup between flyouts (@c true) and Windows menus; set by MainWindow.
    void SetTouchMode(bool touch) noexcept;

    /// @brief @c true while ClipWatch is in touch mode.
    [[nodiscard]] bool TouchMode() noexcept;

    /// @brief What the menu panel shows besides the menu bar.
    struct PanelOptions
    {
        std::wstring          title;          ///< Beside the menu button in the header, e.g. "ClipWatch".
        std::vector<wchar_t>  glyphs;         ///< Icon of each menu of the menu bar, in their order; 0 for none.
        /// @brief A row fixed at the bottom, below the menus, e.g. Settings or Exit.
        struct FixedRow
        {
            UINT         command = 0;
            std::wstring text;
            wchar_t      glyph = 0;
        };
        std::vector<FixedRow> footer;         ///< The fixed rows, top to bottom; they never scroll away.
        RECT                  anchor{};       ///< The button that opened the panel, screen coordinates; see ClosedOnAnchor.
    };

    /**
     * @brief Shows the menus of @p bar in a panel on the left of @p owner's client area.
     *
     * @param bar     The menu bar; its menus are the first rows.
     * @param owner   The window; the panel covers the left of its client area, at most 320 pixels at 96 DPI wide.
     * @param options Title, icons and the fixed row.
     * @return The chosen command, 0 for none.
     */
    UINT ShowPanel(HMENU bar, HWND owner, const PanelOptions& options);

    /**
     * @brief Shows @p menu as a flyout at a button.
     *
     * @param menu   The items; submenus open in place.
     * @param owner  The window it belongs to.
     * @param anchor The button, screen coordinates: the flyout opens below it, or above if there is no room.
     * @param above  Open above the anchor if there is room.
     * @return The chosen command, 0 for none.
     */
    UINT ShowFlyout(HMENU menu, HWND owner, const RECT& anchor, bool above = false);

    /**
     * @brief @c TrackPopupMenu, or a flyout at the point in touch mode.
     *
     * @param menu   The items.
     * @param flags  As for @c TrackPopupMenu; must contain @c TPM_RETURNCMD. In touch mode only
     *               @c TPM_BOTTOMALIGN (open above) and @c TPM_RIGHTALIGN are heeded.
     * @param x      Screen coordinates of the point.
     * @param y      Screen coordinates of the point.
     * @param owner  The window it belongs to.
     * @return The chosen command, 0 for none.
     */
    UINT TrackPopup(HMENU menu, UINT flags, int x, int y, HWND owner);

    /**
     * @brief @c true once if the last flyout or panel was closed by a tap on @p anchor.
     *
     * The tap that closes a flyout also reaches the button below it; the
     * button asks this, so that a second tap on it closes its flyout instead
     * of opening it again.
     */
    [[nodiscard]] bool ClosedOnAnchor(const RECT& anchor) noexcept;

    /// @brief @c true while a flyout or panel of @p owner is open; its title bar then stays active.
    [[nodiscard]] bool IsOpenFor(HWND owner) noexcept;
}
