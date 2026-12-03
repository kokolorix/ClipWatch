/**
 * @file ExplorerWindow.h
 * @brief A tree of folders and ZIP archives with a file name filter and a search, like the explorer of VS Code.
 *
 * Opened from a MainWindow (View > Explorer, Ctrl+Shift+E, or the Explorer
 * button of the toolbar) in a DockPane (DockPane.h): docked to an edge of
 * that window, on the left at first, or floating. It shares an edge with
 * the XPath filter as a tab when both are docked there.
 *
 * - At the top a filter for file names and a search in the files' text,
 *   each with toggles as in the find bar of the CodeWindow. The filter
 *   takes wildcards (*.cpp; *.h), the search text; ".*" makes either a
 *   regular expression (ECMAScript, see ExplorerScan.h), "Aa" distinguishes
 *   case, "W" finds whole words only. The list toggle in the filter's row
 *   shows the files found without their folders, each with its folder in grey.
 * - Below a status line: how many files match, how many lines were found,
 *   or the error of an expression in red.
 * - The rest is a tree. Its roots are the folders and archives copied
 *   last (a clipboard change with at least one folder or archive replaces
 *   them), dropped onto the explorer, or chosen with Open folder (context
 *   menu); they are kept in the settings (ExplorerSettings). When the
 *   explorer opens with only files on the clipboard, the first one is
 *   selected, its folder made the root if it is not below one, unless the
 *   roots were chosen by hand in this session. Folders and
 *   ZIP archives (also docx, jar, nupkg, ...) open on demand; their entries
 *   are read without unpacking. Without filter and search the tree shows
 *   everything; with one of them only what matches, opened up to it. The
 *   search shows the matching lines below each file, the match highlighted.
 *
 * What is selected in the tree is shown in the main window as if it had
 * been copied in Explorer: a file with its text, picture or properties, a
 * folder with its tree, several with Ctrl or Shift held. Entries of
 * archives are unpacked into a temporary folder for that (Zip::ExtractToTemp).
 * A line found by the search shows its file with the match selected.
 * Enter or a double click also puts the focus into the main window.
 *
 * Copy (Ctrl+C, also in the context menu) puts the selected items on the
 * clipboard as files, ready to be pasted in Explorer. The context menu also
 * copies the path, shows the item in File Explorer, opens a folder as a
 * root, removes a root and reads the tree again (F5).
 */

#pragma once

#include "ExplorerScan.h"
#include "WindowState.h"
#include "ZipArchive.h"
#include <windows.h>
#include <commctrl.h>
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

/// One item chosen in the explorer: a file or folder, or an entry of an archive.
struct ExplorerItem
{
    std::filesystem::path file;  ///< On disk: the item, or the archive the entry is in.
    std::wstring entry;          ///< Path inside the archive, '/' separated, folders end with '/'; empty if none.

    /// @brief "C:\\a\\b.zip\\dir\\c.txt" for an entry, otherwise the path.
    [[nodiscard]] std::wstring Title() const;
};

/// Where the main window puts the selection after showing a line found by the search.
struct ExplorerReveal
{
    std::size_t  line = 0;        ///< From 0.
    std::size_t  column = 0;      ///< In characters.
    std::size_t  length = 0;
    std::size_t  occurrence = 0;  ///< For a text shown otherwise (formatted): the n-th occurrence of @c text.
    std::wstring text;            ///< What matched.
};

/// What WM_EXPLORER_OPEN and WM_EXPLORER_COPY hand to the main window.
struct ExplorerSelection
{
    std::vector<ExplorerItem>     items;
    std::optional<ExplorerReveal> reveal;  ///< A line of the search was chosen.
};

/// Sent to the MainWindow to show the selection; @c lParam points to an ExplorerSelection, valid during the call.
constexpr UINT WM_EXPLORER_OPEN = WM_APP + 45;

/// Sent to the MainWindow to put the selection on the clipboard as files; @c lParam as for WM_EXPLORER_OPEN.
constexpr UINT WM_EXPLORER_COPY = WM_APP + 46;

/// Sent to the MainWindow when its explorer closes; @c wParam is the explorer's handle.
constexpr UINT WM_EXPLORER_CLOSED = WM_APP + 47;

/**
 * @brief The explorer; owned by its window handle.
 */
