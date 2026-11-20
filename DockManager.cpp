/**
 * @file DockManager.cpp
 * @brief Implementation of DockManager.
 */

#include "pch.h"
#include "DockManager.h"
#include "DockPane.h"
#include "Log.h"
#include <algorithm>

namespace
{
    constexpr DockSide kLayoutOrder[] = { DockSide::Left, DockSide::Right, DockSide::Top, DockSide::Bottom };

    [[nodiscard]] bool HasVisibleStyle(HWND hwnd) noexcept
    {
        return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
    }

    [[nodiscard]] bool Within(HWND window, HWND hwnd) noexcept
    {
        return window != nullptr && hwnd != nullptr && (hwnd == window || IsChild(window, hwnd) != FALSE);
    }
}

// ---------------------------------------------------------------------------- lookup

DockManager::Tool* DockManager::Find(int id) noexcept
{
    const auto found = std::find_if(m_tools.begin(), m_tools.end(), [id](const Tool& tool) { return tool.id == id; });
    return found != m_tools.end() ? &*found : nullptr;
}

const DockManager::Tool* DockManager::Find(int id) const noexcept
{
    const auto found = std::find_if(m_tools.begin(), m_tools.end(), [id](const Tool& tool) { return tool.id == id; });
    return found != m_tools.end() ? &*found : nullptr;
}

DockManager::Tool* DockManager::FindContent(HWND content) noexcept
{
    const auto found =
        std::find_if(m_tools.begin(), m_tools.end(), [content](const Tool& tool) { return tool.content == content; });
    return found != m_tools.end() ? &*found : nullptr;
}

std::vector<DockPane*> DockManager::Panes() const
{
    std::vector<DockPane*> panes;
    for (const HWND handle : m_panes)
    {
        if (DockPane* pane = DockPane::From(handle))
        {
            panes.push_back(pane);
        }
    }
    return panes;
}

DockPane* DockManager::PaneOf(HWND content) const noexcept
{
    for (DockPane* pane : Panes())
    {
        if (pane->HasPage(content))
        {
            return pane;
        }
    }
    return nullptr;
}

DockPane* DockManager::Docked(DockSide side) const noexcept
{
    for (DockPane* pane : Panes())
    {
        if (!pane->Floating() && pane->Side() == side)
        {
            return pane;
        }
    }
    return nullptr;
}

HWND DockManager::Content(int id) const noexcept
{
    const Tool* tool = Find(id);
    return tool != nullptr ? tool->content : nullptr;
}

int DockManager::ToolAt(HWND hwnd) const noexcept
{
    for (const Tool& tool : m_tools)
    {
        if (Within(tool.content, hwnd))
        {
            return tool.id;
        }
    }
    return 0;
}

DockState DockManager::State(int id) const
{
    if (const Tool* tool = Find(id))
    {
        return tool->state;
    }
    const auto closed = std::find_if(m_closed.begin(), m_closed.end(), [id](const Tool& tool) { return tool.id == id; });
    return closed != m_closed.end() ? closed->state : DockState{};
}

bool DockManager::SideHasTools(DockSide side) const noexcept
{
    const DockPane* pane = Docked(side);
    return pane != nullptr && pane->PageCount() > 0;
}

bool DockManager::Contains(HWND hwnd) const noexcept
{
    const std::vector<DockPane*> panes = Panes();
    return std::any_of(panes.begin(), panes.end(), [hwnd](const DockPane* pane) { return pane->Contains(hwnd); });
}

std::vector<HWND> DockManager::Frames() const
{
    std::vector<HWND> frames;
    for (const DockPane* pane : Panes())
    {
        if (pane->Frame() != nullptr)
        {
            frames.push_back(pane->Frame());
        }
    }
    return frames;
}

unsigned DockManager::HiddenSides() const noexcept
{
    unsigned bits = 0;
    for (std::size_t index = 0; index < m_hidden.size(); ++index)
    {
        if (m_hidden[index])
        {
            bits |= 1u << index;
        }
    }
    return bits;
}

void DockManager::SetHiddenSides(unsigned bits) noexcept
{
    for (std::size_t index = 0; index < m_hidden.size(); ++index)
    {
        m_hidden[index] = (bits & (1u << index)) != 0;
    }
}

// ---------------------------------------------------------------------------- tools

DockPane* DockManager::NewPane(DockSide side, int size, const WindowState& placement)
{
    DockPane* pane = DockPane::Create(*this, m_host, side, size, placement);
    if (pane != nullptr)
    {
        m_panes.push_back(pane->Handle());
    }
    return pane;
}

void DockManager::Notify(DockNotify notify, int id) const
{
    SendMessageW(m_host, WM_DOCK_PANE, static_cast<WPARAM>(notify), static_cast<LPARAM>(id));
}

