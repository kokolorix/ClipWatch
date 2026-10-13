/**
 * @file MainWindow.h
 * @brief Top level ClipWatch window: toolbar, content and clipboard logic.
 *
 * Any number of these windows can be open; the application ends when the
 * last one is closed. Each window
 *
 * - shows the clipboard content in a ContentWindow below a toolbar; a
 *   single text or code block (the clipboard text, one text file) goes to a
 *   CodeWindow (Scintilla) instead, below what else there is to show,
 * - follows clipboard changes while "Monitor clipboard" is on and keeps
 *   its content while it is off,
 * - copies the selected text or image part. Copying first switches the
 *   window's monitoring off, so it keeps showing the source. If another
 *   window still follows the clipboard, that one shows the copy; otherwise a
 *   new window opens, slightly offset, to show it.
 *
 * - saves the clipboard content to a file (File menu, Ctrl+S) and then puts
 *   that file on the clipboard as Explorer's Copy would, ready to be pasted
 *   into a folder, a mail or a chat. As with Copy, the window's monitoring
 *   is switched off, and another window (a new one if needed) shows the file,
 *   When the clipboard holds files, Save makes a copy instead: Save As for
 *   one file, a folder to copy into for a folder or several items,
 * - opens the folder of the files on the clipboard in Explorer, with the
 *   files selected (File menu, Ctrl+E).
 *
 * Commands: Monitor clipboard (Ctrl+M), New window (Ctrl+N), Copy (Ctrl+C),
 * Select all (Ctrl+A), Close window (Ctrl+W), Format JSON, XML and CSV
 * (Ctrl+Shift+F), Word wrap (Alt+Z), Minimap, the Language menu, and for
 * the CodeWindow Find (Ctrl+F, F3, Shift+F3), Fold all (Alt+0), Unfold
 * all (Alt+Shift+0) and Zoom in, out and reset (Ctrl++, Ctrl+-, Ctrl+0;
 * the reset item shows the current factor).
 *
 * The toolbar also folds whole nesting levels of the CodeWindow (buttons 1
 * to 5, Alt+1 to Alt+5; pressed means folded), and its text labels can be
 * hidden for a compact toolbar (View menu or right-click on the toolbar).
 *
 * All windows can be hidden and shown again together (HideAll, ShowAll),
 * which the tray icon does (TrayIcon.h).
 *
 * View > Theme switches between light and dark, or follows the Windows app
 * mode, also while running (Theme.h).
 *
 * Format, Word wrap, Minimap, the folded levels, the toolbar labels, the theme and the
 * zoom (also when changed with Ctrl+wheel) are remembered: each change is saved to the settings file at once, and new
 * windows start with the last choice.
 */

#pragma once

#include "FileInspector.h"
#include "WindowState.h"
#include <windows.h>
#include <commctrl.h>
#include <cstddef>
#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

class CodeWindow;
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

    /// @brief @c true if a window is on the screen: visible and not minimized.
    [[nodiscard]] static bool AnyWindowShown() noexcept;

    /// @brief Hides all windows (taskbar buttons too); they keep following the clipboard.
    static void HideAll();

    /**
     * @brief Shows all windows again, minimized ones restored, and activates
     *        the one that was on top when they were hidden.
     */
    static void ShowAll();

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
    void ApplyToolbarLabels();
    void UpdateToolbarImages();

    /**
     * @brief Applies the current Theme to this window.
     *
     * @param switched @c false right after creation (only frame, scroll bars
     *                 and tooltips need it); @c true after a switch between
     *                 light and dark, which also restyles the code view, the
     *                 toolbar glyphs and re-reads the clipboard.
     */
    void ApplyTheme(bool switched);

    /// @brief ApplyTheme(true) for every window.
    static void ApplyThemeToAll();
    void SetFoldedLevels(unsigned levels);
    void UpdateTitle();

    void SetMonitoring(bool monitoring);
    void RememberViewSettings();
    void SyncCommandState();
    void CopySelection();
    void SaveClipboardToFile();
    void SaveClipboardFilesAs(const ClipboardFiles& files);
    void PutSavedFilesOnClipboard(const std::vector<std::filesystem::path>& paths);
    void ShowNewClipboardContent();
    void OpenClipboardFilesFolder();
    void SelectAll();
    void UpdateCodePane();
    [[nodiscard]] bool CodeShown() const noexcept { return m_codeShown; }

    /// @brief Another window that follows the clipboard, or @c nullptr.
    [[nodiscard]] static MainWindow* FindMonitoringWindow(const MainWindow* except) noexcept;

    /// @brief The visible window highest in the z-order, a minimized one only if no other; or @c nullptr.
    [[nodiscard]] static HWND TopWindow() noexcept;

    bool ReadClipboardContent(bool resetScroll);
    void RefreshFromClipboard(bool resetScroll);
    void StartFileInspection(ClipboardFiles files);

    HWND            m_hwnd = nullptr;
    HWND            m_toolbar = nullptr;
    HWND            m_contentWindow = nullptr;
    ContentWindow*  m_content = nullptr;
    HWND            m_codeWindow = nullptr;
    CodeWindow*     m_code = nullptr;            ///< Scintilla view; @c nullptr if it failed.
    bool            m_codeShown = false;         ///< The CodeWindow shows a block.
    HIMAGELIST      m_images = nullptr;          ///< Toolbar glyphs.
    HIMAGELIST      m_disabledImages = nullptr;  ///< Toolbar glyphs, greyed.
    int             m_number = 0;                ///< 1 for the first window, 2 for the next, ...

    bool            m_monitoring = true;         ///< Follows clipboard changes.
    bool            m_formatting = true;         ///< JSON/XML re-indented, CSV as table.
    bool            m_wordWrap = true;           ///< Long lines wrap at the window width.
    bool            m_miniMap = true;            ///< The CodeWindow shows its minimap.
    bool            m_toolbarLabels = true;      ///< The toolbar buttons show their text.
    unsigned        m_foldedLevels = 0;          ///< Folded nesting levels, see CodeWindow::SetFoldedLevels.
    int             m_zoom = 0;                  ///< Zoom of the CodeWindow in points, see CodeWindow::SetZoom.
    bool            m_hasSelection = false;      ///< Mirrors the content's selection state.
    bool            m_codeHasSelection = false;  ///< Mirrors the CodeWindow's selection state.
    std::wstring    m_clipboardText;             ///< Text read last, for the log.
    std::size_t     m_fileBlocksStart = 0;       ///< First block of the file section.
    std::stop_source m_inspectionStop;           ///< Cancels the running file inspection.
    unsigned        m_inspectionGeneration = 0;  ///< Identifies the latest file inspection.
    int             m_clipboardRetries = 0;      ///< Failed attempts to open the clipboard.

    static std::vector<MainWindow*> s_windows;   ///< All open windows, in creation order.
    static HWND s_topBeforeHiding;               ///< Activated again by ShowAll.
    static int s_nextNumber;                     ///< Number of the next window.
    static ViewSettings s_settings;              ///< Settings of the next window.
};
