/**
 * @file ContentWindow.cpp
 * @brief Implementation of ContentWindow.
 */

#include "pch.h"
#include "ContentWindow.h"
#include "MainWindow.h"
#include "Resource.h"
#include "Theme.h"
#include "TouchMenu.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace
{
    /// Window class name of the content window.
    constexpr wchar_t kClassName[] = L"ClipWatchContent";

    /// Distance between the client edge and the content, in pixels.
    constexpr int kMargin = 10;

    /// Timer that scrolls while a selection is dragged beyond the edge.
    constexpr UINT_PTR kAutoScrollTimer = 1;

    /// Interval of the auto scroll timer, in milliseconds.
    constexpr UINT kAutoScrollInterval = 40;

    /// Timer that hides the zoom label.
    constexpr UINT_PTR kZoomLabelTimer = 2;

    /// How long the zoom label stays, in milliseconds.
    constexpr UINT kZoomLabelDuration = 1200;

    /// Timer that renders pictures from SVG at their new size once zooming
    /// or resizing pauses.
    constexpr UINT_PTR kSharpenTimer = 3;

    /// Pause before rendering them, in milliseconds.
    constexpr UINT kSharpenDelay = 150;

    /// Zoom steps of the images, as image viewers offer them.
    constexpr double kZoomLevels[] = { 0.05, 0.1, 0.125, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 1.0, 1.25, 1.5,
                                       2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0, 24.0, 32.0 };

    /// @brief The zoom @p steps levels above (or below) @p current.
    double NextZoomLevel(double current, int steps)
    {
        constexpr double kTolerance = 1.001;  // a level reached by rounding counts as reached
        double zoom = current;
        for (; steps > 0; --steps)
        {
            const auto next = std::find_if(std::begin(kZoomLevels), std::end(kZoomLevels),
                                           [&](double level) { return level > zoom * kTolerance; });
            zoom = next != std::end(kZoomLevels) ? *next : kZoomLevels[std::size(kZoomLevels) - 1];
        }
        for (; steps < 0; ++steps)
        {
            const auto next = std::find_if(std::rbegin(kZoomLevels), std::rend(kZoomLevels),
                                           [&](double level) { return level < zoom / kTolerance; });
            zoom = next != std::rend(kZoomLevels) ? *next : kZoomLevels[0];
        }
        return zoom;
    }
}

bool ContentWindow::Register(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.style         = CS_DBLCLKS;
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;  // Painted completely in WM_PAINT.
    windowClass.lpszClassName = kClassName;
    return RegisterClassExW(&windowClass) != 0;
}

HWND ContentWindow::Create(HWND parent, int id, HINSTANCE instance)
{
    return CreateWindowExW(0, kClassName, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
                           0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                           instance, nullptr);
}

ContentWindow* ContentWindow::From(HWND hwnd) noexcept
{
    return hwnd != nullptr ? reinterpret_cast<ContentWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)) : nullptr;
}

LRESULT CALLBACK ContentWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        auto* window = new ContentWindow(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
        window->m_view.UpdateFonts();
    }

    ContentWindow* window = From(hwnd);
    if (window == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete window;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    return window->HandleMessage(message, wParam, lParam);
}

void ContentWindow::Replace(std::size_t first, std::vector<ContentBlock>&& blocks, bool resetScroll)
{
    Splice(first, Count(), std::move(blocks), resetScroll);
}

void ContentWindow::Splice(std::size_t first, std::size_t count, std::vector<ContentBlock>&& blocks,
                           bool resetScroll)
{
    EndDrag();
    m_view.Splice(first, count, std::move(blocks));
    if (resetScroll)
    {
        m_scroll = 0;
        m_scrollX = 0;
        m_view.SetImageZoom(0.0);  // new content starts fitted
        m_zoomLabel.clear();
    }
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SelectionChanged();
}