class ExplorerWindow
{
public:
    /// @brief Registers the window class; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates the explorer as a child of @p parent, its DockPane.
     *
     * @param parent The pane it is shown in.
     * @param main   The MainWindow that shows the selection; gets the WM_EXPLORER_ messages.
     * @return The window, or @c nullptr on failure.
     */
    static HWND Create(HWND parent, HWND main);

    /// @brief The object behind an explorer window handle, or @c nullptr.
    [[nodiscard]] static ExplorerWindow* From(HWND hwnd) noexcept;

    /// @brief Where the last explorer pane was (ExplorerSettings::dock).
    [[nodiscard]] static DockState Dock();

    /// @brief @c true if the explorer was open when it was placed or closed last (ExplorerSettings::open).
    [[nodiscard]] static bool WasOpen();

    /// @brief Keeps @p state for the next explorer pane, and whether it is open, and saves them.
    static void SaveDock(const DockState& state, bool open);

    /**
     * @brief Takes the files of the clipboard as the roots, if there is a folder or an archive among them.
     *
     * Only files, no folder or archive: the roots stay. The filter and the search are kept and run again.
     */
    void ShowClipboardFiles(const std::vector<std::filesystem::path>& paths);

    /**
     * @brief Shows the files of the clipboard when the explorer opens.
     *
     * Folders or archives among them become the roots, as ShowClipboardFiles
     * does. Only files: the first one is selected in the tree. If it is not
     * below one of the roots, its folder becomes the only root. Neither
     * happens if the roots were chosen by hand in this session (Open folder,
     * dropped), except for selecting a file that is already below a root.
     */
    void OpenAtClipboardFiles(const std::vector<std::filesystem::path>& paths);

    /// @brief Replaces the roots; saved for the next start.
    void SetRoots(std::vector<std::filesystem::path> roots);

    /// @brief Carries out a menu command or shortcut while the focus is in the explorer.
    /// @return @c true if the explorer handled @p id.
    bool HandleCommand(int id);

    /// @brief Repaints in the current Theme colours after a switch between light and dark.
    void ApplyTheme();

    /// @brief Puts the keyboard focus into the file name filter.
    void FocusFilter() const;

    /// @brief Puts the keyboard focus into the search field, its text selected.
    void FocusSearch() const;

private:
    /// What a tree item stands for.
    enum class Kind
    {
        Folder,         ///< On disk.
        File,           ///< On disk.
        Archive,        ///< A ZIP file on disk, opened like a folder.
        ArchiveFolder,  ///< Inside an archive.
        ArchiveFile,    ///< Inside an archive.
        Match,          ///< A line found by the search, below its file.
        Note,           ///< A message, e.g. "and 300 more".
    };

    struct Node
    {
        Kind kind = Kind::File;
        std::filesystem::path file;   ///< On disk; the archive for its entries.
        std::wstring entry;           ///< In the archive.
        bool populated = false;       ///< The children are in the tree.
        bool root = false;            ///< One of m_roots.
        ExplorerScan::Match match;    ///< For Kind::Match.
        std::size_t prefix = 0;       ///< For Kind::Match: characters of the line number in front of the preview.
        std::size_t detail = 0;       ///< In the flat list: where the folder starts in the text, shown grey; 0 for none.
    };

    /// An archive's directory, read once.
    struct Archive
    {
        Zip::Directory directory;
        Zip::Tree tree;
    };

    /// Handed from the scanning thread to the window.
    struct ScanBatch
    {
        unsigned generation = 0;
        std::vector<ExplorerScan::Hit> hits;
        bool done = false;
        ExplorerScan::Summary summary;
    };

