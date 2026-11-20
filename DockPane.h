/**
 * @file DockPane.h
 * @brief A pane that docks to an edge of a window or floats in a window of its own.
 *
 * Works like the panels of Visual Studio Code: a DockPane holds one child
 * window, its content (the XPath filter, FilterWindow.h), and puts a header
 * above it with the name and buttons:
 *
 * @code
 *   XPath filter                               [|# ] [_#_] [ #|] [ ^ ] [ x ]
 *   +----------------------------------------------------------------------+
 *   | content                                                              |
 * @endcode
 *
 * - Docked, it is a child of its host window (MainWindow) and takes a strip
 *   of the host's area at the left, top, right or bottom edge; the host
 *   gives it that area in its layout (Place). Between the pane and the rest
 *   of the host is a splitter: dragging it changes the width or height.
 * - Floating, it moves into a window of its own, owned by the host, which
 *   can be moved and sized anywhere, also onto another monitor.
 *
 * The buttons dock the pane to the left, bottom or right (the one it is
 * docked to is shown pressed), make it float, and close it. A right click
 * on the header offers the same in a menu, together with "top". A double
 * click on the header switches between docked and floating.
 *
 * Dragging the header of a docked pane takes it out into a floating window
 * which follows the mouse. While a floating window is moved, by its title
 * bar or by the header, a highlight shows where it docks when the mouse is
 * released: near an edge of the host's area, within a third of its width or
 * height. With Ctrl held down it does not dock.
 *
 * The host is told of every change with WM_DOCK_PANE (see DockNotify): it
 * lays out its children again, saves the DockState and closes the pane on
 * request. It answers WM_DOCK_AREA with the part of its client area the
 * pane may dock in, e.g. below its toolbar.
 *
 * Like the other windows of ClipWatch the object belongs to its window
 * handle and is deleted with it.
 */

#pragma once

#include "WindowState.h"
#include <windows.h>
#include <string>

/// Sent to the host of a DockPane; @c wParam is a DockNotify, @c lParam the pane's handle.
constexpr UINT WM_DOCK_PANE = WM_APP + 42;

/**
 * Sent by a DockPane to its host for the area it may dock in: @c lParam
 * points to a RECT that receives it, in client coordinates of the host.
 * The host returns @c TRUE; otherwise its whole client area is used.
 */
constexpr UINT WM_DOCK_AREA = WM_APP + 43;

/// What WM_DOCK_PANE tells the host.
enum class DockNotify : WPARAM
{
    Layout,   ///< The size changes while the splitter is dragged: lay out again, nothing to save yet.
    Changed,  ///< Docked elsewhere, floating, size or floating window changed: lay out again and save DockState.
    Close,    ///< The close button or the floating window's close box: the host destroys the pane (Destroy).
};

/**
 * @brief The pane; owned by its window handle.
 */
class DockPane
{
public:
    /// @brief Registers the window classes; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates a pane for @p host as @p state says, still empty and hidden.
     *
     * Put the content in with SetContent, then show it with Show. A pane
     * that is to float gets its window only in Show.
     *
     * @param host    The window the pane docks in; also owns its floating window.
     * @param caption Name in the header, e.g. "XPath filter".
     * @param state   Edge, size, floating and the floating window's geometry.
     * @return The pane, or @c nullptr on failure.
     */
    static DockPane* Create(HWND host, const std::wstring& caption, const DockState& state);

    /// @brief The object behind a pane handle, or @c nullptr.
    [[nodiscard]] static DockPane* From(HWND hwnd) noexcept;

    /// @brief The pane's own window, a child of the host or of the floating window.
    [[nodiscard]] HWND Handle() const noexcept { return m_hwnd; }

    /// @brief The floating window, or @c nullptr while docked.
    [[nodiscard]] HWND Frame() const noexcept { return m_frame; }

    /// @brief The window that has the pane on the screen: the floating window, or the pane while docked.
    [[nodiscard]] HWND Outer() const noexcept { return m_frame != nullptr ? m_frame : m_hwnd; }

    /// @brief Takes @p content, a child window of the pane, and fills the pane below the header with it.
    void SetContent(HWND content);

    /// @brief Shows the pane: docked (the host lays out), or in its floating window.
    void Show();

    /// @brief Destroys the pane with its content and the floating window.
    void Destroy();

    /// @brief Title of the floating window, e.g. "XPath filter - ClipWatch 2"; the header keeps the caption.
    void SetTitle(const std::wstring& title);

    /// @brief @c true while the pane is in a window of its own.
    [[nodiscard]] bool Floating() const noexcept { return m_floating; }

