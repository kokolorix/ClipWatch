/**
 * @file ContentWindow.h
 * @brief Child window that shows, scrolls and selects the content.
 *
 * Wraps a ContentView in a window with a vertical scroll bar:
 *
 * - Mouse wheel, scroll bar and the keys Up, Down, Page Up, Page Down,
 *   Home and End scroll. Without word wrap the content may be wider than
 *   the window; then a horizontal scroll bar appears, and Shift+wheel, the
 *   tilt wheel and Left/Right scroll sideways.
 * - Dragging over text selects it, Shift+click extends the selection, a
 *   double click selects a word; dragging beyond the edge scrolls.
 * - Dragging over an image spans a rectangle on it.
 * - Ctrl+wheel zooms the images around the mouse pointer, in steps from
 *   5 % to 3200 %; ZoomImages does the same for the menu and the keyboard.
 *   Two fingers zoom them too (pinch, WM_GESTURE), continuously between
 *   the same limits, around the point between the fingers.
 *   Dragging with the middle button moves the view. A short label shows
 *   the new factor. Pictures from SVG are rendered anew once zooming
 *   pauses, so they stay sharp.
 * - RotateImage turns the image in the middle of the view by quarter
 *   turns; the context menu turns the one under the pointer. The spot in
 *   the middle of the view (or under the pointer) stays in place.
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
#include <optional>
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

    /**
     * @brief Replaces @p count blocks from @p first on, see ContentView::Splice.
     *
     * @param resetScroll @c true to show the content from the top.
     */
    void Splice(std::size_t first, std::size_t count, std::vector<ContentBlock>&& blocks, bool resetScroll);

    /// @brief The picture of the first image block, @c nullptr without one.
    [[nodiscard]] const ClipboardImage* FirstImage() const noexcept { return m_view.FirstImage(); }

    /// @brief Number of blocks.
    [[nodiscard]] std::size_t Count() const noexcept { return m_view.Count(); }

    /// @brief @c true if there is an image to zoom.
    [[nodiscard]] bool HasImages() const noexcept { return m_view.HasImages(); }

    /**
     * @brief Zooms the images, keeping the middle of the view in place.
     *
     * @param steps Zoom steps in (positive) or out (negative); 0 fits the
     *              images to the width again.
     */
    void ZoomImages(int steps);

    /// @brief The images' zoom in percent, 0 while they are fitted to the width.
    [[nodiscard]] int ImageZoomPercent() const noexcept;

    /// @brief @c true if ZoomImages(steps) would change anything.
    [[nodiscard]] bool CanZoomImages(int steps) const;

    /**
     * @brief Turns the image in the middle of the view, see ContentView::RotateImage.
     *
     * Not remembered: new content starts upright.
     *
     * @param quarterTurns Clockwise quarter turns; negative values turn
     *                     counter-clockwise.
     */
    void RotateImage(int quarterTurns);

    /// @brief Recreates the fonts after a system font change.
    void UpdateFonts();

    [[nodiscard]] bool HasSelection() const noexcept { return m_view.HasSelection(); }
    [[nodiscard]] std::wstring SelectedText() const { return m_view.SelectedText(); }
    [[nodiscard]] ClipboardImage SelectedImage() const { return m_view.SelectedImage(); }

    /// @brief Selects all text.
    void SelectAll();

    /// @brief Shows JSON and XML re-indented and CSV as a table, or not.
    void SetFormatting(bool formatting);

    [[nodiscard]] bool Formatting() const noexcept { return m_view.Formatting(); }

    /// @brief Wraps long lines at the window width, or scrolls sideways.
    void SetWordWrap(bool wrap);

    [[nodiscard]] bool WordWrap() const noexcept { return m_view.WordWrap(); }

    /// @brief Highlights the code content as @p language, or as detected.
    void SetLanguageOverride(std::optional<Language> language);

    [[nodiscard]] std::optional<Language> LanguageOverride() const noexcept { return m_view.LanguageOverride(); }
    [[nodiscard]] Language DetectedLanguage() const noexcept { return m_view.DetectedLanguage(); }
    [[nodiscard]] bool HasCode() const noexcept { return m_view.HasCode(); }

    /// @brief Leaves the text or code block to CodeWindow, see ContentView::SetCodeHosting.
    void SetCodeHosting(bool hosting);

    [[nodiscard]] bool HasHostedBlock() const noexcept { return m_view.HasHostedBlock(); }
    [[nodiscard]] const std::wstring& HostedText() const { return m_view.HostedText(); }
    [[nodiscard]] Language HostedLanguage() const noexcept { return m_view.HostedLanguage(); }
    [[nodiscard]] const std::vector<SyntaxRun>& HostedRuns() const { return m_view.HostedRuns(); }
    [[nodiscard]] bool HasVisibleBlocks() const noexcept { return m_view.HasVisibleBlocks(); }

    /**
     * @brief Height the content needs at a given window width, margins included.
     *
     * Lets the parent give a short header (file name, properties) just the
     * room it needs above the CodeWindow.
     */
    [[nodiscard]] int PreferredHeight(int width);

    /// @brief Lays the content out for the current size again, e.g. after PreferredHeight.
    void Relayout();

