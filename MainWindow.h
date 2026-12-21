/**
 * @file MainWindow.h
 * @brief Top level ClipWatch window: toolbar, content and clipboard logic.
 *
 * Any number of these windows can be open; the application ends when the
 * last one is closed. Each window
 *
 * - shows the clipboard content in a ContentWindow below a toolbar; a
 *   single text or code block (the clipboard text, one text file) goes to a
 *   CodeWindow (Scintilla) instead, below what else there is to show. If
 *   that block is Markdown or HTML and Format is on, a WebPreview shows it
 *   as a web page on the whole area instead; Format off shows the source,
 * - follows clipboard changes while "Monitor clipboard" is on and keeps
 *   its content while it is off; then its text can be edited, and switching
 *   monitoring on again asks whether to put the edited text on the clipboard,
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
 * (Ctrl+Shift+F), Word wrap (Alt+Z), Show symbol (spaces and tabs, line
 * ends, non-printing and control characters, all of them, indent guide, wrap
 * symbol), Minimap, Status bar, Tab size, the
 * Language menu, and for
 * the CodeWindow Find (Ctrl+F, F3, Shift+F3), Fold all (Alt+0), Unfold
 * all (Alt+Shift+0) and Zoom in, out and reset (Ctrl++, Ctrl+-, Ctrl+0;
 * the reset item shows the current factor). Zoom acts on the images instead
 * when their area has the focus or there is no text, see ZoomTargetsImages.
 * Rotate image right and left (Ctrl+R, Ctrl+Shift+R, toolbar button Rotate)
 * turn the image in the middle of the content by 90 degrees.
 *
 * The toolbar has a Translate button too (Edit > Translate with Claude).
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
 * File > Allow only one instance: a second start of ClipWatch then shows the
 * windows of the running one instead of opening its own (SingleInstance.h).
 * The option takes effect at the next start and is saved at once.
 *
 * File > Hide to tray (Ctrl+H) hides all windows, as a click on the tray
 * icon does; greyed without a tray icon. File > Start in tray starts the
 * next session with the first window hidden (only the icon), also saved at
 * once. A window started hidden from a maximized state comes up maximized.
 *
 * File > Global hotkey opens GlobalHotkey::ShowDialog; the menu item names
 * the combination in effect, e.g. "Global hotkey (Win+Shift+V)...".
 * File > Tray balloon on clipboard change switches the balloon that
 * reports clipboard changes while all windows are hidden (TrayIcon.h).
 *
 * File > Close to tray: closing the last window (close button, Alt+F4, the
 * system menu, Ctrl+W, the taskbar) hides it to the tray instead of ending
 * ClipWatch; File > Exit and Exit in the tray menu still end it, and so
 * does logging off. Other windows close as usual. Without a tray icon the
 * option has no effect, so the windows cannot get lost.
 *
 * File > Minimize to tray: a minimized window (button, system menu,
 * Win+Down, the taskbar) is hidden, so it leaves the taskbar and comes back
 * with the tray icon, the hotkey or the balloon, restored as it was.
 * Only this window: others stay as they are.
 *
 * Edit > XPath filter (Ctrl+Shift+Q, or the XPath button of the toolbar)
 * opens a FilterWindow: XPath 3.1 on the text shown here, XML or JSON, with
 * the result in a code view of its own. It follows what this window shows.
 * It sits in a DockPane, docked to an edge of this window below the
 * toolbar (right at first) or floating in a window of its own; Edit >
 * XPath filter position, the buttons in its header and dragging the header
 * move it, see DockPane.h. The window's DockManager (m_docks) holds the
 * panes; tools docked to the same edge are tabs of one pane. Ctrl+Shift+Q opens it, puts the focus into it,
 * and closes it when the focus is in it already; the toolbar button opens
 * and closes it. While the focus is in the filter, the shortcuts and the
 * menu commands it knows (copy, find, fold, zoom, ...) act on its result.
 * Edit > XPath of element to filter (Ctrl+Shift+X, also in the context
 * menu of the text) puts the path of the XML element or JSON value at the
 * caret into it, e.g. @c /catalog/book[2]/title or @c ?store?book?2?title.
 *
 * View > Explorer (Ctrl+Shift+E, or the Explorer button of the toolbar)
 * opens an ExplorerWindow, docked on the left at first: folders and ZIP
 * archives with a file name filter and a search. Its roots follow the
 * folders and archives copied (UpdateExplorerRoots), also while paused.
 * What is selected in it is shown here as if it had been copied in Explorer
 * (ShowExplorerSelection), which pauses the window; entries of archives are
 * extracted first. View > Explorer placement moves it.
 *
 * View > Clipboard history > Back and Forward (Alt+Left, Alt+Right, the
 * Back and Forward keys of mice and keyboards, the toolbar's Older and
 * Newer) step through the clipboard history of Windows (Win+V): the older or newer
 * entry becomes the clipboard content again, and the window shows it like
 * any other change; a paused window follows the clipboard again first. The
 * title says which entry it is ("history 3 of 12"). With the history turned
 * off in Windows, the command offers to open its settings; see
 * ClipboardHistory. While the web page view has the focus, the same keys
 * navigate the page instead (WebPreview takes them first).
 *
 * Help > Claude usage and costs opens the cost page of the Claude Console
 * in a new, paused window's web view (ShowClaudeUsage); signed in once,
 * WebView2 keeps the session.
 *
 * Edit > Translate with Claude (Ctrl+Shift+T, also in the context menu of
 * the text) sends the selection, or the whole text, to the Claude API and
 * shows the translation in a TranslationWindow, docked on the right at
 * first; the two scroll together line by line. Edit > Claude settings
 * takes the API key (kept in the Windows Credential Manager) and the model.
 *
 * View > Docks switches the edges off and on (Ctrl+B left, Ctrl+J bottom,
 * Ctrl+Alt+B right; also the last buttons of the toolbar), as the side bar
 * and panel of Visual Studio Code; their tools stay open. Which edges are
 * off is kept (ViewSettings::hiddenDocks), and the explorer opens again in
 * new windows if it was open.
 *
 * Format, Word wrap, Show symbol, Minimap, Status bar, Tab size (also when chosen in the
 * status bar), the folded levels, the toolbar labels, the theme and the
 * zoom (also when changed with Ctrl+wheel) are remembered: each change is saved to the settings file at once, and new
 * windows start with the last choice.
 *
 * Touch mode (View > Touch mode; Automatic, On, Off) makes the windows
 * easy to use with the finger, in the manner of Xodo or the Windows
 * calculator: the menu bar gives way to a menu button that opens the menu
 * panel (TouchMenu::ShowPanel), the toolbar has large buttons with their
 * names below, the fold levels are one button with a flyout, the edges are
 * three buttons that fold into one (Panels, a flyout) when the window is too
 * narrow, and buttons that still do not fit go into "More". Context menus become
 * flyouts with large rows (TouchMenu::TrackPopup). Automatic switches with
 * the tablet posture of Windows, e.g. when the keyboard of a Surface is
 * detached (WM_SETTINGCHANGE "ConvertibleSlateMode"). The menu stays the
 * same: detached from the window (m_menu), it is still kept up to date
 * and is what the panel, the flyouts and the settings page show.
 *
 * File > Settings (Ctrl+,) opens the SettingsPage over the window: the
 * options of the menus as cards with switches, in the style of Windows 11.
 */

