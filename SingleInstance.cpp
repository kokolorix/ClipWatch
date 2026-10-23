/**
 * @file SingleInstance.cpp
 * @brief Implementation of the single instance detection.
 */

#include "pch.h"
#include "SingleInstance.h"
#include "TrayIcon.h"

namespace
{
    /// Session-local, so other users on the same machine have their own instance.
    constexpr wchar_t kMutexName[] = L"Local\\ClipWatch.Instance.{6F3C2A9E-5B1D-4E7A-9C42-1D8B7E0F3A65}";

    /// Name of the registered activation message.
    constexpr wchar_t kActivateMessageName[] = L"ClipWatch.ActivateInstance.{6F3C2A9E-5B1D-4E7A-9C42-1D8B7E0F3A65}";

    /// How long to wait for the tray window of an instance that is just starting.
    constexpr DWORD kWaitForWindowMs = 5000;
    constexpr DWORD kPollIntervalMs = 100;

    HANDLE g_mutex = nullptr;
}

bool SingleInstance::Register()
{
    if (g_mutex != nullptr)
    {
        return true;
    }

    g_mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (g_mutex == nullptr)
    {
        // E.g. ERROR_ACCESS_DENIED: the mutex exists, but belongs to an elevated instance.
        return GetLastError() != ERROR_ACCESS_DENIED;
    }
    return GetLastError() != ERROR_ALREADY_EXISTS;
}

void SingleInstance::Unregister() noexcept
{
    if (g_mutex != nullptr)
    {
        CloseHandle(g_mutex);
        g_mutex = nullptr;
    }
}

UINT SingleInstance::ActivateMessage() noexcept
{
    static const UINT message = RegisterWindowMessageW(kActivateMessageName);
    return message;
}

bool SingleInstance::ActivateRunning()
{
    const UINT message = ActivateMessage();
    if (message == 0)
    {
        return false;
    }

    for (DWORD waited = 0;; waited += kPollIntervalMs)
    {
        if (HWND target = FindWindowW(TrayIcon::kClassName, nullptr))
        {
            // This process was just started by the user and may pass the
            // foreground on, so the other one may bring its window to the front.
            DWORD processId = 0;
            GetWindowThreadProcessId(target, &processId);
            if (processId != 0)
            {
                AllowSetForegroundWindow(processId);
            }
            return PostMessageW(target, message, 0, 0) != FALSE;
        }
        if (waited >= kWaitForWindowMs)
        {
            return false;
        }
        Sleep(kPollIntervalMs);
    }
}
