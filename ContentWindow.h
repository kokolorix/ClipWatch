/**
 * @file ContentWindow.h
 * @brief Child window that shows, scrolls and selects the content.
 *
 * Wraps a ContentView in a window with a vertical scroll bar:
 *
 * - Mouse wheel, scroll bar and the keys Up, Down, Page Up, Page Down,
 *   Home and End scroll.
 * - Dragging over text selects it, Shift+click extends the selection, a
 *   double click selects a word; dragging beyond the edge scrolls.
 * - Dragging over an image spans a rectangle on it.
 * - Escape clears the selection.
 *
 * Painting is double buffered, so dragging a selection does not flicker.
 * The parent is told about selection changes with
 * @c WM_CONTENT_SELECTION_CHANGED; copying is the parent's business.
 */

#pragma once

#include "ContentView.h"
#include <windows.h>
#include <cstddef>
#include <string>
#include <vector>

/// Sent to the parent when the selection changed; @c wParam is @c TRUE if
/// something is selected.
constexpr UINT WM_CONTENT_SELECTION_CHANGED = WM_APP + 20;

/**
 * @brief The content child window; one instance per window handle.
 */
class ContentWindow
{
public:
    /// @brief Registers the window class; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates a content window.
     *
     * @param parent   Parent window, receives the notifications.
     * @param id       Child window identifier.
     * @param instance Module instance.
     * @return The window, or @c nullptr on failure.
     */
    static HWND Create(HWND parent, int id, HINSTANCE instance);

    /// @brief The object behind a content window handle, or @c nullptr.
    [[nodiscard]] static ContentWindow* From(HWND hwnd) noexcept;

    /**
     * @brief Replaces blocks from @p first on, see ContentView::Replace.
     *
     * @param first       Index of the first block to replace.
     * @param blocks      New blocks.
     * @param resetScroll @c true to show the content from the top.
     */
    void Replace(std::size_t first, std::vector<ContentBlock>&& blocks, bool resetScroll);

    /// @brief Number of blocks.
    [[nodiscard]] std::size_t Count() const noexcept { return m_view.Count(); }

    /// @brief Recreates the fonts after a system font change.
    void UpdateFonts();

    [[nodiscard]] bool HasSelection() const noexcept { return m_view.HasSelection(); }
    [[nodiscard]] std::wstring SelectedText() const { return m_view.SelectedText(); }
    [[nodiscard]] ClipboardImage SelectedImage() const { return m_view.SelectedImage(); }

    /// @brief Selects all text.
    void SelectAll();

private:
    /// What a drag with the left button does.
    enum class Drag
    {
        None,
        Text,   ///< Extends the text selection.
        Image   ///< Spans a rectangle on an image.
    };

    explicit ContentWindow(HWND hwnd) noexcept : m_hwnd(hwnd) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    void UpdateLayout();
    void ScrollTo(int position);
    [[nodiscard]] int MaximumScroll() const;
    [[nodiscard]] int PageSize() const;
    [[nodiscard]] POINT ToContent(POINT client) const noexcept;

    void OnPaint();
    void OnButtonDown(POINT client, bool extend, bool doubleClick);
    void UpdateDrag(POINT client);
    void OnAutoScroll();
    void EndDrag();
    void SelectionChanged();

    HWND        m_hwnd = nullptr;
    ContentView m_view;
    int         m_scroll = 0;          ///< Topmost visible content pixel.
    int         m_wheelRemainder = 0;  ///< Wheel delta not yet scrolled.

    Drag        m_drag = Drag::None;
    std::size_t m_dragImage = 0;       ///< Image block of an image drag.
    POINT       m_dragFrom{};          ///< Start of an image drag, in image pixels.
    POINT       m_lastMouse{};         ///< Last mouse position during a drag, client coordinates.
};