#pragma once

#include "ClipboardHistory.h"
#include "DockManager.h"
#include "FileInspector.h"
#include "WindowState.h"
#include <windows.h>
#include <commctrl.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

class CodeWindow;
class WebPreview;
class ContentWindow;
struct ExplorerReveal;
struct ExplorerSelection;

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
     * @param showCommand Show command, e.g. the one passed to @c wWinMain;
     *                    @c SW_HIDE creates it hidden (Start in tray).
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

    /**
     * @brief Switches the automatic update checks on or off and keeps it in the settings file.
     *
     * Help > Check for updates automatically, the settings page and the update dialog end here.
     */
    static void SetCheckForUpdates(bool on);

    /// @brief @c true if a window is on the screen: visible and not minimized.
    [[nodiscard]] static bool AnyWindowShown() noexcept;

    /// @brief @c true if a window is visible, minimized ones included: not everything is in the tray.
    [[nodiscard]] static bool AnyWindowVisible() noexcept;

    /// @brief @c true if a window follows the clipboard ("Monitor clipboard" on).
    [[nodiscard]] static bool AnyWindowMonitoring() noexcept;

    /// @brief Hides all windows (taskbar buttons too); they keep following the clipboard.
    static void HideAll();

    /**
     * @brief Shows all windows again, minimized ones restored, and activates
     *        the one that was on top when they were hidden.
     */
    static void ShowAll();

    /// @brief @c true if @p hwnd is one of the windows or belongs to one (a child).
    [[nodiscard]] static bool IsOwnWindow(HWND hwnd) noexcept;

    /**
     * @brief Puts a new GUID on the clipboard, formatted as the Edit > New GUID
     *        options say (braces, upper or lower case).
     *
     * Also for the tray menu. The windows that follow the clipboard show it.
     *
     * @param owner Window that becomes the clipboard owner.
     * @return @c true if the GUID was placed.
     */
    static bool CopyNewGuid(HWND owner);

    /**
     * @brief The menu of a window, also while touch mode has taken it from the window.
     *
     * @param window A MainWindow; for any other window its GetMenu.
     */
    [[nodiscard]] static HMENU MenuOf(HWND window) noexcept;

    /// @brief View settings new windows start with, e.g. as loaded at startup.
    static void SetViewSettings(const ViewSettings& settings) noexcept { s_settings = settings; }

    /**
     * @brief Copies @p text for @p window as Copy does with a selection.
     *
     * For the FilterWindow: the window pauses, so it keeps showing what the
     * text was taken from, and another window shows the copy.
     *
     * @param window A MainWindow; nothing happens for any other window.
     * @param text   The text to put on the clipboard.
     */
    static void CopyText(HWND window, const std::wstring& text);

