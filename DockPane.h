/**
 * @file DockPane.h
 * @brief A pane that docks to an edge of a window or floats in a window of its own, with tabs.
 *
 * Works like the tool windows of Visual Studio and the panels of Visual
 * Studio Code: a DockPane holds one or more pages (child windows such as
 * the XPath filter, FilterWindow.h, or the explorer, ExplorerWindow.h) and
 * puts a header above them with the name of the active page and buttons;
 * with more than one page, tabs below them switch between the pages, as in
 * Visual Studio:
 *
 * @code
 *   Explorer                                   [|# ] [_#_] [ #|] [ ^ ] [ x ]
 *   +----------------------------------------------------------------------+
 *   | active page                                                          |
 *   +----------------------------------------------------------------------+
 *   [ Explorer ] [ XPath filter ]
 * @endcode
 *
 * - Docked, it is a child of its host window (MainWindow) and takes a strip
 *   of the host's area at the left, top, right or bottom edge; the host
 *   gives it that area in its layout (DockManager::Layout, Place). Between
 *   the pane and the rest of the host is a splitter: dragging it changes
 *   the width or height.
 * - Floating, it moves into a window of its own, owned by the host, which
 *   can be moved and sized anywhere, also onto another monitor.
 *
 * The buttons act on the active page: they dock it to the left, bottom or
 * right (the one the pane is docked to is shown pressed), make it float,
 * and close it. A page docked where another pane is already docked becomes
 * a tab of that pane. A right click on the header or a tab offers the same
 * in a menu, together with "top". A double click on the header switches the
 * whole pane between docked and floating.
 *
 * Dragging the header of a docked pane takes the pane with all its pages
 * out into a floating window which follows the mouse; dragging a tab out
 * takes only that page. While a floating window is moved, by its title bar
 * or by the header, a highlight shows where it docks when the mouse is
 * released: near an edge of the host's area, within a third of its width or
 * height; a pane docked there already takes its pages as tabs. With Ctrl
 * held down it does not dock. A middle click on a tab closes its page.
 *
 * The decisions that involve other panes (which pane a page goes to, when a
 * pane is made or destroyed) are taken by the DockManager the pane belongs
 * to; the pane tells it of every change. The host answers WM_DOCK_AREA with
 * the part of its client area the panes may dock in, e.g. below its
 * toolbar.
 *
 * Like the other windows of ClipWatch the object belongs to its window
 * handle and is deleted with it.
 */

#pragma once

#include "WindowState.h"
#include <windows.h>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

class DockManager;

/**
 * Sent by a DockPane to its host for the area it may dock in: @c lParam
 * points to a RECT that receives it, in client coordinates of the host.
 * The host returns @c TRUE; otherwise its whole client area is used.
 */
constexpr UINT WM_DOCK_AREA = WM_APP + 43;

/**
 * @brief The pane; owned by its window handle.
 */
class DockPane
{
public:
    /// @brief A child window shown in the pane, with its tab.
    struct Page
    {
        HWND         content = nullptr;
        std::wstring caption;  ///< In the header and on the tab, e.g. "XPath filter".
        std::wstring title;    ///< Of the floating window while the page is active, e.g. "XPath filter - ClipWatch 2".
    };

    /// @brief Registers the window classes; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates an empty, hidden pane for @p host, docked to @p side.
     *
     * Put pages in with AddPage, then show it with Show, docked or floating.
     *
     * @param manager   Decides where pages go; outlives the pane.
     * @param host      The window the pane docks in; also owns its floating window.
     * @param side      The edge it docks to, or goes back to from floating.
     * @param size      Width or height at 96 DPI; 0 for a share of the host's area.
     * @param placement The floating window's geometry; none for a place beside the pane or the host.
     * @return The pane, or @c nullptr on failure.
     */
    static DockPane* Create(DockManager& manager, HWND host, DockSide side, int size, const WindowState& placement);

    /// @brief The object behind a pane handle, or @c nullptr.
    [[nodiscard]] static DockPane* From(HWND hwnd) noexcept;

    /// @brief The pane's own window, a child of the host or of the floating window.
    [[nodiscard]] HWND Handle() const noexcept { return m_hwnd; }

    /// @brief The floating window, or @c nullptr while docked.
    [[nodiscard]] HWND Frame() const noexcept { return m_frame; }

