/**
 * @file MarkdownView.h
 * @brief Shows Markdown rendered, with text that can be selected and copied.
 *
 * A read-only RichEdit control (Msftedit.dll, built into Windows) filled with
 * the RTF that MarkdownToRtf (MarkdownRtf.h) writes. It behaves like a page
 * in a browser: the text wraps at the window width, selecting with mouse or
 * keyboard works as usual, links open in the default browser, Ctrl+wheel
 * zooms. The RTF is written anew when the width changes, so tables, code
 * boxes and rules fill the window.
 *
 * The control is a child of the MainWindow and sends it its notifications
 * (WM_NOTIFY); MainWindow passes them to HandleNotify. Copying the
 * selection is MainWindow's: SelectedText and SelectedRtf give what it puts
 * on the clipboard.
 */

#pragma once

#include <windows.h>
#include <string>
#include <string_view>

/**
 * @brief The Markdown view; owned by its window handle.
 */
class MarkdownView
{
public:
    /**
     * @brief Creates the view, hidden.
     *
     * @return The window, or @c nullptr if RichEdit is not available.
     */
    static HWND Create(HWND parent, int id, HINSTANCE instance);

    /// @brief The view behind a window made by Create; @c nullptr for others.
    [[nodiscard]] static MarkdownView* From(HWND hwnd) noexcept;

    /**
     * @brief Shows Markdown; does nothing if it is the text shown already.
     *
     * New text starts at the top; the same text keeps its position.
     */
    void SetMarkdown(std::wstring_view markdown);

    /// @brief Empties the view and forgets its text.
    void Clear();

    /// @brief Background, text and link colours from the current theme; renders anew.
    void ApplyTheme();

    [[nodiscard]] HWND Handle() const noexcept { return m_hwnd; }
    [[nodiscard]] bool Contains(HWND hwnd) const noexcept { return hwnd != nullptr && hwnd == m_hwnd; }
    void Focus() const;

    [[nodiscard]] bool HasSelection() const;
    void SelectAll();

    /// @brief The selected text as plain text, with CRLF line ends.
    [[nodiscard]] std::wstring SelectedText() const;

    /**
     * @brief The selection as RTF, in the light colours whatever the theme.
     *
     * Pasted into Word or Outlook it keeps headings, emphasis, lists, tables
     * and links; dark mode's light text would vanish on a white page.
     */
    [[nodiscard]] std::string SelectedRtf() const;

    /// @brief Zoom in percent (100 is normal size).
    [[nodiscard]] int ZoomPercent() const;

    /// @brief Sets the zoom, clamped to 50 ... 400 %.
    void SetZoom(int percent);

    /**
     * @brief Handles a notification of the view: opens clicked links.
     *
     * @return @c true if @p header came from this view.
     */
    bool HandleNotify(const NMHDR* header);

    static constexpr int kMinZoom = 50;
    static constexpr int kMaxZoom = 400;

private:
    explicit MarkdownView(HWND hwnd) : m_hwnd(hwnd) {}

    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id,
                                 DWORD_PTR data);

    /// @brief Writes the RTF for the current width and colours and loads it.
    void Render();

    /// @brief Text width in twips for the current client width.
    [[nodiscard]] long TextWidth() const;

    void UpdateFormattingRect() const;

    HWND         m_hwnd = nullptr;
    std::wstring m_markdown;         ///< The text shown.
    int          m_renderedWidth = -1;  ///< Client width the RTF was written for.
};
