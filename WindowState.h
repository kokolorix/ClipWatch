/**
 * @file WindowState.h
 * @brief Persistence of the main window's position, size and state.
 *
 * The state is stored as a small JSON file below the user's local
 * application data folder, together with the view settings (ViewSettings):
 * @code
 * %LOCALAPPDATA%\ClipWatch\window.json
 * @endcode
 *
 * The file is intentionally written with a dependency-free minimal JSON
 * writer/reader, so the project does not need an external JSON library.
 */

#pragma once

#include "CodeStyles.h"
#include "GlobalHotkey.h"
#include "Theme.h"
#include "XPathEngine.h"
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

/**
 * @brief Persisted geometry and show state of a window.
 *
 * The coordinates always describe the @em restored (non-maximized)
 * rectangle in screen coordinates, as returned by @c GetWindowPlacement.
 * This way a window that was closed while maximized comes back maximized
 * but still remembers a sensible size for the restored state.
 * 
 */
struct WindowState
{
    int  x         = CW_USEDEFAULT;  ///< Left edge of the restored window.
    int  y         = CW_USEDEFAULT;  ///< Top edge of the restored window.
    int  width     = CW_USEDEFAULT;  ///< Width of the restored window.
    int  height    = CW_USEDEFAULT;  ///< Height of the restored window.
    bool maximized = false;          ///< @c true if the window was maximized.

    /// @brief Returns @c true if the geometry members hold usable values.
    [[nodiscard]] bool HasGeometry() const noexcept
    {
        return x != CW_USEDEFAULT && y != CW_USEDEFAULT &&
               width > 0 && height > 0;
    }
};

/**
 * @brief When ClipWatch shows its touch layout: large toolbar, menu panel instead of the menu bar,
 *        touch menus; see MainWindow::TouchModeWanted.
 */
enum class TouchMode
{
    Automatic,  ///< While Windows is in the tablet posture (keyboard detached) on a touch screen.
    On,         ///< Always.
    Off,        ///< Never: the classic menu bar and toolbar.
};

/**
 * @brief View options the user switches in the toolbar.
 *
 * Stored in the same file as the geometry, in an object of its own:
 * @code
 * "view": { "formatting": true, "webPages": false, "wordWrap": true, "miniMap": true, "miniMapWidth": 60,
 *           "statusBar": true, "tabWidth": 3,
 *           "showSpaceTab": false, "showEndOfLine": false, "showNonPrinting": false,
 *           "showControlChars": true, "showIndentGuide": false, "showWrapSymbol": true,
 *           "foldedLevels": [ 2, 3 ], "toolbarLabels": true, "zoom": 2,
 *           "theme": "system", "singleInstance": false,
 *           "startInTray": false, "hotkey": "Win+Shift+V", "hotkeyEnabled": true,
 *           "trayNotifications": true, "checkForUpdates": true,
 *           "closeToTray": false,
 *           "minimizeToTray": false, "pdfPreviewPages": 5,
 *           "guidBraces": false, "guidUppercase": true, "hiddenDocks": [ "bottom" ],
 *           "touchMode": "auto" }
 * @endcode
 */
struct ViewSettings
{
    bool formatting = true;  ///< JSON and XML indented, CSV as a table.
    bool webPages = false;   ///< Clipboard text that is a web address shows the page (WebPreview).
    bool wordWrap = true;    ///< Long lines wrap at the window width.
    bool miniMap = true;     ///< CodeWindow shows the minimap.
    int miniMapWidth = 60;   ///< Width of the minimap at 96 DPI, dragged at its border; see CodeWindow::SetMiniMapWidth.
    bool statusBar = true;   ///< CodeWindow shows the status bar.
    SymbolOptions symbols;   ///< View > Show symbol; stored as "showSpaceTab", "showEndOfLine" and so on.
    int tabWidth = 3;        ///< Columns of a tab in the CodeWindow; see CodeWindow::SetTabWidth.
    unsigned foldedLevels = 0;  ///< Folded nesting levels, bit n-1 for level n; see CodeWindow::SetFoldedLevels.
    bool toolbarLabels = true;  ///< The toolbar buttons show their text.
    int zoom = 0;               ///< Points added to the CodeWindow's font size; see CodeWindow::SetZoom.
    ThemeMode theme = ThemeMode::System;  ///< Light, dark or as Windows; stored as "system", "light", "dark".
    bool singleInstance = false;  ///< A second start shows the running instance's windows instead; see SingleInstance.h.
    bool startInTray = false;     ///< The first window starts hidden, only the tray icon is shown.
    Hotkey hotkey;                ///< Global hotkey; stored as text (GlobalHotkey::Format) and "hotkeyEnabled".
    bool trayNotifications = true;  ///< A balloon at the tray icon reports clipboard changes while hidden.
    bool checkForUpdates = true;  ///< Help > Check for updates automatically; see Updater::SetAutomatic.
    bool closeToTray = false;     ///< Closing the last window hides it; only Exit ends ClipWatch.
    bool minimizeToTray = false;  ///< A minimized window goes to the tray instead of the taskbar.
    unsigned pdfPreviewPages = 5;  ///< Pages of a copied PDF file shown as pictures, 0 for none; see PdfPreview.h.
    bool guidBraces = false;      ///< Copy new GUID: enclosed in braces, {...}.
    bool guidUppercase = true;    ///< Copy new GUID: hex digits A-F instead of a-f.
    unsigned hiddenDocks = 0;     ///< Edges switched off, bit 1 << DockSide; stored as "hiddenDocks": [ "left" ].
    TouchMode touchMode = TouchMode::Automatic;  ///< View > Touch mode; stored as "auto", "on", "off".
};