    /// @brief The window that has the pane on the screen: the floating window, or the pane while docked.
    [[nodiscard]] HWND Outer() const noexcept { return m_frame != nullptr ? m_frame : m_hwnd; }

    // ------------------------------------------------------------ pages

    /// @brief Takes @p page: its content becomes a child of the pane, after the other pages.
    void AddPage(Page page, bool activate);

    /// @brief Gives @p content up: hidden, still a child of the pane until it is added elsewhere or destroyed.
    std::optional<Page> TakePage(HWND content);

    /// @brief Shows @p content's page; the others are hidden.
    void ActivatePage(HWND content);

    [[nodiscard]] std::size_t PageCount() const noexcept { return m_pages.size(); }
    [[nodiscard]] HWND PageContent(std::size_t index) const noexcept;
    [[nodiscard]] bool HasPage(HWND content) const noexcept;

    /// @brief The page shown, or @c nullptr if there are none.
    [[nodiscard]] HWND ActivePage() const noexcept;

    /// @brief Title of the floating window while @p content is active; the header keeps the caption.
    void SetTitle(HWND content, const std::wstring& title);

    // ------------------------------------------------------------ the pane

    /// @brief Shows the pane: docked (the host lays out), or in its floating window.
    void Show(bool floating);

    /// @brief Hides a docked pane, e.g. because its side is switched off; the pages stay.
    void Hide();

    /// @brief Destroys the pane with its pages and the floating window.
    void Destroy();

    /// @brief @c true while the pane is in a window of its own.
    [[nodiscard]] bool Floating() const noexcept { return m_floating; }

    /// @brief The edge it is docked to, or goes back to from floating.
    [[nodiscard]] DockSide Side() const noexcept { return m_side; }

    /// @brief Width or height at 96 DPI; 0 while it has its default share.
    [[nodiscard]] int Size() const noexcept { return m_size; }

    /// @brief The floating window's restored rectangle, also after it docked again.
    [[nodiscard]] const WindowState& Placement() const noexcept { return m_placement; }

    /**
     * @brief Docks the pane with all its pages to @p side of the host, out of the floating window if it floats.
     *
     * The DockManager decides whether that is right (DockManager::DockGroup);
     * this only moves the pane. The focus goes into the active page.
     *
     * @param capture Keeps the floating window's geometry first (not after a drop, which moved it).
     */
    void DockTo(DockSide side, bool capture);

    /**
     * @brief Puts the pane into a floating window.
     *
     * The window opens where the last one was, moved onto a monitor if that
     * place is no longer visible; the first time over the place the pane had
     * when docked, or beside the host.
     */
    void Float();

    /**
     * @brief Floats the pane and lets the mouse drag its window by the title bar, from @p cursor.
     *
     * @param size Size of the window for a pane that never floated, e.g. the one the page came from.
     */
    void TearOff(POINT cursor, SIZE size);

    /**
     * @brief Lays the docked pane out in the host: takes its strip of @p area.
     *
     * The size is kept between a minimum and what leaves the rest of the
     * area usable. Does nothing while floating or hidden.
     *
     * @param area Part of the host's client area still free, in its client coordinates.
     * @return What remains of @p area for the host's other children.
     */
    [[nodiscard]] RECT Place(const RECT& area);

    /// @brief Repaints in the current Theme colours after a switch between light and dark.
    void ApplyTheme();

    /// @brief Takes the new system font for the header; the host calls it on WM_SETTINGCHANGE.
    void UpdateFonts();

    /// @brief @c true if @p hwnd is the pane, its floating window or one of their children.
    [[nodiscard]] bool Contains(HWND hwnd) const noexcept;

private:
    /// The buttons in the header, from left to right.
    enum class Button
    {
        DockLeft,
        DockBottom,
        DockRight,
        Float,
        Close,
        Count,
        None = Count,
    };

    DockPane(HWND hwnd, HWND host) noexcept : m_hwnd(hwnd), m_host(host) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK FrameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PreviewProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleFrameMessage(HWND frame, UINT message, WPARAM wParam, LPARAM lParam);

    void OnCreate();
    void Layout();
    void Paint(HDC hdc) const;
    void PaintTabs(HDC hdc) const;
    void DrawButton(HDC hdc, Button button, const RECT& rect) const;
    void CreateFont();
    void UpdateTips();
    void UpdateFrameTitle();