void ContentWindow::UpdateFonts()
{
    m_view.UpdateFonts();
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ContentWindow::SelectAll()
{
    m_view.SelectAll();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SelectionChanged();
}

void ContentWindow::SetFormatting(bool formatting)
{
    EndDrag();
    m_view.SetFormatting(formatting);
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SelectionChanged();
}

void ContentWindow::SetCodeHosting(bool hosting)
{
    EndDrag();
    m_view.SetCodeHosting(hosting);
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SelectionChanged();
}

int ContentWindow::PreferredHeight(int width)
{
    int height = 0;
    if (HDC hdc = GetDC(m_hwnd))
    {
        m_view.Layout(hdc, std::max(1, width - 2 * kMargin));
        ReleaseDC(m_hwnd, hdc);
        height = m_view.Height() + 2 * kMargin;
        if (m_view.ContentWidth() > width - 2 * kMargin)
        {
            height += GetSystemMetrics(SM_CYHSCROLL);
        }
    }
    // The layout for the real window size follows with WM_SIZE.
    return height;
}

void ContentWindow::Relayout()
{
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ContentWindow::SetWordWrap(bool wrap)
{
    EndDrag();
    m_view.SetWordWrap(wrap);
    m_scrollX = 0;
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ContentWindow::SetLanguageOverride(std::optional<Language> language)
{
    EndDrag();
    m_view.SetLanguageOverride(language);
    UpdateLayout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SelectionChanged();
}

void ContentWindow::SelectionChanged()
{
    SendMessageW(GetParent(m_hwnd), WM_CONTENT_SELECTION_CHANGED, m_view.HasSelection() ? TRUE : FALSE, 0);
}

POINT ContentWindow::ToContent(POINT client) const noexcept
{
    return POINT{ client.x - kMargin + m_scrollX, client.y - kMargin + m_scroll };
}

int ContentWindow::PageSize() const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    return std::max(m_view.LineHeight(), static_cast<int>(client.bottom - client.top) - m_view.LineHeight());
}

int ContentWindow::MaximumScroll() const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);

    const int total = m_view.Height() + 2 * kMargin;
    return std::max(0, total - static_cast<int>(client.bottom - client.top));
}

int ContentWindow::MaximumScrollX() const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);

    const int total = m_view.ContentWidth() + 2 * kMargin;
    return std::max(0, total - static_cast<int>(client.right - client.left));
}

void ContentWindow::UpdateLayout()
{
    // Showing or hiding a scroll bar resizes the client area, which comes
    // back here through WM_SIZE; that is handled by another pass instead.
    if (m_laying)
    {
        m_layAgain = true;
        return;
    }

    m_laying = true;
    for (int pass = 0; pass < 3; ++pass)
    {
        m_layAgain = false;
        ApplyLayout();
        if (!m_layAgain)
        {
            break;
        }
    }
    m_laying = false;

    // Restarted by every change, so it fires once zooming or resizing pauses.
    if (m_view.NeedsSharpImages())
    {
        SetTimer(m_hwnd, kSharpenTimer, kSharpenDelay, nullptr);
    }
}

int ContentWindow::ImageZoomPercent() const noexcept
{
    return static_cast<int>(std::lround(m_view.ImageZoom() * 100.0));
}

bool ContentWindow::CanZoomImages(int steps) const
{
    if (!m_view.HasImages())
    {
        return false;
    }
    if (steps == 0)
    {
        return m_view.ImageZoom() > 0.0;
    }
    // At the end of the levels, or of what SetImageZoom allows, nothing changes.
    const POINT middle{ m_scrollX, m_scroll };
    const std::optional<std::size_t> block = m_view.ImageNear(middle);
    const double current = block ? m_view.DisplayScale(*block) : 1.0;
    const double next = NextZoomLevel(current, steps);
    return std::abs(next - current) > current * 0.001;
}

void ContentWindow::ZoomImages(int steps)
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    ZoomImagesAt(steps, POINT{ (client.left + client.right) / 2, (client.top + client.bottom) / 2 });
}

void ContentWindow::ZoomImagesAt(int steps, POINT client)
{
    const std::optional<std::size_t> block = m_view.ImageNear(ToContent(client));
    if (!block)
    {
        return;
    }
    ZoomImagesTo(steps == 0 ? 0.0 : NextZoomLevel(m_view.DisplayScale(*block), steps), client);
}

