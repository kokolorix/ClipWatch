/**
 * @file MiniMap.cpp
 * @brief Implementation of MiniMap.
 */

#include "pch.h"
#include "MiniMap.h"
#include "Theme.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "msimg32.lib")  // AlphaBlend

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr wchar_t kClassName[] = L"ClipWatchMiniMap";
    constexpr float kFontPerWidth = 2.0f / 45;  // 2 points at a width of 60 pixels and 96 DPI
    constexpr sptr_t kTileLines = 32;
    constexpr sptr_t kStyleAhead = 1000;  // lines; each call of the lexer makes the editor paint anew
    constexpr BYTE kMarkAlpha = 200;

    D2D1_COLOR_F ToColor(COLORREF color)
    {
        return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f, GetBValue(color) / 255.0f);
    }

    /// Decodes the character at the index and moves the index behind it; the
    /// text has a style after each byte. Bytes that are no UTF-8 count as one
    /// character each.
    UINT32 NextCharacter(const std::vector<char>& styled, size_t& index, size_t end)
    {
        const auto byte = [&styled](size_t i) { return static_cast<unsigned char>(styled[2 * i]); };
        const unsigned char lead = byte(index++);
        const int more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
        UINT32 character = more == 0 ? lead : lead & (0x3Fu >> more);
        for (int i = 0; i < more && index < end && (byte(index) & 0xC0) == 0x80; ++i)
        {
            character = character << 6 | (byte(index++) & 0x3Fu);
        }
        return character;
    }
}

// --- Canvas ------------------------------------------------------------------

MiniMap::Canvas::Canvas(int width, int height)
{
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    m_dc = CreateCompatibleDC(nullptr);
    void* pixels = nullptr;
    m_bitmap = CreateDIBSection(m_dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (m_bitmap != nullptr)
    {
        m_previous = SelectObject(m_dc, m_bitmap);
        m_pixels = static_cast<uint32_t*>(pixels);
    }
}

MiniMap::Canvas::~Canvas()
{
    if (m_bitmap != nullptr)
    {
        SelectObject(m_dc, m_previous);
        DeleteObject(m_bitmap);
    }
    DeleteDC(m_dc);
}

// --- Window ------------------------------------------------------------------

bool MiniMap::Register(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WndProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kClassName;
    return RegisterClassExW(&windowClass) != 0;
}

bool MiniMap::Create(HWND parent, int id, HWND editor)
{
    m_editorWindow = editor;
    m_editor = Sci(editor);

    // Without a font the map stays empty, but the shaded part still works.
    ComPtr<IDWriteFontCollection> fonts;
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteFont> font;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf())) &&
        SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &m_dwrite)) &&
        SUCCEEDED(m_dwrite->GetSystemFontCollection(&fonts)) &&
        SUCCEEDED(fonts->FindFamilyName(L"Consolas", &index, &exists)) && exists &&
        SUCCEEDED(fonts->GetFontFamily(index, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                               DWRITE_FONT_STYLE_NORMAL, &font)))
    {
        font->CreateFontFace(&m_face);
    }
    return CreateWindowExW(0, kClassName, L"Minimap", WS_CHILD, 0, 0, 0, 0, parent,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                           this) != nullptr;
}

