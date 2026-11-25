/**
 * @file Credentials.cpp
 * @brief Implementation of Credentials.
 */

#include "pch.h"
#include "Credentials.h"
#include "Log.h"
#include <wincred.h>

#pragma comment(lib, "Advapi32.lib")  // CredReadW, CredWriteW, CredDeleteW

std::optional<std::wstring> Credentials::Read(const wchar_t* target)
{
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target, CRED_TYPE_GENERIC, 0, &credential))
    {
        if (const DWORD error = GetLastError(); error != ERROR_NOT_FOUND)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Credential could not be read",
                                 std::wstring(target) + L", GetLastError: " + std::to_wstring(error));
        }
        return std::nullopt;
    }

    std::wstring value(reinterpret_cast<const wchar_t*>(credential->CredentialBlob),
                       credential->CredentialBlobSize / sizeof(wchar_t));
    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    CredFree(credential);
    return value;
}

bool Credentials::Write(const wchar_t* target, const std::wstring& value)
{
    if (value.empty())
    {
        if (CredDeleteW(target, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND)
        {
            return true;
        }
        LOG_DETAILED_MESSAGE(Warning, L"Credential could not be deleted",
                             std::wstring(target) + L", GetLastError: " + std::to_wstring(GetLastError()));
        return false;
    }

    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target);
    credential.CredentialBlobSize = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<wchar_t*>(value.data()));
    // Per machine: another machine may sync from another folder or link.
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<LPWSTR>(L"ClipWatch");
    if (!CredWriteW(&credential, 0))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Credential could not be stored",
                             std::wstring(target) + L", GetLastError: " + std::to_wstring(GetLastError()));
        return false;
    }
    return true;
}
