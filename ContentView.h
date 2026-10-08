/**
 * @file ContentView.h
 * @brief Layout and painting of the main window's content.
 *
 * The content is a vertical list of blocks: plain text, headings, monospaced
 * text (file contents, hex dumps), notes, two-column property tables and
 * images. ContentView measures them for a given width and paints the part
 * that intersects the update region; scrolling stays with the caller.
 */

#pragma once

#include "ClipboardImage.h"
#include <windows.h>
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
        Heading,     ///< Bold single line; long paths are shortened in the middle.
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
 * @brief Measures and paints a list of ContentBlock.
 */
class ContentView
{
public:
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
     * @brief Replaces all blocks from @p first on.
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
     * @brief Paints the blocks that intersect @p clip.
     *
     * @param hdc    Target device context.
     * @param origin Position of the content's top left corner; already
     *               shifted by the scroll position.
     * @param clip   Update rectangle; blocks outside it are skipped.
     */
    void Paint(HDC hdc, POINT origin, const RECT& clip) const;

private:
    /// Result of the layout for one block, relative to the content origin.
    struct Placement
    {
        int              top = 0;          ///< Top edge.
        int              height = 0;       ///< Height of the block.
        int              labelWidth = 0;   ///< Label column of a property table.
        std::vector<int> rowHeights;       ///< Row heights of a property table.
        SIZE             imageSize{};      ///< Display size of an image.
    };

    [[nodiscard]] HFONT FontFor(ContentBlock::Style style) const noexcept;
    void DeleteFonts() noexcept;

    std::vector<ContentBlock> m_blocks;
    std::vector<Placement>    m_placements;
    int                       m_width = 0;
    int                       m_height = 0;
    int                       m_lineHeight = 16;

    HFONT m_textFont = nullptr;       ///< Message font.
    HFONT m_headingFont = nullptr;    ///< Message font, bold.
    HFONT m_noteFont = nullptr;       ///< Message font, italic.
    HFONT m_monospaceFont = nullptr;  ///< Consolas.
};
