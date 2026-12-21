/**
 * @file SettingsPage.cpp
 * @brief The settings page, see SettingsPage.h.
 */

#include "pch.h"
#include "SettingsPage.h"
#include "Resource.h"
#include "Theme.h"
#include "TouchUi.h"
#include <windowsx.h>
#include <algorithm>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

namespace
{
    constexpr wchar_t kClassName[] = L"ClipWatchSettingsPage";

    // Sizes at 96 DPI, as in the Windows 11 settings.
    constexpr int kHeaderHeight = 64;
    constexpr int kBackSize = 40;
    constexpr int kMargin = 24;           ///< Left and right of the cards.
    constexpr int kMaxWidth = 1000;       ///< Of the cards; wider windows centre them.
    constexpr int kGroupHeight = 44;      ///< Group heading with the space above it.
    constexpr int kCardHeight = 56;
    constexpr int kCardHeightTwoLines = 68;  ///< With a description.
    constexpr int kOptionHeight = 48;     ///< A row of an unfolded card.
    constexpr int kCardGap = 4;
    constexpr int kIconColumn = 56;
    constexpr int kTextLeft = 20;         ///< Without an icon.
    constexpr int kRadius = 6;
    constexpr int kSwitchWidth = 40;
    constexpr int kSwitchHeight = 20;
    constexpr int kRadioSize = 20;
    constexpr int kTouchSlop = 8;

    /// @brief What a card does.
    enum class Kind
    {
        Toggle,   ///< One command whose item is checked: a switch.
        Choice,   ///< Radio items: unfolds to radio buttons; shows the chosen one.
        Toggles,  ///< Several checked items: unfolds to switches.
        Action,   ///< A command that opens a dialog or does something: a chevron.
    };

    struct Card
    {
        Kind              kind;
        wchar_t           glyph;        ///< 0: no icon.
        const wchar_t*    title;        ///< @c nullptr: the menu text of the first command.
        const wchar_t*    description;  ///< @c nullptr: one line.
        std::vector<UINT> commands;
    };

    struct Group
    {
        const wchar_t*    title;
        std::vector<Card> cards;
    };

