/**
 * @file GlobalHotkey.h
 * @brief System wide key combination that shows or hides the ClipWatch windows.
 *
 * The hotkey is registered for the tray icon's window (TrayIcon), which
 * lives as long as the process; @c WM_HOTKEY there shows the windows and
 * brings them to the front, or hides them if ClipWatch already is in front.
 *
 * It is stored readably in the settings file, e.g. @c "Win+Shift+V"
 * (ViewSettings::hotkey), and changed in File > Global hotkey (ShowDialog).
 * A combination another application already holds cannot be registered; the
 * dialog says so and keeps the old one.
 */

#pragma once

#include <windows.h>
#include <string>
#include <string_view>

/**
 * @brief A key with modifiers as @c RegisterHotKey takes them.
 */
struct Hotkey
{
    UINT modifiers = MOD_WIN | MOD_SHIFT;  ///< @c MOD_ALT, @c MOD_CONTROL, @c MOD_SHIFT, @c MOD_WIN.
    UINT key = 'V';                        ///< Virtual key code; 0 for none.
    bool enabled = true;                   ///< Registered at all.

    [[nodiscard]] bool HasKey() const noexcept { return key != 0; }
    [[nodiscard]] bool operator==(const Hotkey&) const noexcept = default;
};

namespace GlobalHotkey
{
    /// Identifier passed to @c RegisterHotKey, in @c WM_HOTKEY's @c wParam.
    constexpr int kId = 1;

    /**
     * @brief Text of the combination, e.g. "Win+Ctrl+Alt+Shift+F12" or "Ctrl+Alt+#186".
     *
     * Language independent (no @c GetKeyNameText), so the settings file reads
     * the same everywhere; ignores @c enabled.
     */
    [[nodiscard]] std::wstring Format(const Hotkey& hotkey);

    /**
     * @brief Parses the text written by Format; case and spaces do not matter.
     *
     * @param      text   E.g. "win + shift + v".
     * @param[out] hotkey Receives modifiers and key on success; @c enabled is kept.
     * @return @c false for an unknown key or modifier.
     */
    bool Parse(std::wstring_view text, Hotkey& hotkey);

    /**
     * @brief Registers @p hotkey for @p owner, replacing the current one.
     *
     * On failure the previous registration is restored, so a conflict
     * leaves the working hotkey in place. A disabled hotkey only unregisters.
     *
     * @return @c true if @p hotkey is now in effect.
     */
    bool Apply(HWND owner, const Hotkey& hotkey);

    /// @brief Removes the registration; call before @p owner is destroyed.
    void Unregister(HWND owner) noexcept;

    /// @brief The combination in effect, if any.
    [[nodiscard]] bool IsRegistered() noexcept;

    /// @brief The combination last applied; registered only if IsRegistered().
    [[nodiscard]] const Hotkey& Current() noexcept;

    /**
     * @brief Dialog to change the hotkey; registers the new one on OK.
     *
     * @param         parent Owner of the dialog.
     * @param         owner  Window the hotkey is registered for (the tray window).
     * @param[in,out] hotkey The current setting; the new one after OK.
     * @return @c true after OK with a changed setting, which the caller saves.
     */
    bool ShowDialog(HWND parent, HWND owner, Hotkey& hotkey);
}