private:
    explicit MainWindow(HWND hwnd) noexcept : m_hwnd(hwnd), m_docks(hwnd) {}

    /// The host's numbers for its tool windows, see DockManager.
    enum Tool : int
    {
        kToolFilter = 1,    ///< The XPath filter.
        kToolExplorer = 2,  ///< The explorer.
        kToolTranslation = 3,  ///< The translation with Claude.
    };

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    bool OnCreate();
    void OnDestroy();
    void OnCommand(int id);
    void LayoutChildren();
    void CreateToolbar();
    void ApplyToolbarLabels();
    void UpdateToolbarImages();

    /// @brief @c true if touch mode should be on now: as chosen, or for Automatic the tablet posture on a touch screen.
    [[nodiscard]] static bool TouchModeWanted() noexcept;

    /// @brief Switches all windows to or from touch mode if TouchModeWanted changed; @p force: in any case.
    static void UpdateTouchMode(bool force);

    /// @brief Shows this window as s_touch says: menu bar or not, which toolbar.
    void ApplyTouchMode();

    /**
     * @brief Touch mode: makes the toolbar fit the window.
     *
     * First the three edge buttons give way to Panels, one button with a
     * flyout; then buttons go into "More", by priority (kOverflowOrder).
     */
    void FitToolbar();

    /// @brief The button of @p command in screen coordinates; empty if it is not shown.
    [[nodiscard]] RECT ToolbarButtonRect(int command) const;

    /// @brief The menu button: shows the menu panel and carries out what is chosen.
    void ShowMenuPanel();

    /// @brief Fold, Panels and More of the touch toolbar: shows their flyout and carries out what is chosen.
    void ShowToolbarFlyout(int command);

    /// @brief The Language menu above the language in the code view's status bar (WM_CODE_LANGUAGE_MENU).
    /// @param screen Where the menu's bottom left corner goes, in screen coordinates.
    void ShowLanguageMenu(POINT screen);

    /**
     * @brief Help > Claude usage and costs: the cost page of the Claude Console in a new window's web view.
     *
     * The window is paused, so the clipboard does not replace the page; the
     * address as last left on the page (its filter) is kept for the next
     * time, see LoadClaudeUsageAddress. Without WebView2 the default browser
     * shows it.
     */
    void ShowClaudeUsage();

    /// @brief File > Settings: shows the SettingsPage over this window.
    void ShowSettings();

    /// @brief The SettingsPage of this window if it is open, else @c nullptr.
    [[nodiscard]] HWND OpenSettingsPage() const noexcept;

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

    /// @brief @c true if Zoom in, out and reset act on the images rather
    ///        than the CodeWindow: there are images, and the image area has
    ///        the focus or there is no text pane.
    [[nodiscard]] bool ZoomTargetsImages() const;

    /**
     * @brief Application wide items: the options, Hide to tray, the hotkey.
     *
     * Their state depends on the tray icon and the hotkey, which are set up
     * after the first window, so they are also updated whenever a menu opens.
     */
    static void UpdateApplicationMenuItems(HMENU menu);
    void CopySelection();

    /// @brief Puts @p text (or @p image) on the clipboard; see CopyText.
    void CopyToClipboard(const std::wstring& text, const ClipboardImage& image, const std::wstring& html = {});

    /// @brief Opens the FilterWindow in its DockPane, or brings it to the front; the focus goes into its expression.
    void OpenFilter();

    /// @brief Closes the FilterWindow and its DockPane, keeping where the pane was.
    void CloseFilter();

    /// @brief Ctrl+Shift+Q: opens the filter, focuses it, or closes it if it has the focus.
    void ToggleFilter();

    /**
     * @brief Edit > XPath filter position, View > Explorer placement: docks the tool or makes it float, opening it if needed.
     *
     * @param tool     kToolFilter or kToolExplorer.
     * @param side     The edge; ignored for @p floating.
     * @param floating Float button; for a floating tool it docks it again (the menu item is checked).
     */
    void PlaceTool(int tool, DockSide side, bool floating);

    /// @brief Opens the explorer in its DockPane, or activates it; @p focus puts the focus into its filter.
    void OpenExplorer(bool focus);

    /// @brief Closes the explorer, keeping where it was.
    void CloseExplorer();

    /// @brief Ctrl+Shift+E: opens the explorer, focuses it, or closes it if it has the focus.
    void ToggleExplorer();

    /// @brief Opens the translation in its DockPane, or activates it.
    void OpenTranslation();

    /// @brief Closes the translation, keeping where it was.
    void CloseTranslation();

    /**
     * @brief Edit > Translate with Claude (Ctrl+Shift+T): the selection, or else the whole text, into the
     *        kept language, shown in the translation pane, which opens if needed.
     */
    void TranslateText();

    /**
     * @brief New clipboard text or a new copied image while monitoring and the translation is open:
     *        it is translated anew, at once if this window is in the foreground, otherwise when it is activated.
     *
     * Only the latest text or image is translated, and only once, so a window
     * in the background or in the tray costs nothing.
     */
    void QueueAutoTranslation();

    /// @brief @c true if the text pane or the copied image is not the one translated last.
    [[nodiscard]] bool AutoTranslationDue() const;

    /// @brief Translates the text QueueAutoTranslation left for later, if this window is in the foreground now.
    void TryAutoTranslation();

    /// @brief Tells the translation, if open, what the text pane shows now, see TranslationWindow::SetMainText.
    void UpdateTranslationSource();

    /// @brief The text pane is on the screen: the CodeWindow, not the web page.
    [[nodiscard]] bool CodePaneShown() const noexcept { return m_code != nullptr && m_codeShown && !m_previewShown; }

    /**
     * @brief View > Docks: switches an edge with its tools off or on, as the side bar toggles of Visual Studio Code do.
     *
     * An edge without tools opens the tool that was there last (the explorer first).
     */
    void ToggleDockSide(DockSide side);

    /// @brief @c true if the keyboard focus is in the tool's window.
    [[nodiscard]] bool FocusIn(int tool) const noexcept;

    /// @brief @c true if the keyboard focus is in the FilterWindow.
    [[nodiscard]] bool FocusInFilter() const noexcept { return FocusIn(kToolFilter); }

    /// @brief Passes a menu command or shortcut to the filter or the explorer while it has the focus.
    /// @return @c true if the tool carried it out.
    bool RouteToTool(int id);

    /// @brief Saves where the tools are and which edges are shown.
    void SaveDocks();

    /**
     * @brief Shows what was chosen in the explorer as if it had been copied in Explorer.
     *
     * Pauses monitoring, as Copy does. Entries of archives are extracted
     * first, on the inspection thread.
     */
    void ShowExplorerSelection(const ExplorerSelection& selection);

    /// @brief Puts what was chosen in the explorer on the clipboard as files.
    void CopyExplorerSelection(const ExplorerSelection& selection);

    /// @brief Gives the explorer the folders and archives of the clipboard as roots.
    void UpdateExplorerRoots(const ClipboardFiles& files);

    /// @brief The part of the client area below the toolbar, where the children and the DockPane go.
    [[nodiscard]] RECT DockArea() const;

    /// @brief Gives the FilterWindow, if open, the text this window shows now.
    void UpdateFilterSource();

    /// @brief Puts the XPath of the XML element or JSON value at the caret
    ///        into the FilterWindow, which opens if needed; see CodeWindow::XPathAtSelection.
    void XPathOfElementToFilter();
    void SaveClipboardToFile();
    void SaveClipboardFilesAs(const ClipboardFiles& files);
    void PutSavedFilesOnClipboard(const std::vector<std::filesystem::path>& paths);
    void ShowNewClipboardContent();
    void OpenClipboardFilesFolder();

    /**
     * @brief Back (@p steps > 0, older) or Forward (< 0, newer) in the Windows clipboard history.
     *
     * Asynchronous; the result arrives in OnClipboardHistoryStep.
     */
    void StepClipboardHistory(int steps);

    /// @brief Shows where in the history the step ended, or why it did not work.
    void OnClipboardHistoryStep(const ClipboardHistory::Result& result);
    void SelectAll();
    void UpdateCodePane();
    [[nodiscard]] bool CodeShown() const noexcept { return m_codeShown; }

    /// @brief Another window that follows the clipboard, or @c nullptr.
    [[nodiscard]] static MainWindow* FindMonitoringWindow(const MainWindow* except) noexcept;

    /// @brief The visible window highest in the z-order, a minimized one only if no other; or @c nullptr.
    [[nodiscard]] static HWND TopWindow() noexcept;

    bool ReadClipboardContent(bool resetScroll);
    void RefreshFromClipboard(bool resetScroll);
    /**
     * @brief Describes @p files on a worker thread; the result replaces the file section.
     *
     * @param files   What to describe.
     * @param entries For each path an entry of an archive (ExplorerItem) to extract first, or none.
     */
    void StartFileInspection(ClipboardFiles files, std::vector<std::wstring> entries = {});

    /**
     * @brief Blocks of the text section, the first blocks of the content.
     *
     * The clipboard text as code, or, if it is Base64 encoded data and
     * formatting is on, a note until StartTextInspection's result replaces it.
     */
    [[nodiscard]] std::vector<ContentBlock> BuildTextSection() const;

    /// @brief Describes m_textData on a worker thread, or cancels that if the text section shows the text.
    void StartTextInspection();

    /// @brief Builds the text section anew after formatting was switched; see BuildTextSection.
    void RebuildTextSection();

    /// @brief Puts what is shown on the clipboard as Base64 text: decoded data, a single file or the image.
    void CopyAsBase64(bool dataUri);

    /// @brief What Copy encoded / Copy decoded converts the selection with.
    enum class TextCoding
    {
        Base64,  ///< UTF-8 as Base64; decoded data must be text, see DecodedText in MainWindow.cpp.
        Json,    ///< Content of a JSON string: \" \\ \n \uXXXX ...; decoding drops surrounding quotes.
        Url,     ///< Percent encoding of UTF-8 (RFC 3986 component); decoding also takes + as space.
        Xml,     ///< The five predefined entities; decoding also character references &#...; and &#x...;.
    };

    /**
     * @brief Copies the selected text encoded or decoded.
     *
     * Without a selection, the content of the string literal the caret is in,
     * which is selected then. Text that cannot be decoded is reported with a
     * message, and nothing is copied.
     *
     * @param coding The format.
     * @param encode @c true: encode; @c false: decode.
     */
    void CopySelectionConverted(TextCoding coding, bool encode);

    /// @brief Sets the CodeWindow's tab width (clamped), remembers it and updates the menu.
    void SetTabWidth(int columns);

    /// @brief Carries out a command of View > Show symbol: toggles the option,
    ///        applies and remembers it.
    void ToggleSymbol(UINT command);

    /// @brief The text Copy would take: from the pane with the focus, else from the one with a selection.
    [[nodiscard]] std::wstring SelectedTextOfPanes() const;

    HWND            m_hwnd = nullptr;
    HMENU           m_menu = nullptr;            ///< The menu bar; kept, not attached, in touch mode.
    bool            m_touch = false;             ///< This window shows the touch layout.
    std::vector<int> m_overflow;                 ///< Toolbar commands FitToolbar hid; they are in "More".
    bool            m_docksFolded = false;       ///< FitToolbar showed Panels instead of the three edge buttons.
    int             m_fittedWidth = -1;          ///< Client width FitToolbar fitted the toolbar to; -1: fit anew.
    HWND            m_settingsPage = nullptr;    ///< The SettingsPage, if open.
    std::wstring    m_pinnedPage;                ///< A web page shown instead of the clipboard (Claude usage); empty: none.
    std::wstring    m_savedUsageAddress;         ///< The usage page's address saved last.
    HWND            m_toolbar = nullptr;
    HWND            m_contentWindow = nullptr;
    ContentWindow*  m_content = nullptr;
    HWND            m_codeWindow = nullptr;
    CodeWindow*     m_code = nullptr;            ///< Scintilla view; @c nullptr if it failed.
    DockManager     m_docks;                     ///< The panes of the filter and the explorer.
    HWND            m_filterWindow = nullptr;    ///< The XPath filter of this window; @c nullptr if closed.
    HWND            m_explorerWindow = nullptr;  ///< The explorer of this window; @c nullptr if closed.
    HWND            m_translationWindow = nullptr;  ///< The translation of this window; @c nullptr if closed.
    bool            m_translationPending = false;  ///< New clipboard text waits for the window to come to the foreground.
    DWORD           m_imageSequence = 0;         ///< GetClipboardSequenceNumber when the shown clipboard image was read; 0: none.
    DWORD           m_translatedImageSequence = 0;  ///< m_imageSequence of the image translated last.
    double          m_syncedTop = -1;            ///< TopLine of the code view as the translation set it; its scroll notice is ignored.
    HWND            m_lastFocus = nullptr;       ///< In a docked tool when the window was deactivated.
    std::shared_ptr<ExplorerReveal> m_pendingReveal;  ///< Selected once the inspection of the explorer's choice is in.
    bool            m_codeShown = false;         ///< The CodeWindow shows a block.
    HWND            m_previewWindow = nullptr;
    WebPreview*     m_preview = nullptr;         ///< Markdown and HTML as a web page; @c nullptr if it could not be created.
    bool            m_previewShown = false;      ///< The WebPreview shows the hosted block instead of the CodeWindow.
    HIMAGELIST      m_images = nullptr;          ///< Toolbar glyphs.
    HIMAGELIST      m_disabledImages = nullptr;  ///< Toolbar glyphs, greyed.
    int             m_number = 0;                ///< 1 for the first window, 2 for the next, ...

    bool            m_monitoring = true;         ///< Follows clipboard changes.
    bool            m_formatting = true;         ///< JSON/XML re-indented, CSV as table.
    bool            m_webPages = false;          ///< Clipboard text that is a web address shows the page.
    bool            m_wordWrap = true;           ///< Long lines wrap at the window width.
    bool            m_miniMap = true;            ///< The CodeWindow shows its minimap.
    bool            m_statusBar = true;          ///< The CodeWindow shows its status bar.
    SymbolOptions   m_symbols;                   ///< View > Show symbol, see CodeWindow::SetSymbols.
    int             m_tabWidth = 3;              ///< Tab width of the CodeWindow, see CodeWindow::SetTabWidth.
    bool            m_toolbarLabels = true;      ///< The toolbar buttons show their text.
    unsigned        m_foldedLevels = 0;          ///< Folded nesting levels, see CodeWindow::SetFoldedLevels.
    int             m_zoom = 0;                  ///< Zoom of the CodeWindow in points, see CodeWindow::SetZoom.
    bool            m_maximizeOnShow = false;    ///< Created hidden from a maximized state; ShowAll maximizes it.
    bool            m_hasSelection = false;      ///< Mirrors the content's selection state.
    bool            m_codeHasSelection = false;  ///< Mirrors the CodeWindow's selection state.
    std::wstring    m_clipboardText;             ///< Text read last.
    std::wstring    m_clipboardTextFormat;       ///< Registered format m_clipboardText came from; empty for CF_UNICODETEXT.
    std::shared_ptr<const TextData> m_textData;  ///< Base64 data in m_clipboardText; @c nullptr if none.
    ClipboardFiles  m_files;                     ///< Files read last.
    std::size_t     m_textBlocks = 0;            ///< Blocks of the text section, at the start of the content.
    std::size_t     m_fileBlocksStart = 0;       ///< First block of the file section, the last one.
    std::stop_source m_inspectionStop;           ///< Cancels the running file inspection.
    unsigned        m_inspectionGeneration = 0;  ///< Identifies the latest file inspection.
    std::stop_source m_textInspectionStop;       ///< Cancels the running description of m_textData.
    unsigned        m_textInspectionGeneration = 0;  ///< Identifies the latest description of m_textData.
    int             m_clipboardRetries = 0;      ///< Failed attempts to open the clipboard.
    std::wstring    m_historyPosition;           ///< "history 3 of 12" in the title, while that entry is shown; else empty.

    static std::vector<MainWindow*> s_windows;   ///< All open windows, in creation order.
    static HWND s_topBeforeHiding;               ///< Activated again by ShowAll.
    static int s_nextNumber;                     ///< Number of the next window.
    static ViewSettings s_settings;              ///< Settings of the next window.
    static bool s_touch;                         ///< Touch mode is on, see TouchModeWanted.
};
