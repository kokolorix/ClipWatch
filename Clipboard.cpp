/**
 * @file Clipboard.cpp
 * @brief Implementation of the clipboard helpers.
 */

#include "pch.h"
#include "Clipboard.h"
#include <cstring>
#include <utility>

namespace
{
    /// Attempts to open the clipboard for writing.
    constexpr int kOpenAttempts = 10;

    /// Pause between two attempts, in milliseconds.
    constexpr DWORD kOpenDelay = 10;

    /// @brief Opens the clipboard, retrying for a moment if another
    ///        application holds it.
    bool OpenClipboardWithRetry(HWND hWnd)
    {
        for (int attempt = 0; attempt < kOpenAttempts; ++attempt)
        {
            if (OpenClipboard(hWnd))
            {
                return true;
            }
            Sleep(kOpenDelay);
        }
        return false;
    }

    /// @brief Copies text into a movable global block with terminating zero.
    HGLOBAL CreateTextBlock(std::wstring_view text)
    {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
        if (memory == nullptr)
        {
            return nullptr;
        }

        auto* buffer = static_cast<wchar_t*>(GlobalLock(memory));
        if (buffer == nullptr)
        {
            GlobalFree(memory);
            return nullptr;
        }
        if (!text.empty())
        {
            std::memcpy(buffer, text.data(), text.size() * sizeof(wchar_t));
        }
        buffer[text.size()] = L'\0';
        GlobalUnlock(memory);
        return memory;
    }

    /// @brief Hands a block to the clipboard, or frees it if that fails.
    bool Place(UINT format, HGLOBAL memory)
    {
        if (memory == nullptr)
        {
            return false;
        }
        // The clipboard owns the block once this succeeds.
        if (SetClipboardData(format, memory) == nullptr)
        {
            GlobalFree(memory);
            return false;
        }
        return true;
    }
}

std::wstring GetClipboardTextContent()
{
    std::wstring text;

    if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
    {
        return text;
    }

    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData != nullptr)
    {
        LPCWSTR pszText = static_cast<LPCWSTR>(GlobalLock(hData));
        if (pszText != nullptr)
        {
            text = pszText;
            GlobalUnlock(hData);
        }
    }

    return text;
}

std::wstring ListClipboardFormats()
{
    static constexpr std::pair<UINT, const wchar_t*> kStandard[] = {
        { CF_TEXT, L"CF_TEXT" }, { CF_BITMAP, L"CF_BITMAP" }, { CF_METAFILEPICT, L"CF_METAFILEPICT" },
        { CF_SYLK, L"CF_SYLK" }, { CF_DIF, L"CF_DIF" }, { CF_TIFF, L"CF_TIFF" },
        { CF_OEMTEXT, L"CF_OEMTEXT" }, { CF_DIB, L"CF_DIB" }, { CF_PALETTE, L"CF_PALETTE" },
        { CF_PENDATA, L"CF_PENDATA" }, { CF_RIFF, L"CF_RIFF" }, { CF_WAVE, L"CF_WAVE" },
        { CF_UNICODETEXT, L"CF_UNICODETEXT" }, { CF_ENHMETAFILE, L"CF_ENHMETAFILE" },
        { CF_HDROP, L"CF_HDROP" }, { CF_LOCALE, L"CF_LOCALE" }, { CF_DIBV5, L"CF_DIBV5" },
    };

    std::wstring list;
    for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format))
    {
        std::wstring name;
        for (const auto& [id, standard] : kStandard)
        {
            if (id == format)
            {
                name = standard;
            }
        }
        if (name.empty())
        {
            wchar_t buffer[128]{};
            name = GetClipboardFormatNameW(format, buffer, ARRAYSIZE(buffer)) > 0 ? buffer : L"?";
        }

        if (!list.empty())
        {
            list += L", ";
        }
        list += name + L" (" + std::to_wstring(format) + L")";
    }
    return list.empty() ? L"(empty)" : list;
}

std::wstring DescribeClipboardBlocker()
{
    HWND holder = GetOpenClipboardWindow();
    if (holder == nullptr)
    {
        return L"no window holds the clipboard";
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(holder, &processId);

    std::wstring name = L"unknown process";
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId))
    {
        wchar_t path[MAX_PATH]{};
        DWORD length = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(process, 0, path, &length))
        {
            name = path;
            if (const auto slash = name.find_last_of(L'\\'); slash != std::wstring::npos)
            {
                name.erase(0, slash + 1);
            }
        }
        CloseHandle(process);
    }
    return name + L" (PID " + std::to_wstring(processId) + L")";
}

bool SetClipboardContent(HWND hWnd, std::wstring_view text, const ClipboardImage* image)
{
    const bool withImage = image != nullptr && !image->Empty();
    if (text.empty() && !withImage)
    {
        return false;
    }

    if (!OpenClipboardWithRetry(hWnd))
    {
        return false;
    }

    bool succeeded = EmptyClipboard() != FALSE;
    if (succeeded && !text.empty())
    {
        succeeded = Place(CF_UNICODETEXT, CreateTextBlock(text));
    }
    if (succeeded && withImage)
    {
        succeeded = Place(CF_DIB, image->CreatePackedDib());
    }

    CloseClipboard();
    return succeeded;
}

bool SetClipboardTextContent(HWND hWnd, std::wstring_view text)
{
    return SetClipboardContent(hWnd, text, nullptr);
}
