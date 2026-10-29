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
 * Text content (the clipboard text, text files) can be syntax highlighted:
 * blocks made with ContentBlock::MakeCode carry the detected language, and
 * a language override applies to all of them. Highlighted blocks are shown
 * monospaced, see SyntaxHighlighter.h. With formatting on, JSON and XML are
 * shown re-indented and CSV as a table (see Formatter.h); the selectable
 * text is then the formatted one, for a table tab separated values.
 *
 * Images are fitted to the width (never enlarged) or shown at a zoom factor
 * shared by all images, see SetImageZoom. Pictures rendered from SVG keep
 * their document and are rendered anew at the display size
 * (UpdateSharpImages), so they stay sharp at any zoom. Each image can be
 * turned by quarter turns, see RotateImage.
 *
 * Two kinds of selection exist, never both at once:
 * - a text selection from an anchor to a caret position, which may span
 *   several blocks;
 * - a rectangle on one image, in image pixels.
 */

#pragma once

#include "ClipboardImage.h"
#include "SyntaxHighlighter.h"
#include <windows.h>
#include <compare>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class SvgDocument;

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
        Table,       ///< Grid of cells with a header row (formatted CSV).
        Image        ///< A picture, fitted to the available width.
    };

    /// One row of a property table: label and value.
    using Property = std::pair<std::wstring, std::wstring>;

    Style                 style = Style::Text;  ///< Rendering of the block, as currently shown.
    Style                 plainStyle = Style::Text;  ///< Rendering without highlighting.
    bool                  code = false;         ///< Content that may be syntax highlighted.
    Language              language = Language::None;  ///< Detected language of code content.
    std::wstring          text;                 ///< Content of the text styles.
    std::vector<Property> properties;           ///< Rows of a property table.
    std::vector<std::vector<std::wstring>> cells;  ///< Rows of a table, filled for formatted CSV.
    ClipboardImage        image;                ///< Picture of an image block; its pixels are what is selected and copied.
    std::shared_ptr<const SvgDocument> vector;  ///< The SVG the picture was rendered from; @c nullptr for raster images.
    ClipboardImage        sharp;                ///< @c vector rendered at the display size, see ContentView::UpdateSharpImages.
    int                   quarterTurns = 0;     ///< Clockwise quarter turns applied to @c image (0 to 3), see ContentView::RotateImage.

    /// @brief Creates a block of one of the text styles.
    [[nodiscard]] static ContentBlock MakeText(Style style, std::wstring text);

    /**
     * @brief Creates a block of text content that may be highlighted.
     *
     * @param style    Rendering when shown as plain text.
     * @param text     The content.
     * @param language Detected language; @c None shows it as plain text
     *                 unless the user picks a language.
     */
    [[nodiscard]] static ContentBlock MakeCode(Style style, std::wstring text, Language language);

    /// @brief Creates a property table.
    [[nodiscard]] static ContentBlock MakeProperties(std::vector<Property> properties);

    /**
     * @brief Creates an image block.
     *
     * @param image  The picture.
     * @param vector The SVG document it was rendered from, if any; lets
     *               zooming render it anew instead of enlarging pixels.
     */
    [[nodiscard]] static ContentBlock MakeImage(ClipboardImage image, std::shared_ptr<const SvgDocument> vector = {});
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
     * image stay while the file section is filled in later. Replacing
     * everything (@p first 0) also resets the language override.
     *
     * @param first  Index of the first block to replace; clamped to the count.
     * @param blocks New blocks appended after the kept ones.
     */
    void Replace(std::size_t first, std::vector<ContentBlock>&& blocks);

    /**
     * @brief Replaces @p count blocks from @p first on and clears the selection.
     *
     * The blocks after them stay, which lets the text section change while
     * the file section remains. The language override is kept unless all
     * blocks are replaced.
     *
     * @param first  Index of the first block to replace; clamped to the count.
     * @param count  Blocks to remove; clamped to those there are.
     * @param blocks New blocks inserted in their place.
     */
    void Splice(std::size_t first, std::size_t count, std::vector<ContentBlock>&& blocks);

    /// @brief The picture of the first image block, @c nullptr without one.
    [[nodiscard]] const ClipboardImage* FirstImage() const noexcept;

    /// @brief Number of blocks.
    [[nodiscard]] std::size_t Count() const noexcept { return m_blocks.size(); }

    /**
     * @brief Highlights all code blocks as @p language, or as detected.
     *
     * Clears the selection, since the text may change its layout; call Layout
     * afterwards.
     *
     * @param language Language to use; @c std::nullopt for the detected one.
     */
    void SetLanguageOverride(std::optional<Language> language);

    /**
     * @brief Shows JSON and XML re-indented and CSV as a table, or not.
     *
     * Clears the selection; call Layout afterwards.
     */
    void SetFormatting(bool formatting);

    /**
     * @brief Wraps long lines at the window width, or lets them run on.
     *
     * Without wrapping, text and code blocks keep their lines and tables
     * their natural column widths; the content may then be wider than the
     * window, see ContentWidth. Headings and property tables always wrap.
     * Call Layout afterwards.
     */
    void SetWordWrap(bool wrap);

    /// @brief @c true if long lines are wrapped.
    [[nodiscard]] bool WordWrap() const noexcept { return m_wordWrap; }

    /// @brief Width of the content after the last layout; at least the layout width.
    [[nodiscard]] int ContentWidth() const noexcept { return m_contentWidth; }

    /// @brief @c true if JSON, XML and CSV are shown formatted.
    [[nodiscard]] bool Formatting() const noexcept { return m_formatting; }

    /// @brief The language chosen by the user, @c std::nullopt for automatic.
    [[nodiscard]] std::optional<Language> LanguageOverride() const noexcept { return m_languageOverride; }

    /// @brief Detected language of the first code block, @c None without one.
    [[nodiscard]] Language DetectedLanguage() const noexcept;

    /// @brief @c true if any block is code content.
    [[nodiscard]] bool HasCode() const noexcept;

    /**
     * @brief Lets CodeWindow show the text or code block, if there is one.
     *
     * With hosting on and exactly one text or code block that is not shown
     * as a table, that block is "hosted": it takes no room in the layout,
     * is not painted and not part of the selection here; HostedText and
     * friends describe it for CodeWindow. The hosted block is determined
     * anew whenever the blocks, the formatting or the language change.
     */
    void SetCodeHosting(bool hosting);

    /// @brief @c true if a block is hosted, see SetCodeHosting.
    [[nodiscard]] bool HasHostedBlock() const noexcept { return m_hosted < m_blocks.size(); }

    /// @brief Text of the hosted block as shown (formatted); empty without one.
    [[nodiscard]] const std::wstring& HostedText() const;

    /// @brief Language of the hosted block, the override applied.
    [[nodiscard]] Language HostedLanguage() const noexcept;

    /// @brief Highlighting runs of the hosted block.
    [[nodiscard]] const std::vector<SyntaxRun>& HostedRuns() const;

    /// @brief @c true if there are blocks besides the hosted one.
    [[nodiscard]] bool HasVisibleBlocks() const noexcept;

    /// Smallest and largest image zoom factor, see SetImageZoom.
    static constexpr double kMinImageZoom = 0.05;
    static constexpr double kMaxImageZoom = 32.0;

    /**
     * @brief Shows all images at a zoom factor, or fitted to the width.
     *
     * The factor applies to every image's own pixels: 1 shows them one to
     * one. Fitted (0) shows images at their size, but reduces those wider
     * than the layout width; that is the default. Clamped to kMinImageZoom
     * and kMaxImageZoom, and so that no image becomes larger than 2^20
     * pixels on a side. Call Layout afterwards.
     *
     * @param zoom The factor, or 0 to fit.
     */
    void SetImageZoom(double zoom);

    /// @brief The zoom factor set, 0 when images are fitted.
    [[nodiscard]] double ImageZoom() const noexcept { return m_imageZoom; }

    /// @brief @c true if there is an image block with a picture.
    [[nodiscard]] bool HasImages() const noexcept;

    /**
     * @brief The image block to zoom around for a point.
     *
     * The image under @p point; else the one closest to it vertically; @c
     * std::nullopt without images. Needs a layout.
     *
     * @param point Point in content coordinates.
     */
    [[nodiscard]] std::optional<std::size_t> ImageNear(POINT point) const;

    /// @brief Display rectangle of an image block in content coordinates, after the last layout.
    [[nodiscard]] RECT ImageBounds(std::size_t block) const;

    /// @brief Display size of an image block divided by its picture size; 1 without a layout.
    [[nodiscard]] double DisplayScale(std::size_t block) const;

    /**
     * @brief Turns the picture of an image block by quarter turns.
     *
     * The pixels themselves are turned, so copying a part, Copy as Base64
     * and saving work on what is shown. An image selection on the block
     * turns with it. A picture from SVG is rendered anew turned. Call Layout
     * afterwards.
     *
     * @param block        Index of an image block.
     * @param quarterTurns Clockwise quarter turns; negative values turn
     *                     counter-clockwise.
     * @return @c true if the picture was turned; @c false for other blocks,
     *         a multiple of four turns or when memory runs out.
     */
    bool RotateImage(std::size_t block, int quarterTurns);

    /// @brief @c true if UpdateSharpImages would render something.
    [[nodiscard]] bool NeedsSharpImages() const;

    /**
     * @brief Renders pictures from SVG anew at their display size.
     *
     * Takes as long as rendering does, so the caller lets zooming and
     * resizing settle first. Display sizes above 16 million pixels are
     * rendered smaller and enlarged.
     *
     * @return @c true if a picture changed and needs painting.
     */
    bool UpdateSharpImages();

    /**
     * @brief Measures all blocks for a given width.
     *
     * @param hdc   Device context used for text measurement.
     * @param width Available width in pixels.
     */
    void Layout(HDC hdc, int width);

    /// @brief Total height of the last layout in pixels.
    [[nodiscard]] int Height() const noexcept { return m_height; }

    /// @brief The font of plain text, for labels drawn over the content.
    [[nodiscard]] HFONT LabelFont() const noexcept { return m_textFont; }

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
        std::vector<int>  columns;         ///< Table: left edge of each column, then the right edge.
        std::vector<int>  rowBottoms;      ///< Table: bottom edge of each row.
        int               right = 0;       ///< Right edge of unwrapped lines.
    };

    [[nodiscard]] HFONT FontFor(ContentBlock::Style style) const noexcept;
    void DeleteFonts() noexcept;
    void BuildText(std::size_t block);
    void ApplyLanguage(std::size_t block);
    void UpdateHostedBlock();
    [[nodiscard]] int LayoutTable(HDC hdc, std::size_t block, int top, Placement& place) const;

    [[nodiscard]] int LayoutPiece(HDC hdc, std::size_t block, std::size_t begin, std::size_t end,
                                  int x, int width, int y, Placement& place, bool wrap = true) const;

    [[nodiscard]] std::size_t OffsetInLine(HDC hdc, std::size_t block, const Line& line, int x) const;
    [[nodiscard]] std::pair<TextPosition, TextPosition> Ordered() const noexcept;
    [[nodiscard]] std::pair<std::size_t, std::size_t> SelectionIn(std::size_t block) const noexcept;
    [[nodiscard]] RECT ImageRect(std::size_t block) const;

    void PaintLine(HDC hdc, std::size_t block, const Placement& place, const Line& line, POINT origin,
                   COLORREF colour, bool active) const;

    std::vector<ContentBlock> m_blocks;
    std::vector<std::wstring> m_texts;       ///< Selectable text per block.
    std::vector<std::vector<SyntaxRun>> m_runs;  ///< Highlighting per block.
    std::optional<Language>   m_languageOverride;  ///< Chosen by the user.
    bool                      m_formatting = true;  ///< Re-indent JSON/XML, CSV as table.
    bool                      m_wordWrap = true;    ///< Wrap long lines at the width.
    bool                      m_hosting = false;    ///< CodeWindow may show a block.
    std::size_t               m_hosted = static_cast<std::size_t>(-1);  ///< Block CodeWindow shows.
    int                       m_contentWidth = 0;   ///< Widest line or table, at least m_width.
    std::vector<Placement>    m_placements;
    int                       m_width = 0;
    int                       m_height = 0;
    double                    m_imageZoom = 0.0;   ///< Zoom of all images; 0 fits them to the width.
    int                       m_lineHeight = 16;

    TextPosition m_anchor;                   ///< Where the text selection started.
    TextPosition m_caret;                    ///< Where it ends; equal to the anchor if empty.
    std::size_t  m_imageBlock = static_cast<std::size_t>(-1);  ///< Block of the image selection.
    RECT         m_imageSelection{};         ///< Selected image pixels, right/bottom exclusive.

    HFONT m_textFont = nullptr;       ///< Message font.
    HFONT m_headingFont = nullptr;    ///< Message font, bold.
    HFONT m_noteFont = nullptr;       ///< Message font, italic.
    HFONT m_monospaceFont = nullptr;  ///< Consolas.
    HFONT m_monospaceItalicFont = nullptr;  ///< Consolas, italic: comments and strings.
};