private:
    /// @brief Copy, Select all and Copy as Base64, enabled as in the top level window's menu bar.
    void OnContextMenu(POINT screen);

    /// What a drag with the left button does.
    enum class Drag
    {
        None,
        Text,   ///< Extends the text selection.
        Image,  ///< Spans a rectangle on an image.
        Pan     ///< Moves the view (middle button).
    };

    explicit ContentWindow(HWND hwnd) noexcept : m_hwnd(hwnd) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    void UpdateLayout();
    void ApplyLayout();
    void ScrollTo(int position);
    void ScrollToX(int position);
    [[nodiscard]] int MaximumScroll() const;
    [[nodiscard]] int MaximumScrollX() const;
    [[nodiscard]] int WheelStep(bool horizontal) const;
    [[nodiscard]] int PageSize() const;
    [[nodiscard]] POINT ToContent(POINT client) const noexcept;

    void OnPaint();
    void ZoomImagesAt(int steps, POINT client);

    /// @brief Sets the image zoom to @p zoom (0 fits), the spot at @p client staying in place.
    void ZoomImagesTo(double zoom, POINT client);

    /// @brief Pinch on a touch screen: GID_ZOOM zooms the images; other gestures are Windows'.
    /// @return @c true if handled.
    bool OnGesture(HGESTUREINFO handle);
    void RotateImageAt(int quarterTurns, POINT client);
    void ShowZoomLabel(std::wstring text);
    [[nodiscard]] RECT ZoomLabelRect(HDC hdc) const;
    void OnButtonDown(POINT client, bool extend, bool doubleClick);
    void UpdateDrag(POINT client);
    void OnAutoScroll();
    void EndDrag();
    void SelectionChanged();

    HWND        m_hwnd = nullptr;
    ContentView m_view;
    int         m_scroll = 0;          ///< Topmost visible content pixel.
    int         m_scrollX = 0;         ///< Leftmost visible content pixel.
    int         m_wheelRemainderX = 0; ///< Horizontal wheel delta not yet scrolled.
    bool        m_laying = false;      ///< UpdateLayout is running.
    bool        m_layAgain = false;    ///< The client size changed meanwhile.
    int         m_wheelRemainder = 0;  ///< Wheel delta not yet scrolled.

    Drag        m_drag = Drag::None;
    std::size_t m_dragImage = 0;       ///< Image block of an image drag.
    POINT       m_dragFrom{};          ///< Start of an image drag, in image pixels.
    POINT       m_lastMouse{};         ///< Last mouse position during a drag, client coordinates.
    POINT       m_panScroll{};         ///< Scroll position (x, y) when a pan started.

    int          m_zoomWheelRemainder = 0;  ///< Ctrl+wheel delta not yet zoomed.
    double       m_pinchDistance = 0;       ///< Between the fingers when the pinch began; 0 if none.
    double       m_pinchScale = 0;          ///< Display scale of the image under them then.
    std::wstring m_zoomLabel;               ///< Shown factor after zooming; empty when hidden.
};