LRESULT CALLBACK MiniMap::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        auto* self = static_cast<MiniMap*>(reinterpret_cast<const CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<MiniMap*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self != nullptr ? self->HandleMessage(message, wParam, lParam)
                           : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT MiniMap::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_SIZE:
        m_height = GET_Y_LPARAM(lParam);
        if (const int width = GET_X_LPARAM(lParam); width != m_width)
        {
            m_width = width;
            Reset();  // the size of the print follows the width
        }
        return 0;

    case WM_NCHITTEST:
    {
        POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(m_hwnd, &point);
        return point.x < m_grip ? HTTRANSPARENT : HTCLIENT;
    }

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        OnButtonDown(GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSEMOVE:
        if (m_dragging)
        {
            OnDrag(GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_LBUTTONUP:
        if (m_dragging)
        {
            ReleaseCapture();
        }
        return 0;

    case WM_CAPTURECHANGED:
        m_dragging = false;
        Update();
        return 0;

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        return SendMessageW(m_editorWindow, message, wParam, lParam);

    case WM_CONTEXTMENU:  // not the one of the parent
        return 0;

    case WM_ERASEBKGND:
        return TRUE;

    case WM_PAINT:
        OnPaint();
        return 0;

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}

void MiniMap::Reset()
{
    m_tiles.clear();
    m_em = 0;  // for PrepareFont()
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MiniMap::Update()
{
    if (IsWindowVisible(m_hwnd) && PrepareFont() && CurrentView() != m_shown)
    {
        InvalidateRect(m_hwnd, nullptr, FALSE);
        UpdateWindow(m_hwnd);
    }
}

// --- Mouse -------------------------------------------------------------------

void MiniMap::OnButtonDown(int y)
{
    if (!PrepareFont())
    {
        return;
    }
    View view = CurrentView();
    if (y < view.sliderTop || y >= view.sliderTop + view.sliderHeight)
    {
        // Outside the shaded part: that line to the middle of the editor first.
        const auto row = std::clamp(static_cast<sptr_t>((y + view.offset) / m_lineHeight), sptr_t{ 0 }, view.rows - 1);
        const sptr_t top = m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(LineOfRow(row))) -
                           m_editor(SCI_LINESONSCREEN) / 2;
        m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<sptr_t>(0, top)));
        view = CurrentView();
    }
    SetCapture(m_hwnd);
    m_dragTop = static_cast<double>(m_editor(SCI_GETFIRSTVISIBLELINE));
    m_dragging = true;
    m_grabOffset = y - view.sliderTop;
    UpdateWindow(m_editorWindow);
    Update();
}

void MiniMap::OnDrag(int y)
{
    const View view = CurrentView();
    if (view.travel <= 0)
    {
        return;
    }
    m_dragTop = std::clamp((y - m_grabOffset) / view.travel, 0.0, 1.0) * static_cast<double>(view.lastTop);
    m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::llround(m_dragTop)));
    // Both at once, since painting would otherwise wait until the mouse rests.
    UpdateWindow(m_editorWindow);
    Update();
}

// --- Geometry ----------------------------------------------------------------

/// Returns false if there is nothing to show.
bool MiniMap::PrepareFont()
{
    if (m_width <= 0 || m_height <= 0)
    {
        return false;
    }
    if (m_em > 0)
    {
        return true;
    }
    m_em = std::max(1.0f, static_cast<float>(m_width) * kFontPerWidth);
    DWRITE_FONT_METRICS metrics{ 2048, 1884, 514 };  // those of Consolas
    DWRITE_GLYPH_METRICS glyph{};
    glyph.advanceWidth = 1126;
    if (m_face)
    {
        constexpr UINT32 letter = L'x';
        UINT16 index = 0;
        m_face->GetMetrics(&metrics);
        m_face->GetGlyphIndices(&letter, 1, &index);
        m_face->GetDesignGlyphMetrics(&index, 1, &glyph);
    }
    const float scale = m_em / static_cast<float>(metrics.designUnitsPerEm);
    m_advance = static_cast<float>(glyph.advanceWidth) * scale;
    const float height = static_cast<float>(metrics.ascent + metrics.descent) * scale;
    m_lineHeight = std::max(2, static_cast<int>(std::lround(height)));
    m_baseline = static_cast<int>(std::lround(static_cast<float>(metrics.ascent) * scale));
    m_tabWidth = std::max(1, static_cast<int>(m_editor(SCI_GETTABWIDTH)));
    for (size_t style = 0; style < m_colors.size(); ++style)
    {
        m_colors[style] = static_cast<COLORREF>(m_editor(SCI_STYLEGETFORE, style));
    }
    return true;
}

/// While the editor wraps lines, a line still has one row, so its own
/// numbering of what is visible serves only without that.
void MiniMap::FindRows()
{
    m_listed.clear();
    if (m_editor(SCI_GETALLLINESVISIBLE))
    {
        m_rows = Rows::All;
    }
    else if (m_editor(SCI_GETWRAPMODE) == SC_WRAP_NONE)
    {
        m_rows = Rows::Unfolded;
    }
    else
    {
        m_rows = Rows::Listed;
        const sptr_t lines = m_editor(SCI_GETLINECOUNT);
        for (sptr_t line = 0; line < lines; ++line)
        {
            if (m_editor(SCI_GETLINEVISIBLE, static_cast<uptr_t>(line)))
            {
                m_listed.push_back(line);
            }
        }
    }
}