void DockManager::Remember(const DockPane& pane)
{
    for (std::size_t index = 0; index < pane.PageCount(); ++index)
    {
        if (Tool* tool = FindContent(pane.PageContent(index)))
        {
            tool->state.side = pane.Side();
            tool->state.size = pane.Size();
            tool->state.floating = pane.Floating();
            if (pane.Placement().HasGeometry())
            {
                tool->state.window = pane.Placement();
            }
        }
    }
}

void DockManager::DropIfEmpty(DockPane& pane)
{
    if (pane.PageCount() != 0)
    {
        return;
    }
    std::erase(m_panes, pane.Handle());
    pane.Destroy();
}

void DockManager::MovePage(DockPane& from, HWND content, DockPane& to)
{
    std::optional<DockPane::Page> page = from.TakePage(content);
    if (!page)
    {
        return;
    }
    to.AddPage(std::move(*page), true);
    DropIfEmpty(from);
}

HWND DockManager::Open(int id, const std::wstring& caption, const DockState& state,
                       const std::function<HWND(HWND pane)>& create)
{
    if (const Tool* open = Find(id))
    {
        Activate(id);
        return open->content;
    }

    DockPane* pane = state.floating ? nullptr : Docked(state.side);
    const bool fresh = pane == nullptr;
    if (fresh)
    {
        pane = NewPane(state.side, state.size, state.window);
        if (pane == nullptr)
        {
            return nullptr;
        }
    }
    const HWND content = create(pane->Handle());
    if (content == nullptr)
    {
        if (fresh)
        {
            DropIfEmpty(*pane);
        }
        return nullptr;
    }

    std::erase_if(m_closed, [id](const Tool& tool) { return tool.id == id; });
    m_tools.push_back({ id, content, caption, state });
    pane->AddPage({ content, caption, {} }, true);
    if (!state.floating)
    {
        m_hidden[Index(state.side)] = false;
    }
    if (fresh)
    {
        pane->Show(state.floating);
    }
    Remember(*pane);
    Notify(DockNotify::Changed, id);
    return content;
}

void DockManager::Close(int id)
{
    Tool* tool = Find(id);
    if (tool == nullptr)
    {
        return;
    }
    Notify(DockNotify::Closing, id);
    tool = Find(id);  // the host may have changed the list
    if (tool == nullptr)
    {
        return;
    }
    const HWND content = tool->content;
    const bool hadFocus = Within(content, GetFocus());
    std::erase_if(m_closed, [id](const Tool& closed) { return closed.id == id; });
    m_closed.push_back(*tool);
    std::erase_if(m_tools, [id](const Tool& open) { return open.id == id; });

    if (DockPane* pane = PaneOf(content))
    {
        pane->TakePage(content);
        DestroyWindow(content);
        DropIfEmpty(*pane);
    }
    else
    {
        DestroyWindow(content);
    }
    Notify(DockNotify::Layout, 0);
    if (hadFocus)
    {
        SetForegroundWindow(m_host);
        SetFocus(m_host);  // the text, see MainWindow's WM_SETFOCUS
    }
}

void DockManager::Activate(int id)
{
    const Tool* tool = Find(id);
    DockPane* pane = tool != nullptr ? PaneOf(tool->content) : nullptr;
    if (pane == nullptr)
    {
        return;
    }
    pane->ActivatePage(tool->content);
    if (pane->Floating())
    {
        if (IsIconic(pane->Frame()))
        {
            ShowWindow(pane->Frame(), SW_RESTORE);
        }
        SetForegroundWindow(pane->Frame());
    }
    else if (!SideShown(pane->Side()))
    {
        ShowSide(pane->Side(), true);
    }
}

void DockManager::Dock(int id, DockSide side)
{
    const Tool* tool = Find(id);
    if (DockPane* pane = tool != nullptr ? PaneOf(tool->content) : nullptr)
    {
        DockPage(*pane, tool->content, side);
    }
}

void DockManager::Float(int id)
{
    const Tool* tool = Find(id);
    if (DockPane* pane = tool != nullptr ? PaneOf(tool->content) : nullptr)
    {
        FloatPage(*pane, tool->content);
    }
}

// ---------------------------------------------------------------------------- edges, layout

void DockManager::ShowSide(DockSide side, bool show)
{
    m_hidden[Index(side)] = !show;
    if (DockPane* pane = Docked(side))
    {
        if (show)
        {
            pane->Show(false);
            Notify(DockNotify::Changed, 0);
            SetFocus(pane->ActivePage());
            return;
        }
        if (pane->Contains(GetFocus()))
        {
            SetFocus(m_host);
        }
        pane->Hide();
    }
    Notify(DockNotify::Changed, 0);
}

RECT DockManager::Layout(RECT area)
{
    for (const DockSide side : kLayoutOrder)
    {
        DockPane* pane = Docked(side);
        if (pane == nullptr || pane->PageCount() == 0)
        {
            continue;
        }
        if (!SideShown(side))
        {
            pane->Hide();
            continue;
        }
        if (!HasVisibleStyle(pane->Handle()))
        {
            pane->Show(false);
        }
        area = pane->Place(area);
    }
    return area;
}

