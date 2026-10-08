/**
 * @file ContentView.h
 * @brief Layout, painting, hit testing and selection of the window content.
 *
 * The content is a vertical list of blocks: plain text, headings, monospaced
 * text (file contents, hex dumps), notes, two-column property tables and
 * images. ContentView measures them for a given width and paints the part
 * that intersects the update region; scrolling stays with the caller.
 *
 * Text is laid out here rather than with @c DrawText, because selecting it
 * needs the position of every character: lines are broken at spaces, tabs,
 * hyphens and path separators, words longer than a line are broken anywhere.
 *
 * Two kinds of selection exist, never both at once:
 * - a text selection from an anchor to a caret position, which may span
 *   several blocks;
 * - a rectangle on one image, in image pixels.
 */

#pragma once

#include "ClipboardImage.h"
#include <windows.h>
#include <compare>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief One piece of content shown in the main window.
 */
struct ContentBlock
{
    /// @brief How a block is rendered.
    enum class Style
    {
        Text,        ///< Proportional, word wrapped text.
        Heading,     ///< Bold, word wrapped; paths break at separators.
        Monospace,   ///< Fixed pitch, word wrapped, tabs every four characters.
        Note,        ///< Grey italic remark such as "Reading files...".
        Properties,  ///< Two-column table of label and value.
        Image        ///< A picture, fitted to the available width.
    };

    /// One row of a property table: label and value.
    using Property = std::pair<std::wstring, std::wstring>;

    Style                 style = Style::Text;  ///< Rendering of the block.
    std::wstring          text;                 ///< Content of the text styles.
    std::vector<Property> properties;           ///< Rows of a property table.
    ClipboardImage        image;                ///< Picture of an image block.

    /// @brief Creates a block of one of the text styles.
    [[nodiscard]] static ContentBlock MakeText(Style style, std::wstring text);

    /// @brief Creates a property table.
    [[nodiscard]] static ContentBlock MakeProperties(std::vector<Property> properties);

    /// @brief Creates an image block.
    [[nodiscard]] static ContentBlock MakeImage(ClipboardImage image);
};

/**
 * @brief A position in the text of the content.
 *
 * The text of a property table is "label<TAB>value<CR><LF>" per row, which
 * is also what copying a selected table produces.
 */
struct TextPosition
{
    std::size_t block = 0;   ///< Index of the block.
    std::size_t offset = 0;  ///< Character offset within the block's text.

    auto operator<=>(const TextPosition&) const = default;
};

/**
 * @brief Measures, paints and hit tests a list of ContentBlock.
 *
 * All coordinates are content coordinates: (0, 0) is the top left corner of
 * the first block, independent of scrolling.
 */
class ContentView
{
public:
    /// @brief What is under a point.
    enum class HitKind
    {
        None,   ///< Empty space; @c position is still the nearest text position.
        Text,   ///< A line of text.
        Image   ///< An image; @c imageBlock and @c imagePoint are valid.
    };

    /// @brief Result of HitTest.
    struct Hit
    {
        HitKind      kind = HitKind::None;
        TextPosition position;          ///< Nearest text position.
        std::size_t  imageBlock = 0;    ///< Block of the image under the point.
        POINT        imagePoint{};      ///< Point in image pixels.
    };

    ContentView() = default;
    ~ContentView();

    ContentView(const ContentView&)            = delete;
    ContentView& operator=(const ContentView&) = delete;

    /**
     * @brief (Re)creates the fonts from the current system settings.
     *
     * Uses the message font of the non-client metrics for text and Consolas
     * at the same height for monospaced blocks. Call once before the first
     * layout and again on @c WM_SETTINGCHANGE.
     */
    void UpdateFonts();

    /**
     * @brief Replaces all blocks from @p first on and clears the selection.
     *
     * Blocks before @p first are kept, which lets the clipboard text and
     * image stay while the file section is filled in later.
     *
     * @param first  Index of the first block to replace; clamped to the count.
     * @param blocks New blocks appended after the kept ones.
     */
    void Replace(std::size_t first, std::vector<ContentBlock>&& blocks);

    /// @brief Number of blocks.
    [[nodiscard]] std::size_t Count() const noexcept { return m_blocks.size(); }

    /**
     * @brief Measures all blocks for a given width.
     *
     * @param hdc   Device context used for text measurement.
     * @param width Available width in pixels.
     */
    void Layout(HDC hdc, int width);

    /// @brief Total height of the last layout in pixels.
    [[nodiscard]] int Height() const noexcept { return m_height; }

    /// @brief Height of one line of text, the unit of line scrolling.
    [[nodiscard]] int LineHeight() const noexcept { return m_lineHeight; }