sptr_t MiniMap::RowCount() const
{
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    const sptr_t rows = m_rows == Rows::All        ? lines
                        : m_rows == Rows::Unfolded ? m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(lines))
                                                   : std::ssize(m_listed);
    return std::max<sptr_t>(1, rows);
}

sptr_t MiniMap::LineOfRow(sptr_t row) const
{
    if (m_rows == Rows::Listed)
    {
        return m_listed.empty() ? 0 : m_listed[std::min(static_cast<size_t>(row), m_listed.size() - 1)];
    }
    return m_rows == Rows::All ? row : m_editor(SCI_DOCLINEFROMVISIBLE, static_cast<uptr_t>(row));
}

sptr_t MiniMap::RowOfLine(sptr_t line) const
{
    if (m_rows == Rows::Listed)
    {
        return std::ranges::lower_bound(m_listed, line) - m_listed.begin();
    }
    return m_rows == Rows::All ? line : m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line));
}

/// The shaded part moves in proportion, so that it reaches both ends together
/// with the editor.
MiniMap::View MiniMap::CurrentView()
{
    FindRows();
    View view;
    view.rows = RowCount();
    // Folded and wrapped lines make these differ from the lines of the text.
    const sptr_t lines = m_editor(SCI_GETLINECOUNT);
    const sptr_t all = std::max<sptr_t>(1, m_editor(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(lines)));
    const sptr_t onScreen = std::max<sptr_t>(1, m_editor(SCI_LINESONSCREEN));
    view.lastTop = std::max<sptr_t>(0, all - onScreen);

    const double top = m_dragging ? m_dragTop : static_cast<double>(m_editor(SCI_GETFIRSTVISIBLELINE));
    const auto topLine = std::min(static_cast<sptr_t>(top), all - 1);
    const sptr_t first = RowOfLine(m_editor(SCI_DOCLINEFROMVISIBLE, static_cast<uptr_t>(topLine)));
    const sptr_t last =
        RowOfLine(m_editor(SCI_DOCLINEFROMVISIBLE, static_cast<uptr_t>(std::min(topLine + onScreen, all) - 1)));
    const double start = (static_cast<double>(first) + top - static_cast<double>(topLine)) * m_lineHeight;
    const double total = static_cast<double>(view.rows) * m_lineHeight;
    const double room = std::min<double>(total, m_height);
    view.sliderHeight = std::min(static_cast<double>(last - first + 1) * m_lineHeight, room);
    view.travel = room - view.sliderHeight;
    if (total <= m_height)
    {
        view.sliderTop = std::min(start, view.travel);
    }
    else if (view.lastTop > 0)
    {
        view.sliderTop = std::min(top / static_cast<double>(view.lastTop), 1.0) * view.travel;
        view.offset = std::clamp(start - view.sliderTop, 0.0, total - m_height);
    }
    return view;
}

// --- Painting ----------------------------------------------------------------

void MiniMap::OnPaint()
{
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(m_hwnd, &paint);
    if (PrepareFont())
    {
        const View view = CurrentView();
        m_shown = view;
        const Canvas canvas(m_width, m_height);
        const RECT area{ 0, 0, m_width, m_height };
        FillRect(canvas.Dc(), &area, Theme::Brush(Theme::Colors().window));

        const auto offset = static_cast<sptr_t>(std::llround(view.offset));
        const sptr_t tile = kTileLines * m_lineHeight;
        const sptr_t firstTile = offset / tile;
        const sptr_t lastTile = std::min((offset + m_height - 1) / tile, (view.rows - 1) / kTileLines);
        for (sptr_t i = firstTile; i <= lastTile; ++i)
        {
            BitBlt(canvas.Dc(), 0, static_cast<int>(i * tile - offset), m_width, static_cast<int>(tile),
                   TileAt(i).Dc(), 0, 0, SRCCOPY);
        }
        // Those near by stay, for scrolling back.
        const sptr_t spare = lastTile - firstTile + 1;
        std::erase_if(m_tiles, [&](const auto& entry)
                      { return entry.first < firstTile - spare || entry.first > lastTile + spare; });
        Shade(canvas, view);
        DrawMarks(canvas.Dc(), view);
        BitBlt(dc, 0, 0, m_width, m_height, canvas.Dc(), 0, 0, SRCCOPY);
    }
    EndPaint(m_hwnd, &paint);
}