void ContentWindow::ZoomImagesTo(double zoom, POINT client)
{
    const POINT point = ToContent(client);
    const std::optional<std::size_t> block = m_view.ImageNear(point);
    if (!block)
    {
        return;
    }

    // Where the point lies on the image: as a fraction inside it, as a
    // distance outside, so the same spot stays under the pointer.
    const RECT before = m_view.ImageBounds(*block);
    auto anchor = [](LONG at, LONG low, LONG high) -> std::pair<bool, double>
    {
        if (at >= low && at < high && high > low)
        {
            return { true, static_cast<double>(at - low) / (high - low) };
        }
        return { false, static_cast<double>(at - low) };
    };
    const auto [insideX, ax] = anchor(point.x, before.left, before.right);
    const auto [insideY, ay] = anchor(point.y, before.top, before.bottom);

    const double previous = m_view.ImageZoom();
    m_view.SetImageZoom(zoom);
    if (m_view.ImageZoom() != previous)
    {
        UpdateLayout();

        const RECT after = m_view.ImageBounds(*block);
        auto place = [](bool inside, double value, LONG low, LONG high)
        {
            return low + static_cast<LONG>(std::lround(inside ? value * (high - low) : value));
        };
        const LONG x = place(insideX, ax, after.left, after.right);
        const LONG y = place(insideY, ay, after.top, after.bottom);
        m_scrollX = std::clamp(static_cast<int>(x - (client.x - kMargin)), 0, MaximumScrollX());
        m_scroll = std::clamp(static_cast<int>(y - (client.y - kMargin)), 0, MaximumScroll());
        SetScrollPos(m_hwnd, SB_HORZ, m_scrollX, TRUE);
        SetScrollPos(m_hwnd, SB_VERT, m_scroll, TRUE);
        if (m_drag == Drag::Image)
        {
            UpdateDrag(m_lastMouse);
        }
    }

    const int percent = static_cast<int>(std::lround(m_view.DisplayScale(*block) * 100.0));
    ShowZoomLabel(m_view.ImageZoom() > 0.0 ? std::format(L"{} %", percent)
                                          : std::format(L"Fit to width ({} %)", percent));
}

bool ContentWindow::OnGesture(HGESTUREINFO handle)
{
    GESTUREINFO info{};
    info.cbSize = sizeof(info);
    if (!GetGestureInfo(handle, &info) || info.dwID != GID_ZOOM)
    {
        return false;
    }

    // ullArguments is the distance between the fingers, ptsLocation the point between them.
    POINT center{ info.ptsLocation.x, info.ptsLocation.y };
    ScreenToClient(m_hwnd, &center);
    const double distance = static_cast<double>(info.ullArguments);
    if ((info.dwFlags & GF_BEGIN) != 0)
    {
        m_pinchDistance = 0;
        if (const std::optional<std::size_t> block = m_view.ImageNear(ToContent(center)); block && distance > 0)
        {
            m_pinchDistance = distance;
            m_pinchScale = m_view.DisplayScale(*block);
        }
    }
    else if (m_pinchDistance > 0 && distance > 0)
    {
        // Continuous, not in the steps of the wheel; SetImageZoom clamps.
        ZoomImagesTo(m_pinchScale * distance / m_pinchDistance, center);
    }
    if ((info.dwFlags & GF_END) != 0)
    {
        m_pinchDistance = 0;
    }
    CloseGestureInfoHandle(handle);
    return true;
}

void ContentWindow::RotateImage(int quarterTurns)
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    RotateImageAt(quarterTurns, POINT{ (client.left + client.right) / 2, (client.top + client.bottom) / 2 });
}

