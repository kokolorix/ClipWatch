/**
 * @file ContentWindow.cpp
 * @brief Implementation of ContentWindow.
 */

#include "pch.h"
#include "ContentWindow.h"
#include <windowsx.h>
#include <algorithm>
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
    return CreateWindowExW(0, kClassName, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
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
    EndDrag();
    m_view.Replace(first, std::move(blocks));
    if (resetScroll)
    {
        m_scroll = 0;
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

void ContentWindow::SelectionChanged()
{
    SendMessageW(GetParent(m_hwnd), WM_CONTENT_SELECTION_CHANGED, m_view.HasSelection() ? TRUE : FALSE, 0);
}

POINT ContentWindow::ToContent(POINT client) const noexcept
{
    return POINT{ client.x - kMargin, client.y - kMargin + m_scroll };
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

void ContentWindow::UpdateLayout()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);

    if (HDC hdc = GetDC(m_hwnd))
    {
        m_view.Layout(hdc, std::max(1L, client.right - client.left - 2 * kMargin));
        ReleaseDC(m_hwnd, hdc);
    }

    m_scroll = std::clamp(m_scroll, 0, MaximumScroll());

    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin   = 0;
    info.nMax   = std::max(0, m_view.Height() + 2 * kMargin - 1);
    info.nPage  = static_cast<UINT>(std::max(0L, client.bottom - client.top));
    info.nPos   = m_scroll;
    SetScrollInfo(m_hwnd, SB_VERT, &info, TRUE);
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

    // Moves the pixels and repaints only the exposed strip.
    ScrollWindowEx(m_hwnd, 0, delta, nullptr, nullptr, nullptr, nullptr, SW_INVALIDATE);
    SetScrollPos(m_hwnd, SB_VERT, m_scroll, TRUE);
    UpdateWindow(m_hwnd);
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

            FillRect(buffer, &area, GetSysColorBrush(COLOR_WINDOW));
            m_view.Paint(buffer, POINT{ kMargin, kMargin - m_scroll }, area, GetFocus() == m_hwnd);

            SetViewportOrgEx(buffer, 0, 0, nullptr);
            BitBlt(hdc, area.left, area.top, width, height, buffer, 0, 0, SRCCOPY);
            SelectObject(buffer, previous);
        }
        else
        {
            FillRect(hdc, &area, GetSysColorBrush(COLOR_WINDOW));
            m_view.Paint(hdc, POINT{ kMargin, kMargin - m_scroll }, area, GetFocus() == m_hwnd);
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

    // The further outside, the faster.
    int distance = 0;
    if (m_lastMouse.y < client.top)
    {
        distance = m_lastMouse.y - client.top;
    }
    else if (m_lastMouse.y >= client.bottom)
    {
        distance = m_lastMouse.y - client.bottom + 1;
    }

    if (distance == 0 || m_drag == Drag::None)
    {
        KillTimer(m_hwnd, kAutoScrollTimer);
        return;
    }

    const int step = std::clamp(distance, -4 * m_view.LineHeight(), 4 * m_view.LineHeight());
    ScrollTo(m_scroll + step);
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

    case WM_MOUSEWHEEL:
    {
        // Keep the remainder of high resolution wheels, so slow turning
        // does not get swallowed.
        m_wheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);

        UINT linesPerNotch = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &linesPerNotch, 0);
        const int step = linesPerNotch == WHEEL_PAGESCROLL ? PageSize()
                                                           : static_cast<int>(linesPerNotch) * m_view.LineHeight();

        const int notches = m_wheelRemainder / WHEEL_DELTA;
        if (notches != 0)
        {
            m_wheelRemainder -= notches * WHEEL_DELTA;
            ScrollTo(m_scroll - notches * step);
            if (m_drag != Drag::None)
            {
                UpdateDrag(m_lastMouse);
            }
        }
        return 0;
    }

    case WM_KEYDOWN:
        switch (wParam)
        {
        case VK_UP:     ScrollTo(m_scroll - m_view.LineHeight()); return 0;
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
        OnButtonDown(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, (wParam & MK_SHIFT) != 0,
                     message == WM_LBUTTONDBLCLK);
        return 0;

    case WM_MOUSEMOVE:
        if (m_drag != Drag::None && (wParam & MK_LBUTTON) != 0)
        {
            m_lastMouse = POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            UpdateDrag(m_lastMouse);

            RECT client{};
            GetClientRect(m_hwnd, &client);
            if (m_lastMouse.y < client.top || m_lastMouse.y >= client.bottom)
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
        EndDrag();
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
        break;

    case WM_SETCURSOR:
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