    [[nodiscard]] UINT Dpi() const noexcept;
    [[nodiscard]] int Scale(int value) const noexcept;
    [[nodiscard]] int HeaderHeight() const noexcept;
    [[nodiscard]] int TabHeight() const noexcept;    ///< 0 with a single page: no tabs.
    [[nodiscard]] int SplitterSize() const noexcept;

    /// @brief Starts dragging the splitter at @p screen.
    void BeginSplitterDrag(POINT screen);

    /// @brief The splitter dragged to @p screen: the pane takes its new size.
    void DragSplitterTo(POINT screen);
    [[nodiscard]] bool Horizontal() const noexcept;  ///< Docked left or right: the splitter moves sideways.
    [[nodiscard]] RECT SplitterRect() const noexcept;
    [[nodiscard]] RECT InnerRect() const noexcept;   ///< Client area without the splitter.
    [[nodiscard]] RECT HeaderRect() const noexcept;
    [[nodiscard]] RECT ContentRect() const noexcept;
    [[nodiscard]] RECT TabStripRect() const noexcept;
    [[nodiscard]] std::vector<RECT> TabRects() const;
    [[nodiscard]] int TabAt(POINT point) const;      ///< -1 if none.
    [[nodiscard]] RECT ButtonRect(Button button) const noexcept;
    [[nodiscard]] Button ButtonAt(POINT point) const noexcept;
    [[nodiscard]] bool ButtonShown(Button button) const noexcept;
    [[nodiscard]] std::size_t ActiveIndex() const noexcept { return m_active; }

    /// @brief The area the pane may dock in, in screen coordinates.
    [[nodiscard]] RECT DockArea() const;

    /// @brief Size in pixels along the docking direction for @p side in @p area, as Place would make it.
    [[nodiscard]] int PixelSize(DockSide side, const RECT& area) const;

    /// @brief The edge the floating window docks to if released at @p cursor, if any.
    [[nodiscard]] bool DropTarget(POINT cursor, DockSide& side, RECT& preview) const;
    void ShowPreview(const RECT* rect);

    void OnButton(Button button);
    void ShowMenu(POINT screen);
    void FocusContent() const;
    [[nodiscard]] bool CreateFrame(const WindowState& placement);
    void CaptureFramePlacement();
    void Changed(bool save) const;

    HWND m_hwnd = nullptr;
    HWND m_host = nullptr;
    DockManager* m_manager = nullptr;
    HWND m_frame = nullptr;     ///< The floating window; @c nullptr while docked.
    HWND m_preview = nullptr;   ///< Highlight of the drop target while the floating window moves.
    HWND m_tips = nullptr;
    HFONT m_font = nullptr;     ///< Header, semibold.
    HFONT m_tabFont = nullptr;  ///< Tabs, regular.
    int m_fontHeight = 0;

    std::vector<Page> m_pages;
    std::size_t m_active = 0;
    DockSide m_side = DockSide::Right;
    int m_size = 0;             ///< At 96 DPI; 0: a share of the host's area.
    bool m_floating = false;
    WindowState m_placement;    ///< The floating window, restored rectangle.
    HWND m_lastFocus = nullptr; ///< Had the focus when the floating window was deactivated.

    // Mouse
    Button m_hot = Button::None;
    Button m_pressed = Button::None;
    int m_hotTab = -1;
    bool m_tracking = false;     ///< TrackMouseEvent is on for WM_MOUSELEAVE.
    bool m_sizing = false;       ///< The splitter is being dragged.
    bool m_touchSizing = false;  ///< ... by a finger: mouse moves are ignored meanwhile.
    bool m_splitterHot = false;
    POINT m_dragStart{};         ///< Screen position of the mouse when the drag began.
    int m_dragSize = 0;          ///< Size in pixels when the splitter drag began.
    bool m_headerDown = false;   ///< The left button went down on the header, not on a button.
    int m_tabDown = -1;          ///< The left button went down on this tab.
    bool m_inSizeMove = false;   ///< The floating window is being moved or sized.
    bool m_moving = false;       ///< The floating window is being moved.
    bool m_hasTarget = false;    ///< While moving: released now, it docks to m_target.
    DockSide m_target = DockSide::Right;
    RECT m_previewRect{};        ///< Where m_preview is.
};
