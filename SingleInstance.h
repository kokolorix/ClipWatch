/**
 * @file SingleInstance.h
 * @brief Detection of a ClipWatch already running in this session.
 *
 * Every process holds a named mutex in the session namespace, whether
 * "Allow only one instance" (ViewSettings::singleInstance) is on or not: so
 * a later start with the option on also finds an instance that was started
 * while it was off. A start that finds the mutex and has the option on asks
 * the running instance to show its windows (MainWindow::ShowAll
 * on ActivateMessage, see TrayIcon) and ends.
 */

#pragma once

#include <windows.h>

namespace SingleInstance
{
    /**
     * @brief Creates or opens the instance mutex; call once at startup.
     *
     * @return @c true if no other ClipWatch runs in this session.
     */
    bool Register();

    /// @brief Releases the mutex; call at shutdown.
    void Unregister() noexcept;

    /**
     * @brief Asks the running instance to show its windows and bring them to the front.
     *
     * Waits a moment for an instance that is just starting and has not yet
     * created its tray window.
     *
     * @return @c true if the request was delivered.
     */
    bool ActivateRunning();

    /// @brief Registered message the tray window of the running instance receives.
    [[nodiscard]] UINT ActivateMessage() noexcept;
}
