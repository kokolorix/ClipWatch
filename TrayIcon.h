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
 *
 * The same window receives SingleInstance::ActivateMessage from a second
 * start of ClipWatch and then shows all windows (MainWindow::ShowAll), and
 * the global hotkey (GlobalHotkey.h): it shows the windows, or hides them
 * if a ClipWatch window is in front.
 *
 * While all windows are hidden and one of them follows the clipboard, a
 * change of the clipboard is reported in a balloon at the icon: what kind
 * of content it is (text, image, files) and how to get the windows back.
 * A click on the balloon shows them. The window listens to the clipboard
 * itself, so several hidden windows give one balloon; changes coming in
 * quick succession are merged, and ClipWatch's own copies are left out.
 * The text never contains clipboard content, only its kind, so nothing
 * private ends up in the Windows notification history.
 *
 * The update check (Updater.h) reports a newer build in a balloon too; a
 * click on that one opens the update dialog. While a newer build is known,
 * the menu of the icon offers "Update to ..." as well.
 */

#pragma once

#include <windows.h>
#include <string>

/**
 * @brief The application's tray icon; one per process.
 */
class TrayIcon
{
public:
    /// Window class of the hidden window that owns the icon; found by SingleInstance.
    static constexpr wchar_t kClassName[] = L"CLIPWATCH_TRAY";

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

    /// @brief @c true once the icon's window exists, i.e. hidden windows can be shown again.
    [[nodiscard]] static bool IsAvailable() noexcept { return s_hwnd != nullptr; }

    /// @brief The icon's hidden window, which the global hotkey is registered for; or @c nullptr.
    [[nodiscard]] static HWND Window() noexcept { return s_hwnd; }

    /// @brief Switches the clipboard balloons on or off (ViewSettings::trayNotifications).
    static void SetNotifications(bool enabled) noexcept { s_notifications = enabled; }

    /// @brief Reports a newer build of ClipWatch; a click on the balloon opens the update dialog.
    static void ShowUpdateBalloon(const std::wstring& title, const std::wstring& text);

    /// @brief Removes a balloon still on the screen, e.g. once the windows are shown.
    static void DismissBalloon() noexcept;

    /// @brief Shows or hides all windows, as a click on the icon does.
    static void ToggleWindows();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static bool AddIcon();
    static void ShowMenu(POINT screen);
    static void OnHotkey();
    static void OnClipboardChanged();
    static void ShowBalloon(const std::wstring& title, const std::wstring& text);

    static HWND      s_hwnd;
    static HINSTANCE s_instance;
    static UINT      s_taskbarCreated;  ///< Registered "TaskbarCreated" message.
    static bool      s_notifications;   ///< Clipboard balloons wanted.
    static bool      s_balloonShown;    ///< A balloon may still be on the screen.
    static bool      s_updateBalloon;   ///< The balloon on the screen reports an update.
    static HICON     s_balloonIcon;     ///< Large icon of the balloons; kept, the shell reads it later.
};