    ExplorerWindow(HWND hwnd, HWND main) noexcept : m_hwnd(hwnd), m_main(main) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data);
    static LRESULT CALLBACK TreeProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data);

    bool OnCreate();
    void OnDestroy();
    void CreateControls();
    void Layout();
    LRESULT OnNotify(const NMHDR& header);
    LRESULT OnCustomDraw(NMTVCUSTOMDRAW& draw);
    void OnContextMenu(POINT screen);

    // The tree
    void Rebuild();
    void ShowRoots();
    HTREEITEM Insert(HTREEITEM parent, Kind kind, const std::wstring& text, std::filesystem::path file,
                     std::wstring entry, bool expanded);
    void Populate(HTREEITEM item);
    void PopulateFolder(HTREEITEM item, const Node& node);
    void PopulateArchive(HTREEITEM item, const Node& node);
    [[nodiscard]] Node* NodeOf(HTREEITEM item) const;
    [[nodiscard]] const Archive* ArchiveOf(const std::filesystem::path& file);
    [[nodiscard]] int IconOf(Kind kind, const std::wstring& name, bool open) const;

    // Filter and search
    void StartScan();
    void CancelScan();
    void OnScanBatch(std::unique_ptr<ScanBatch> batch);
    void AddHit(const ExplorerScan::Hit& hit);
    void UpdateStatus();
    void SetStatus(std::wstring text, bool error);

    // Selection
    [[nodiscard]] std::vector<HTREEITEM> SelectedItems() const;
    void ClearExtraSelection();
    void ToggleExtra(HTREEITEM item);
    void SelectRange(HTREEITEM to);
    [[nodiscard]] ExplorerSelection Selection() const;
    [[nodiscard]] std::optional<ExplorerItem> ItemOf(HTREEITEM item) const;
    void OpenSelection(bool focusMain);
    void CopySelection();
    void CopyPath();
    void RevealInExplorer();
    void ChooseFolder();
    void RemoveRoot(HTREEITEM item);
    /// @brief Opens the folders down to @p path and selects it, if it is below a root and the tree shows all items.
    bool SelectPath(const std::filesystem::path& path);
    void SaveSettings() const;

    [[nodiscard]] std::wstring Text(HWND control) const;

    /// The toggles beside the filter and the search, in the order of the tab key.
    enum Option : std::size_t
    {
        kFilterCase,   ///< "Aa" of the filter.
        kFilterRegex,  ///< ".*" of the filter.
        kFlat,         ///< The flat list.
        kSearchCase,   ///< "Aa" of the search.
        kSearchWord,   ///< "W" of the search.
        kSearchRegex,  ///< ".*" of the search.
        kOptionCount,
    };

    /// @brief @c true if the toggle is pressed.
    [[nodiscard]] bool IsOn(Option option) const noexcept;

    /// @brief Presses or releases a toggle, as a click does (Alt+C, Alt+W, Alt+R, Alt+L in a field).
    void Toggle(Option option);

    /// @brief The query the fields and toggles make.
    [[nodiscard]] ExplorerScan::Query MakeQuery() const;

    /// @brief Tab and Shift+Tab: filter, its toggles, search, its toggles, tree.
    void FocusNext(HWND from, bool back);

    HWND m_hwnd = nullptr;
    HWND m_main = nullptr;
    HWND m_filter = nullptr;     ///< File name filter.
    HWND m_search = nullptr;     ///< Search in the files' text.
    std::array<HWND, kOptionCount> m_options{};  ///< Push-like check boxes, see Option.
    HWND m_status = nullptr;
    HWND m_tree = nullptr;
    HWND m_tips = nullptr;
    HFONT m_font = nullptr;
    HIMAGELIST m_icons = nullptr;   ///< The system's small icons; not ours to destroy.
    mutable std::map<std::wstring, int> m_iconCache;  ///< Icon index by kind and extension.

    std::vector<std::filesystem::path> m_roots;
    std::vector<std::unique_ptr<Node>> m_nodes;  ///< The tree items' lParam.
    std::map<std::wstring, HTREEITEM> m_scanItems;  ///< Items made for the hits so far, by root and path.
    std::map<std::filesystem::path, std::shared_ptr<const Archive>> m_archives;
    std::vector<HTREEITEM> m_extra;  ///< Selected with Ctrl or Shift besides the caret.
    HTREEITEM m_anchor = nullptr;    ///< Where a Shift range starts.

    bool m_scanning = false;         ///< A scan is out.
    bool m_scanMode = false;         ///< The tree shows hits, not all items.
    unsigned m_generation = 0;       ///< Of the newest scan.
    std::stop_source m_scanStop;
    ExplorerScan::Summary m_summary;
    std::size_t m_files = 0;         ///< Files with hits shown.
    std::size_t m_matchCount = 0;    ///< Lines shown.
    bool m_statusError = false;
    bool m_selecting = false;        ///< The window changes the selection itself.
};
