/**
 * @file SettingsPage.h
 * @brief The settings of ClipWatch as a page in the style of the Windows 11
 *        settings: cards with switches, choices that unfold, and actions.
 *
 * Opened with File > Settings (Ctrl+,), the Settings button of the touch
 * toolbar or the last row of the menu panel. The page covers the client area
 * of its window, with a back button at the top left, as the settings of the
 * Windows calculator do; Esc, Backspace, Alt+Left and the back button of
 * the mouse close it too. It scrolls with the wheel, the keys and the finger.
 *
 * The page holds no state of its own: every card stands for commands of the
 * window's menu. It shows what the menu shows (checked, greyed, the text of
 * the chosen item) and sends the menu's commands to the window, which keeps
 * the menu up to date (MainWindow::SyncCommandState) and saves the settings
 * as before. So the menu bar, the menu panel and the page always agree.
 *
 * Shortcuts pressed while the page is active go to the window too.
 */

#pragma once

#include <windows.h>

namespace SettingsPage
{
    /**
     * @brief Shows the settings page of @p owner, creating it if needed.
     *
     * @param owner The main window: the page covers its client area and sends it the commands.
     * @param page  The page shown before, or @c nullptr; reused if it still exists.
     * @param menu  The window's menu, attached or not (touch mode); read for the state of the cards.
     * @return The page, or @c nullptr if it could not be created.
     */
    HWND Show(HWND owner, HWND page, HMENU menu);

    /// @brief Follows the owner's client area after the owner moved or changed size; nothing for @c nullptr.
    void Place(HWND page);

    /// @brief Shows the current state of the menu again, e.g. after a theme switch; nothing for @c nullptr.
    void Refresh(HWND page);

    /// @brief Closes the page; nothing for @c nullptr.
    void Close(HWND page);
}