/// Edge of the main window a DockPane is docked to; see DockPane.h.
enum class DockSide
{
    Left,
    Top,
    Right,
    Bottom,
};

/**
 * @brief Where a DockPane is: docked to an edge of its window, or floating in a window of its own.
 */
struct DockState
{
    DockSide side = DockSide::Right;  ///< The edge it is docked to; also the one it goes back to from floating.
    int size = 0;                     ///< Width (left, right) or height (top, bottom) at 96 DPI; 0 for the default.
    bool floating = false;            ///< In a window of its own instead of docked.
    WindowState window;               ///< Geometry of that window; none until the pane floated once.
};

/**
 * @brief Options of the XPath filter (FilterWindow.h).
 *
 * Stored in the settings file in an object of its own:
 * @code
 * "xpath": { "history": [ "//book/title", "?items?*?name" ],
 *            "input": "auto", "anyNamespace": true,
 *            "dock": "right", "dockSize": 420, "floating": false,
 *            "window": { "x": 900, "y": 120, "width": 640, "height": 480, "maximized": false } }
 * @endcode
 *
 * "window" is the floating window; it kept its name from the time the
 * filter was always a window of its own.
 */
struct XPathSettings
{
    std::vector<std::wstring> history;    ///< Last expressions, the newest first.
    XPathInput input = XPathInput::Auto;  ///< Stored as "auto", "xml", "json", "text".
    bool anyNamespace = true;             ///< Unprefixed element names match any namespace.
    DockState dock;                       ///< Where the filter pane is; dock.side stored as "left", "top", "right", "bottom".
};

/**
 * @brief Options of the explorer (ExplorerWindow.h).
 *
 * Stored in the settings file in an object of its own:
 * @code
 * "explorer": { "roots": [ "C:\\Projects\\ClipWatch", "D:\\Downloads\\archive.zip" ],
 *               "filterRegex": false, "filterMatchCase": false, "flat": false,
 *               "matchCase": false, "wholeWord": false, "searchRegex": false, "open": true,
 *               "dock": "left", "dockSize": 300, "floating": false,
 *               "window": { "x": 900, "y": 120, "width": 640, "height": 480, "maximized": false } }
 * @endcode
 */
struct ExplorerSettings
{
    std::vector<std::filesystem::path> roots;  ///< Folders, archives and files shown at the top level.
    bool filterRegex = false;                  ///< The file name filter is a regular expression, not wildcards.
    bool filterMatchCase = false;              ///< The file name filter distinguishes case.
    bool flat = false;                         ///< Filter and search list the files without their folders.
    bool matchCase = false;                    ///< The search distinguishes case.
    bool wholeWord = false;                    ///< The search matches whole words.
    bool searchRegex = false;                  ///< The search is a regular expression, not text.
    DockState dock{ DockSide::Left, 300 };     ///< Where the explorer pane is; at first on the left, as in Visual Studio Code.
    bool open = false;                         ///< It was open when it was last placed; new windows open it then.
};

