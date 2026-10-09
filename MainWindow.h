/**
 * @file MainWindow.h
 * @brief Top level ClipWatch window: toolbar, content and clipboard logic.
 *
 * Any number of these windows can be open; the application ends when the
 * last one is closed. Each window
 *
 * - shows the clipboard content in a ContentWindow below a toolbar,
 * - follows clipboard changes while "Monitor clipboard" is on and keeps
 *   its content while it is off,
 * - copies the selected text or image part. Copying first switches the
 *   window's monitoring off, so it keeps showing the source. If another
 *   window still follows the clipboard, that one shows the copy; otherwise a
 *   new window opens, slightly offset, to show it.
 *
 * Commands: Monitor clipboard (Ctrl+M), New window (Ctrl+N), Copy (Ctrl+C),
 * Select all (Ctrl+A), Close window (Ctrl+W), Format JSON, XML and CSV
 * (Ctrl+Shift+F), Word wrap (Alt+Z), and the Language menu.
 *
 * Format and Word wrap are remembered: each change is saved to the
 * settings file at once, and new windows start with the last choice.
 */

#pragma once

#include "FileInspector.h"
#include "WindowState.h"
#include <windows.h>
#include <commctrl.h>
#include <cstddef>
#include <stop_token>
#include <string>
#include <vector>

class ContentWindow;

/**
 * @brief One top level window; owned by its window handle.
 */
class MainWindow
{
public:
    /// @brief Registers the window class; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates and shows a window.
     *
     * @param state       Geometry to use; @c nullptr for the system default.
     * @param showCommand Show command, e.g. the one passed to @c wWinMain.
     * @return The window, or @c nullptr on failure.
     */
    static HWND Create(const WindowState* state, int showCommand);

    /**
     * @brief Opens a new window, offset from @p source by a title bar height.
     *
     * @param source Window the new one is placed relative to.
     * @return The window, or @c nullptr on failure.
     */
    static HWND CreateNear(HWND source);

    /// @brief Closes all windows, which ends the application.
    static void CloseAll();

    /// @brief View settings new windows start with, e.g. as loaded at startup.
    static void SetViewSettings(const ViewSettings& settings) noexcept { s_settings = settings; }

private:
    explicit MainWindow(HWND hwnd) noexcept : m_hwnd(hwnd) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    bool OnCreate();
    void OnDestroy();
    void OnCommand(int id);
    void LayoutChildren();
    void CreateToolbar();
    void UpdateTitle();

    void SetMonitoring(bool monitoring);
    void RememberViewSettings();
    void SyncCommandState();
    void CopySelection();

    /// @brief Another window that follows the clipboard, or @c nullptr.
    [[nodiscard]] static MainWindow* FindMonitoringWindow(const MainWindow* except) noexcept;

    bool ReadClipboardContent(bool resetScroll);
    void RefreshFromClipboard(bool resetScroll);
    void StartFileInspection(ClipboardFiles files);

    HWND            m_hwnd = nullptr;
    HWND            m_toolbar = nullptr;
    HWND            m_contentWindow = nullptr;
    ContentWindow*  m_content = nullptr;
    HIMAGELIST      m_images = nullptr;          ///< Toolbar glyphs.
    HIMAGELIST      m_disabledImages = nullptr;  ///< Toolbar glyphs, greyed.
    int             m_number = 0;                ///< 1 for the first window, 2 for the next, ...

    bool            m_monitoring = true;         ///< Follows clipboard changes.
    bool            m_formatting = true;         ///< JSON/XML re-indented, CSV as table.
    bool            m_wordWrap = true;           ///< Long lines wrap at the window width.
    bool            m_hasSelection = false;      ///< Mirrors the content's selection state.
    std::wstring    m_clipboardText;             ///< Text read last, for the log.
    std::size_t     m_fileBlocksStart = 0;       ///< First block of the file section.
    std::stop_source m_inspectionStop;           ///< Cancels the running file inspection.
    unsigned        m_inspectionGeneration = 0;  ///< Identifies the latest file inspection.
    int             m_clipboardRetries = 0;      ///< Failed attempts to open the clipboard.

    static std::vector<MainWindow*> s_windows;   ///< All open windows, in creation order.
    static int s_nextNumber;                     ///< Number of the next window.
    static ViewSettings s_settings;              ///< Settings of the next window.
};