    /// @brief The page's content: the cards and the menu commands they stand for.
    const std::vector<Group>& Groups()
    {
        using namespace TouchUi::Glyph;
        static const std::vector<Group> groups = {
            { L"Appearance", {
                { Kind::Choice, Color, L"Theme", L"Light, dark, or as the app mode of Windows",
                  { IDM_THEME_SYSTEM, IDM_THEME_LIGHT, IDM_THEME_DARK } },
                { Kind::Choice, Tablet, L"Touch mode",
                  L"Large toolbar, menu panel and touch menus; Automatic: while the keyboard is detached",
                  { IDM_TOUCH_AUTO, IDM_TOUCH_ON, IDM_TOUCH_OFF } },
                { Kind::Toggle, 0, L"Toolbar labels", L"Names beside the buttons of the compact toolbar",
                  { IDM_TOOLBAR_LABELS } },
            } },
            { L"Clipboard", {
                { Kind::Toggle, View, L"Monitor clipboard", L"This window follows clipboard changes (Ctrl+M)",
                  { IDM_MONITOR } },
                { Kind::Toggle, Code, L"Format", L"Indent JSON and XML, CSV as a table, Base64 and RTF as pages or images",
                  { IDM_FORMAT } },
                { Kind::Toggle, Globe, L"Preview web pages", L"Clipboard text that is a web address shows the page",
                  { IDM_WEB_PAGES } },
                { Kind::Choice, Document, L"Page preview", L"Pages of copied PDF and RTF files shown as pictures",
                  { IDM_PDF_PAGES_OFF, IDM_PDF_PAGES_1, IDM_PDF_PAGES_3, IDM_PDF_PAGES_5, IDM_PDF_PAGES_10,
                    IDM_PDF_PAGES_20 } },
            } },
            { L"Text view", {
                { Kind::Toggle, ReturnKey, L"Word wrap", L"Long lines wrap at the window width (Alt+Z)",
                  { IDM_WORD_WRAP } },
                { Kind::Toggle, 0, L"Minimap", L"Overview of the whole text beside the scroll bar", { IDM_MINIMAP } },
                { Kind::Toggle, 0, L"Status bar", L"Caret, selection, tab size and language below the text",
                  { IDM_STATUS_BAR } },
                { Kind::Choice, 0, L"Tab size", L"Columns of a tab",
                  { IDM_TAB_SIZE_1, IDM_TAB_SIZE_2, IDM_TAB_SIZE_3, IDM_TAB_SIZE_4, IDM_TAB_SIZE_5, IDM_TAB_SIZE_6,
                    IDM_TAB_SIZE_7, IDM_TAB_SIZE_8 } },
                { Kind::Toggles, BulletedList, L"Show symbols",
                  L"Spaces, tabs, line ends and invisible characters, as in Notepad++",
                  { IDM_SHOW_SPACE_TAB, IDM_SHOW_END_OF_LINE, IDM_SHOW_NON_PRINTING, IDM_SHOW_CONTROL_CHARS,
                    IDM_SHOW_INDENT_GUIDE, IDM_SHOW_WRAP_SYMBOL } },
            } },
            { L"Window and tray", {
                { Kind::Toggle, 0, L"Allow only one instance",
                  L"A second start shows the windows of the running one; from the next start on",
                  { IDM_SINGLE_INSTANCE } },
                { Kind::Toggle, 0, L"Start in tray", L"The next start shows only the tray icon", { IDM_START_IN_TRAY } },
                { Kind::Toggle, 0, L"Minimize to tray", L"A minimized window leaves the taskbar",
                  { IDM_MINIMIZE_TO_TRAY } },
                { Kind::Toggle, 0, L"Close to tray", L"Closing the last window hides it; only Exit ends ClipWatch",
                  { IDM_CLOSE_TO_TRAY } },
                { Kind::Toggle, 0, L"Tray balloon", L"Reports clipboard changes while all windows are hidden",
                  { IDM_TRAY_NOTIFICATIONS } },
                { Kind::Action, Keyboard, nullptr, L"Shows the windows from anywhere", { IDM_GLOBAL_HOTKEY } },
            } },
            { L"New GUID", {
                { Kind::Toggle, 0, L"With braces", L"{...} around the GUID", { IDM_GUID_BRACES } },
                { Kind::Toggle, 0, L"Uppercase", L"Hex digits A-F instead of a-f", { IDM_GUID_UPPERCASE } },
            } },
            { L"Claude", {
                { Kind::Action, 0, L"Claude settings", L"API key and model for Translate with Claude",
                  { IDM_CLAUDE_SETTINGS } },
                { Kind::Action, 0, L"Usage and costs", L"The cost page of the Claude Console, in a window of its own",
                  { IDM_CLAUDE_USAGE } },
            } },
            { L"About", {
                { Kind::Action, Refresh, L"Check for updates", nullptr, { IDM_CHECK_UPDATES } },
                { Kind::Toggle, 0, L"Check for updates automatically",
                  L"Asks GitHub for a newer release 20 s after the start and every six hours",
                  { IDM_CHECK_UPDATES_AUTO } },
                { Kind::Action, Info, L"About ClipWatch", L"Version and keyboard shortcuts", { IDM_ABOUT } },
            } },
        };
        return groups;
    }

    /// @brief Something on the page that reacts to a click or tap.
    struct Hit
    {
        enum class Type { Back, Card, Option };
        Type  type = Type::Card;
        int   card = -1;     ///< Index into Page::m_cards.
        int   option = -1;   ///< Index into the card's commands.
        RECT  rect{};        ///< Content coordinates; the back button: client coordinates.
    };

    /// @brief A heading or card as laid out.
    struct Block
    {
        const Group* group = nullptr;  ///< A heading if set.
        int          card = -1;        ///< Otherwise the card.
        RECT         rect{};           ///< Content coordinates, the unfolded rows included.
    };

    class Page
    {
    public:
        Page(HWND owner, HMENU menu) noexcept : m_owner(owner), m_menu(menu) {}
        Page(const Page&) = delete;
        Page& operator=(const Page&) = delete;
        ~Page() { DeleteFonts(); }

        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

        bool Create();
        void Place();
        void Refresh();
        [[nodiscard]] HWND Window() const noexcept { return m_hwnd; }

    private:
        struct CardState
        {
            const Card* spec = nullptr;
            bool        expanded = false;
        };

        LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

        void CreateFonts();
        void DeleteFonts() noexcept;
        void Layout();
        void Paint(HDC hdc);
        void PaintCard(HDC hdc, int index, RECT rect);

        [[nodiscard]] int Px(int value) const noexcept { return TouchUi::Scale(value, m_dpi); }
        [[nodiscard]] RECT ScrollArea() const noexcept;
        [[nodiscard]] RECT HitRect(int index) const noexcept;  ///< Client coordinates.
        [[nodiscard]] int HitAt(POINT client) const noexcept;
        [[nodiscard]] bool HitEnabled(int index) const noexcept;
        [[nodiscard]] int MaxScroll() const noexcept;
        [[nodiscard]] std::wstring Title(const Card& card) const;
        [[nodiscard]] std::wstring OptionLabel(UINT command) const;
        [[nodiscard]] bool CardEnabled(const Card& card) const;
        [[nodiscard]] int HitIndex(Hit::Type type, int card, int option) const noexcept;

