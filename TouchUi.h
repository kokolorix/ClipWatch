/**
 * @file TouchUi.h
 * @brief Shared pieces of the surfaces made for the finger: the menu panel
 *        and flyouts (TouchMenu.h) and the settings page (SettingsPage.h).
 *
 * Sizes are given at 96 DPI and scaled with the window's DPI. The glyphs
 * come from the system icon font, Segoe Fluent Icons (Windows 11) or Segoe
 * MDL2 Assets (Windows 10), as those of the toolbar.
 *
 * Both surfaces scroll the same way: the mouse wheel, and a finger that
 * moves more than a few pixels (DragScroll); a finger that stays is a tap.
 */

#pragma once

#include "Theme.h"
#include <windows.h>
#include <string>
#include <string_view>

namespace TouchUi
{
    /// Glyphs of the icon font used by the touch surfaces.
    namespace Glyph
    {
        constexpr wchar_t GlobalNav    = L'\xE700';  ///< The "hamburger".
        constexpr wchar_t Tablet       = L'\xE70A';
        constexpr wchar_t ChevronDown  = L'\xE70D';
        constexpr wchar_t ChevronUp    = L'\xE70E';
        constexpr wchar_t Edit         = L'\xE70F';
        constexpr wchar_t More         = L'\xE712';
        constexpr wchar_t Settings     = L'\xE713';
        constexpr wchar_t Search       = L'\xE721';
        constexpr wchar_t Back         = L'\xE72B';
        constexpr wchar_t Refresh      = L'\xE72C';
        constexpr wchar_t CheckMark    = L'\xE73E';
        constexpr wchar_t ReturnKey    = L'\xE751';
        constexpr wchar_t Keyboard     = L'\xE765';
        constexpr wchar_t ChevronRight = L'\xE76C';
        constexpr wchar_t Globe        = L'\xE774';
        constexpr wchar_t Color        = L'\xE790';
        constexpr wchar_t View         = L'\xE890';
        constexpr wchar_t Help         = L'\xE897';
        constexpr wchar_t Document     = L'\xE8A5';
        constexpr wchar_t Copy         = L'\xE8C8';
        constexpr wchar_t PowerButton  = L'\xE7E8';
        constexpr wchar_t BulletedList = L'\xE8FD';
        constexpr wchar_t Code         = L'\xE943';
        constexpr wchar_t Info         = L'\xE946';
    }

    /// @brief @p value at 96 DPI for @p dpi.
    [[nodiscard]] int Scale(int value, UINT dpi) noexcept;

    /**
     * @brief The user interface font (the message font of Windows, Segoe UI) at a given size.
     *
     * @param dpi      DPI of the window.
     * @param pixels96 Height of the characters at 96 DPI, in pixels.
     * @param weight   E.g. @c FW_NORMAL or @c FW_SEMIBOLD.
     * @return The font; the caller deletes it.
     */
    [[nodiscard]] HFONT CreateTextFont(UINT dpi, int pixels96, int weight = FW_NORMAL);

    /// @brief The icon font at @p pixels96; @c nullptr if neither icon font is installed. The caller deletes it.
    [[nodiscard]] HFONT CreateIconFont(UINT dpi, int pixels96);

    /// @brief The text of a menu item, split as the menu shows it.
    struct MenuText
    {
        std::wstring label;     ///< Without the & marks of the access keys.
        std::wstring shortcut;  ///< What follows the tab, e.g. "Ctrl+C"; may be empty.
    };

    /// @brief Splits @p text at the tab and removes the access key marks ("&&" stays one "&").
    [[nodiscard]] MenuText SplitMenuText(std::wstring_view text);

    /// @brief The text of the item at @p position of @p menu, split; empty for a separator.
    [[nodiscard]] MenuText ReadMenuText(HMENU menu, UINT position);

    /// @brief The text of the item with the command @p command anywhere in @p menu, split.
    [[nodiscard]] MenuText ReadMenuTextByCommand(HMENU menu, UINT command);

    /// @brief The submenu of @p menu (or of one of its submenus) that holds @p command directly; @c nullptr if none.
    [[nodiscard]] HMENU FindSubMenuWith(HMENU menu, UINT command) noexcept;

    /// @brief @c true if the item with the command @p command is checked.
    [[nodiscard]] bool IsChecked(HMENU menu, UINT command) noexcept;

    /// @brief @c true if the item with the command @p command can be chosen: it exists and is not greyed.
    [[nodiscard]] bool IsEnabled(HMENU menu, UINT command) noexcept;

    /// @brief Mixes @p percent of @p over into @p base.
    [[nodiscard]] COLORREF Blend(COLORREF base, COLORREF over, int percent) noexcept;

    /// @brief Fills @p rect with rounded corners of @p radius.
    void FillRounded(HDC hdc, const RECT& rect, int radius, COLORREF colour);

    /// @brief Draws a one pixel outline with rounded corners.
    void FrameRounded(HDC hdc, const RECT& rect, int radius, COLORREF colour);

    /// @brief Draws @p glyph of @p iconFont centred in @p rect; nothing without the font.
    void DrawGlyph(HDC hdc, HFONT iconFont, wchar_t glyph, const RECT& rect, COLORREF colour);

    /**
     * @brief Draws a toggle switch as Windows 11 does: a pill with a knob, filled with the accent while on.
     *
     * @param hdc     Where to draw.
     * @param rect    The switch, about 40 x 20 pixels at 96 DPI.
     * @param on      Its state.
     * @param enabled Greyed if @c false.
     * @param back    The colour around it, for the knob's hole while off.
     */
    void DrawToggle(HDC hdc, const RECT& rect, bool on, bool enabled, COLORREF back);

    /// @brief Draws a radio button (a circle, with a dot while chosen) into @p rect, a square.
    void DrawRadio(HDC hdc, const RECT& rect, bool on, bool enabled, COLORREF back);

    /// @brief @c true if the pointer of a @c WM_POINTER... message is a finger.
    [[nodiscard]] bool IsTouchPointer(WPARAM wParam) noexcept;

    /// @brief The position of a @c WM_POINTER... message in client coordinates of @p hwnd.
    [[nodiscard]] POINT PointerClientPoint(HWND hwnd, LPARAM lParam) noexcept;

    /**
     * @brief Tells a tap from a finger that scrolls, and follows the scrolling.
     *
     * Begin at the touch, Move for each move (it returns @c true while the
     * finger scrolls and gives the new offset), End when the finger leaves:
     * @c true if it was a tap.
     */
    class DragScroll
    {
    public:
        /// @brief The finger touched at @p point (client); @p offset is the current scroll offset.
        void Begin(POINT point, int offset) noexcept;

        /**
         * @brief The finger moved to @p point.
         *
         * @param point  Client coordinates.
         * @param slop   Distance that makes a move a scroll, in pixels.
         * @param offset Receives the new scroll offset while scrolling (not clamped).
         * @return @c true while scrolling.
         */
        bool Move(POINT point, int slop, int& offset) noexcept;

        /// @brief The finger left; @c true if it was a tap rather than a scroll.
        bool End() noexcept;

        /// @brief @c true between Begin and End.
        [[nodiscard]] bool Active() const noexcept { return m_active; }

        /// @brief @c true once the finger moved far enough to scroll.
        [[nodiscard]] bool Scrolling() const noexcept { return m_scrolling; }

    private:
        bool  m_active = false;
        bool  m_scrolling = false;
        POINT m_start{};
        int   m_startOffset = 0;
    };
}