void ContentWindow::RotateImageAt(int quarterTurns, POINT client)
{
    const POINT point = ToContent(client);
    const std::optional<std::size_t> block = m_view.ImageNear(point);
    if (!block)
    {
        return;
    }
    EndDrag();

    // Where the point lies on the picture, as a fraction; only a point on
    // it is kept in place, otherwise the scroll position stays.
    const RECT before = m_view.ImageBounds(*block);
    const bool inside = PtInRect(&before, point) != FALSE;
    double fx = inside ? static_cast<double>(point.x - before.left) / (before.right - before.left) : 0.0;
    double fy = inside ? static_cast<double>(point.y - before.top) / (before.bottom - before.top) : 0.0;

    if (!m_view.RotateImage(*block, quarterTurns))
    {
        return;
    }

    // Clockwise, the fraction (x, y) goes to (1 - y, x).
    for (int turn = ((quarterTurns % 4) + 4) % 4; turn > 0; --turn)
    {
        fx = std::exchange(fy, fx);
        fx = 1.0 - fx;
    }

    UpdateLayout();
    if (inside)
    {
        const RECT after = m_view.ImageBounds(*block);
        const LONG x = after.left + static_cast<LONG>(std::lround(fx * (after.right - after.left)));
        const LONG y = after.top + static_cast<LONG>(std::lround(fy * (after.bottom - after.top)));
        m_scrollX = std::clamp(static_cast<int>(x - (client.x - kMargin)), 0, MaximumScrollX());
        m_scroll = std::clamp(static_cast<int>(y - (client.y - kMargin)), 0, MaximumScroll());
        SetScrollPos(m_hwnd, SB_HORZ, m_scrollX, TRUE);
        SetScrollPos(m_hwnd, SB_VERT, m_scroll, TRUE);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SelectionChanged();  // the selection turned along; the parent updates its commands
}

void ContentWindow::ShowZoomLabel(std::wstring text)
{
    m_zoomLabel = std::move(text);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SetTimer(m_hwnd, kZoomLabelTimer, kZoomLabelDuration, nullptr);
}

RECT ContentWindow::ZoomLabelRect(HDC hdc) const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    SIZE extent{};
    GetTextExtentPoint32W(hdc, m_zoomLabel.c_str(), static_cast<int>(m_zoomLabel.size()), &extent);
    const int padX = 8;
    const int padY = 4;
    const int right = client.right - kMargin;
    const int top = client.top + kMargin;
    return RECT{ right - extent.cx - 2 * padX, top, right, top + extent.cy + 2 * padY };
}

void ContentWindow::ApplyLayout()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);

    if (HDC hdc = GetDC(m_hwnd))
    {
        m_view.Layout(hdc, std::max(1L, client.right - client.left - 2 * kMargin));
        ReleaseDC(m_hwnd, hdc);
    }

    m_scroll = std::clamp(m_scroll, 0, MaximumScroll());
    m_scrollX = std::clamp(m_scrollX, 0, MaximumScrollX());

    // A range smaller than the page hides the scroll bar.
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin   = 0;
    info.nMax   = std::max(0, m_view.Height() + 2 * kMargin - 1);
    info.nPage  = static_cast<UINT>(std::max(0L, client.bottom - client.top));
    info.nPos   = m_scroll;
    SetScrollInfo(m_hwnd, SB_VERT, &info, TRUE);

    info.nMax   = std::max(0, m_view.ContentWidth() + 2 * kMargin - 1);
    info.nPage  = static_cast<UINT>(std::max(0L, client.right - client.left));
    info.nPos   = m_scrollX;
    SetScrollInfo(m_hwnd, SB_HORZ, &info, TRUE);
}