        void SetScroll(int scroll);
        void ScrollIntoView(int index);
        void MoveFocus(int step);
        void Activate(int index);
        void SendCommand(UINT command);
        void SetHot(int index);

        HWND   m_owner = nullptr;
        HMENU  m_menu = nullptr;
        HWND   m_hwnd = nullptr;
        UINT   m_dpi = 96;

        std::vector<CardState> m_cards;
        std::vector<Block>     m_blocks;
        std::vector<Hit>       m_hits;
        int    m_contentHeight = 0;
        int    m_scroll = 0;
        int    m_hot = -1;
        int    m_pressed = -1;
        int    m_focus = -1;
        bool   m_tracking = false;
        TouchUi::DragScroll m_drag;

        HFONT  m_titleFont = nullptr;
        HFONT  m_groupFont = nullptr;
        HFONT  m_font = nullptr;
        HFONT  m_smallFont = nullptr;
        HFONT  m_iconFont = nullptr;
        HFONT  m_smallIconFont = nullptr;
    };

    Page* From(HWND hwnd) noexcept
    {
        wchar_t name[64]{};
        if (hwnd == nullptr || GetClassNameW(hwnd, name, ARRAYSIZE(name)) == 0 || wcscmp(name, kClassName) != 0)
        {
            return nullptr;
        }
        return reinterpret_cast<Page*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    LRESULT CALLBACK Page::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            auto* page = static_cast<Page*>(create->lpCreateParams);
            page->m_hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(page));
        }
        auto* page = reinterpret_cast<Page*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (page == nullptr)
        {
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        if (message == WM_NCDESTROY)
        {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            delete page;  // the window owns the page
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        return page->HandleMessage(message, wParam, lParam);
    }

    bool Page::Create()
    {
        static bool registered = false;
        if (!registered)
        {
            WNDCLASSEXW windowClass{};
            windowClass.cbSize        = sizeof(windowClass);
            windowClass.lpfnWndProc   = WindowProc;
            windowClass.hInstance     = GetModuleHandleW(nullptr);
            windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
            windowClass.lpszClassName = kClassName;
            registered = RegisterClassExW(&windowClass) != 0;
            if (!registered)
            {
                return false;
            }
        }

        for (const Group& group : Groups())
        {
            for (const Card& card : group.cards)
            {
                m_cards.push_back(CardState{ &card, false });
            }
        }

        m_dpi = GetDpiForWindow(m_owner);
        CreateFonts();
        if (CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"Settings", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0,
                            m_owner, nullptr, GetModuleHandleW(nullptr), this) == nullptr)
        {
            return false;
        }
        Theme::ApplyToControl(m_hwnd);
        Place();
        return true;
    }

    void Page::CreateFonts()
    {
        DeleteFonts();
        m_titleFont = TouchUi::CreateTextFont(m_dpi, 26, FW_SEMIBOLD);
        m_groupFont = TouchUi::CreateTextFont(m_dpi, 14, FW_SEMIBOLD);
        m_font = TouchUi::CreateTextFont(m_dpi, 14);
        m_smallFont = TouchUi::CreateTextFont(m_dpi, 12);
        m_iconFont = TouchUi::CreateIconFont(m_dpi, 18);
        m_smallIconFont = TouchUi::CreateIconFont(m_dpi, 12);
    }

    void Page::DeleteFonts() noexcept
    {
        for (HFONT* font : { &m_titleFont, &m_groupFont, &m_font, &m_smallFont, &m_iconFont, &m_smallIconFont })
        {
            if (*font != nullptr)
            {
                DeleteObject(*font);
                *font = nullptr;
            }
        }
    }

    void Page::Place()
    {
        // Exactly over the owner's client area.
        RECT client{};
        GetClientRect(m_owner, &client);
        MapWindowPoints(m_owner, nullptr, reinterpret_cast<POINT*>(&client), 2);
        SetWindowPos(m_hwnd, nullptr, client.left, client.top, client.right - client.left, client.bottom - client.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Page::Refresh()
    {
        // The menu's dynamic items (application options, the hotkey's text) as they are now.
        SendMessageW(m_owner, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(m_menu), 0);
        Layout();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    std::wstring Page::Title(const Card& card) const
    {
        if (card.title != nullptr)
        {
            return card.title;
        }
        std::wstring title = TouchUi::ReadMenuTextByCommand(m_menu, card.commands.front()).label;
        // "Global hotkey (Win+Shift+V)...": no dots on a card.
        while (!title.empty() && (title.back() == L'.' || title.back() == L'…'))
        {
            title.pop_back();
        }
        return title;
    }

    std::wstring Page::OptionLabel(UINT command) const
    {
        return TouchUi::ReadMenuTextByCommand(m_menu, command).label;
    }

    bool Page::CardEnabled(const Card& card) const
    {
        return std::any_of(card.commands.begin(), card.commands.end(),
                           [this](UINT command) { return TouchUi::IsEnabled(m_menu, command); });
    }

    void Page::Layout()
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        const int width = std::min(Px(kMaxWidth), std::max(0, static_cast<int>(client.right) - 2 * Px(kMargin)));
        const int left = std::max(Px(kMargin), (static_cast<int>(client.right) - width) / 2);

        m_blocks.clear();
        m_hits.clear();
        m_hits.push_back(Hit{ Hit::Type::Back, -1, -1,
                              RECT{ Px(12), (Px(kHeaderHeight) - Px(kBackSize)) / 2, Px(12) + Px(kBackSize),
                                    (Px(kHeaderHeight) + Px(kBackSize)) / 2 } });

        int y = 0;
        int index = 0;
        for (const Group& group : Groups())
        {
            m_blocks.push_back(Block{ &group, -1, RECT{ left, y, left + width, y + Px(kGroupHeight) } });
            y += Px(kGroupHeight);
            for (std::size_t i = 0; i < group.cards.size(); ++i, ++index)
            {
                const CardState& state = m_cards[static_cast<std::size_t>(index)];
                const Card& card = *state.spec;
                const int header = Px(card.description != nullptr ? kCardHeightTwoLines : kCardHeight);
                const RECT headerRect{ left, y, left + width, y + header };
                m_hits.push_back(Hit{ Hit::Type::Card, index, -1, headerRect });
                int bottom = y + header;
                if (state.expanded)
                {
                    for (std::size_t option = 0; option < card.commands.size(); ++option)
                    {
                        const RECT row{ left, bottom, left + width, bottom + Px(kOptionHeight) };
                        m_hits.push_back(Hit{ Hit::Type::Option, index, static_cast<int>(option), row });
                        bottom += Px(kOptionHeight);
                    }
                }
                m_blocks.push_back(Block{ nullptr, index, RECT{ left, y, left + width, bottom } });
                y = bottom + Px(kCardGap);
            }
        }
        m_contentHeight = y + Px(kMargin);
        if (m_focus >= static_cast<int>(m_hits.size()))
        {
            m_focus = -1;
        }
        m_hot = -1;
        SetScroll(m_scroll);
    }

    RECT Page::ScrollArea() const noexcept
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        client.top = std::min(client.bottom, static_cast<LONG>(Px(kHeaderHeight)));
        return client;
    }

    RECT Page::HitRect(int index) const noexcept
    {
        const Hit& hit = m_hits[static_cast<std::size_t>(index)];
        if (hit.type == Hit::Type::Back)
        {
            return hit.rect;
        }
        const RECT area = ScrollArea();
        RECT rect = hit.rect;
        OffsetRect(&rect, 0, area.top - m_scroll);
        return rect;
    }

    int Page::HitAt(POINT client) const noexcept
    {
        const RECT area = ScrollArea();
        for (int i = 0; i < static_cast<int>(m_hits.size()); ++i)
        {
            const RECT rect = HitRect(i);
            const bool scrolled = m_hits[static_cast<std::size_t>(i)].type != Hit::Type::Back;
            if (PtInRect(&rect, client) && (!scrolled || PtInRect(&area, client)))
            {
                return i;
            }
        }
        return -1;
    }

    bool Page::HitEnabled(int index) const noexcept
    {
        if (index < 0 || index >= static_cast<int>(m_hits.size()))
        {
            return false;
        }
        const Hit& hit = m_hits[static_cast<std::size_t>(index)];
        if (hit.type == Hit::Type::Back)
        {
            return true;
        }
        const Card& card = *m_cards[static_cast<std::size_t>(hit.card)].spec;
        if (hit.type == Hit::Type::Option)
        {
            return TouchUi::IsEnabled(m_menu, card.commands[static_cast<std::size_t>(hit.option)]);
        }
        return CardEnabled(card);
    }

    int Page::HitIndex(Hit::Type type, int card, int option) const noexcept
    {
        for (int i = 0; i < static_cast<int>(m_hits.size()); ++i)
        {
            const Hit& hit = m_hits[static_cast<std::size_t>(i)];
            if (hit.type == type && hit.card == card && hit.option == option)
            {
                return i;
            }
        }
        return -1;
    }

    int Page::MaxScroll() const noexcept
    {
        const RECT area = ScrollArea();
        return std::max(0, m_contentHeight - static_cast<int>(area.bottom - area.top));
    }

    void Page::SetScroll(int scroll)
    {
        m_scroll = std::clamp(scroll, 0, MaxScroll());
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Page::ScrollIntoView(int index)
    {
        if (index < 0 || m_hits[static_cast<std::size_t>(index)].type == Hit::Type::Back)
        {
            return;
        }
        const RECT area = ScrollArea();
        const RECT& rect = m_hits[static_cast<std::size_t>(index)].rect;
        const int height = area.bottom - area.top;
        if (rect.top < m_scroll)
        {
            SetScroll(rect.top - Px(kGroupHeight));  // with its heading, if it is the first
        }
        else if (rect.bottom > m_scroll + height)
        {
            SetScroll(rect.bottom - height + Px(kCardGap));
        }
    }

    void Page::MoveFocus(int step)
    {
        const int count = static_cast<int>(m_hits.size());
        int index = m_focus;
        for (int tries = 0; tries < count; ++tries)
        {
            index = index < 0 ? (step > 0 ? 0 : count - 1) : (index + step + count) % count;
            if (HitEnabled(index))
            {
                m_focus = index;
                ScrollIntoView(index);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
    }

    void Page::SendCommand(UINT command)
    {
        // As if chosen in the menu: the window carries it out, updates the menu and saves.
        // The command may close the page (and delete this), e.g. by hiding the window to the tray.
        const HWND hwnd = m_hwnd;
        SendMessageW(m_owner, WM_COMMAND, MAKEWPARAM(command, 0), 0);
        if (IsWindow(hwnd) && From(hwnd) == this)
        {
            Refresh();
        }
    }

    void Page::Activate(int index)
    {
        if (!HitEnabled(index))
        {
            return;
        }
        const Hit hit = m_hits[static_cast<std::size_t>(index)];
        if (hit.type == Hit::Type::Back)
        {
            DestroyWindow(m_hwnd);
            return;
        }
        CardState& state = m_cards[static_cast<std::size_t>(hit.card)];
        const Card& card = *state.spec;
        if (hit.type == Hit::Type::Option)
        {
            SendCommand(card.commands[static_cast<std::size_t>(hit.option)]);
            return;
        }
        switch (card.kind)
        {
        case Kind::Toggle:
        case Kind::Action:
            SendCommand(card.commands.front());
            break;
        case Kind::Choice:
        case Kind::Toggles:
            state.expanded = !state.expanded;
            Layout();
            m_focus = m_focus >= 0 ? HitIndex(Hit::Type::Card, hit.card, -1) : -1;
            if (state.expanded)
            {
                // The unfolded rows into view.
                const int last = HitIndex(Hit::Type::Option, hit.card, static_cast<int>(card.commands.size()) - 1);
                ScrollIntoView(last);
                ScrollIntoView(HitIndex(Hit::Type::Card, hit.card, -1));
            }
            break;
        }
    }

    void Page::SetHot(int index)
    {
        if (index != m_hot)
        {
            m_hot = index;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    void Page::Paint(HDC hdc)
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        const Palette& colours = Theme::Colors();
        const bool dark = Theme::IsDark();
        const COLORREF pageBack = dark ? colours.window : colours.face;

        HDC memory = CreateCompatibleDC(hdc);
        HBITMAP bitmap = CreateCompatibleBitmap(hdc, std::max(1L, client.right), std::max(1L, client.bottom));
        HGDIOBJ previousBitmap = SelectObject(memory, bitmap);
        FillRect(memory, &client, Theme::Brush(pageBack));
        SetBkMode(memory, TRANSPARENT);

        // Headings and cards, clipped below the header.
        const RECT area = ScrollArea();
        HRGN clip = CreateRectRgnIndirect(&area);
        SelectClipRgn(memory, clip);
        for (const Block& block : m_blocks)
        {
            RECT rect = block.rect;
            OffsetRect(&rect, 0, area.top - m_scroll);
            if (rect.bottom < area.top || rect.top > area.bottom)
            {
                continue;
            }
            if (block.group != nullptr)
            {
                RECT text = rect;
                text.left += Px(2);
                text.bottom -= Px(8);
                HGDIOBJ previous = SelectObject(memory, m_groupFont);
                SetTextColor(memory, colours.faceText);
                DrawTextW(memory, block.group->title, -1, &text, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
                SelectObject(memory, previous);
            }
            else
            {
                PaintCard(memory, block.card, rect);
            }
        }
        SelectClipRgn(memory, nullptr);
        DeleteObject(clip);

        // The header: back button and title, fixed.
        RECT header{ 0, 0, client.right, area.top };
        FillRect(memory, &header, Theme::Brush(pageBack));
        const RECT back = HitRect(0);
        if (m_pressed == 0 || m_hot == 0 || m_focus == 0)
        {
            TouchUi::FillRounded(memory, back, Px(4), m_pressed == 0 ? colours.facePressed : colours.faceHot);
        }
        TouchUi::DrawGlyph(memory, m_iconFont, TouchUi::Glyph::Back, back, colours.faceText);
        RECT title{ back.right + Px(12), 0, client.right - Px(kMargin), header.bottom };
        HGDIOBJ previous = SelectObject(memory, m_titleFont);
        SetTextColor(memory, colours.faceText);
        DrawTextW(memory, L"Settings", -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(memory, previous);

        // A thin bar shows where the page is scrolled to.
        if (MaxScroll() > 0)
        {
            const int height = area.bottom - area.top;
            const int thumb = std::max(Px(32), height * height / std::max(1, m_contentHeight));
            const int top = area.top + (height - thumb) * m_scroll / std::max(1, MaxScroll());
            RECT bar{ client.right - Px(5), top, client.right - Px(2), top + thumb };
            TouchUi::FillRounded(memory, bar, Px(1), colours.grayText);
        }

        BitBlt(hdc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, previousBitmap);
        DeleteObject(bitmap);
        DeleteDC(memory);
    }

    void Page::PaintCard(HDC hdc, int index, RECT rect)
    {
        const Palette& colours = Theme::Colors();
        const bool dark = Theme::IsDark();
        const COLORREF cardBack = dark ? colours.face : colours.window;
        const CardState& state = m_cards[static_cast<std::size_t>(index)];
        const Card& card = *state.spec;
        const bool enabled = CardEnabled(card);
        const COLORREF text = enabled ? colours.faceText : colours.grayText;
        const int areaTop = ScrollArea().top - m_scroll;

        TouchUi::FillRounded(hdc, rect, Px(kRadius), cardBack);

        // Highlights of the header and the rows.
        for (int i = 0; i < static_cast<int>(m_hits.size()); ++i)
        {
            const Hit& hit = m_hits[static_cast<std::size_t>(i)];
            if (hit.card != index || !(i == m_hot || i == m_pressed || i == m_focus) || !HitEnabled(i))
            {
                continue;
            }
            RECT highlight = hit.rect;
            OffsetRect(&highlight, 0, areaTop);
            const COLORREF colour = i == m_pressed ? TouchUi::Blend(cardBack, colours.facePressed, 70)
                                                   : TouchUi::Blend(cardBack, colours.faceHot, 70);
            TouchUi::FillRounded(hdc, highlight, Px(kRadius), colour);
            if (i == m_focus)
            {
                TouchUi::FrameRounded(hdc, highlight, Px(kRadius), colours.faceText);
            }
        }

        const int header = Px(card.description != nullptr ? kCardHeightTwoLines : kCardHeight);
        RECT top{ rect.left, rect.top, rect.right, rect.top + header };

        // Icon, title and description.
        int textLeft = top.left + Px(kTextLeft);
        if (card.glyph != 0 && m_iconFont != nullptr)
        {
            RECT icon{ top.left, top.top, top.left + Px(kIconColumn), top.bottom };
            TouchUi::DrawGlyph(hdc, m_iconFont, card.glyph, icon, text);
            textLeft = top.left + Px(kIconColumn);
        }

        // The right side: switch, chosen value with chevron, or chevron.
        int textRight = top.right - Px(kTextLeft);
        const int centreY = (top.top + top.bottom) / 2;
        auto drawRightText = [&](const std::wstring& value, int right)
        {
            RECT area{ textLeft, top.top, right, top.bottom };
            HGDIOBJ previous = SelectObject(hdc, m_font);
            SetTextColor(hdc, enabled ? colours.faceText : colours.grayText);
            DrawTextW(hdc, value.c_str(), static_cast<int>(value.size()), &area,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SIZE size{};
            GetTextExtentPoint32W(hdc, value.c_str(), static_cast<int>(value.size()), &size);
            SelectObject(hdc, previous);
            return right - static_cast<int>(size.cx);
        };
        switch (card.kind)
        {
        case Kind::Toggle:
        {
            const bool on = TouchUi::IsChecked(m_menu, card.commands.front());
            const RECT toggle{ textRight - Px(kSwitchWidth), centreY - Px(kSwitchHeight) / 2, textRight,
                               centreY - Px(kSwitchHeight) / 2 + Px(kSwitchHeight) };
            TouchUi::DrawToggle(hdc, toggle, on, enabled, cardBack);
            textRight = drawRightText(on ? L"On" : L"Off", toggle.left - Px(12)) - Px(12);
            break;
        }
        case Kind::Choice:
        case Kind::Toggles:
        {
            const RECT chevron{ textRight - Px(20), top.top, textRight, top.bottom };
            TouchUi::DrawGlyph(hdc, m_smallIconFont,
                               state.expanded ? TouchUi::Glyph::ChevronUp : TouchUi::Glyph::ChevronDown, chevron, text);
            textRight = chevron.left - Px(12);
            if (card.kind == Kind::Choice && !state.expanded)
            {
                const auto chosen = std::find_if(card.commands.begin(), card.commands.end(),
                                                 [this](UINT command) { return TouchUi::IsChecked(m_menu, command); });
                if (chosen != card.commands.end())
                {
                    textRight = drawRightText(OptionLabel(*chosen), textRight) - Px(12);
                }
            }
            break;
        }
        case Kind::Action:
        {
            const RECT chevron{ textRight - Px(20), top.top, textRight, top.bottom };
            TouchUi::DrawGlyph(hdc, m_smallIconFont, TouchUi::Glyph::ChevronRight, chevron, text);
            textRight = chevron.left - Px(12);
            break;
        }
        }

        const std::wstring title = Title(card);
        HGDIOBJ previous = SelectObject(hdc, m_font);
        SetTextColor(hdc, text);
        if (card.description != nullptr)
        {
            RECT titleRect{ textLeft, top.top + Px(13), textRight, centreY + Px(2) };
            DrawTextW(hdc, title.c_str(), static_cast<int>(title.size()), &titleRect,
                      DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(hdc, m_smallFont);
            SetTextColor(hdc, colours.grayText);
            RECT descriptionRect{ textLeft, centreY + Px(2), textRight, top.bottom - Px(10) };
            DrawTextW(hdc, card.description, -1, &descriptionRect,
                      DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        else
        {
            RECT titleRect{ textLeft, top.top, textRight, top.bottom };
            DrawTextW(hdc, title.c_str(), static_cast<int>(title.size()), &titleRect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        SelectObject(hdc, previous);

        if (!state.expanded)
        {
            return;
        }

        // The unfolded rows: radio buttons or switches, below a line.
        HPEN line = CreatePen(PS_SOLID, 1, dark ? colours.window : colours.face);
        HGDIOBJ previousPen = SelectObject(hdc, line);
        int y = top.bottom;
        for (std::size_t option = 0; option < card.commands.size(); ++option)
        {
            const UINT command = card.commands[option];
            const bool optionEnabled = TouchUi::IsEnabled(m_menu, command);
            const bool on = TouchUi::IsChecked(m_menu, command);
            MoveToEx(hdc, rect.left, y, nullptr);
            LineTo(hdc, rect.right, y);
            const RECT row{ rect.left, y, rect.right, y + Px(kOptionHeight) };
            const int rowCentre = (row.top + row.bottom) / 2;
            const int left = card.glyph != 0 ? row.left + Px(kIconColumn) : row.left + Px(kTextLeft) + Px(24);
            int labelLeft = left;
            int labelRight = row.right - Px(kTextLeft);
            if (card.kind == Kind::Choice)
            {
                const RECT radio{ left, rowCentre - Px(kRadioSize) / 2, left + Px(kRadioSize),
                                  rowCentre - Px(kRadioSize) / 2 + Px(kRadioSize) };
                TouchUi::DrawRadio(hdc, radio, on, optionEnabled, cardBack);
                labelLeft = radio.right + Px(12);
            }
            else
            {
                const RECT toggle{ labelRight - Px(kSwitchWidth), rowCentre - Px(kSwitchHeight) / 2, labelRight,
                                   rowCentre - Px(kSwitchHeight) / 2 + Px(kSwitchHeight) };
                TouchUi::DrawToggle(hdc, toggle, on, optionEnabled, cardBack);
                labelRight = toggle.left - Px(12);
            }
            const std::wstring label = OptionLabel(command);
            RECT labelRect{ labelLeft, row.top, labelRight, row.bottom };
            HGDIOBJ previousFont = SelectObject(hdc, m_font);
            SetTextColor(hdc, optionEnabled ? colours.faceText : colours.grayText);
            DrawTextW(hdc, label.c_str(), static_cast<int>(label.size()), &labelRect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(hdc, previousFont);
            y = row.bottom;
        }
        SelectObject(hdc, previousPen);
        DeleteObject(line);
    }

    LRESULT Page::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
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

        case WM_SIZE:
            Layout();
            return 0;

        case WM_ACTIVATE:
            // The window's title bar stays active while the page, which belongs to it, is.
            if (LOWORD(wParam) != WA_INACTIVE)
            {
                SendMessageW(m_owner, WM_NCACTIVATE, TRUE, 0);
                if (HIWORD(wParam) == 0)
                {
                    SetFocus(m_hwnd);
                }
            }
            else if (reinterpret_cast<HWND>(lParam) != m_owner)
            {
                SendMessageW(m_owner, WM_NCACTIVATE, FALSE, 0);
            }
            return 0;

        case WM_DPICHANGED_AFTERPARENT:
        case WM_DPICHANGED:
            m_dpi = GetDpiForWindow(m_owner);
            CreateFonts();
            Place();
            return 0;

        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETNONCLIENTMETRICS)
            {
                CreateFonts();
                Layout();
            }
            return 0;

        case WM_COMMAND:
            // Shortcuts while the page is active (TranslateAccelerator sends them to the active window).
            if (lParam == 0)
            {
                SendCommand(LOWORD(wParam));
                return 0;
            }
            break;

        case WM_MOUSEMOVE:
        {
            if (!m_tracking)
            {
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hwnd, 0 };
                m_tracking = TrackMouseEvent(&track) != FALSE;
            }
            const int hit = HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            SetHot(HitEnabled(hit) ? hit : -1);
            return 0;
        }

        case WM_MOUSELEAVE:
            m_tracking = false;
            SetHot(-1);
            return 0;

        case WM_LBUTTONDOWN:
        {
            const int hit = HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            m_pressed = HitEnabled(hit) ? hit : -1;
            m_focus = -1;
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
            const int hit = HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            const int pressed = std::exchange(m_pressed, -1);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            if (pressed >= 0 && pressed == hit)
            {
                Activate(hit);
            }
            return 0;
        }

        case WM_XBUTTONUP:
            if (GET_XBUTTON_WPARAM(wParam) == XBUTTON1)
            {
                DestroyWindow(m_hwnd);  // the mouse's back button
                return TRUE;
            }
            break;

        case WM_MOUSEWHEEL:
            SetScroll(m_scroll - GET_WHEEL_DELTA_WPARAM(wParam) * Px(kCardHeight) * 2 / WHEEL_DELTA);
            return 0;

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
                m_drag.Begin(point, m_scroll);
                const int hit = HitAt(point);
                m_pressed = HitEnabled(hit) ? hit : -1;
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
                if (tap && pressed >= 0 && pressed == HitAt(point))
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
            switch (wParam)
            {
            case VK_ESCAPE:
            case VK_BACK:
            case VK_BROWSER_BACK:
                DestroyWindow(m_hwnd);
                return 0;
            case VK_TAB:
                MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
                return 0;
            case VK_DOWN:
                MoveFocus(1);
                return 0;
            case VK_UP:
                MoveFocus(-1);
                return 0;
            case VK_RETURN:
            case VK_SPACE:
                Activate(m_focus);
                return 0;
            case VK_PRIOR:
                SetScroll(m_scroll - (ScrollArea().bottom - ScrollArea().top) * 9 / 10);
                return 0;
            case VK_NEXT:
                SetScroll(m_scroll + (ScrollArea().bottom - ScrollArea().top) * 9 / 10);
                return 0;
            case VK_HOME:
                SetScroll(0);
                return 0;
            case VK_END:
                SetScroll(MaxScroll());
                return 0;
            default:
                break;
            }
            break;

        case WM_SYSKEYDOWN:
            if (wParam == VK_LEFT)
            {
                DestroyWindow(m_hwnd);  // Alt+Left, as in a browser
                return 0;
            }
            break;

        default:
            break;
        }
        return DefWindowProcW(m_hwnd, message, wParam, lParam);
    }
}

namespace SettingsPage
{
    HWND Show(HWND owner, HWND page, HMENU menu)
    {
        if (Page* existing = From(page))
        {
            existing->Refresh();
            SetForegroundWindow(page);
            return page;
        }
        auto* created = new Page(owner, menu);
        if (!created->Create())
        {
            if (created->Window() == nullptr)
            {
                delete created;  // otherwise the window deleted it
            }
            return nullptr;
        }
        const HWND hwnd = created->Window();
        created->Refresh();
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        return hwnd;
    }

    void Place(HWND page)
    {
        if (Page* existing = From(page))
        {
            existing->Place();
        }
    }

    void Refresh(HWND page)
    {
        if (Page* existing = From(page))
        {
            existing->Refresh();
        }
    }

    void Close(HWND page)
    {
        if (From(page) != nullptr)
        {
            DestroyWindow(page);
        }
    }
}
