/**
 * @file TrayIcon.h
 * @brief Notification area icon that shows and hides the ClipWatch windows.
 *
 * - Left click (or Enter / Space with the keyboard): hides all windows if
 *   one of them is visible, otherwise shows them all again and activates the
 *   one that was on top. Hidden windows keep following the clipboard.
 * - Right click: menu with "Show ClipWatch" / "Hide ClipWatch" and "Exit".
 *
 * The icon belongs to a hidden top level window of its own, so it outlives
 * any single ClipWatch window. A message-only window would not do: it does
 * not get the "TaskbarCreated" broadcast, after which the icon is added
 * again when Explorer was restarted.
 */

#pragma once

#include <windows.h>

/**
 * @brief The application's tray icon; one per process.
 */
class TrayIcon
{
public:
    /**
     * @brief Creates the hidden window and adds the icon.
     *
     * @param instance Module instance; the icon is IDI_CLIPWATCH in the small size.
     * @return @c false if the window could not be created. A missing
     *         notification area (no Explorer) is no error: the icon is added
     *         when the taskbar appears.
     */
    static bool Create(HINSTANCE instance);

    /// @brief Removes the icon and destroys the window.
    static void Destroy() noexcept;

    /// @brief Shows or hides all windows, as a click on the icon does.
    static void ToggleWindows();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static bool AddIcon();
    static void ShowMenu(POINT screen);

    static HWND      s_hwnd;
    static HINSTANCE s_instance;
    static UINT      s_taskbarCreated;  ///< Registered "TaskbarCreated" message.
};