    /// @brief The edge it is docked to, or goes back to from floating.
    [[nodiscard]] DockSide Side() const noexcept { return m_side; }

    /// @brief Where the pane is, for saving.
    [[nodiscard]] DockState State() const;

    /**
     * @brief Docks the pane to @p side of the host, out of the floating window if it floats.
     *
     * The host is told with DockNotify::Changed. The focus goes into the pane.
     */
    void Dock(DockSide side);

    /**
     * @brief Puts the pane into a floating window.
     *
     * The window opens where the last one was, moved onto a monitor if that
     * place is no longer visible; the first time over the place the pane had
     * when docked, or beside the host. The host is told with DockNotify::Changed.
     */
    void Float();

    /**
     * @brief Lays the docked pane out in the host: takes its strip of @p area.
     *
     * The size is kept between a minimum and what leaves the rest of the
     * area usable. Does nothing while floating.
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
    void DrawButton(HDC hdc, Button button, const RECT& rect) const;
    void CreateFont();
    void UpdateTips();

    [[nodiscard]] UINT Dpi() const noexcept;
    [[nodiscard]] int Scale(int value) const noexcept;
    [[nodiscard]] int HeaderHeight() const noexcept;
    [[nodiscard]] int SplitterSize() const noexcept;
    [[nodiscard]] bool Horizontal() const noexcept;  ///< Docked left or right: the splitter moves sideways.
    [[nodiscard]] RECT SplitterRect() const noexcept;
    [[nodiscard]] RECT HeaderRect() const noexcept;
    [[nodiscard]] RECT ButtonRect(Button button) const noexcept;
    [[nodiscard]] Button ButtonAt(POINT point) const noexcept;
    [[nodiscard]] bool ButtonShown(Button button) const noexcept;

    /// @brief The area the pane may dock in, in screen coordinates.
    [[nodiscard]] RECT DockArea() const;

    /// @brief Size in pixels along the docking direction for @p side in @p area, as Place would make it.
    [[nodiscard]] int PixelSize(DockSide side, const RECT& area) const;

    /// @brief The edge the floating window docks to if released at @p cursor, if any.
    [[nodiscard]] bool DropTarget(POINT cursor, DockSide& side, RECT& preview) const;
    void ShowPreview(const RECT* rect);

    void Notify(DockNotify notify) const;
    /// @brief Docks to @p side; @p capture keeps the floating window's geometry first (not after a drop).
    void DockTo(DockSide side, bool capture);
    void OnButton(Button button);
    void ShowMenu(POINT screen);
    /// @brief Floats the pane and lets the mouse drag its window by the title bar, from @p cursor.
    void TearOff(POINT cursor);
    void FocusContent() const;
    [[nodiscard]] bool CreateFrame(const WindowState& placement);
    void CaptureFramePlacement();

    HWND m_hwnd = nullptr;
    HWND m_host = nullptr;
    HWND m_content = nullptr;
    HWND m_frame = nullptr;     ///< The floating window; @c nullptr while docked.
    HWND m_preview = nullptr;   ///< Highlight of the drop target while the floating window moves.
    HWND m_tips = nullptr;
    HFONT m_font = nullptr;
    int m_fontHeight = 0;

    std::wstring m_caption;
    std::wstring m_title;
    DockSide m_side = DockSide::Right;
    int m_size = 0;             ///< At 96 DPI; 0: a share of the host's area.
    bool m_floating = false;
    bool m_floatOnShow = false; ///< Created for floating: Show makes the window.
    WindowState m_placement;    ///< The floating window, restored rectangle.
    HWND m_lastFocus = nullptr; ///< Had the focus when the floating window was deactivated.

    // Mouse
    Button m_hot = Button::None;
    Button m_pressed = Button::None;
    bool m_tracking = false;     ///< TrackMouseEvent is on for WM_MOUSELEAVE.
    bool m_sizing = false;       ///< The splitter is being dragged.
    bool m_splitterHot = false;
    POINT m_dragStart{};         ///< Screen position of the mouse when the drag began.
    int m_dragSize = 0;          ///< Size in pixels when the splitter drag began.
    bool m_headerDown = false;   ///< The left button went down on the header, not on a button.
    bool m_inSizeMove = false;   ///< The floating window is being moved or sized.
    bool m_moving = false;       ///< The floating window is being moved.
    bool m_hasTarget = false;    ///< While moving: released now, it docks to m_target.
    DockSide m_target = DockSide::Right;
    RECT m_previewRect{};        ///< Where m_preview is.
};
