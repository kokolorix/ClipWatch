/**
 * @file DockManager.h
 * @brief The docks of a MainWindow: which tool window is in which DockPane, and which edges are shown.
 *
 * A MainWindow has tool windows, the XPath filter (FilterWindow.h) and the
 * explorer (ExplorerWindow.h), each identified by a number of the host's
 * choosing. The manager puts them into DockPanes (DockPane.h):
 *
 * - at most one docked pane per edge (left, top, right, bottom); a tool
 *   docked to an edge that has a pane becomes another tab of it, as tool
 *   windows do in Visual Studio. The last page of a pane takes the pane
 *   with it;
 * - any number of floating panes, each in a window of its own. A floating
 *   pane dropped onto an edge where a pane is docked gives its pages to
 *   that pane.
 *
 * The edges can be switched off and on again (ShowSide), like the side bars
 * and the panel of Visual Studio Code: the pane of a switched off edge is
 * hidden with all its pages, which stay open. Opening or activating a tool
 * on a switched off edge switches it on.
 *
 * The host is told with WM_DOCK_PANE (DockNotify) when it has to lay out
 * again, save the tools' DockState, or a tool closes.
 */

#pragma once

#include "WindowState.h"
#include <windows.h>
#include <array>
#include <functional>
#include <string>
#include <vector>

class DockPane;

/// Sent to the host of a DockManager; @c wParam is a DockNotify, @c lParam the tool's id (0 for none).
constexpr UINT WM_DOCK_PANE = WM_APP + 42;

/// What WM_DOCK_PANE tells the host.
enum class DockNotify : WPARAM
{
    Layout,   ///< A pane is sized by its splitter: lay out again, nothing to save yet.
    Changed,  ///< Docked elsewhere, floating, size, floating window or shown edges changed: lay out again and save.
    Closing,  ///< The tool closes (its close button, or Close): save its DockState; its window is destroyed next.
};

/**
 * @brief The docks of one host window.
 */
class DockManager
{
public:
    explicit DockManager(HWND host) noexcept : m_host(host) {}
    DockManager(const DockManager&) = delete;
    DockManager& operator=(const DockManager&) = delete;

    /**
     * @brief Opens a tool where @p state says, or activates it if it is open.
     *
     * @param id      The host's number for the tool, not 0.
     * @param caption Name in the header and on the tab.
     * @param state   Edge, size, floating and the floating window's geometry.
     * @param create  Makes the tool's window as a child of the given pane.
     * @return The tool's window, or @c nullptr on failure.
     */
    HWND Open(int id, const std::wstring& caption, const DockState& state, const std::function<HWND(HWND pane)>& create);

    /// @brief Closes a tool: the host gets DockNotify::Closing, then its window is destroyed.
    void Close(int id);

    [[nodiscard]] bool IsOpen(int id) const noexcept { return Find(id) != nullptr; }

    /// @brief The tool's window, or @c nullptr if closed.
    [[nodiscard]] HWND Content(int id) const noexcept;

    /// @brief The tool whose window is or contains @p hwnd, or 0.
    [[nodiscard]] int ToolAt(HWND hwnd) const noexcept;

    /// @brief Where the tool is; for a closed one the state it was opened with last.
    [[nodiscard]] DockState State(int id) const;

    /// @brief Shows the tool: its edge on, its tab selected, its floating window in front.
    void Activate(int id);

    /// @brief Docks the tool to @p side, as its pane's buttons do.
    void Dock(int id, DockSide side);

    /// @brief Puts the tool into a floating window of its own, as the float button does.
    void Float(int id);

    // ------------------------------------------------------------ edges

    /// @brief @c true if a pane is docked to @p side (shown or not).
    [[nodiscard]] bool SideHasTools(DockSide side) const noexcept;

    /// @brief @c false if @p side is switched off.
    [[nodiscard]] bool SideShown(DockSide side) const noexcept { return !m_hidden[Index(side)]; }

    /// @brief Switches @p side on or off; the host gets DockNotify::Changed.
    void ShowSide(DockSide side, bool show);

    /// @brief The switched off edges, bit 1 << DockSide, for the settings.
    [[nodiscard]] unsigned HiddenSides() const noexcept;
    void SetHiddenSides(unsigned bits) noexcept;

    // ------------------------------------------------------------ host

    /**
     * @brief Gives the docked panes their strips of @p area: left and right first, over the whole
     *        height, then top and bottom between them, as Visual Studio Code does.
     *
     * @return What remains for the host's own children.
     */
    [[nodiscard]] RECT Layout(RECT area);

    void ApplyTheme();
    void UpdateFonts();

    /// @brief @c true if @p hwnd is in one of the panes or their floating windows.
    [[nodiscard]] bool Contains(HWND hwnd) const noexcept;

    /// @brief The floating windows, e.g. to hide and show them with the host.
    [[nodiscard]] std::vector<HWND> Frames() const;

    /// @brief Sends @p message to every tool window, e.g. WM_SETTINGCHANGE, which children do not get.
    void Broadcast(UINT message, WPARAM wParam, LPARAM lParam) const;

    // ------------------------------------------------------------ called by the panes

    /// @brief A button or menu item: @p content goes to @p side, into the pane there if there is one.
    void DockPage(DockPane& pane, HWND content, DockSide side);

    /// @brief A button or menu item: @p content into a floating window; a single page takes the pane along.
    void FloatPage(DockPane& pane, HWND content);

    /// @brief A floating pane dropped on an edge, or its header double-clicked: all its pages go there.
    void DockGroup(DockPane& pane, DockSide side);

    /// @brief A tab dragged out: @p content into a floating window that follows the mouse.
    void TearOffPage(DockPane& pane, HWND content, POINT cursor);

    /// @brief The close button or the tab's middle click.
    void ClosePage(HWND content);

    /// @brief The floating window's close box: all its pages.
    void ClosePane(DockPane& pane);

    /// @brief The pane moved, was sized or docked; @p save @c false while its splitter is dragged.
    void PaneChanged(DockPane& pane, bool save);

private:
    struct Tool
    {
        int          id = 0;
        HWND         content = nullptr;
        std::wstring caption;
        DockState    state;  ///< Kept up to date for State.
    };

    [[nodiscard]] static std::size_t Index(DockSide side) noexcept { return static_cast<std::size_t>(side); }

    [[nodiscard]] Tool* Find(int id) noexcept;
    [[nodiscard]] const Tool* Find(int id) const noexcept;
    [[nodiscard]] Tool* FindContent(HWND content) noexcept;
    [[nodiscard]] DockPane* PaneOf(HWND content) const noexcept;
    [[nodiscard]] DockPane* Docked(DockSide side) const noexcept;
    [[nodiscard]] std::vector<DockPane*> Panes() const;

    DockPane* NewPane(DockSide side, int size, const WindowState& placement);

    /// @brief Moves @p content from @p from to @p to and activates it there; @p from goes if empty.
    void MovePage(DockPane& from, HWND content, DockPane& to);

    /// @brief Destroys @p pane if it has no pages left.
    void DropIfEmpty(DockPane& pane);

    /// @brief Copies the pane's place into the states of its tools.
    void Remember(const DockPane& pane);

    void Notify(DockNotify notify, int id) const;

    HWND m_host = nullptr;
    std::vector<HWND> m_panes;   ///< Handles of the panes; DockPane::From gives the objects.
    std::vector<Tool> m_tools;
    std::vector<Tool> m_closed;  ///< States of closed tools, for State.
    std::array<bool, 4> m_hidden{};
};
