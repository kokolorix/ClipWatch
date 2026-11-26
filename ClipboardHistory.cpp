/**
 * @file ClipboardHistory.cpp
 * @brief Back and forward through the clipboard history of Windows (Win+V).
 */

#include "pch.h"
#include "ClipboardHistory.h"
#include "Log.h"

// winrt/base.h needs IUnknown, which WIN32_LEAN_AND_MEAN leaves out.
#include <unknwn.h>
#include <shellapi.h>

#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <format>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    using winrt::Windows::ApplicationModel::DataTransfer::Clipboard;
    using winrt::Windows::ApplicationModel::DataTransfer::ClipboardHistoryItem;
    using winrt::Windows::ApplicationModel::DataTransfer::ClipboardHistoryItemsResultStatus;
    using winrt::Windows::ApplicationModel::DataTransfer::SetHistoryItemAsContentStatus;
    using ClipboardHistory::Result;
    using ClipboardHistory::Status;

    /**
     * @brief Clipboard changes this long after a step count as caused by it.
     *
     * Windows puts the entry on the clipboard from its own process, so the
     * change cannot be told apart by its owner; and it may arrive in more
     * than one @c WM_CLIPBOARDUPDATE. A copy by the user within this time is
     * still noticed at the next step, as an entry the series does not know.
     */
    constexpr ULONGLONG kOwnChangeTime = 1500;

    /// The history as it was at the first step of the series, newest first.
    std::vector<ClipboardHistoryItem> s_items;

    /// Index in s_items of the entry on the clipboard; 0 = newest.
    std::size_t s_cursor = 0;

    /// A change from elsewhere happened: the next step starts a new series.
    bool s_external = true;

    /// GetTickCount64 when the last step put an entry on the clipboard; 0: never.
    ULONGLONG s_lastSet = 0;

    /// Steps requested but not done yet; positive: older.
    int s_pending = 0;

    /// A step is running; further ones only add to s_pending.
    bool s_busy = false;

    /// Gets the result of the steps running now.
    ClipboardHistory::Callback s_done;

    [[nodiscard]] bool Contains(const std::vector<ClipboardHistoryItem>& items, const winrt::hstring& id)
    {
        return std::any_of(items.begin(), items.end(),
                           [&id](const ClipboardHistoryItem& item) { return item.Id() == id; });
    }

    /**
     * @brief Brings the series up to date with the history as it is now.
     *
     * A new entry (copied since), or a change from elsewhere, starts a new
     * series at the newest entry. Otherwise the order of the series stays,
     * only entries deleted meanwhile drop out.
     */
    void Synchronize(std::vector<ClipboardHistoryItem> current)
    {
        bool fresh = s_external || s_items.empty();
        for (const ClipboardHistoryItem& item : current)
        {
            if (fresh)
            {
                break;
            }
            fresh = !Contains(s_items, item.Id());
        }

        if (fresh)
        {
            s_items = std::move(current);
            s_cursor = 0;
            s_external = false;
            return;
        }

        const winrt::hstring cursorId = s_cursor < s_items.size() ? s_items[s_cursor].Id() : winrt::hstring();
        std::erase_if(s_items, [&current](const ClipboardHistoryItem& item) { return !Contains(current, item.Id()); });
        const auto found = std::find_if(s_items.begin(), s_items.end(),
                                        [&cursorId](const ClipboardHistoryItem& item) { return item.Id() == cursorId; });
        s_cursor = found != s_items.end() ? static_cast<std::size_t>(found - s_items.begin())
                                          : std::min(s_cursor, s_items.empty() ? 0 : s_items.size() - 1);
    }

    /**
     * @brief Moves the cursor by @p steps and puts that entry on the clipboard.
     *
     * An entry deleted meanwhile is skipped in the same direction.
     */
    [[nodiscard]] Result Apply(int steps)
    {
        Result result;
        while (!s_items.empty())
        {
            const std::ptrdiff_t last = static_cast<std::ptrdiff_t>(s_items.size()) - 1;
            const std::ptrdiff_t target = std::clamp(static_cast<std::ptrdiff_t>(s_cursor) + steps,
                                                     std::ptrdiff_t{ 0 }, last);
            result.count = s_items.size();
            if (static_cast<std::size_t>(target) == s_cursor)
            {
                result.status = Status::AtEnd;
                result.position = s_cursor + 1;
                return result;
            }

            const ClipboardHistoryItem item = s_items[static_cast<std::size_t>(target)];
            // Also before: the call may dispatch the WM_CLIPBOARDUPDATE it causes.
            s_lastSet = GetTickCount64();
            switch (Clipboard::SetHistoryItemAsContent(item))
            {
            case SetHistoryItemAsContentStatus::Success:
                s_cursor = static_cast<std::size_t>(target);
                s_lastSet = GetTickCount64();
                result.status = Status::Shown;
                result.position = s_cursor + 1;
                return result;

            case SetHistoryItemAsContentStatus::AccessDenied:
                result.status = Status::AccessDenied;
                return result;

            case SetHistoryItemAsContentStatus::ItemDeleted:
            default:
            {
                // Gone since the list was read: on to the next one in the same direction.
                const std::ptrdiff_t removed = target;
                s_items.erase(s_items.begin() + removed);
                if (static_cast<std::size_t>(removed) < s_cursor)
                {
                    --s_cursor;
                }
                const std::ptrdiff_t next = steps > 0 ? removed : removed - 1;
                steps = static_cast<int>(next - static_cast<std::ptrdiff_t>(s_cursor));
                break;
            }
            }
        }
        result.status = Status::Empty;
        return result;
    }

    /// @brief Status for an exception of the WinRT calls.
    [[nodiscard]] Result FromError(const winrt::hresult_error& error)
    {
        Result result;
        const HRESULT code = error.code();
        if (code == REGDB_E_CLASSNOTREG || code == E_NOINTERFACE || code == E_NOTIMPL)
        {
            result.status = Status::Unsupported;
        }
        else if (code == E_ACCESSDENIED)
        {
            result.status = Status::AccessDenied;
        }
        else
        {
            result.status = Status::Failed;
        }
        result.detail = std::format(L"{} (HRESULT 0x{:08X})", std::wstring_view(error.message()),
                                    static_cast<unsigned>(code));
        return result;
    }

    /// @brief Does the steps in s_pending, then calls s_done.
    winrt::fire_and_forget Run()
    {
        s_busy = true;
        Result result;
        try
        {
            // The UI thread: the state above belongs to it.
            winrt::apartment_context ui;
            while (s_pending != 0)
            {
                const int steps = std::exchange(s_pending, 0);
                if (!Clipboard::IsHistoryEnabled())
                {
                    result = Result{ Status::Disabled };
                    s_pending = 0;
                    break;
                }

                const auto history = co_await Clipboard::GetHistoryItemsAsync();
                co_await ui;
                if (history.Status() == ClipboardHistoryItemsResultStatus::ClipboardHistoryDisabled)
                {
                    result = Result{ Status::Disabled };
                    s_pending = 0;
                    break;
                }
                if (history.Status() == ClipboardHistoryItemsResultStatus::AccessDenied)
                {
                    result = Result{ Status::AccessDenied };
                    s_pending = 0;
                    break;
                }

                const auto items = history.Items();
                Synchronize(std::vector<ClipboardHistoryItem>(begin(items), end(items)));
                result = Apply(steps);
                if (result.status != Status::Shown && result.status != Status::AtEnd)
                {
                    s_pending = 0;
                    break;
                }
            }
        }
        catch (const winrt::hresult_error& error)
        {
            result = FromError(error);
            s_pending = 0;
        }
        catch (const std::exception& error)
        {
            result = Result{ Status::Failed };
            result.detail = std::wstring(error.what(), error.what() + std::strlen(error.what()));
            s_pending = 0;
        }

        s_busy = false;
        if (const ClipboardHistory::Callback done = std::exchange(s_done, nullptr))
        {
            done(result);
        }
    }
}

namespace ClipboardHistory
{
    void Step(int steps, Callback done)
    {
        if (steps == 0)
        {
            return;
        }
        s_pending += steps;
        s_done = std::move(done);
        if (!s_busy)
        {
            Run();
        }
    }

    bool NoteClipboardChange()
    {
        const bool own = s_lastSet != 0 && GetTickCount64() - s_lastSet <= kOwnChangeTime;
        if (!own)
        {
            s_external = true;
        }
        return own;
    }

    bool IsEnabled() noexcept
    {
        try
        {
            return Clipboard::IsHistoryEnabled();
        }
        catch (...)
        {
            return false;
        }
    }

    void OpenSettings(HWND owner)
    {
        const HINSTANCE result = ShellExecuteW(owner, L"open", L"ms-settings:clipboard", nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Clipboard settings could not be opened",
                                 L"ShellExecute: " + std::to_wstring(reinterpret_cast<INT_PTR>(result)));
        }
    }
}
