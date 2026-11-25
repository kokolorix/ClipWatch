/**
 * @file DockPane.cpp
 * @brief Implementation of DockPane.
 */

#include "pch.h"
#include "DockPane.h"
#include "ClipWatch.h"
#include "DockManager.h"
#include "Log.h"
#include "Theme.h"
#include "TouchMenu.h"
#include "TouchUi.h"
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <cstdlib>
#include <iterator>

namespace
{
    constexpr wchar_t kPaneClassName[] = L"CLIPWATCH_DOCK_PANE";
    constexpr wchar_t kFrameClassName[] = L"CLIPWATCH_DOCK_FRAME";
    constexpr wchar_t kPreviewClassName[] = L"CLIPWATCH_DOCK_PREVIEW";

    /// Posted to the pane when the floating window was dropped on an edge; @c wParam is the DockSide.
    constexpr UINT WM_APP_DOCK_TO = WM_APP + 44;

    /// Smallest width or height of a docked pane, at 96 DPI.
    constexpr int kMinPaneSize = 160;

    /// Width of the splitter at 96 DPI; in touch mode wide enough for a finger, with a grip in the middle.
    constexpr int kSplitterSize = 5;
    constexpr int kTouchSplitterSize = 14;
    constexpr int kGripLength = 40;
    constexpr int kGripThickness = 4;

    /// Room a docked pane leaves to the rest of the host, at 96 DPI.
    constexpr int kMinRestSize = 120;

    /// Smallest floating window, at 96 DPI; as the filter window had.
    constexpr int kMinFrameWidth = 420;
    constexpr int kMinFrameHeight = 200;

    /// Share of the host's area a pane takes before it was sized: two fifths.
    constexpr int kDefaultShareNumerator = 2;
    constexpr int kDefaultShareDenominator = 5;

    /// Released this close to an edge (as a share of the area), the floating window docks there.
    constexpr double kDropBand = 1.0 / 3.0;

    /// Transparency of the drop highlight, 0 to 255.
    constexpr BYTE kPreviewAlpha = 90;

    /// Narrowest tab when they do not all fit, at 96 DPI.
    constexpr int kMinTabWidth = 48;

    /// Menu commands of the header's context menu.
    enum MenuCommand : UINT
    {
        kMenuDockLeft = 1,
        kMenuDockTop,
        kMenuDockRight,
        kMenuDockBottom,
        kMenuFloat,
        kMenuClose,
    };

    /// @brief Draws the outline of @p rect, @p thickness pixels wide, inside it.
    void FrameRectangle(HDC hdc, const RECT& rect, int thickness, HBRUSH brush)
    {
        const RECT edges[] = {
            { rect.left, rect.top, rect.right, rect.top + thickness },
            { rect.left, rect.bottom - thickness, rect.right, rect.bottom },
            { rect.left, rect.top, rect.left + thickness, rect.bottom },
            { rect.right - thickness, rect.top, rect.right, rect.bottom },
        };
        for (const RECT& edge : edges)
        {
            FillRect(hdc, &edge, brush);
        }
    }

    [[nodiscard]] bool Inside(const RECT& rect, POINT point) noexcept
    {
        return PtInRect(&rect, point) != FALSE;
    }

    [[nodiscard]] bool IsHorizontalSide(DockSide side) noexcept
    {
        return side == DockSide::Left || side == DockSide::Right;
    }

    [[nodiscard]] bool HasVisibleStyle(HWND hwnd) noexcept
    {
        // Not IsWindowVisible: that is false while the host itself is hidden (in the tray).
        return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
    }
}

bool DockPane::Register(HINSTANCE instance)
{
    WNDCLASSEXW pane{};
    pane.cbSize        = sizeof(pane);
    pane.style         = CS_DBLCLKS;
    pane.lpfnWndProc   = WindowProc;
    pane.hInstance     = instance;
    pane.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    pane.lpszClassName = kPaneClassName;
    if (RegisterClassExW(&pane) == 0)
    {
        return false;
    }

    WNDCLASSEXW frame{};
    frame.cbSize        = sizeof(frame);
    frame.lpfnWndProc   = FrameProc;
    frame.hInstance     = instance;
    frame.hIcon         = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH));
    frame.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    frame.lpszClassName = kFrameClassName;
    frame.hIconSm       = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CLIPWATCH));
    if (RegisterClassExW(&frame) == 0)
    {
        return false;
    }

    WNDCLASSEXW preview{};
    preview.cbSize        = sizeof(preview);
    preview.lpfnWndProc   = PreviewProc;
    preview.hInstance     = instance;
    preview.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    preview.lpszClassName = kPreviewClassName;
    return RegisterClassExW(&preview) != 0;
}

DockPane* DockPane::Create(DockManager& manager, HWND host, DockSide side, int size, const WindowState& placement)
{
    HWND hwnd = CreateWindowExW(0, kPaneClassName, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, host,
                                nullptr, hInst, nullptr);
    if (hwnd == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Dock pane could not be created", L"GetLastError: " + std::to_wstring(GetLastError()));
        return nullptr;
    }
    DockPane* pane = From(hwnd);
    pane->m_manager = &manager;
    pane->m_side = side;
    pane->m_size = size;
    pane->m_placement = placement;
    return pane;
}

DockPane* DockPane::From(HWND hwnd) noexcept
{
    wchar_t className[32]{};
    if (hwnd == nullptr || GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) == 0 ||
        wcscmp(className, kPaneClassName) != 0)
    {
        return nullptr;
    }
    return reinterpret_cast<DockPane*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

LRESULT CALLBACK DockPane::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* pane = new DockPane(hwnd, create->hwndParent);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pane));
    }

    auto* pane = reinterpret_cast<DockPane*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (pane == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    const LRESULT result = pane->HandleMessage(message, wParam, lParam);
    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete pane;
    }
    return result;
}

