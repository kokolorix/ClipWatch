/**
 * @file MiniMap.h
 * @brief The minimap beside the editor of a CodeWindow.
 */

#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <map>
#include <vector>

#include "CodeStyles.h"

/**
 * @brief The text of a Scintilla control in tiny print, without the lines
 *        that are hidden there.
 *
 * The lines on the editor's screen are shaded, and the matches of the search
 * (kFindIndicator) are marked. The size of the print follows the width: a
 * wider map draws its text anew, larger.
 *
 * It works as in Visual Studio Code: dragging the shaded part goes through the
 * whole text, however long it is, and the map moves along; a click elsewhere
 * goes there first. The map moves by pixels. For this it draws the text
 * itself, a few lines at a time into bitmaps, which it only copies while it
 * scrolls. It reads the text and its styles straight from the editor, so it
 * needs no copy of the text.
 */
class MiniMap
{
public:
    /// @brief Registers the window class; once per process.
    static bool Register(HINSTANCE instance);

    /// @param editor Must live as long as the window.
    bool Create(HWND parent, int id, HWND editor);

    [[nodiscard]] HWND Handle() const noexcept { return m_hwnd; }

    /// @brief The mouse at the left edge, up to this many pixels, is left to the parent.
    void SetGrip(int width) noexcept { m_grip = width; }

    /// @brief After a change of the text, its colours or the tab width.
    void Reset();

    /// @brief Shows at once what has changed in the editor: its position or the hidden lines.
    void Update();

private:
    /// A bitmap with its device context.
    class Canvas
    {
    public:
        Canvas(int width, int height);
        ~Canvas();
        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;

        [[nodiscard]] HDC Dc() const noexcept { return m_dc; }
        /// From the top, without gaps; nullptr if there is no memory.
        [[nodiscard]] uint32_t* Pixels() const noexcept { return m_pixels; }

    private:
        HDC      m_dc = nullptr;
        HBITMAP  m_bitmap = nullptr;
        HGDIOBJ  m_previous = nullptr;
        uint32_t* m_pixels = nullptr;
    };

    /// Some rows of the map.
    struct Tile
    {
        Tile(int width, int height) : canvas(width, height) {}

        Canvas canvas;
        std::vector<sptr_t> lines;  ///< The lines of the text that are drawn there.
    };

    /// What is where, in pixels.
    struct View
    {
        double offset = 0;        ///< Of the window in the map of the whole text.
        double sliderTop = 0;     ///< The shaded part, in the window.
        double sliderHeight = 0;
        double travel = 0;        ///< How far the shaded part can move.
        sptr_t rows = 0;          ///< Of the map.
        sptr_t lastTop = 0;       ///< The highest first line that the editor can show.

        bool operator==(const View&) const = default;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void OnButtonDown(int y);
    void OnDrag(int y);
    void OnPaint();

    bool PrepareFont();
    View CurrentView();
    void FindRows();
    [[nodiscard]] sptr_t RowCount() const;
    [[nodiscard]] sptr_t LineOfRow(sptr_t row) const;
    [[nodiscard]] sptr_t RowOfLine(sptr_t line) const;
    const Canvas& TileAt(sptr_t index);
    void DrawTile(const Tile& tile);
    void DrawTextLine(sptr_t line, int y);
    void DrawMarks(HDC dc, const View& view) const;
    void Shade(const Canvas& canvas, const View& view) const;

    HWND m_hwnd = nullptr;
    HWND m_editorWindow = nullptr;
    Sci  m_editor;
    int  m_grip = 0;
    int  m_width = 0;
    int  m_height = 0;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteFontFace> m_face;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_target;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
    float m_em = 0;       ///< The size of the font, in pixels.
    float m_advance = 0;  ///< The width of a character.
    int   m_lineHeight = 1;
    int   m_baseline = 0;
    int   m_tabWidth = 4;
    std::array<COLORREF, 256> m_colors{};  ///< By style.

    std::map<sptr_t, Tile> m_tiles;
    /// Which lines of the text have a row.
    enum class Rows { All, Unfolded, Listed } m_rows = Rows::All;
    std::vector<sptr_t> m_listed;  ///< These lines, if the editor both wraps and hides lines.
    View m_shown;

    bool   m_dragging = false;
    double m_dragTop = 0;     ///< The first line of the editor by the mouse, between two lines as well.
    double m_grabOffset = 0;  ///< From the top of the shaded part to the mouse.

    // Kept to spare allocations.
    std::vector<char> m_styled;
    std::vector<UINT32> m_characters;
    std::vector<COLORREF> m_characterColors;
    std::vector<UINT16> m_glyphs;
    std::vector<float> m_advances;
};