void ContentWindow::ScrollTo(int position)
{
    position = std::clamp(position, 0, MaximumScroll());
    if (position == m_scroll)
    {
        return;
    }

    const int delta = m_scroll - position;
    m_scroll = position;

    // Moves the pixels and repaints only the exposed strip; with the zoom
    // label everything, since the label stays where it is.
    ScrollWindowEx(m_hwnd, 0, delta, nullptr, nullptr, nullptr, nullptr, SW_INVALIDATE);
    if (!m_zoomLabel.empty())
    {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    SetScrollPos(m_hwnd, SB_VERT, m_scroll, TRUE);
    UpdateWindow(m_hwnd);
}

void ContentWindow::ScrollToX(int position)
{
    position = std::clamp(position, 0, MaximumScrollX());
    if (position == m_scrollX)
    {
        return;
    }

    const int delta = m_scrollX - position;
    m_scrollX = position;

    ScrollWindowEx(m_hwnd, delta, 0, nullptr, nullptr, nullptr, nullptr, SW_INVALIDATE);
    if (!m_zoomLabel.empty())
    {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    SetScrollPos(m_hwnd, SB_HORZ, m_scrollX, TRUE);
    UpdateWindow(m_hwnd);
}

int ContentWindow::WheelStep(bool horizontal) const
{
    UINT amount = 3;
    SystemParametersInfoW(horizontal ? SPI_GETWHEELSCROLLCHARS : SPI_GETWHEELSCROLLLINES, 0, &amount, 0);
    if (!horizontal && amount == WHEEL_PAGESCROLL)
    {
        return PageSize();
    }
    // A "character" is taken as half a line height, roughly a digit.
    return static_cast<int>(amount) * (horizontal ? std::max(1, m_view.LineHeight() / 2) : m_view.LineHeight());
}

void ContentWindow::OnPaint()
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(m_hwnd, &ps);

    const RECT area = ps.rcPaint;
    const int width = area.right - area.left;
    const int height = area.bottom - area.top;

    if (width > 0 && height > 0)
    {
        // Drawn into a bitmap of the update rectangle, then copied in one go.
        HDC buffer = CreateCompatibleDC(hdc);
        HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
        if (buffer != nullptr && bitmap != nullptr)
        {
            HGDIOBJ previous = SelectObject(buffer, bitmap);
            SetViewportOrgEx(buffer, -area.left, -area.top, nullptr);

            FillRect(buffer, &area, Theme::Brush(Theme::Colors().window));
            m_view.Paint(buffer, POINT{ kMargin - m_scrollX, kMargin - m_scroll }, area, GetFocus() == m_hwnd);

            // The zoom factor, in the top right corner over the content.
            if (!m_zoomLabel.empty())
            {
                const HGDIOBJ previousFont = SelectObject(buffer, m_view.LabelFont());
                const RECT box = ZoomLabelRect(buffer);
                FillRect(buffer, &box, Theme::Brush(Theme::Colors().infoBack));
                SetBkMode(buffer, TRANSPARENT);
                SetTextColor(buffer, Theme::Colors().infoText);
                RECT text = box;
                DrawTextW(buffer, m_zoomLabel.c_str(), static_cast<int>(m_zoomLabel.size()), &text,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                SelectObject(buffer, previousFont);
            }

            SetViewportOrgEx(buffer, 0, 0, nullptr);
            BitBlt(hdc, area.left, area.top, width, height, buffer, 0, 0, SRCCOPY);
            SelectObject(buffer, previous);
        }
        else
        {
            FillRect(hdc, &area, Theme::Brush(Theme::Colors().window));
            m_view.Paint(hdc, POINT{ kMargin - m_scrollX, kMargin - m_scroll }, area, GetFocus() == m_hwnd);
        }

        if (bitmap != nullptr)
        {
            DeleteObject(bitmap);
        }
        if (buffer != nullptr)
        {
            DeleteDC(buffer);
        }
    }

    EndPaint(m_hwnd, &ps);
}

void ContentWindow::OnButtonDown(POINT client, bool extend, bool doubleClick)
{
    SetFocus(m_hwnd);

    const POINT point = ToContent(client);
    ContentView::Hit hit;
    if (HDC hdc = GetDC(m_hwnd))
    {
        hit = m_view.HitTest(hdc, point);
        ReleaseDC(m_hwnd, hdc);
    }

    if (doubleClick && hit.kind == ContentView::HitKind::Text)
    {
        m_view.SelectWord(hit.position);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        SelectionChanged();
        return;
    }

    if (hit.kind == ContentView::HitKind::Image)
    {
        m_drag = Drag::Image;
        m_dragImage = hit.imageBlock;
        m_dragFrom = hit.imagePoint;
        m_view.SetImageSelection(m_dragImage, m_dragFrom, m_dragFrom);
    }
    else
    {
        m_drag = Drag::Text;
        const TextPosition anchor = extend && m_view.HasTextSelection() ? m_view.Anchor() : hit.position;
        m_view.SetTextSelection(anchor, hit.position);
    }

    m_lastMouse = client;
    SetCapture(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ContentWindow::UpdateDrag(POINT client)
{
    const POINT point = ToContent(client);

    if (m_drag == Drag::Image)
    {
        m_view.SetImageSelection(m_dragImage, m_dragFrom, m_view.ImagePoint(m_dragImage, point));
    }
    else if (m_drag == Drag::Text)
    {
        if (HDC hdc = GetDC(m_hwnd))
        {
            const ContentView::Hit hit = m_view.HitTest(hdc, point);
            ReleaseDC(m_hwnd, hdc);
            m_view.SetTextSelection(m_view.Anchor(), hit.position);
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ContentWindow::OnAutoScroll()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);

    // The further outside, the faster; in both directions.
    auto outside = [](LONG position, LONG low, LONG high)
    {
        return position < low ? position - low : position >= high ? position - high + 1 : 0;
    };
    const int distance = outside(m_lastMouse.y, client.top, client.bottom);
    const int distanceX = outside(m_lastMouse.x, client.left, client.right);

    if ((distance == 0 && distanceX == 0) || m_drag == Drag::None)
    {
        KillTimer(m_hwnd, kAutoScrollTimer);
        return;
    }

    const int limit = 4 * m_view.LineHeight();
    ScrollTo(m_scroll + std::clamp(distance, -limit, limit));
    ScrollToX(m_scrollX + std::clamp(distanceX, -limit, limit));
    UpdateDrag(m_lastMouse);
}

void ContentWindow::EndDrag()
{
    if (m_drag == Drag::None)
    {
        return;
    }

    m_drag = Drag::None;
    KillTimer(m_hwnd, kAutoScrollTimer);
    if (GetCapture() == m_hwnd)
    {
        ReleaseCapture();
    }
    SelectionChanged();
}

void ContentWindow::OnContextMenu(POINT screen)
{
    // From the keyboard (Shift+F10): at the top left corner.
    if (screen.x == -1 && screen.y == -1)
    {
        screen = POINT{ 8, 8 };
        ClientToScreen(m_hwnd, &screen);
    }

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }

    // The top level window knows what can be copied; its menu is kept up to date,
    // also while touch mode shows it in the menu panel instead of the menu bar.
    HWND root = GetAncestor(m_hwnd, GA_ROOT);
    HMENU bar = MainWindow::MenuOf(root);
    struct Item
    {
        UINT           id;
        const wchar_t* text;  ///< @c nullptr for a separator.
    };
    static constexpr Item kItems[] = {
        { IDM_COPY, L"&Copy\tCtrl+C" },
        { IDM_SELECT_ALL, L"Select &all\tCtrl+A" },
        { 0, nullptr },
        { IDM_COPY_BASE64, L"Copy as &Base64\tCtrl+Shift+B" },
        { IDM_COPY_DATA_URI, L"Copy as data UR&I" },
    };
    for (const Item& item : kItems)
    {
        if (item.text == nullptr)
        {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        const UINT state = bar != nullptr ? GetMenuState(bar, item.id, MF_BYCOMMAND) : 0;
        const bool grayed = state != static_cast<UINT>(-1) && (state & (MF_GRAYED | MF_DISABLED)) != 0;
        AppendMenuW(menu, MF_STRING | (grayed ? MF_GRAYED : MF_ENABLED), item.id, item.text);
    }

    // Copy encoded / decoded: Base64, JSON string, URL, XML; enabled as in the menu bar.
    const UINT codingState = bar != nullptr ? GetMenuState(bar, IDM_COPY_BASE64_ENCODED, MF_BYCOMMAND) : 0;
    const bool codingGrayed = codingState != static_cast<UINT>(-1) && (codingState & (MF_GRAYED | MF_DISABLED)) != 0;
    for (const bool encode : { true, false })
    {
        if (HMENU sub = CreatePopupMenu())
        {
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_BASE64_ENCODED : IDM_COPY_BASE64_DECODED, L"&Base64");
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_JSON_ENCODED : IDM_COPY_JSON_DECODED, L"&JSON string");
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_URL_ENCODED : IDM_COPY_URL_DECODED, L"&URL");
            AppendMenuW(sub, MF_STRING, encode ? IDM_COPY_XML_ENCODED : IDM_COPY_XML_DECODED, L"&XML");
            AppendMenuW(menu, MF_POPUP | (codingGrayed ? MF_GRAYED : MF_ENABLED), reinterpret_cast<UINT_PTR>(sub),
                        encode ? L"Copy &encoded" : L"Copy &decoded");
        }
    }
    if (m_view.HasImages())
    {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_ROTATE_RIGHT, L"Rotate &right\tCtrl+R");
        AppendMenuW(menu, MF_STRING, IDM_ROTATE_LEFT, L"Rotate &left\tCtrl+Shift+R");
    }

    const UINT command = TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                               screen.x, screen.y, m_hwnd);
    DestroyMenu(menu);
    if (command == IDM_ROTATE_RIGHT || command == IDM_ROTATE_LEFT)
    {
        // The image under the pointer, not the one in the middle of the view.
        POINT client = screen;
        ScreenToClient(m_hwnd, &client);
        RotateImageAt(command == IDM_ROTATE_RIGHT ? 1 : -1, client);
    }
    else if (command != 0)
    {
        SendMessageW(root, WM_COMMAND, MAKEWPARAM(command, 0), 0);
    }
}