LRESULT CALLBACK DockPane::FrameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* pane = reinterpret_cast<DockPane*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (pane == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (pane->m_frame == hwnd)
        {
            pane->m_frame = nullptr;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return pane->HandleFrameMessage(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK DockPane::PreviewProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_ERASEBKGND:
    {
        RECT client{};
        GetClientRect(hwnd, &client);
        HDC hdc = reinterpret_cast<HDC>(wParam);
        const Palette& colours = Theme::Colors();
        FillRect(hdc, &client, Theme::Brush(colours.selection));
        FrameRectangle(hdc, client, std::max(1, MulDiv(2, static_cast<int>(GetDpiForWindow(hwnd)), 96)),
                       Theme::Brush(colours.accent));
        return 1;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// ---------------------------------------------------------------------------- geometry

UINT DockPane::Dpi() const noexcept
{
    const UINT dpi = GetDpiForWindow(m_hwnd);
    return dpi != 0 ? dpi : 96;
}

int DockPane::Scale(int value) const noexcept
{
    return MulDiv(value, static_cast<int>(Dpi()), 96);
}

int DockPane::HeaderHeight() const noexcept
{
    return std::max(m_fontHeight, Scale(15)) + Scale(12);
}

int DockPane::TabHeight() const noexcept
{
    return m_pages.size() > 1 ? std::max(m_fontHeight, Scale(15)) + Scale(10) : 0;
}

int DockPane::SplitterSize() const noexcept
{
    return m_floating ? 0 : Scale(TouchMenu::TouchMode() ? kTouchSplitterSize : kSplitterSize);
}

void DockPane::BeginSplitterDrag(POINT screen)
{
    RECT pane{};
    GetWindowRect(m_hwnd, &pane);
    m_sizing = true;
    m_dragStart = screen;
    m_dragSize = Horizontal() ? pane.right - pane.left : pane.bottom - pane.top;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DockPane::DragSplitterTo(POINT screen)
{
    const RECT area = DockArea();
    const int extent = Horizontal() ? area.right - area.left : area.bottom - area.top;
    const int delta = Horizontal() ? screen.x - m_dragStart.x : screen.y - m_dragStart.y;
    const bool growsTowardsStart = m_side == DockSide::Right || m_side == DockSide::Bottom;
    const int minimum = Scale(kMinPaneSize);
    const int maximum = std::max(minimum, extent - Scale(kMinRestSize));
    const int size = std::clamp(m_dragSize + (growsTowardsStart ? -delta : delta), minimum, maximum);
    const int size96 = MulDiv(size, 96, static_cast<int>(Dpi()));
    if (size96 == m_size)
    {
        return;  // nothing to lay out
    }
    m_size = size96;
    Changed(false);
    UpdateWindow(GetParent(m_hwnd));
}

bool DockPane::Horizontal() const noexcept
{
    return IsHorizontalSide(m_side);
}

RECT DockPane::SplitterRect() const noexcept
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int size = SplitterSize();
    if (size == 0)
    {
        return {};
    }
    switch (m_side)
    {
    case DockSide::Left:   return { client.right - size, 0, client.right, client.bottom };
    case DockSide::Top:    return { 0, client.bottom - size, client.right, client.bottom };
    case DockSide::Right:  return { 0, 0, size, client.bottom };
    case DockSide::Bottom: return { 0, 0, client.right, size };
    }
    return {};
}

RECT DockPane::InnerRect() const noexcept
{
    RECT inner{};
    GetClientRect(m_hwnd, &inner);
    const int size = SplitterSize();
    switch (m_side)
    {
    case DockSide::Left:   inner.right -= size; break;
    case DockSide::Top:    inner.bottom -= size; break;
    case DockSide::Right:  inner.left += size; break;
    case DockSide::Bottom: inner.top += size; break;
    }
    return inner;
}

RECT DockPane::HeaderRect() const noexcept
{
    RECT header = InnerRect();
    header.bottom = std::min(header.bottom, header.top + HeaderHeight());
    return header;
}

RECT DockPane::TabStripRect() const noexcept
{
    RECT strip = InnerRect();
    strip.top = std::max(strip.top + HeaderHeight(), strip.bottom - TabHeight());
    return strip;
}

RECT DockPane::ContentRect() const noexcept
{
    const RECT header = HeaderRect();
    const RECT strip = TabStripRect();
    return { header.left, header.bottom, header.right, std::max(header.bottom, strip.top) };
}

std::vector<RECT> DockPane::TabRects() const
{
    std::vector<RECT> rects;
    if (m_pages.size() < 2)
    {
        return rects;
    }
    const RECT strip = TabStripRect();
    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ old = SelectObject(hdc, m_tabFont != nullptr ? static_cast<HGDIOBJ>(m_tabFont) : GetStockObject(DEFAULT_GUI_FONT));
    std::vector<int> widths;
    int total = 0;
    for (const Page& page : m_pages)
    {
        SIZE extent{};
        GetTextExtentPoint32W(hdc, page.caption.c_str(), static_cast<int>(page.caption.size()), &extent);
        widths.push_back(extent.cx + Scale(20));
        total += widths.back();
    }
    SelectObject(hdc, old);
    ReleaseDC(m_hwnd, hdc);

    // Too many for the width: all narrower, by the same share.
    const int available = std::max(0, static_cast<int>(strip.right - strip.left) - Scale(4));
    if (total > available && total > 0)
    {
        for (int& width : widths)
        {
            width = std::max(Scale(kMinTabWidth), MulDiv(width, available, total));
        }
    }
    int x = strip.left + Scale(2);
    for (const int width : widths)
    {
        rects.push_back({ x, strip.top, std::min(x + width, static_cast<int>(strip.right)), strip.bottom });
        x += width;
    }
    return rects;
}

int DockPane::TabAt(POINT point) const
{
    const std::vector<RECT> rects = TabRects();
    for (std::size_t index = 0; index < rects.size(); ++index)
    {
        if (Inside(rects[index], point))
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool DockPane::ButtonShown(Button button) const noexcept
{
    // Floating, the dock buttons dock it again; "float" only has to do with tabs: one page goes into a window of its own.
    return button != Button::Float || !m_floating || m_pages.size() > 1;
}

RECT DockPane::ButtonRect(Button button) const noexcept
{
    if (!ButtonShown(button))
    {
        return {};
    }
    const RECT header = HeaderRect();
    const int height = header.bottom - header.top;
    const int size = std::min(height - Scale(6), Scale(24));
    const int gap = Scale(2);
    const int top = header.top + (height - size) / 2;
    int right = header.right - Scale(6);
    for (int index = static_cast<int>(Button::Count) - 1; index >= 0; --index)
    {
        const auto current = static_cast<Button>(index);
        if (!ButtonShown(current))
        {
            continue;
        }
        const RECT rect{ right - size, top, right, top + size };
        if (current == button)
        {
            return rect;
        }
        right -= size + gap;
        if (current == Button::Float || current == Button::Close)
        {
            right -= Scale(4);  // a little apart from the dock buttons
        }
    }
    return {};
}

DockPane::Button DockPane::ButtonAt(POINT point) const noexcept
{
    for (int index = 0; index < static_cast<int>(Button::Count); ++index)
    {
        const auto button = static_cast<Button>(index);
        if (Inside(ButtonRect(button), point))
        {
            return button;
        }
    }
    return Button::None;
}

RECT DockPane::DockArea() const
{
    RECT area{};
    if (SendMessageW(m_host, WM_DOCK_AREA, 0, reinterpret_cast<LPARAM>(&area)) == FALSE)
    {
        GetClientRect(m_host, &area);
    }
    MapWindowPoints(m_host, nullptr, reinterpret_cast<POINT*>(&area), 2);
    return area;
}

int DockPane::PixelSize(DockSide side, const RECT& area) const
{
    const int dpi = static_cast<int>(GetDpiForWindow(m_host) != 0 ? GetDpiForWindow(m_host) : 96);
    const int extent = IsHorizontalSide(side) ? area.right - area.left : area.bottom - area.top;
    const int minimum = MulDiv(kMinPaneSize, dpi, 96);
    const int maximum = std::max(minimum, extent - MulDiv(kMinRestSize, dpi, 96));
    const int wanted = m_size > 0 ? MulDiv(m_size, dpi, 96) : extent * kDefaultShareNumerator / kDefaultShareDenominator;
    return std::max(0, std::min(std::clamp(wanted, minimum, maximum), extent));
}

RECT DockPane::Place(const RECT& area)
{
    if (m_floating || !HasVisibleStyle(m_hwnd))
    {
        return area;
    }
    const int size = PixelSize(m_side, area);
    RECT pane = area;
    RECT rest = area;
    switch (m_side)
    {
    case DockSide::Left:
        pane.right = area.left + size;
        rest.left = pane.right;
        break;
    case DockSide::Top:
        pane.bottom = area.top + size;
        rest.top = pane.bottom;
        break;
    case DockSide::Right:
        pane.left = area.right - size;
        rest.right = pane.left;
        break;
    case DockSide::Bottom:
        pane.top = area.bottom - size;
        rest.bottom = pane.top;
        break;
    }
    SetWindowPos(m_hwnd, nullptr, pane.left, pane.top, pane.right - pane.left, pane.bottom - pane.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    return rest;
}

bool DockPane::Contains(HWND hwnd) const noexcept
{
    return hwnd != nullptr && (hwnd == m_hwnd || hwnd == m_frame || IsChild(m_hwnd, hwnd) != FALSE);
}

// ---------------------------------------------------------------------------- pages

HWND DockPane::PageContent(std::size_t index) const noexcept
{
    return index < m_pages.size() ? m_pages[index].content : nullptr;
}

bool DockPane::HasPage(HWND content) const noexcept
{
    return std::any_of(m_pages.begin(), m_pages.end(), [content](const Page& page) { return page.content == content; });
}

HWND DockPane::ActivePage() const noexcept
{
    return m_active < m_pages.size() ? m_pages[m_active].content : nullptr;
}

void DockPane::AddPage(Page page, bool activate)
{
    if (page.content == nullptr || HasPage(page.content))
    {
        return;
    }
    const bool moved = GetParent(page.content) != m_hwnd;
    if (moved)
    {
        ShowWindow(page.content, SW_HIDE);
        SetParent(page.content, m_hwnd);
    }
    m_pages.push_back(std::move(page));
    if (activate || m_pages.size() == 1)
    {
        m_active = m_pages.size() - 1;
    }
    if (moved)
    {
        // From another window, perhaps on a monitor with another scaling.
        SendMessageW(m_pages.back().content, WM_DPICHANGED_AFTERPARENT, 0, 0);
    }
    Layout();
    UpdateFrameTitle();
}

std::optional<DockPane::Page> DockPane::TakePage(HWND content)
{
    const auto found = std::find_if(m_pages.begin(), m_pages.end(), [content](const Page& page) { return page.content == content; });
    if (found == m_pages.end())
    {
        return std::nullopt;
    }
    const auto index = static_cast<std::size_t>(found - m_pages.begin());
    Page page = std::move(*found);
    m_pages.erase(found);
    ShowWindow(page.content, SW_HIDE);
    if (index < m_active || m_active >= m_pages.size())
    {
        m_active = m_active > 0 ? m_active - 1 : 0;
    }
    m_hot = Button::None;
    m_hotTab = -1;
    Layout();
    UpdateFrameTitle();
    return page;
}

void DockPane::ActivatePage(HWND content)
{
    for (std::size_t index = 0; index < m_pages.size(); ++index)
    {
        if (m_pages[index].content == content && index != m_active)
        {
            m_active = index;
            Layout();
            UpdateFrameTitle();
            return;
        }
    }
}

void DockPane::SetTitle(HWND content, const std::wstring& title)
{
    for (Page& page : m_pages)
    {
        if (page.content == content)
        {
            page.title = title;
        }
    }
    UpdateFrameTitle();
}

void DockPane::UpdateFrameTitle()
{
    if (m_frame == nullptr || m_active >= m_pages.size())
    {
        return;
    }
    const Page& page = m_pages[m_active];
    SetWindowTextW(m_frame, (page.title.empty() ? page.caption : page.title).c_str());
}

// ---------------------------------------------------------------------------- layout, painting

void DockPane::OnCreate()
{
    CreateFont();
    m_tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                             CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_hwnd, nullptr, hInst, nullptr);
    if (m_tips != nullptr)
    {
        static constexpr const wchar_t* kTips[] = {
            L"Dock left",
            L"Dock at the bottom",
            L"Dock right",
            L"Float in a window of its own (or drag the header or the tab out; double-click the header to switch)",
            L"Close",
        };
        static_assert(std::size(kTips) == static_cast<std::size_t>(Button::Count));
        for (std::size_t index = 0; index < std::size(kTips); ++index)
        {
            TTTOOLINFOW tool{};
            tool.cbSize = sizeof(tool);
            tool.uFlags = TTF_SUBCLASS;
            tool.hwnd = m_hwnd;
            tool.uId = index + 1;
            tool.lpszText = const_cast<LPWSTR>(kTips[index]);
            SendMessageW(m_tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        Theme::ApplyToControl(m_tips);
    }
}

void DockPane::CreateFont()
{
    for (HFONT* font : { &m_font, &m_tabFont })
    {
        if (*font != nullptr)
        {
            DeleteObject(*font);
            *font = nullptr;
        }
    }
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, Dpi()))
    {
        m_tabFont = CreateFontIndirectW(&metrics.lfMessageFont);
        metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
        m_font = CreateFontIndirectW(&metrics.lfMessageFont);
    }
    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ old = SelectObject(hdc, m_font != nullptr ? static_cast<HGDIOBJ>(m_font) : GetStockObject(DEFAULT_GUI_FONT));
    TEXTMETRICW text{};
    GetTextMetricsW(hdc, &text);
    SelectObject(hdc, old);
    ReleaseDC(m_hwnd, hdc);
    m_fontHeight = text.tmHeight;
}

void DockPane::UpdateFonts()
{
    CreateFont();
    Layout();
}

void DockPane::Layout()
{
    const RECT content = ContentRect();
    for (std::size_t index = 0; index < m_pages.size(); ++index)
    {
        const HWND page = m_pages[index].content;
        if (index == m_active)
        {
            MoveWindow(page, content.left, content.top, std::max(0, static_cast<int>(content.right - content.left)),
                       std::max(0, static_cast<int>(content.bottom - content.top)), TRUE);
            ShowWindow(page, SW_SHOWNA);
        }
        else
        {
            ShowWindow(page, SW_HIDE);
        }
    }
    UpdateTips();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DockPane::UpdateTips()
{
    if (m_tips == nullptr)
    {
        return;
    }
    for (int index = 0; index < static_cast<int>(Button::Count); ++index)
    {
        TTTOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.hwnd = m_hwnd;
        tool.uId = static_cast<UINT_PTR>(index) + 1;
        tool.rect = ButtonRect(static_cast<Button>(index));
        SendMessageW(m_tips, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&tool));
    }
}

void DockPane::Paint(HDC target) const
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0)
    {
        return;
    }

    // Into a bitmap first: no flicker while the splitter is dragged.
    HDC hdc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ oldBitmap = SelectObject(hdc, bitmap);

    const Palette& colours = Theme::Colors();
    FillRect(hdc, &client, Theme::Brush(colours.face));

    // The splitter: a line towards the host's content; the accent while used.
    if (!m_floating)
    {
        const RECT splitter = SplitterRect();
        if (m_sizing || m_splitterHot)
        {
            FillRect(hdc, &splitter, Theme::Brush(colours.accent));
        }
        else
        {
            RECT line = splitter;
            switch (m_side)
            {
            case DockSide::Left:   line.left = line.right - 1; break;
            case DockSide::Top:    line.top = line.bottom - 1; break;
            case DockSide::Right:  line.right = line.left + 1; break;
            case DockSide::Bottom: line.bottom = line.top + 1; break;
            }
            FillRect(hdc, &line, Theme::Brush(colours.shadow));
        }

        // Touch mode: a grip in the middle shows where the finger can take hold.
        if (TouchMenu::TouchMode() && !IsRectEmpty(&splitter))
        {
            const int length = Scale(kGripLength);
            const int thickness = Scale(kGripThickness);
            const int centreX = (splitter.left + splitter.right) / 2;
            const int centreY = (splitter.top + splitter.bottom) / 2;
            const RECT grip = Horizontal()
                                  ? RECT{ centreX - thickness / 2, centreY - length / 2, centreX - thickness / 2 + thickness,
                                          centreY - length / 2 + length }
                                  : RECT{ centreX - length / 2, centreY - thickness / 2, centreX - length / 2 + length,
                                          centreY - thickness / 2 + thickness };
            TouchUi::FillRounded(hdc, grip, thickness / 2,
                                 m_sizing || m_splitterHot ? colours.selectionText : colours.grayText);
        }
    }

    // The caption of the active page, then the buttons.
    const RECT header = HeaderRect();
    RECT text = header;
    text.left += Scale(8);
    for (int index = 0; index < static_cast<int>(Button::Count); ++index)
    {
        const RECT rect = ButtonRect(static_cast<Button>(index));
        if (rect.right > rect.left)
        {
            text.right = std::min(text.right, rect.left - Scale(4));
        }
    }
    HGDIOBJ oldFont = SelectObject(hdc, m_font != nullptr ? static_cast<HGDIOBJ>(m_font) : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, colours.faceText);
    if (m_active < m_pages.size())
    {
        const std::wstring& caption = m_pages[m_active].caption;
        DrawTextW(hdc, caption.c_str(), static_cast<int>(caption.size()), &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(hdc, oldFont);

    for (int index = 0; index < static_cast<int>(Button::Count); ++index)
    {
        const auto button = static_cast<Button>(index);
        const RECT rect = ButtonRect(button);
        if (rect.right > rect.left)
        {
            DrawButton(hdc, button, rect);
        }
    }

    PaintTabs(hdc);

    BitBlt(target, 0, 0, width, height, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(hdc);
}

void DockPane::PaintTabs(HDC hdc) const
{
    const std::vector<RECT> rects = TabRects();
    if (rects.empty())
    {
        return;
    }
    const Palette& colours = Theme::Colors();
    const RECT strip = TabStripRect();
    const RECT line{ strip.left, strip.top, strip.right, strip.top + 1 };
    FillRect(hdc, &line, Theme::Brush(colours.shadow));

    HGDIOBJ oldFont = SelectObject(hdc, m_tabFont != nullptr ? static_cast<HGDIOBJ>(m_tabFont) : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    for (std::size_t index = 0; index < rects.size(); ++index)
    {
        RECT tab = rects[index];
        const bool active = index == m_active;
        // The active tab joins the page above it, as in Visual Studio, with the accent below.
        if (active)
        {
            RECT fill{ tab.left, tab.top, tab.right, tab.bottom - Scale(2) };
            FillRect(hdc, &fill, Theme::Brush(colours.window));
            RECT accent{ tab.left, tab.bottom - Scale(2), tab.right, tab.bottom };
            FillRect(hdc, &accent, Theme::Brush(colours.accent));
        }
        else if (static_cast<int>(index) == m_hotTab)
        {
            RECT fill{ tab.left, tab.top + 1, tab.right, tab.bottom };
            FillRect(hdc, &fill, Theme::Brush(colours.faceHot));
        }
        SetTextColor(hdc, active ? colours.text : colours.faceText);
        tab.left += Scale(8);
        tab.right -= Scale(6);
        const std::wstring& caption = m_pages[index].caption;
        DrawTextW(hdc, caption.c_str(), static_cast<int>(caption.size()), &tab,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(hdc, oldFont);
}

void DockPane::DrawButton(HDC hdc, Button button, const RECT& rect) const
{
    const Palette& colours = Theme::Colors();

    // Pressed while the mouse is on it; the edge it is docked to stays pressed.
    const bool current = !m_floating && ((button == Button::DockLeft && m_side == DockSide::Left) ||
                                         (button == Button::DockBottom && m_side == DockSide::Bottom) ||
                                         (button == Button::DockRight && m_side == DockSide::Right));
    COLORREF back = colours.face;
    if (current)
    {
        back = colours.faceChecked;
    }
    if (m_hot == button)
    {
        back = m_pressed == button ? colours.facePressed : colours.faceHot;
    }
    if (back != colours.face)
    {
        FillRect(hdc, &rect, Theme::Brush(back));
    }

    // The glyphs: the window layouts of Visual Studio Code, drawn with rectangles.
    HBRUSH brush = Theme::Brush(colours.faceText);
    const int line = std::max(1, Scale(1));
    const int size = Scale(14);
    const int left = (rect.left + rect.right - size) / 2;
    const int top = (rect.top + rect.bottom - size) / 2;
    const RECT box{ left, top + Scale(2), left + size, top + size - Scale(1) };
    const int boxWidth = box.right - box.left;
    const int boxHeight = box.bottom - box.top;

    switch (button)
    {
    case Button::DockLeft:
    case Button::DockBottom:
    case Button::DockRight:
    {
        FrameRectangle(hdc, box, line, brush);
        RECT part = box;
        if (button == Button::DockLeft)
        {
            part.right = box.left + boxWidth * 2 / 5;
        }
        else if (button == Button::DockRight)
        {
            part.left = box.right - boxWidth * 2 / 5;
        }
        else
        {
            part.top = box.bottom - boxHeight * 2 / 5;
        }
        FillRect(hdc, &part, brush);
        break;
    }
    case Button::Float:
    {
        // A window in front of another one.
        const int offset = Scale(3);
        const RECT back{ box.left + offset, box.top - offset + Scale(1), box.right, box.bottom - offset };
        const RECT front{ box.left, box.top + Scale(1), box.right - offset, box.bottom };
        FrameRectangle(hdc, back, line, brush);
        FillRect(hdc, &front, Theme::Brush(m_hot == button ? (m_pressed == button ? colours.facePressed : colours.faceHot)
                                                           : colours.face));
        FrameRectangle(hdc, front, line, brush);
        RECT title = front;
        title.bottom = title.top + Scale(3);
        FillRect(hdc, &title, brush);
        break;
    }
    case Button::Close:
    {
        HPEN pen = CreatePen(PS_SOLID, line, colours.faceText);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        const int inset = Scale(3);
        const int a = left + inset;
        const int b = left + size - inset;
        const int c = top + inset;
        const int d = top + size - inset;
        MoveToEx(hdc, a, c, nullptr);
        LineTo(hdc, b + 1, d + 1);
        MoveToEx(hdc, b, c, nullptr);
        LineTo(hdc, a - 1, d + 1);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
        break;
    }
    default:
        break;
    }
}

void DockPane::ApplyTheme()
{
    if (m_frame != nullptr)
    {
        Theme::ApplyToTopLevel(m_frame);
    }
    if (m_tips != nullptr)
    {
        Theme::ApplyToControl(m_tips);
    }
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
}

// ---------------------------------------------------------------------------- docking and floating

void DockPane::Changed(bool save) const
{
    if (m_manager != nullptr)
    {
        m_manager->PaneChanged(*const_cast<DockPane*>(this), save);
    }
}

void DockPane::FocusContent() const
{
    const HWND content = ActivePage();
    const HWND focus = GetFocus();
    if (content != nullptr && (focus == nullptr || (focus != content && !IsChild(content, focus))))
    {
        SetFocus(content);
    }
}

void DockPane::Show(bool floating)
{
    if (floating)
    {
        Float();
        return;
    }
    Layout();
    ShowWindow(m_hwnd, SW_SHOWNA);
}

void DockPane::Hide()
{
    if (!m_floating)
    {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void DockPane::Destroy()
{
    ShowPreview(nullptr);
    if (m_frame != nullptr)
    {
        DestroyWindow(m_frame);  // with the pane in it
    }
    else
    {
        DestroyWindow(m_hwnd);
    }
}

void DockPane::DockTo(DockSide side, bool capture)
{
    if (!m_floating && side == m_side && HasVisibleStyle(m_hwnd))
    {
        FocusContent();
        return;
    }
    m_side = side;
    if (m_floating)
    {
        if (capture)
        {
            CaptureFramePlacement();
        }
        ShowPreview(nullptr);
        HWND frame = m_frame;
        m_frame = nullptr;
        m_floating = false;
        ShowWindow(m_hwnd, SW_HIDE);
        SetParent(m_hwnd, m_host);
        if (frame != nullptr)
        {
            SetWindowLongPtrW(frame, GWLP_USERDATA, 0);
            DestroyWindow(frame);
        }
        // From a monitor with another scaling, perhaps.
        CreateFont();
        for (const Page& page : m_pages)
        {
            SendMessageW(page.content, WM_DPICHANGED_AFTERPARENT, 0, 0);
        }
        SetForegroundWindow(GetAncestor(m_host, GA_ROOT));
    }
    Layout();
    ShowWindow(m_hwnd, SW_SHOWNA);
    Changed(true);
    FocusContent();
    LOG_DETAILED_MESSAGE(Debug, L"Pane docked", m_active < m_pages.size() ? m_pages[m_active].caption : std::wstring());
}

void DockPane::Float()
{
    if (m_floating)
    {
        FocusContent();
        return;
    }

    WindowState placement = m_placement;
    if (placement.HasGeometry())
    {
        ClampToVisibleArea(placement);
    }
    else
    {
        const UINT dpi = Dpi();
        RECT pane{};
        GetWindowRect(m_hwnd, &pane);
        if (IsWindowVisible(m_hwnd) && pane.right - pane.left > 0 && pane.bottom - pane.top > 0)
        {
            // Where the pane was, with the frame around it.
            RECT outer = pane;
            AdjustWindowRectExForDpi(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
            placement = { outer.left, outer.top, std::max(MulDiv(kMinFrameWidth, static_cast<int>(dpi), 96),
                                                          static_cast<int>(outer.right - outer.left)),
                          std::max(MulDiv(kMinFrameHeight, static_cast<int>(dpi), 96),
                                   static_cast<int>(outer.bottom - outer.top)),
                          false };
        }
        else
        {
            // Beside the host if that fits on its monitor, else over its right half.
            const HWND root = GetAncestor(m_host, GA_ROOT);
            RECT owner{};
            GetWindowRect(root, &owner);
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            GetMonitorInfoW(MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT& work = monitor.rcWork;
            const int width = std::max(MulDiv(520, static_cast<int>(dpi), 96), static_cast<int>(owner.right - owner.left) * 3 / 5);
            const int height = std::min(std::max(MulDiv(360, static_cast<int>(dpi), 96), static_cast<int>(owner.bottom - owner.top)),
                                        static_cast<int>(work.bottom - work.top));
            int x = owner.right;
            if (x + width > work.right)
            {
                x = std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width);
            }
            const int y = std::clamp(static_cast<int>(owner.top), static_cast<int>(work.top),
                                     std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));
            placement = { x, y, width, height, false };
        }
        ClampToVisibleArea(placement);
    }

    if (!CreateFrame(placement))
    {
        return;
    }
    ShowWindow(m_frame, placement.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    CaptureFramePlacement();
    Changed(true);
    FocusContent();
    LOG_DETAILED_MESSAGE(Debug, L"Pane floating", m_active < m_pages.size() ? m_pages[m_active].caption : std::wstring());
}

bool DockPane::CreateFrame(const WindowState& placement)
{
    m_frame = CreateWindowExW(0, kFrameClassName, L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, placement.x,
                              placement.y, placement.width, placement.height, GetAncestor(m_host, GA_ROOT), nullptr,
                              hInst, this);
    if (m_frame == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Floating window could not be created",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return false;
    }
    Theme::ApplyToTopLevel(m_frame);
    UpdateFrameTitle();

    ShowWindow(m_hwnd, SW_HIDE);
    SetParent(m_hwnd, m_frame);
    m_floating = true;
    CreateFont();
    for (const Page& page : m_pages)
    {
        SendMessageW(page.content, WM_DPICHANGED_AFTERPARENT, 0, 0);
    }
    RECT client{};
    GetClientRect(m_frame, &client);
    MoveWindow(m_hwnd, 0, 0, client.right, client.bottom, TRUE);
    Layout();
    ShowWindow(m_hwnd, SW_SHOWNA);
    return true;
}

void DockPane::CaptureFramePlacement()
{
    WindowState placement;
    if (m_frame != nullptr && CaptureWindowState(m_frame, placement))
    {
        m_placement = placement;
    }
}

void DockPane::TearOff(POINT cursor, SIZE size)
{
    if (!m_floating)
    {
        // Under the mouse as it was in the header: the same spot of the title bar.
        RECT pane{};
        GetWindowRect(m_hwnd, &pane);
        if (!IsWindowVisible(m_hwnd) || pane.right <= pane.left)
        {
            pane = { cursor.x - size.cx / 2, cursor.y, cursor.x + size.cx / 2, cursor.y + size.cy };
        }
        const UINT dpi = Dpi();
        int width = std::max(MulDiv(kMinFrameWidth, static_cast<int>(dpi), 96), static_cast<int>(pane.right - pane.left));
        int height = std::max(MulDiv(kMinFrameHeight, static_cast<int>(dpi), 96), static_cast<int>(pane.bottom - pane.top));
        if (m_placement.HasGeometry())
        {
            width = m_placement.width;
            height = m_placement.height;
        }
        const int border = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        const int caption = GetSystemMetricsForDpi(SM_CYCAPTION, dpi);
        const int offset = std::clamp(static_cast<int>(cursor.x - pane.left), Scale(40), std::max(Scale(40), width - Scale(140)));
        WindowState placement{ cursor.x - offset, cursor.y - border - caption / 2, width, height, false };
        if (!CreateFrame(placement))
        {
            return;
        }
        ShowWindow(m_frame, SW_SHOWNORMAL);
        CaptureFramePlacement();
        Changed(true);
        FocusContent();
        LOG_DETAILED_MESSAGE(Debug, L"Pane torn off", m_active < m_pages.size() ? m_pages[m_active].caption : std::wstring());
    }
    // The system moves the window while the button is held; WM_MOVING shows where it docks.
    SetForegroundWindow(m_frame);
    SendMessageW(m_frame, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, MAKELPARAM(cursor.x, cursor.y));
}

bool DockPane::DropTarget(POINT cursor, DockSide& side, RECT& preview) const
{
    const RECT area = DockArea();
    const int width = area.right - area.left;
    const int height = area.bottom - area.top;
    if (width <= 0 || height <= 0 || !Inside(area, cursor))
    {
        return false;
    }
    const std::pair<double, DockSide> distances[] = {
        { static_cast<double>(cursor.x - area.left) / width, DockSide::Left },
        { static_cast<double>(cursor.y - area.top) / height, DockSide::Top },
        { static_cast<double>(area.right - cursor.x) / width, DockSide::Right },
        { static_cast<double>(area.bottom - cursor.y) / height, DockSide::Bottom },
    };
    const auto nearest = std::min_element(std::begin(distances), std::end(distances),
                                          [](const auto& a, const auto& b) { return a.first < b.first; });
    if (nearest->first > kDropBand)
    {
        return false;
    }
    side = nearest->second;
    const int size = PixelSize(side, area);
    preview = area;
    switch (side)
    {
    case DockSide::Left:   preview.right = area.left + size; break;
    case DockSide::Top:    preview.bottom = area.top + size; break;
    case DockSide::Right:  preview.left = area.right - size; break;
    case DockSide::Bottom: preview.top = area.bottom - size; break;
    }
    return true;
}

void DockPane::ShowPreview(const RECT* rect)
{
    if (rect == nullptr)
    {
        if (m_preview != nullptr)
        {
            ShowWindow(m_preview, SW_HIDE);
        }
        m_previewRect = {};
        return;
    }
    if (m_preview == nullptr)
    {
        m_preview = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    kPreviewClassName, nullptr, WS_POPUP, 0, 0, 0, 0, GetAncestor(m_host, GA_ROOT),
                                    nullptr, hInst, nullptr);
        if (m_preview == nullptr)
        {
            return;
        }
        SetLayeredWindowAttributes(m_preview, 0, kPreviewAlpha, LWA_ALPHA);
    }
    if (EqualRect(rect, &m_previewRect) && IsWindowVisible(m_preview))
    {
        return;
    }
    m_previewRect = *rect;
    // Behind the window that is moved, in front of the host.
    SetWindowPos(m_preview, m_frame != nullptr ? m_frame : HWND_TOP, rect->left, rect->top, rect->right - rect->left,
                 rect->bottom - rect->top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(m_preview, nullptr, TRUE);
}

void DockPane::OnButton(Button button)
{
    // The manager may move the page into another pane, or destroy this one: nothing after it.
    const HWND page = ActivePage();
    if (page == nullptr || m_manager == nullptr)
    {
        return;
    }
    switch (button)
    {
    case Button::DockLeft:   m_manager->DockPage(*this, page, DockSide::Left); break;
    case Button::DockBottom: m_manager->DockPage(*this, page, DockSide::Bottom); break;
    case Button::DockRight:  m_manager->DockPage(*this, page, DockSide::Right); break;
    case Button::Float:      m_manager->FloatPage(*this, page); break;
    case Button::Close:      m_manager->ClosePage(page); break;
    default: break;
    }
}

void DockPane::ShowMenu(POINT screen)
{
    const HWND page = ActivePage();
    HMENU menu = page != nullptr && m_manager != nullptr ? CreatePopupMenu() : nullptr;
    if (menu == nullptr)
    {
        return;
    }
    AppendMenuW(menu, MF_STRING, kMenuDockLeft, L"Dock &left");
    AppendMenuW(menu, MF_STRING, kMenuDockTop, L"Dock at the &top");
    AppendMenuW(menu, MF_STRING, kMenuDockRight, L"Dock &right");
    AppendMenuW(menu, MF_STRING, kMenuDockBottom, L"Dock at the &bottom");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (m_floating && m_pages.size() == 1 ? MF_CHECKED : MF_UNCHECKED), kMenuFloat,
                L"&Float in own window");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuClose, L"&Close");
    if (!m_floating)
    {
        CheckMenuRadioItem(menu, kMenuDockLeft, kMenuDockBottom, kMenuDockLeft + static_cast<UINT>(m_side), MF_BYCOMMAND);
    }
    const UINT command = static_cast<UINT>(
        TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, m_hwnd));
    DestroyMenu(menu);
    DockManager& manager = *m_manager;
    switch (command)
    {
    case kMenuDockLeft:   manager.DockPage(*this, page, DockSide::Left); break;
    case kMenuDockTop:    manager.DockPage(*this, page, DockSide::Top); break;
    case kMenuDockRight:  manager.DockPage(*this, page, DockSide::Right); break;
    case kMenuDockBottom: manager.DockPage(*this, page, DockSide::Bottom); break;
    case kMenuFloat:
        if (m_floating && m_pages.size() == 1)
        {
            manager.DockGroup(*this, m_side);  // the item is checked: unchecking docks it again
        }
        else
        {
            manager.FloatPage(*this, page);
        }
        break;
    case kMenuClose:      manager.ClosePage(page); break;
    default: break;
    }
}

// ---------------------------------------------------------------------------- messages

LRESULT DockPane::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        OnCreate();
        return 0;

    case WM_DESTROY:
        if (m_preview != nullptr)
        {
            DestroyWindow(m_preview);
            m_preview = nullptr;
        }
        if (m_tips != nullptr)
        {
            DestroyWindow(m_tips);
            m_tips = nullptr;
        }
        for (HFONT* font : { &m_font, &m_tabFont })
        {
            if (*font != nullptr)
            {
                DeleteObject(*font);
                *font = nullptr;
            }
        }
        return 0;

    case WM_NCDESTROY:
        // The floating window may outlive the pane for a moment; it must not use it.
        if (m_frame != nullptr && IsWindow(m_frame))
        {
            SetWindowLongPtrW(m_frame, GWLP_USERDATA, 0);
        }
        break;

    case WM_SIZE:
        Layout();
        return 0;

    case WM_SETFOCUS:
        FocusContent();
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT paint{};
        HDC hdc = BeginPaint(m_hwnd, &paint);
        Paint(hdc);
        EndPaint(m_hwnd, &paint);
        return 0;
    }

    case WM_DPICHANGED_AFTERPARENT:
        CreateFont();
        Layout();
        return 0;

    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wParam) == m_hwnd && LOWORD(lParam) == HTCLIENT && !m_floating)
        {
            POINT point{};
            GetCursorPos(&point);
            ScreenToClient(m_hwnd, &point);
            if (m_sizing || Inside(SplitterRect(), point))
            {
                SetCursor(LoadCursorW(nullptr, Horizontal() ? IDC_SIZEWE : IDC_SIZENS));
                return TRUE;
            }
        }
        break;

    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERCAPTURECHANGED:
        // A finger on the splitter drags it by itself, with the finger's position only (the
        // pointer is captured to the pane on touch). Left alone, Windows could take the move
        // for a pan gesture; everything else goes on as mouse messages.
        if (message == WM_POINTERCAPTURECHANGED)
        {
            if (m_touchSizing)
            {
                m_touchSizing = false;
                m_sizing = false;
                Changed(true);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            break;
        }
        if (TouchUi::IsTouchPointer(wParam))
        {
            const POINT screen{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            POINT point = screen;
            ScreenToClient(m_hwnd, &point);
            if (message == WM_POINTERDOWN && !m_floating && !m_sizing && Inside(SplitterRect(), point))
            {
                m_touchSizing = true;
                BeginSplitterDrag(screen);
                return 0;
            }
            if (m_touchSizing && message == WM_POINTERUPDATE)
            {
                DragSplitterTo(screen);
                return 0;
            }
            if (m_touchSizing && message == WM_POINTERUP)
            {
                m_touchSizing = false;
                m_sizing = false;
                Changed(true);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
        }
        break;

    case WM_MOUSEMOVE:
    {
        const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        POINT screen = point;
        ClientToScreen(m_hwnd, &screen);
        if (m_touchSizing)
        {
            // Windows makes up mouse moves while the windows below the cursor change; the
            // cursor is not where the finger is, and the splitter would jump back and forth.
            return 0;
        }
        if (m_sizing)
        {
            DragSplitterTo(screen);
            return 0;
        }
        const bool dragged = std::abs(screen.x - m_dragStart.x) > GetSystemMetrics(SM_CXDRAG) * 2 ||
                             std::abs(screen.y - m_dragStart.y) > GetSystemMetrics(SM_CYDRAG) * 2;
        if (m_headerDown)
        {
            if (dragged)
            {
                m_headerDown = false;
                ReleaseCapture();
                TearOff(screen, {});
            }
            return 0;
        }
        if (m_tabDown >= 0)
        {
            // Out of the strip: only that page goes, into a window of its own.
            const RECT strip = TabStripRect();
            if (dragged && !Inside(strip, point) && m_pages.size() > 1 && m_manager != nullptr)
            {
                const HWND page = PageContent(static_cast<std::size_t>(m_tabDown));
                m_tabDown = -1;
                ReleaseCapture();
                m_manager->TearOffPage(*this, page, screen);
            }
            return 0;
        }
        if (!m_tracking)
        {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = m_hwnd;
            m_tracking = TrackMouseEvent(&track) != FALSE;
        }
        const Button hot = ButtonAt(point);
        const int hotTab = TabAt(point);
        const bool splitterHot = !m_floating && m_pressed == Button::None && Inside(SplitterRect(), point);
        if (hot != m_hot || splitterHot != m_splitterHot || hotTab != m_hotTab)
        {
            m_hot = hot;
            m_hotTab = hotTab;
            m_splitterHot = splitterHot;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_tracking = false;
        if (m_hot != Button::None || m_splitterHot || m_hotTab >= 0)
        {
            m_hot = Button::None;
            m_hotTab = -1;
            m_splitterHot = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    {
        const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        POINT screen = point;
        ClientToScreen(m_hwnd, &screen);
        if (!m_floating && Inside(SplitterRect(), point))
        {
            BeginSplitterDrag(screen);
            SetCapture(m_hwnd);
            return 0;
        }
        if (const Button button = ButtonAt(point); button != Button::None)
        {
            m_pressed = button;
            m_hot = button;
            SetCapture(m_hwnd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        if (const int tab = TabAt(point); tab >= 0)
        {
            ActivatePage(PageContent(static_cast<std::size_t>(tab)));
            FocusContent();
            m_tabDown = tab;
            m_dragStart = screen;
            SetCapture(m_hwnd);
            return 0;
        }
        if (Inside(HeaderRect(), point))
        {
            if (message == WM_LBUTTONDBLCLK)
            {
                m_headerDown = false;
                if (m_floating)
                {
                    if (m_manager != nullptr)
                    {
                        m_manager->DockGroup(*this, m_side);  // may destroy this pane
                    }
                }
                else
                {
                    Float();
                }
                return 0;
            }
            FocusContent();
            m_headerDown = true;
            m_dragStart = screen;
            SetCapture(m_hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        if (m_sizing)
        {
            m_sizing = false;
            ReleaseCapture();
            Changed(true);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        if (m_pressed != Button::None)
        {
            const Button pressed = m_pressed;
            m_pressed = Button::None;
            ReleaseCapture();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            if (ButtonAt(point) == pressed)
            {
                OnButton(pressed);  // may destroy this pane: nothing after it
            }
            return 0;
        }
        if (m_headerDown || m_tabDown >= 0)
        {
            m_headerDown = false;
            m_tabDown = -1;
            ReleaseCapture();
        }
        return 0;
    }

    case WM_MBUTTONUP:
    {
        const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        if (const int tab = TabAt(point); tab >= 0 && m_manager != nullptr)
        {
            m_manager->ClosePage(PageContent(static_cast<std::size_t>(tab)));  // may destroy this pane
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        // Taken away, e.g. by Alt+Tab: what was dragged so far stays.
        if (m_sizing)
        {
            m_sizing = false;
            Changed(true);
        }
        m_pressed = Button::None;
        m_headerDown = false;
        m_tabDown = -1;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_CONTEXTMENU:
        // Only for the header and the tabs; the pages have their own menus.
        if (reinterpret_cast<HWND>(wParam) == m_hwnd)
        {
            POINT screen{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            if (lParam == -1)
            {
                const RECT header = HeaderRect();
                screen = { header.left + Scale(8), header.bottom };
                ClientToScreen(m_hwnd, &screen);
            }
            else
            {
                POINT point = screen;
                ScreenToClient(m_hwnd, &point);
                if (const int tab = TabAt(point); tab >= 0)
                {
                    ActivatePage(PageContent(static_cast<std::size_t>(tab)));
                }
                else if (!Inside(HeaderRect(), point))
                {
                    return 0;
                }
            }
            ShowMenu(screen);
        }
        return 0;

    case WM_APP_DOCK_TO:
        if (m_floating && m_manager != nullptr)
        {
            m_manager->DockGroup(*this, static_cast<DockSide>(wParam));  // may destroy this pane
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}

LRESULT DockPane::HandleFrameMessage(HWND frame, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_SIZE:
        if (GetParent(m_hwnd) == frame)
        {
            MoveWindow(m_hwnd, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
        }
        // Maximized or restored by its buttons: worth keeping. A drag is saved when it ends.
        if (!m_inSizeMove && (wParam == SIZE_MAXIMIZED || wParam == SIZE_RESTORED) && IsWindowVisible(frame))
        {
            CaptureFramePlacement();
            Changed(true);
        }
        return 0;

    case WM_ENTERSIZEMOVE:
        CaptureFramePlacement();  // where it goes back to after docking by a drop
        m_inSizeMove = true;
        m_moving = false;
        m_hasTarget = false;
        break;

    case WM_MOVING:
    {
        m_moving = true;
        POINT cursor{};
        GetCursorPos(&cursor);
        RECT preview{};
        DockSide side = DockSide::Right;
        m_hasTarget = GetKeyState(VK_CONTROL) >= 0 && DropTarget(cursor, side, preview);
        if (m_hasTarget)
        {
            m_target = side;
            ShowPreview(&preview);
        }
        else
        {
            ShowPreview(nullptr);
        }
        break;
    }

    case WM_EXITSIZEMOVE:
    {
        m_inSizeMove = false;
        ShowPreview(nullptr);
        const bool dock = m_moving && m_hasTarget && GetKeyState(VK_CONTROL) >= 0;
        m_moving = false;
        m_hasTarget = false;
        if (dock)
        {
            // Not from within the frame's own message: docking destroys it.
            PostMessageW(m_hwnd, WM_APP_DOCK_TO, static_cast<WPARAM>(m_target), 0);
        }
        else
        {
            CaptureFramePlacement();
            Changed(true);
        }
        break;
    }

    case WM_MOVE:
        // E.g. the suggestions of the filter stay where they were otherwise.
        for (const Page& page : m_pages)
        {
            SendMessageW(page.content, WM_MOVE, 0, 0);
        }
        break;

    case WM_CLOSE:
        if (m_manager != nullptr)
        {
            m_manager->ClosePane(*this);  // destroys the frame
        }
        return 0;

    case WM_COMMAND:
        // Accelerators are translated for the top level window, which is this one.
        return SendMessageW(m_host, WM_COMMAND, wParam, lParam);

    case WM_ACTIVATE:
        // Back to where the focus was when the window was left, as dialogs do.
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            const HWND focus = GetFocus();
            m_lastFocus = focus != nullptr && IsChild(frame, focus) ? focus : nullptr;
        }
        else if (HIWORD(wParam) == 0)
        {
            if (m_lastFocus != nullptr && IsWindow(m_lastFocus) && IsChild(frame, m_lastFocus) &&
                IsWindowVisible(m_lastFocus))
            {
                SetFocus(m_lastFocus);
            }
            else
            {
                FocusContent();
            }
            return 0;
        }
        break;

    case WM_SETFOCUS:
        FocusContent();
        return 0;

    case WM_ERASEBKGND:
        return 1;  // the pane covers it

    case WM_GETMINMAXINFO:
    {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        const int dpi = static_cast<int>(GetDpiForWindow(frame));
        info->ptMinTrackSize.x = MulDiv(kMinFrameWidth, dpi, 96);
        info->ptMinTrackSize.y = MulDiv(kMinFrameHeight, dpi, 96);
        return 0;
    }

    case WM_DPICHANGED:
    {
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(frame, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    default:
        break;
    }
    return DefWindowProcW(frame, message, wParam, lParam);
}
