/**
 * @file Credentials.h
 * @brief Small secrets of this machine in the Windows Credential Manager.
 *
 * Values are kept as generic credentials of the current user with
 * persistence @c CRED_PERSIST_LOCAL_MACHINE: they stay on this machine and
 * do not roam with the profile, so each machine has its own value. They show
 * in Control Panel > Credential Manager > Windows Credentials under the
 * given target name, e.g. "ClipWatch/Update source".
 *
 * The text is stored as UTF-16 without a terminating zero.
 */

#pragma once

#include <optional>
#include <string>

namespace Credentials
{
    /// @brief The stored value of @p target, or @c std::nullopt if there is none.
    [[nodiscard]] std::optional<std::wstring> Read(const wchar_t* target);

    /**
     * @brief Stores @p value under @p target; an empty value deletes the credential.
     *
     * @return @c true on success; deleting a credential that does not exist succeeds too.
     */
    bool Write(const wchar_t* target, const std::wstring& value);
}