/// Changes the background to its colour; the text on it changes by the same
/// amount and stays readable.
void MiniMap::Shade(const Canvas& canvas, const View& view) const
{
    if (canvas.Pixels() == nullptr)
    {
        return;
    }
    const Palette& colors = Theme::Colors();
    const int red = GetRValue(colors.viewBack) - GetRValue(colors.window);
    const int green = GetGValue(colors.viewBack) - GetGValue(colors.window);
    const int blue = GetBValue(colors.viewBack) - GetBValue(colors.window);
    const auto shifted = [](uint32_t channel, int by)
    { return static_cast<uint32_t>(std::clamp(static_cast<int>(channel & 0xFF) + by, 0, 255)); };
    GdiFlush();
    const int top = std::clamp(static_cast<int>(std::lround(view.sliderTop)), 0, m_height);
    const int bottom = std::clamp(static_cast<int>(std::lround(view.sliderTop + view.sliderHeight)), top, m_height);
    uint32_t* const end = canvas.Pixels() + static_cast<ptrdiff_t>(bottom) * m_width;
    for (uint32_t* pixel = canvas.Pixels() + static_cast<ptrdiff_t>(top) * m_width; pixel < end; ++pixel)
    {
        *pixel = shifted(*pixel >> 16, red) << 16 | shifted(*pixel >> 8, green) << 8 | shifted(*pixel, blue);
    }
}

void MiniMap::DrawMarks(HDC dc, const View& view) const
{
    const Canvas color(1, 1);
    if (color.Pixels() == nullptr)
    {
        return;
    }
    const COLORREF mark = Theme::Colors().findMatch;
    *color.Pixels() = RGB(GetBValue(mark), GetGValue(mark), GetRValue(mark));  // the pixels are BGR
    const auto offset = static_cast<sptr_t>(std::llround(view.offset));
    const sptr_t last = std::min((offset + m_height - 1) / m_lineHeight, view.rows - 1);
    const auto x = [this](sptr_t position)
    { return static_cast<float>(m_editor(SCI_GETCOLUMN, static_cast<uptr_t>(position))) * m_advance; };
    for (sptr_t row = offset / m_lineHeight; row <= last; ++row)
    {
        const auto line = static_cast<uptr_t>(LineOfRow(row));
        sptr_t position = m_editor(SCI_POSITIONFROMLINE, line);
        // Far to the right there is nothing to see, and the columns would take time.
        const sptr_t end =
            std::min(m_editor(SCI_GETLINEENDPOSITION, line), position + 4 * static_cast<sptr_t>(m_width));
        while (position < end)
        {
            const bool marked = m_editor(SCI_INDICATORVALUEAT, static_cast<uptr_t>(kFindIndicator), position) != 0;
            const sptr_t next = m_editor(SCI_INDICATOREND, static_cast<uptr_t>(kFindIndicator), position);
            if (next <= position)  // no more of them
            {
                break;
            }
            if (marked)
            {
                const int left = static_cast<int>(x(position));
                const int right = std::max(left + 2, static_cast<int>(std::ceil(x(std::min(next, end)))));
                AlphaBlend(dc, left, static_cast<int>(row * m_lineHeight - offset), right - left, m_lineHeight,
                           color.Dc(), 0, 0, 1, 1, { AC_SRC_OVER, 0, kMarkAlpha, 0 });
            }
            position = next;
        }
    }
}

/// Drawn anew if it has other lines than before, after folding or filtering.
const MiniMap::Canvas& MiniMap::TileAt(sptr_t index)
{
    std::vector<sptr_t> lines;
    const sptr_t end = std::min((index + 1) * kTileLines, RowCount());
    for (sptr_t row = index * kTileLines; row < end; ++row)
    {
        lines.push_back(LineOfRow(row));
    }
    const int height = static_cast<int>(kTileLines) * m_lineHeight;
    Tile& tile = m_tiles.try_emplace(index, m_width, height).first->second;
    if (tile.lines != lines)
    {
        tile.lines = std::move(lines);
        DrawTile(tile);
    }
    return tile.canvas;
}