/**
 * @brief Options of the translation with Claude (TranslationWindow.h).
 *
 * Stored in the settings file in an object of its own:
 * @code
 * "translation": { "language": "Deutsch", "model": "claude-opus-5-5",
 *                  "dock": "right", "dockSize": 480, "floating": false,
 *                  "window": { "x": 900, "y": 120, "width": 640, "height": 480, "maximized": false } }
 * @endcode
 *
 * The API key is not in this file: it is in the Windows Credential Manager
 * (ClaudeApi.h).
 */
struct TranslationSettings
{
    std::wstring language = L"Deutsch";            ///< Target language, as typed or chosen; used until changed.
    std::wstring model = L"claude-opus-5-5";       ///< Claude model id the requests name.
    DockState dock{ DockSide::Right, 480 };        ///< Where the translation pane is: beside the text.
};

/**
 * @brief Help > Claude usage and costs: the page of the Claude Console shown, as last left.
 *
 * Stored as "claudeUsage": { "address": "https://platform.claude.com/cost?api_key=...&range=mtd" },
 * so a filter chosen on the page (the API key of ClipWatch, the range) is kept.
 */
constexpr wchar_t kClaudeUsageAddress[] = L"https://platform.claude.com/cost?range=mtd";

/// @brief The address of the usage page as last left; kClaudeUsageAddress at first.
std::wstring LoadClaudeUsageAddress();

/// @brief Keeps @p address for the next time; @c true on success.
bool SaveClaudeUsageAddress(const std::wstring& address);

/// @brief Reads the translation options; missing values keep their defaults.
TranslationSettings LoadTranslationSettings();

/**
 * @brief Writes the translation options, keeping everything else in the file.
 *
 * @return @c true on success; otherwise @c false.
 */
bool SaveTranslationSettings(const TranslationSettings& settings);

/// @brief Reads the explorer options; missing values keep their defaults.
ExplorerSettings LoadExplorerSettings();

/**
 * @brief Writes the explorer options, keeping everything else in the file.
 *
 * @return @c true on success; otherwise @c false.
 */
bool SaveExplorerSettings(const ExplorerSettings& settings);

/**
 * @brief Returns the full path of the settings file.
 *
 * @return @c %LOCALAPPDATA%\\ClipWatch\\window.json, or an empty path if the
 *         known folder could not be resolved.
 */
std::filesystem::path GetSettingsFilePath();

/**
 * @brief Reads the persisted window state.
 *
 * Missing, unreadable or malformed files are treated as "no state
 * available"; @p state is then left untouched.
 *
 * @param[out] state Receives the persisted values on success.
 * @return @c true if a usable state was read; otherwise @c false.
 */
bool LoadWindowState(WindowState& state);

/**
 * @brief Writes the window state to the settings file.
 *
 * Creates the containing directory if necessary and writes atomically via
 * a temporary file, so an interrupted write cannot leave a truncated file
 * behind.
 *
 * @param state The state to persist.
 * @return @c true on success; otherwise @c false.
 */
bool SaveWindowState(const WindowState& state);

/**
 * @brief Reads the view settings; missing values keep their defaults.
 *
 * @return The settings from the file, or the defaults.
 */
ViewSettings LoadViewSettings();

/**
 * @brief Writes the view settings, keeping everything else in the file.
 *
 * @param settings The settings to persist.
 * @return @c true on success; otherwise @c false.
 */
bool SaveViewSettings(const ViewSettings& settings);

/// @brief Reads the XPath filter options; missing values keep their defaults.
XPathSettings LoadXPathSettings();

/**
 * @brief Writes the XPath filter options, keeping everything else in the file.
 *
 * @return @c true on success; otherwise @c false.
 */
bool SaveXPathSettings(const XPathSettings& settings);

/**
 * @brief Captures the current state of a window.
 *
 * Uses @c GetWindowPlacement so that the restored rectangle is recorded
 * even while the window is maximized. A minimized window is recorded as
 * "normal", because starting up minimized is rarely what the user wants.
 *
 * @param      hWnd  Handle of the window to inspect.
 * @param[out] state Receives the captured state.
 * @return @c true on success; otherwise @c false.
 */
bool CaptureWindowState(HWND hWnd, WindowState& state);

/**
 * @brief Moves a stored rectangle back onto a currently attached monitor.
 *
 * Guards against monitor setups that changed since the last run (e.g. a
 * window restored onto a display that is no longer connected). The size is
 * clamped to the work area of the nearest monitor and the position is
 * shifted so that the whole window is visible.
 *
 * @param[in,out] state The state to adjust; unchanged if it has no geometry.
 */
void ClampToVisibleArea(WindowState& state);
