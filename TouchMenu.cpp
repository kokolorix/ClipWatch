/**
 * @file TouchMenu.cpp
 * @brief The menu panel and the flyouts for the finger, see TouchMenu.h.
 */

#include "pch.h"
#include "TouchMenu.h"
#include "Theme.h"
#include "TouchUi.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace
{
    constexpr wchar_t kClassName[] = L"ClipWatchTouchMenu";

    // Sizes at 96 DPI.
    constexpr int kFlyoutRowHeight = 44;   ///< Large enough for a finger.
    constexpr int kPanelRowHeight = 48;
    constexpr int kHeaderHeight = 48;
    constexpr int kSeparatorHeight = 9;
    constexpr int kPadding = 4;            ///< Above and below the rows of a flyout.
    constexpr int kInset = 4;              ///< Highlight inside the row.
    constexpr int kRadius = 4;
    constexpr int kLeftColumn = 44;        ///< Check mark or icon.
    constexpr int kRightColumn = 36;       ///< Chevron of a submenu.
    constexpr int kTextGap = 16;           ///< Left of the text without a left column.
    constexpr int kMinFlyoutWidth = 200;
    constexpr int kMaxFlyoutWidth = 420;
    constexpr int kPanelWidth = 320;
    constexpr int kTextSize = 15;          ///< Pixels at 96 DPI.
    constexpr int kIconSize = 16;
    constexpr int kSmallIconSize = 12;     ///< Check mark and chevrons.
    constexpr int kTouchSlop = 8;          ///< A finger that moves farther scrolls.
    constexpr ULONGLONG kAnchorMemory = 3000;  ///< How long ClosedOnAnchor remembers, in milliseconds.

    // DWMWA_WINDOW_CORNER_PREFERENCE and DWMWCP_ROUNDSMALL, Windows 11; older SDKs lack the names.
    constexpr DWORD kCornerPreference = 33;
    constexpr int kRoundSmall = 3;

    bool s_touchMode = false;
    HWND s_openOwner = nullptr;            ///< Owner of the open flyout or panel.
    RECT s_closedAnchor{};                 ///< The anchor tapped to close the last one.
    ULONGLONG s_closedTick = 0;

    /// @brief One row of the list.
    struct Row
    {
        enum class Kind { Header, Item, Separator, Footer };
        Kind         kind = Kind::Item;
        UINT         id = 0;
        HMENU        sub = nullptr;      ///< Submenu that opens in place.
        std::wstring label;
        wchar_t      glyph = 0;          ///< Icon in the left column.
        bool         checked = false;
        bool         radio = false;      ///< Checked as a radio item: a dot instead of a check mark.
        bool         enabled = true;
        RECT         rect{};             ///< Header and footer: client coordinates; others: content coordinates.
    };

    /// @brief One menu shown: the one passed in first, submenus follow.
    struct Level
    {
        HMENU        menu = nullptr;
        std::wstring title;              ///< Header of a submenu.
        int          scroll = 0;
    };

    class Popup
    {
    public:
        Popup(HWND owner, bool panel) noexcept : m_owner(owner), m_panel(panel) {}
        Popup(const Popup&) = delete;
        Popup& operator=(const Popup&) = delete;
        ~Popup() { DeleteFonts(); }

        /// @brief Shows the popup and returns the chosen command once it is closed.
        UINT Run(HMENU menu, const RECT& anchor, bool above, bool rightAlign, const TouchMenu::PanelOptions* options);

        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    private:
        LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

        void CreateFonts();
        void DeleteFonts() noexcept;
        void BuildRows();
        void Place();
        void Paint(HDC hdc);
        void PaintRow(HDC hdc, const Row& row, RECT rect, int index);

        [[nodiscard]] int Px(int value) const noexcept { return TouchUi::Scale(value, m_dpi); }
        [[nodiscard]] int RowHeight() const noexcept { return Px(m_panel ? kPanelRowHeight : kFlyoutRowHeight); }
        [[nodiscard]] bool HasHeader() const noexcept { return m_panel || m_levels.size() > 1; }
        [[nodiscard]] bool HasFooter() const noexcept { return m_panel && !m_options.footer.empty(); }
        /// @brief Height of the fixed rows with the line above them; 0 without.
        [[nodiscard]] int FooterHeight() const noexcept
        {
            return HasFooter() ? static_cast<int>(m_options.footer.size()) * RowHeight() + Px(kSeparatorHeight) : 0;
        }
        [[nodiscard]] RECT ScrollArea() const noexcept;
        [[nodiscard]] RECT RowRect(int index) const noexcept;  ///< Client coordinates.
        [[nodiscard]] int RowAt(POINT client) const noexcept;
        [[nodiscard]] bool Selectable(int index) const noexcept;
        [[nodiscard]] int MaxScroll() const noexcept;
        [[nodiscard]] int& Scroll() noexcept { return m_levels.back().scroll; }

        void SetScroll(int scroll);
        void ScrollIntoView(int index);
        void MoveFocus(int step);
        void Activate(int index);
        void Back();
        void Finish(UINT result);
        void SetHot(int index);

        HWND   m_owner = nullptr;
        HWND   m_hwnd = nullptr;
        bool   m_panel = false;
        bool   m_above = false;
        bool   m_rightAlign = false;
        RECT   m_anchor{};
        UINT   m_dpi = 96;
        TouchMenu::PanelOptions m_options;

        std::vector<Level> m_levels;
        std::vector<Row>   m_rows;
        int    m_contentHeight = 0;
        bool   m_leftColumn = false;    ///< Some row has a check mark or an icon.
        int    m_hot = -1;              ///< Under the mouse.
        int    m_pressed = -1;          ///< Mouse button or finger down on it.
        int    m_focus = -1;            ///< Chosen with the keys.
        bool   m_tracking = false;      ///< TrackMouseEvent asked for WM_MOUSELEAVE.
        TouchUi::DragScroll m_drag;

        HFONT  m_font = nullptr;
        HFONT  m_headerFont = nullptr;
        HFONT  m_iconFont = nullptr;
        HFONT  m_smallIconFont = nullptr;

        bool   m_done = false;
        UINT   m_result = 0;
    };

    bool RegisterClassOnce()
    {
        static bool registered = false;
        if (!registered)
        {
            WNDCLASSEXW windowClass{};
            windowClass.cbSize        = sizeof(windowClass);
            windowClass.style         = CS_DROPSHADOW;
            windowClass.lpfnWndProc   = Popup::WindowProc;
            windowClass.hInstance     = GetModuleHandleW(nullptr);
            windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
            windowClass.lpszClassName = kClassName;
            registered = RegisterClassExW(&windowClass) != 0;
        }
        return registered;
    }

    LRESULT CALLBACK Popup::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            auto* popup = static_cast<Popup*>(create->lpCreateParams);
            popup->m_hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(popup));
        }
        auto* popup = reinterpret_cast<Popup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (popup == nullptr)
        {
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        if (message == WM_NCDESTROY)
        {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            popup->m_hwnd = nullptr;
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        return popup->HandleMessage(message, wParam, lParam);
    }

    UINT Popup::Run(HMENU menu, const RECT& anchor, bool above, bool rightAlign, const TouchMenu::PanelOptions* options)
    {
        if (menu == nullptr || !RegisterClassOnce())
        {
            return 0;
        }
        m_owner = GetAncestor(m_owner, GA_ROOT);
        m_anchor = anchor;
        m_above = above;
        m_rightAlign = rightAlign;
        if (options != nullptr)
        {
            m_options = *options;
        }
        m_dpi = m_owner != nullptr ? GetDpiForWindow(m_owner) : 96;
        m_levels.push_back(Level{ menu, m_options.title, 0 });
        CreateFonts();
        BuildRows();

        // The owner's title bar keeps looking active meanwhile (see IsOpenFor), as with a menu.
        const HWND previousOwner = s_openOwner;
        s_openOwner = m_owner;

        if (CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, m_owner,
                            nullptr, GetModuleHandleW(nullptr), this) == nullptr)
        {
            s_openOwner = previousOwner;
            return 0;
        }

        Theme::ApplyToControl(m_hwnd);  // dark scroll bars, should Windows add any
        const int corner = kRoundSmall;
        DwmSetWindowAttribute(m_hwnd, kCornerPreference, &corner, sizeof(corner));  // fails before Windows 11

        Place();
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);

        // The modal loop of a menu: keys go to the popup, anything that
        // takes the activation away closes it.
        MSG msg{};
        while (!m_done && m_hwnd != nullptr)
        {
            if (m_owner != nullptr && !IsWindow(m_owner))
            {
                break;
            }
            const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
            if (got == 0 || got == -1)
            {
                if (got == 0)
                {
                    PostQuitMessage(static_cast<int>(msg.wParam));  // for the outer loop
                }
                break;
            }
            if (msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST && msg.hwnd != m_hwnd)
            {
                msg.hwnd = m_hwnd;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        s_openOwner = previousOwner;
        if (m_hwnd != nullptr)
        {
            DestroyWindow(m_hwnd);  // Windows activates the owner again
        }
        // Another program took the activation: the owner shows that now.
        if (m_owner != nullptr && IsWindow(m_owner) && GetForegroundWindow() != m_owner)
        {
            SendMessageW(m_owner, WM_NCACTIVATE, FALSE, 0);
        }
        return m_result;
    }

    void Popup::CreateFonts()
    {
        DeleteFonts();
        m_font = TouchUi::CreateTextFont(m_dpi, kTextSize);
        m_headerFont = TouchUi::CreateTextFont(m_dpi, kTextSize, FW_SEMIBOLD);
        m_iconFont = TouchUi::CreateIconFont(m_dpi, kIconSize);
        m_smallIconFont = TouchUi::CreateIconFont(m_dpi, kSmallIconSize);
    }

    void Popup::DeleteFonts() noexcept
    {
        for (HFONT* font : { &m_font, &m_headerFont, &m_iconFont, &m_smallIconFont })
        {
            if (*font != nullptr)
            {
                DeleteObject(*font);
                *font = nullptr;
            }
        }
    }

    void Popup::BuildRows()
    {
        m_rows.clear();
        m_hot = m_pressed = m_focus = -1;
        const Level& level = m_levels.back();
        const bool root = m_levels.size() == 1;

        if (HasHeader())
        {
            Row header;
            header.kind = Row::Kind::Header;
            header.label = level.title;
            header.glyph = root ? TouchUi::Glyph::GlobalNav : TouchUi::Glyph::Back;
            m_rows.push_back(std::move(header));
        }

        // Separators only between items: none at the start or end, never two.
        bool pendingSeparator = false;
        const int count = GetMenuItemCount(level.menu);
        for (int position = 0; position < count; ++position)
        {
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
            if (!GetMenuItemInfoW(level.menu, static_cast<UINT>(position), TRUE, &info))
            {
                continue;
            }
            if ((info.fType & MFT_SEPARATOR) != 0)
            {
                pendingSeparator = true;
                continue;
            }
            Row row;
            row.label = TouchUi::ReadMenuText(level.menu, static_cast<UINT>(position)).label;
            if (row.label.empty())
            {
                continue;  // bitmaps and owner drawn items: nothing to show
            }
            if (pendingSeparator && std::any_of(m_rows.begin(), m_rows.end(),
                                                [](const Row& r) { return r.kind == Row::Kind::Item; }))
            {
                Row separator;
                separator.kind = Row::Kind::Separator;
                m_rows.push_back(separator);
            }
            pendingSeparator = false;
            row.id = info.wID;
            row.sub = info.hSubMenu;
            row.checked = (info.fState & MFS_CHECKED) != 0;
            row.radio = (info.fType & MFT_RADIOCHECK) != 0;
            row.enabled = (info.fState & MFS_DISABLED) == 0;
            if (m_panel && root && static_cast<std::size_t>(position) < m_options.glyphs.size())
            {
                row.glyph = m_options.glyphs[static_cast<std::size_t>(position)];
            }
            m_rows.push_back(std::move(row));
        }

        if (HasFooter())
        {
            for (const TouchMenu::PanelOptions::FixedRow& fixed : m_options.footer)
            {
                Row footer;
                footer.kind = Row::Kind::Footer;
                footer.id = fixed.command;
                footer.label = fixed.text;
                footer.glyph = fixed.glyph;
                m_rows.push_back(std::move(footer));
            }
        }

        m_leftColumn = std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r)
                                   { return r.kind == Row::Kind::Item && (r.checked || r.glyph != 0); }) ||
                       m_panel;

        // Positions of the scrolled rows in the content.
        int y = 0;
        for (Row& row : m_rows)
        {
            if (row.kind == Row::Kind::Item || row.kind == Row::Kind::Separator)
            {
                const int height = row.kind == Row::Kind::Separator ? Px(kSeparatorHeight) : RowHeight();
                row.rect = RECT{ 0, y, 0, y + height };
                y += height;
            }
        }
        m_contentHeight = y;
    }

    void Popup::Place()
    {
        const int header = HasHeader() ? Px(kHeaderHeight) : 0;
        const int footer = FooterHeight();
        RECT bounds{};

        if (m_panel)
        {
            // The left of the owner's client area, full height.
            RECT client{};
            GetClientRect(m_owner, &client);
            MapWindowPoints(m_owner, nullptr, reinterpret_cast<POINT*>(&client), 2);
            bounds = client;
            bounds.right = bounds.left + std::min(Px(kPanelWidth), static_cast<int>(client.right - client.left));
        }
        else
        {
            // As wide as the longest text, as high as the rows, within the work area.
            int width = Px(kMinFlyoutWidth);
            if (HDC hdc = GetDC(m_hwnd))
            {
                HGDIOBJ previous = SelectObject(hdc, m_font);
                for (const Row& row : m_rows)
                {
                    SIZE size{};
                    GetTextExtentPoint32W(hdc, row.label.c_str(), static_cast<int>(row.label.size()), &size);
                    const int left = row.kind == Row::Kind::Header || m_leftColumn ? Px(kLeftColumn) : Px(kTextGap);
                    width = std::max(width, static_cast<int>(left + size.cx + Px(kRightColumn) + 2 * Px(kInset)));
                }
                SelectObject(hdc, previous);
                ReleaseDC(m_hwnd, hdc);
            }
            width = std::min(width, Px(kMaxFlyoutWidth));

            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            GetMonitorInfoW(MonitorFromRect(&m_anchor, MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT work = monitor.rcWork;
            const int wanted = header + m_contentHeight + footer + 2 * Px(kPadding);
            const int below = work.bottom - m_anchor.bottom;
            const int aboveRoom = m_anchor.top - work.top;
            const bool up = m_above ? (aboveRoom >= wanted || aboveRoom > below) : (below < wanted && aboveRoom > below);
            const int height = std::min(wanted, std::max(up ? aboveRoom : below, RowHeight() * 3));

            int x = m_rightAlign ? m_anchor.right - width : m_anchor.left;
            x = std::clamp(x, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width));
            int y = up ? m_anchor.top - height : m_anchor.bottom;
            y = std::clamp(y, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));
            bounds = RECT{ x, y, x + width, y + height };
        }

        SetWindowPos(m_hwnd, HWND_TOP, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                     SWP_NOACTIVATE);

        // Header and footer stay; the rows between them scroll.
        RECT client{};
        GetClientRect(m_hwnd, &client);
        int footerTop = client.bottom - Px(kPadding) - (HasFooter() ? static_cast<int>(m_options.footer.size()) * RowHeight() : 0);
        for (Row& row : m_rows)
        {
            if (row.kind == Row::Kind::Header)
            {
                row.rect = RECT{ 0, 0, client.right, header };
            }
            else if (row.kind == Row::Kind::Footer)
            {
                row.rect = RECT{ 0, footerTop, client.right, footerTop + RowHeight() };
                footerTop += RowHeight();
            }
        }
        SetScroll(Scroll());
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    RECT Popup::ScrollArea() const noexcept
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        RECT area = client;
        area.top = (HasHeader() ? Px(kHeaderHeight) : 0) + (m_panel ? 0 : Px(kPadding));
        area.bottom = client.bottom - FooterHeight() - Px(kPadding);
        area.bottom = std::max(area.top, area.bottom);
        return area;
    }

    RECT Popup::RowRect(int index) const noexcept
    {
        const Row& row = m_rows[static_cast<std::size_t>(index)];
        if (row.kind == Row::Kind::Header || row.kind == Row::Kind::Footer)
        {
            return row.rect;
        }
        const RECT area = ScrollArea();
        return RECT{ area.left, area.top + row.rect.top - m_levels.back().scroll, area.right,
                     area.top + row.rect.bottom - m_levels.back().scroll };
    }

    int Popup::RowAt(POINT client) const noexcept
    {
        const RECT area = ScrollArea();
        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i)
        {
            const Row& row = m_rows[static_cast<std::size_t>(i)];
            const RECT rect = RowRect(i);
            const bool scrolled = row.kind == Row::Kind::Item || row.kind == Row::Kind::Separator;
            if (PtInRect(&rect, client) && (!scrolled || PtInRect(&area, client)))
            {
                return i;
            }
        }
        return -1;
    }

    bool Popup::Selectable(int index) const noexcept
    {
        if (index < 0 || index >= static_cast<int>(m_rows.size()))
        {
            return false;
        }
        const Row& row = m_rows[static_cast<std::size_t>(index)];
        return row.kind != Row::Kind::Separator && row.enabled;
    }

    int Popup::MaxScroll() const noexcept
    {
        const RECT area = ScrollArea();
        return std::max(0, m_contentHeight - static_cast<int>(area.bottom - area.top));
    }

    void Popup::SetScroll(int scroll)
    {
        Scroll() = std::clamp(scroll, 0, MaxScroll());
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Popup::ScrollIntoView(int index)
    {
        if (index < 0 || m_rows[static_cast<std::size_t>(index)].kind != Row::Kind::Item)
        {
            return;
        }
        const RECT area = ScrollArea();
        const Row& row = m_rows[static_cast<std::size_t>(index)];
        const int height = area.bottom - area.top;
        if (row.rect.top < Scroll())
        {
            SetScroll(row.rect.top);
        }
        else if (row.rect.bottom > Scroll() + height)
        {
            SetScroll(row.rect.bottom - height);
        }
    }

    void Popup::MoveFocus(int step)
    {
        const int count = static_cast<int>(m_rows.size());
        if (count == 0)
        {
            return;
        }
        int index = m_focus;
        for (int tries = 0; tries < count; ++tries)
        {
            index = index < 0 ? (step > 0 ? 0 : count - 1) : (index + step + count) % count;
            if (Selectable(index))
            {
                m_focus = index;
                ScrollIntoView(index);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
    }

    void Popup::Activate(int index)
    {
        if (!Selectable(index))
        {
            return;
        }
        const Row& row = m_rows[static_cast<std::size_t>(index)];
        switch (row.kind)
        {
        case Row::Kind::Header:
            if (m_levels.size() > 1)
            {
                Back();
            }
            else
            {
                Finish(0);  // the menu button closes the panel
            }
            break;
        case Row::Kind::Footer:
            Finish(row.id);
            break;
        case Row::Kind::Item:
            if (row.sub != nullptr)
            {
                m_levels.push_back(Level{ row.sub, row.label, 0 });
                BuildRows();
                Place();
                MoveFocus(1);
                if (GetKeyState(VK_LBUTTON) < 0 || m_drag.Active())
                {
                    m_focus = -1;  // the focus mark only for the keys
                }
            }
            else
            {
                Finish(row.id);
            }
            break;
        default:
            break;
        }
    }

    void Popup::Back()
    {
        if (m_levels.size() > 1)
        {
            m_levels.pop_back();
            BuildRows();
            Place();
        }
    }

    void Popup::Finish(UINT result)
    {
        m_result = result;
        m_done = true;
    }

    void Popup::SetHot(int index)
    {
        if (index != m_hot)
        {
            m_hot = index;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    void Popup::Paint(HDC hdc)
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        const Palette& colours = Theme::Colors();

        // Into a bitmap first: no flicker while scrolling.
        HDC memory = CreateCompatibleDC(hdc);
        HBITMAP bitmap = CreateCompatibleBitmap(hdc, std::max(1L, client.right), std::max(1L, client.bottom));
        HGDIOBJ previousBitmap = SelectObject(memory, bitmap);
        FillRect(memory, &client, Theme::Brush(colours.face));
        SetBkMode(memory, TRANSPARENT);

        const RECT area = ScrollArea();
        HRGN clip = CreateRectRgnIndirect(&area);
        SelectClipRgn(memory, clip);
        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i)
        {
            const Row& row = m_rows[static_cast<std::size_t>(i)];
            if (row.kind == Row::Kind::Item || row.kind == Row::Kind::Separator)
            {
                RECT rect = RowRect(i);
                if (rect.bottom > area.top && rect.top < area.bottom)
                {
                    PaintRow(memory, row, rect, i);
                }
            }
        }
        SelectClipRgn(memory, nullptr);
        DeleteObject(clip);

        HPEN line = CreatePen(PS_SOLID, 1, colours.shadow);
        HGDIOBJ previousPen = SelectObject(memory, line);
        bool firstFooter = true;
        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i)
        {
            const Row& row = m_rows[static_cast<std::size_t>(i)];
            if (row.kind == Row::Kind::Header || row.kind == Row::Kind::Footer)
            {
                PaintRow(memory, row, RowRect(i), i);
            }
            if (row.kind == Row::Kind::Footer && std::exchange(firstFooter, false))
            {
                // A line above the fixed rows, as in the calculator's pane.
                const int y = row.rect.top - Px(kSeparatorHeight) / 2;
                MoveToEx(memory, 0, y, nullptr);
                LineTo(memory, client.right, y);
            }
        }

        // A scrolled list shows a thin bar at the right.
        if (MaxScroll() > 0)
        {
            const int height = area.bottom - area.top;
            const int thumb = std::max(Px(24), height * height / std::max(1, m_contentHeight));
            const int top = area.top + (height - thumb) * Scroll() / std::max(1, MaxScroll());
            RECT bar{ client.right - Px(4), top, client.right - Px(2), top + thumb };
            TouchUi::FillRounded(memory, bar, Px(1), colours.grayText);
        }

        if (m_panel)
        {
            // The edge towards the content.
            MoveToEx(memory, client.right - 1, 0, nullptr);
            LineTo(memory, client.right - 1, client.bottom);
        }
        else
        {
            FrameRect(memory, &client, Theme::Brush(colours.shadow));
        }
        SelectObject(memory, previousPen);
        DeleteObject(line);

        BitBlt(hdc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, previousBitmap);
        DeleteObject(bitmap);
        DeleteDC(memory);
    }

    void Popup::PaintRow(HDC hdc, const Row& row, RECT rect, int index)
    {
        const Palette& colours = Theme::Colors();
        if (row.kind == Row::Kind::Separator)
        {
            HPEN line = CreatePen(PS_SOLID, 1, colours.shadow);
            HGDIOBJ previous = SelectObject(hdc, line);
            const int y = (rect.top + rect.bottom) / 2;
            MoveToEx(hdc, rect.left + Px(kTextGap), y, nullptr);
            LineTo(hdc, rect.right - Px(kTextGap), y);
            SelectObject(hdc, previous);
            DeleteObject(line);
            return;
        }

        // The highlight: pressed, under the mouse, or chosen with the keys.
        RECT highlight = rect;
        InflateRect(&highlight, -Px(kInset), -Px(kInset) / 2);
        if (row.enabled && (index == m_pressed || index == m_hot || index == m_focus))
        {
            TouchUi::FillRounded(hdc, highlight, Px(kRadius), index == m_pressed ? colours.facePressed : colours.faceHot);
        }

        const COLORREF text = row.enabled ? colours.faceText : colours.grayText;
        const bool header = row.kind == Row::Kind::Header;

        // Left column: the icon, the check mark, or the dot of a radio item.
        RECT left{ rect.left + Px(kInset), rect.top, rect.left + Px(kLeftColumn), rect.bottom };
        if (row.glyph != 0)
        {
            TouchUi::DrawGlyph(hdc, m_iconFont, row.glyph, left, text);
        }
        else if (row.checked && row.radio)
        {
            const int size = Px(6);
            const int cx = (left.left + left.right) / 2;
            const int cy = (left.top + left.bottom) / 2;
            TouchUi::FillRounded(hdc, RECT{ cx - size / 2, cy - size / 2, cx - size / 2 + size, cy - size / 2 + size },
                                 size / 2, row.enabled ? colours.accent : colours.grayText);
        }
        else if (row.checked)
        {
            TouchUi::DrawGlyph(hdc, m_smallIconFont, TouchUi::Glyph::CheckMark, left,
                               row.enabled ? colours.accent : colours.grayText);
        }

        RECT label = rect;
        label.left += header || m_leftColumn ? Px(kLeftColumn) : Px(kTextGap);
        label.right -= row.sub != nullptr ? Px(kRightColumn) : Px(kTextGap);
        HGDIOBJ previous = SelectObject(hdc, header ? m_headerFont : m_font);
        SetTextColor(hdc, text);
        DrawTextW(hdc, row.label.c_str(), static_cast<int>(row.label.size()), &label,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(hdc, previous);

        if (row.sub != nullptr)
        {
            RECT right{ rect.right - Px(kRightColumn), rect.top, rect.right - Px(kInset), rect.bottom };
            TouchUi::DrawGlyph(hdc, m_smallIconFont, TouchUi::Glyph::ChevronRight, right, text);
        }
    }

    LRESULT Popup::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            HDC hdc = BeginPaint(m_hwnd, &paint);
            Paint(hdc);
            EndPaint(m_hwnd, &paint);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && !m_done)
            {
                // A tap on the button that opened it: the button must not open it again.
                POINT cursor{};
                GetCursorPos(&cursor);
                if (PtInRect(&m_anchor, cursor))
                {
                    s_closedAnchor = m_anchor;
                    s_closedTick = GetTickCount64();
                }
                Finish(0);
            }
            return 0;

        case WM_CANCELMODE:
            Finish(0);
            return 0;

        case WM_CLOSE:
            Finish(0);
            return 0;

        case WM_DPICHANGED:
            m_dpi = HIWORD(wParam);
            CreateFonts();
            BuildRows();
            Place();
            return 0;

        case WM_MOUSEMOVE:
        {
            if (!m_tracking)
            {
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hwnd, 0 };
                m_tracking = TrackMouseEvent(&track) != FALSE;
            }
            const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            const int row = RowAt(point);
            SetHot(Selectable(row) ? row : -1);
            if (m_focus >= 0 && m_hot >= 0)
            {
                m_focus = -1;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            m_tracking = false;
            SetHot(-1);
            return 0;

        case WM_LBUTTONDOWN:
        {
            const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            const int row = RowAt(point);
            m_pressed = Selectable(row) ? row : -1;
            SetCapture(m_hwnd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONUP:
        {
            if (GetCapture() == m_hwnd)
            {
                ReleaseCapture();
            }
            const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            const int row = RowAt(point);
            const int pressed = std::exchange(m_pressed, -1);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            if (pressed >= 0 && pressed == row)
            {
                Activate(row);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
        {
            const int lines = GET_WHEEL_DELTA_WPARAM(wParam) * 3 / WHEEL_DELTA;
            SetScroll(Scroll() - lines * RowHeight() / 2);
            return 0;
        }

        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP:
        case WM_POINTERCAPTURECHANGED:
        {
            if (message != WM_POINTERCAPTURECHANGED && !TouchUi::IsTouchPointer(wParam))
            {
                break;  // mouse and pen: Windows makes mouse messages of them
            }
            const POINT point = message == WM_POINTERCAPTURECHANGED ? POINT{} : TouchUi::PointerClientPoint(m_hwnd, lParam);
            if (message == WM_POINTERDOWN)
            {
                m_drag.Begin(point, Scroll());
                const int row = RowAt(point);
                m_pressed = Selectable(row) ? row : -1;
                m_focus = -1;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            else if (message == WM_POINTERUPDATE)
            {
                int offset = 0;
                if (m_drag.Move(point, Px(kTouchSlop), offset))
                {
                    m_pressed = -1;
                    SetScroll(offset);
                }
            }
            else if (message == WM_POINTERUP)
            {
                const bool tap = m_drag.End();
                const int pressed = std::exchange(m_pressed, -1);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                if (tap && pressed >= 0 && pressed == RowAt(point))
                {
                    Activate(pressed);
                }
            }
            else
            {
                m_drag.End();
                m_pressed = -1;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            switch (wParam)
            {
            case VK_UP:
                MoveFocus(-1);
                return 0;
            case VK_DOWN:
                MoveFocus(1);
                return 0;
            case VK_HOME:
                m_focus = -1;
                MoveFocus(1);
                return 0;
            case VK_END:
                m_focus = -1;
                MoveFocus(-1);
                return 0;
            case VK_PRIOR:
                SetScroll(Scroll() - (ScrollArea().bottom - ScrollArea().top));
                return 0;
            case VK_NEXT:
                SetScroll(Scroll() + (ScrollArea().bottom - ScrollArea().top));
                return 0;
            case VK_RETURN:
            case VK_SPACE:
                Activate(m_focus);
                return 0;
            case VK_RIGHT:
                if (m_focus >= 0 && m_rows[static_cast<std::size_t>(m_focus)].sub != nullptr)
                {
                    Activate(m_focus);
                }
                return 0;
            case VK_LEFT:
            case VK_BACK:
                Back();
                return 0;
            case VK_ESCAPE:
                if (m_levels.size() > 1)
                {
                    Back();
                }
                else
                {
                    Finish(0);
                }
                return 0;
            case VK_MENU:
            case VK_F10:
                Finish(0);  // as a menu does
                return 0;
            default:
                break;
            }
            break;

        case WM_SYSCHAR:
            return 0;  // no beep for Alt combinations

        default:
            break;
        }
        return DefWindowProcW(m_hwnd, message, wParam, lParam);
    }
}

namespace TouchMenu
{
    void SetTouchMode(bool touch) noexcept
    {
        s_touchMode = touch;
    }

    bool TouchMode() noexcept
    {
        return s_touchMode;
    }

    UINT ShowPanel(HMENU bar, HWND owner, const PanelOptions& options)
    {
        Popup popup(owner, true);
        return popup.Run(bar, options.anchor, false, false, &options);
    }

    UINT ShowFlyout(HMENU menu, HWND owner, const RECT& anchor, bool above)
    {
        Popup popup(owner, false);
        return popup.Run(menu, anchor, above, false, nullptr);
    }

    UINT TrackPopup(HMENU menu, UINT flags, int x, int y, HWND owner)
    {
        if (!s_touchMode)
        {
            return static_cast<UINT>(TrackPopupMenu(menu, flags | TPM_RETURNCMD, x, y, 0, owner, nullptr));
        }
        if ((flags & TPM_NONOTIFY) == 0 && owner != nullptr)
        {
            SendMessageW(owner, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(menu), 0);
        }
        Popup popup(owner, false);
        const RECT point{ x, y, x, y };
        return popup.Run(menu, point, (flags & TPM_BOTTOMALIGN) != 0, (flags & TPM_RIGHTALIGN) != 0, nullptr);
    }

    bool ClosedOnAnchor(const RECT& anchor) noexcept
    {
        const bool closed = EqualRect(&anchor, &s_closedAnchor) && GetTickCount64() - s_closedTick < kAnchorMemory;
        s_closedAnchor = RECT{};
        return closed;
    }

    bool IsOpenFor(HWND owner) noexcept
    {
        return owner != nullptr && s_openOwner == owner;
    }
}