LRESULT ContentWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_SIZE:
        UpdateLayout();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;  // WM_PAINT covers everything.

    case WM_PAINT:
        OnPaint();
        return 0;

    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        // The selection changes colour with the focus.
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_VSCROLL:
    {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask  = SIF_TRACKPOS;
        GetScrollInfo(m_hwnd, SB_VERT, &info);

        int position = m_scroll;
        switch (LOWORD(wParam))
        {
        case SB_TOP:           position = 0;                          break;
        case SB_BOTTOM:        position = MaximumScroll();            break;
        case SB_LINEUP:        position -= m_view.LineHeight();       break;
        case SB_LINEDOWN:      position += m_view.LineHeight();       break;
        case SB_PAGEUP:        position -= PageSize();                break;
        case SB_PAGEDOWN:      position += PageSize();                break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: position = info.nTrackPos;             break;
        default:                                                      break;
        }
        ScrollTo(position);
        return 0;
    }

    case WM_HSCROLL:
    {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask  = SIF_TRACKPOS;
        GetScrollInfo(m_hwnd, SB_HORZ, &info);

        RECT client{};
        GetClientRect(m_hwnd, &client);
        const int page = std::max(m_view.LineHeight(), static_cast<int>(client.right - client.left) - m_view.LineHeight());

        int position = m_scrollX;
        switch (LOWORD(wParam))
        {
        case SB_LEFT:          position = 0;                          break;
        case SB_RIGHT:         position = MaximumScrollX();           break;
        case SB_LINELEFT:      position -= 2 * m_view.LineHeight();   break;
        case SB_LINERIGHT:     position += 2 * m_view.LineHeight();   break;
        case SB_PAGELEFT:      position -= page;                      break;
        case SB_PAGERIGHT:     position += page;                      break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: position = info.nTrackPos;             break;
        default:                                                      break;
        }
        ScrollToX(position);
        return 0;
    }

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    {
        // Ctrl+wheel zooms the images around the pointer.
        if (message == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0 && m_view.HasImages())
        {
            m_zoomWheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
            const int notches = m_zoomWheelRemainder / WHEEL_DELTA;
            if (notches != 0)
            {
                m_zoomWheelRemainder -= notches * WHEEL_DELTA;
                POINT cursor{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };  // screen coordinates
                ScreenToClient(m_hwnd, &cursor);
                ZoomImagesAt(notches, cursor);
            }
            return 0;
        }

        // Shift turns the wheel sideways, like in most editors. Tilting
        // reports right as positive, the wheel reports up as positive.
        const bool horizontal = message == WM_MOUSEHWHEEL || (GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT) != 0;
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam) * (message == WM_MOUSEHWHEEL ? -1 : 1);

        // Keep the remainder of high resolution wheels, so slow turning
        // does not get swallowed.
        int& remainder = horizontal ? m_wheelRemainderX : m_wheelRemainder;
        remainder += delta;

        const int notches = remainder / WHEEL_DELTA;
        if (notches != 0)
        {
            remainder -= notches * WHEEL_DELTA;
            if (horizontal)
            {
                ScrollToX(m_scrollX - notches * WheelStep(true));
            }
            else
            {
                ScrollTo(m_scroll - notches * WheelStep(false));
            }
            if (m_drag != Drag::None)
            {
                UpdateDrag(m_lastMouse);
            }
        }
        return 0;
    }

    case WM_GESTURE:
        // Pinch zooms the images; panning with a finger stays as Windows does it.
        if (m_view.HasImages() && OnGesture(reinterpret_cast<HGESTUREINFO>(lParam)))
        {
            return 0;
        }
        break;

    case WM_CONTEXTMENU:
        OnContextMenu(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        return 0;

    case WM_KEYDOWN:
        switch (wParam)
        {
        case VK_UP:     ScrollTo(m_scroll - m_view.LineHeight()); return 0;
        case VK_LEFT:   ScrollToX(m_scrollX - 2 * m_view.LineHeight()); return 0;
        case VK_RIGHT:  ScrollToX(m_scrollX + 2 * m_view.LineHeight()); return 0;
        case VK_DOWN:   ScrollTo(m_scroll + m_view.LineHeight()); return 0;
        case VK_PRIOR:  ScrollTo(m_scroll - PageSize());          return 0;
        case VK_NEXT:   ScrollTo(m_scroll + PageSize());          return 0;
        case VK_HOME:   ScrollTo(0);                              return 0;
        case VK_END:    ScrollTo(MaximumScroll());                return 0;
        case VK_ESCAPE:
            EndDrag();
            m_view.ClearSelection();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            SelectionChanged();
            return 0;
        default:
            break;
        }
        break;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (m_drag == Drag::Pan)
        {
            return 0;
        }
        OnButtonDown(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, (wParam & MK_SHIFT) != 0,
                     message == WM_LBUTTONDBLCLK);
        return 0;

    case WM_MBUTTONDOWN:
        if (m_drag == Drag::None)
        {
            SetFocus(m_hwnd);
            m_drag = Drag::Pan;
            m_lastMouse = POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            m_panScroll = POINT{ m_scrollX, m_scroll };
            SetCapture(m_hwnd);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        }
        return 0;

    case WM_MBUTTONUP:
        if (m_drag == Drag::Pan)
        {
            EndDrag();
        }
        return 0;

    case WM_MOUSEMOVE:
        if (m_drag == Drag::Pan)
        {
            const POINT mouse{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScrollToX(m_panScroll.x - (mouse.x - m_lastMouse.x));
            ScrollTo(m_panScroll.y - (mouse.y - m_lastMouse.y));
            return 0;
        }
        if (m_drag != Drag::None && (wParam & MK_LBUTTON) != 0)
        {
            m_lastMouse = POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            UpdateDrag(m_lastMouse);

            RECT client{};
            GetClientRect(m_hwnd, &client);
            if (m_lastMouse.y < client.top || m_lastMouse.y >= client.bottom ||
                m_lastMouse.x < client.left || m_lastMouse.x >= client.right)
            {
                SetTimer(m_hwnd, kAutoScrollTimer, kAutoScrollInterval, nullptr);
            }
            else
            {
                KillTimer(m_hwnd, kAutoScrollTimer);
            }
        }
        return 0;

    case WM_LBUTTONUP:
        if (m_drag != Drag::Pan)
        {
            EndDrag();
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != m_hwnd && m_drag != Drag::None)
        {
            m_drag = Drag::None;
            KillTimer(m_hwnd, kAutoScrollTimer);
            SelectionChanged();
        }
        return 0;

    case WM_TIMER:
        if (wParam == kAutoScrollTimer)
        {
            OnAutoScroll();
            return 0;
        }
        if (wParam == kZoomLabelTimer)
        {
            KillTimer(m_hwnd, kZoomLabelTimer);
            m_zoomLabel.clear();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        if (wParam == kSharpenTimer)
        {
            KillTimer(m_hwnd, kSharpenTimer);
            if (m_view.UpdateSharpImages())
            {
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && m_drag == Drag::Pan)
        {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return TRUE;
        }
        if (LOWORD(lParam) == HTCLIENT)
        {
            POINT cursor{};
            GetCursorPos(&cursor);
            ScreenToClient(m_hwnd, &cursor);

            ContentView::HitKind kind = ContentView::HitKind::None;
            if (HDC hdc = GetDC(m_hwnd))
            {
                kind = m_view.HitTest(hdc, ToContent(cursor)).kind;
                ReleaseDC(m_hwnd, hdc);
            }

            const LPCWSTR shape = kind == ContentView::HitKind::Text  ? IDC_IBEAM
                                : kind == ContentView::HitKind::Image ? IDC_CROSS
                                                                      : IDC_ARROW;
            SetCursor(LoadCursorW(nullptr, shape));
            return TRUE;
        }
        break;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