    /**
     * @brief Paints the blocks that intersect @p clip, with the selection.
     *
     * @param hdc    Target device context.
     * @param origin Position of the content's top left corner in @p hdc;
     *               already shifted by the scroll position.
     * @param clip   Update rectangle in @p hdc coordinates.
     * @param active @c true when the window has the focus; an inactive
     *               selection is drawn in the inactive colours.
     */
    void Paint(HDC hdc, POINT origin, const RECT& clip, bool active) const;

    /**
     * @brief Finds what lies under a point.
     *
     * @param hdc   Device context used for text measurement.
     * @param point Point in content coordinates.
     */
    [[nodiscard]] Hit HitTest(HDC hdc, POINT point) const;

    /// @brief Point in image pixels for a content point, clamped to the image.
    [[nodiscard]] POINT ImagePoint(std::size_t block, POINT point) const;

    /// @brief Selects text from @p anchor to @p caret; clears an image selection.
    void SetTextSelection(TextPosition anchor, TextPosition caret);

    /// @brief Selects the word (or run of blanks, or single symbol) at @p at.
    void SelectWord(TextPosition at);

    /// @brief Selects all text.
    void SelectAll();

    /// @brief Selects a rectangle on an image; clears a text selection.
    void SetImageSelection(std::size_t block, POINT from, POINT to);

    /// @brief Removes any selection.
    void ClearSelection();

    /// @brief Anchor of the text selection.
    [[nodiscard]] TextPosition Anchor() const noexcept { return m_anchor; }

    [[nodiscard]] bool HasTextSelection() const noexcept { return m_anchor != m_caret; }
    [[nodiscard]] bool HasImageSelection() const noexcept;
    [[nodiscard]] bool HasSelection() const noexcept { return HasTextSelection() || HasImageSelection(); }

    /**
     * @brief The selected text, with CRLF line ends.
     *
     * Blocks are separated by a line break; images contribute nothing.
     */
    [[nodiscard]] std::wstring SelectedText() const;

    /// @brief The selected part of an image; empty without image selection.
    [[nodiscard]] ClipboardImage SelectedImage() const;

private:
    /// One laid out line: a range of the block text at a position.
    struct Line
    {
        std::size_t start = 0;   ///< Offset of the first character in the block text.
        std::size_t length = 0;  ///< Number of characters, without the line break.
        int         x = 0;       ///< Left edge of the column.
        int         width = 0;   ///< Width of the column.
        int         y = 0;       ///< Top edge, content coordinates.
    };

    /// Result of the layout for one block.
    struct Placement
    {
        int               top = 0;         ///< Top edge.
        int               height = 0;      ///< Height of the block.
        int               lineHeight = 0;  ///< Height of a line in the block's font.
        int               tabWidth = 8;    ///< Tab stop distance in pixels.
        std::vector<Line> lines;           ///< Lines in text order.
        SIZE              imageSize{};     ///< Display size of an image.
    };

    [[nodiscard]] HFONT FontFor(ContentBlock::Style style) const noexcept;
    void DeleteFonts() noexcept;
    void BuildText(std::size_t block);

    [[nodiscard]] int LayoutPiece(HDC hdc, std::size_t block, std::size_t begin, std::size_t end,
                                  int x, int width, int y, Placement& place) const;

    [[nodiscard]] std::size_t OffsetInLine(HDC hdc, std::size_t block, const Line& line, int x) const;
    [[nodiscard]] std::pair<TextPosition, TextPosition> Ordered() const noexcept;
    [[nodiscard]] std::pair<std::size_t, std::size_t> SelectionIn(std::size_t block) const noexcept;
    [[nodiscard]] RECT ImageRect(std::size_t block) const;

    void PaintLine(HDC hdc, std::size_t block, const Placement& place, const Line& line, POINT origin,
                   COLORREF colour, bool active) const;

    std::vector<ContentBlock> m_blocks;
    std::vector<std::wstring> m_texts;       ///< Selectable text per block.
    std::vector<Placement>    m_placements;
    int                       m_width = 0;
    int                       m_height = 0;
    int                       m_lineHeight = 16;

    TextPosition m_anchor;                   ///< Where the text selection started.
    TextPosition m_caret;                    ///< Where it ends; equal to the anchor if empty.
    std::size_t  m_imageBlock = static_cast<std::size_t>(-1);  ///< Block of the image selection.
    RECT         m_imageSelection{};         ///< Selected image pixels, right/bottom exclusive.

    HFONT m_textFont = nullptr;       ///< Message font.
    HFONT m_headingFont = nullptr;    ///< Message font, bold.
    HFONT m_noteFont = nullptr;       ///< Message font, italic.
    HFONT m_monospaceFont = nullptr;  ///< Consolas.
};