void MiniMap::DrawTile(const Tile& tile)
{
    const RECT area{ 0, 0, m_width, static_cast<int>(kTileLines) * m_lineHeight };
    FillRect(tile.canvas.Dc(), &area, Theme::Brush(Theme::Colors().window));
    if (!m_face || tile.lines.empty())
    {
        return;
    }
    if (!m_target)
    {
        // In software, as the result goes into a bitmap in memory anyway.
        const auto properties =
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                         { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE }, 96, 96);
        if (FAILED(m_d2d->CreateDCRenderTarget(&properties, &m_target)) ||
            FAILED(m_target->CreateSolidColorBrush(D2D1::ColorF(0), m_brush.ReleaseAndGetAddressOf())))
        {
            m_target.Reset();
            return;
        }
        m_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }

    // Lines far down may not be styled yet; the lexer then runs a bit further.
    const sptr_t last = tile.lines.back();
    const sptr_t styled = m_editor(SCI_GETENDSTYLED);
    if (styled < m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(last)))
    {
        const sptr_t from = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(styled));
        const sptr_t to = std::min(last + kStyleAhead, m_editor(SCI_GETLINECOUNT) - 1);
        m_editor(SCI_COLOURISE, static_cast<uptr_t>(m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(from))),
                 m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(to)));
    }
    if (FAILED(m_target->BindDC(tile.canvas.Dc(), &area)))
    {
        return;
    }
    m_target->BeginDraw();
    int y = 0;
    for (const sptr_t line : tile.lines)
    {
        DrawTextLine(line, y);
        y += m_lineHeight;
    }
    if (m_target->EndDraw() == D2DERR_RECREATE_TARGET)
    {
        m_target.Reset();
    }
}

void MiniMap::DrawTextLine(sptr_t line, int y)
{
    const auto columns = static_cast<size_t>(static_cast<float>(m_width) / m_advance) + 1;
    const sptr_t start = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
    const sptr_t end = std::min(m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line)),
                                start + 4 * static_cast<sptr_t>(columns));  // of UTF-8
    const auto length = static_cast<size_t>(end - start);
    if (length == 0)
    {
        return;
    }
    m_styled.resize(2 * length + 2);
    Sci_TextRangeFull range{ { start, end }, m_styled.data() };
    m_editor(SCI_GETSTYLEDTEXTFULL, 0, &range);

    m_characters.clear();
    m_characterColors.clear();
    for (size_t i = 0; i < length && m_characters.size() < columns;)
    {
        const COLORREF color = m_colors[static_cast<unsigned char>(m_styled[2 * i + 1])];
        const UINT32 character = NextCharacter(m_styled, i, length);
        const auto tab = static_cast<size_t>(m_tabWidth);
        const size_t count = character == L'\t' ? tab - m_characters.size() % tab : 1;
        m_characters.insert(m_characters.end(), count, character == L'\t' ? L' ' : character);
        m_characterColors.insert(m_characterColors.end(), count, color);
    }
    m_glyphs.resize(m_characters.size());
    m_advances.assign(m_characters.size(), m_advance);
    if (FAILED(m_face->GetGlyphIndices(m_characters.data(), static_cast<UINT32>(m_characters.size()),
                                       m_glyphs.data())))
    {
        return;
    }
    for (size_t i = 0; i < m_characters.size();)
    {
        if (m_characters[i] == L' ')
        {
            ++i;
            continue;
        }
        size_t next = i + 1;  // spaces have no colour of their own
        while (next < m_characters.size() &&
               (m_characterColors[next] == m_characterColors[i] || m_characters[next] == L' '))
        {
            ++next;
        }
        DWRITE_GLYPH_RUN run{};
        run.fontFace = m_face.Get();
        run.fontEmSize = m_em;
        run.glyphCount = static_cast<UINT32>(next - i);
        run.glyphIndices = &m_glyphs[i];
        run.glyphAdvances = &m_advances[i];
        m_brush->SetColor(ToColor(m_characterColors[i]));
        m_target->DrawGlyphRun({ static_cast<float>(i) * m_advance, static_cast<float>(y + m_baseline) }, &run,
                               m_brush.Get());
        i = next;
    }
}
