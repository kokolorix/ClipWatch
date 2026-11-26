/**
 * @file ClipboardHistory.h
 * @brief Back and forward through the clipboard history of Windows (Win+V).
 *
 * Uses Windows.ApplicationModel.DataTransfer.Clipboard through C++/WinRT
 * (Windows 10 1809 and later). A step makes the chosen history entry the
 * current clipboard content again, as choosing it in the Win+V panel does;
 * the windows that follow the clipboard then show it like any other change,
 * with all their views (text, images, RTF, files).
 *
 * While the user steps through the history, the order of the entries is
 * kept from the first step on, so a series of steps walks the list as it
 * was, even if Windows moves the chosen entry to the front. A clipboard
 * change from elsewhere, or a new entry, starts the next series at the
 * newest entry again.
 *
 * Everything runs on the UI thread: the asynchronous calls resume in the
 * thread's single-threaded apartment, which the message loop keeps going.
 */

#pragma once

#include <windows.h>
#include <cstddef>
#include <functional>
#include <string>

namespace ClipboardHistory
{
    /// @brief What a step came to.
    enum class Status
    {
        Shown,         ///< The entry at @c position is the clipboard content now.
        AtEnd,         ///< No older or newer entry; nothing changed.
        Empty,         ///< The history has no entries.
        Disabled,      ///< Clipboard history is turned off in the Windows settings.
        AccessDenied,  ///< Windows refused access, e.g. by group policy.
        Unsupported,   ///< Windows older than 10 1809: no clipboard history API.
        Failed,        ///< Any other error; see @c detail.
    };

    /// @brief Outcome of Step, passed to its callback.
    struct Result
    {
        Status       status = Status::Failed;
        std::size_t  position = 0;  ///< 1-based, 1 = newest; valid for Shown and AtEnd.
        std::size_t  count = 0;     ///< Entries in the history; valid for Shown and AtEnd.
        std::wstring detail;        ///< Error text for Failed, for the log.
    };

    /// @brief Called on the UI thread once a step is done.
    using Callback = std::function<void(const Result&)>;

    /**
     * @brief Moves through the history and puts the entry on the clipboard.
     *
     * Asynchronous: returns at once. Steps requested while one is still
     * running are added up and done together, so a held key does not queue
     * a long series of clipboard changes; only the last callback is called.
     *
     * @param steps Positive: older entries (Back); negative: newer (Forward).
     * @param done  Gets the result; may find its window closed by then.
     */
    void Step(int steps, Callback done);

    /**
     * @brief To be called on every @c WM_CLIPBOARDUPDATE.
     *
     * @return @c true if the change is the one the last step caused, so a
     *         window may keep showing the history position; @c false for a
     *         change from elsewhere, which also ends the current series.
     */
    bool NoteClipboardChange();

    /**
     * @brief @c true if clipboard history is on in the Windows settings.
     *
     * @c false also where Windows has no clipboard history.
     */
    [[nodiscard]] bool IsEnabled() noexcept;

    /// @brief Opens Settings > System > Clipboard, where the history is turned on.
    void OpenSettings(HWND owner);
}