void DockManager::ApplyTheme()
{
    for (DockPane* pane : Panes())
    {
        pane->ApplyTheme();
    }
}

void DockManager::UpdateFonts()
{
    for (DockPane* pane : Panes())
    {
        pane->UpdateFonts();
    }
}

void DockManager::Broadcast(UINT message, WPARAM wParam, LPARAM lParam) const
{
    for (const Tool& tool : m_tools)
    {
        SendMessageW(tool.content, message, wParam, lParam);
    }
}

// ---------------------------------------------------------------------------- from the panes

void DockManager::DockPage(DockPane& pane, HWND content, DockSide side)
{
    m_hidden[Index(side)] = false;
    DockPane* target = Docked(side);
    if (target == &pane || (target == nullptr && pane.PageCount() == 1))
    {
        // The pane goes as it is.
        pane.ActivatePage(content);
        pane.DockTo(side, true);  // tells PaneChanged
        return;
    }
    const Tool* tool = FindContent(content);
    if (tool == nullptr)
    {
        return;
    }
    if (target == nullptr)
    {
        // A pane of its own at that edge.
        target = NewPane(side, tool->state.side == side && !tool->state.floating ? tool->state.size : 0, tool->state.window);
        if (target == nullptr)
        {
            return;
        }
        MovePage(pane, content, *target);  // pane may be gone now
        target->Show(false);
    }
    else
    {
        // Another tab of the pane there.
        MovePage(pane, content, *target);
        target->ActivatePage(content);
    }
    Remember(*target);
    Notify(DockNotify::Changed, 0);
    SetForegroundWindow(m_host);
    SetFocus(content);
}

void DockManager::FloatPage(DockPane& pane, HWND content)
{
    if (pane.PageCount() == 1)
    {
        pane.Float();  // tells PaneChanged
        return;
    }
    const Tool* tool = FindContent(content);
    if (tool == nullptr)
    {
        return;
    }
    DockPane* floating = NewPane(pane.Side(), pane.Size(), tool->state.window);
    if (floating == nullptr)
    {
        return;
    }
    MovePage(pane, content, *floating);
    floating->Show(true);
    Remember(*floating);
    Notify(DockNotify::Changed, 0);
}

void DockManager::DockGroup(DockPane& pane, DockSide side)
{
    m_hidden[Index(side)] = false;
    DockPane* target = Docked(side);
    if (target == nullptr || target == &pane)
    {
        pane.DockTo(side, false);  // tells PaneChanged
        return;
    }
    // All pages become tabs of the pane there; the last one takes the floating window along.
    const HWND active = pane.ActivePage();
    std::vector<HWND> contents;
    for (std::size_t index = 0; index < pane.PageCount(); ++index)
    {
        contents.push_back(pane.PageContent(index));
    }
    for (const HWND content : contents)
    {
        MovePage(pane, content, *target);  // the last one destroys pane
    }
    target->ActivatePage(active);
    Remember(*target);
    Notify(DockNotify::Changed, 0);
    SetForegroundWindow(m_host);
    SetFocus(active);
    LOG_MESSAGE(Debug, L"Floating pane joined a docked one");
}

void DockManager::TearOffPage(DockPane& pane, HWND content, POINT cursor)
{
    if (pane.PageCount() == 1)
    {
        pane.TearOff(cursor, {});
        return;
    }
    const Tool* tool = FindContent(content);
    if (tool == nullptr)
    {
        return;
    }
    RECT outer{};
    GetWindowRect(pane.Outer(), &outer);
    const SIZE size{ outer.right - outer.left, outer.bottom - outer.top };
    DockPane* floating = NewPane(pane.Side(), pane.Size(), tool->state.window);
    if (floating == nullptr)
    {
        return;
    }
    MovePage(pane, content, *floating);
    Notify(DockNotify::Layout, 0);
    floating->TearOff(cursor, size);  // follows the mouse until the button is released
}

void DockManager::ClosePage(HWND content)
{
    if (const Tool* tool = FindContent(content))
    {
        Close(tool->id);
    }
}

void DockManager::ClosePane(DockPane& pane)
{
    std::vector<int> ids;
    for (std::size_t index = 0; index < pane.PageCount(); ++index)
    {
        if (const Tool* tool = FindContent(pane.PageContent(index)))
        {
            ids.push_back(tool->id);
        }
    }
    if (ids.empty())
    {
        DropIfEmpty(pane);
        return;
    }
    for (const int id : ids)
    {
        Close(id);  // the last one destroys the pane
    }
}

void DockManager::PaneChanged(DockPane& pane, bool save)
{
    if (save)
    {
        Remember(pane);
    }
    Notify(save ? DockNotify::Changed : DockNotify::Layout, 0);
}
