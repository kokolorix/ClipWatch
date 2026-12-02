/**
 * @file Updater.cpp
 * @brief Implementation of Updater.
 */

#include "pch.h"
#include "Updater.h"
#include "ClipWatch.h"
#include "CodeStyles.h"
#include "Credentials.h"
#include "Json.h"
#include "Log.h"
#include "MainWindow.h"
#include "Theme.h"
#include "TrayIcon.h"
#include "Version.h"
#include <bcrypt.h>
#include <commctrl.h>
#include <winhttp.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "Bcrypt.lib")   // SHA-256
#pragma comment(lib, "Version.lib")  // GetFileVersionInfoW
#pragma comment(lib, "Winhttp.lib")

namespace fs = std::filesystem;

namespace
{
    /// Name of the generic credential with the update source of this machine.
    constexpr wchar_t kCredentialName[] = L"ClipWatch/Update source";

    constexpr wchar_t kWindowClass[] = L"CLIPWATCH_UPDATER";

    /// Posted to the hidden window by a check; @c lParam is a CheckResult the receiver deletes.
    constexpr UINT WM_UPDATER_CHECKED = WM_APP + 70;
    /// Posted to the hidden window by an update; @c lParam is an InstallResult the receiver deletes.
    constexpr UINT WM_UPDATER_INSTALLED = WM_APP + 71;
    /// Sent to the open dialog when the state changed.
    constexpr UINT WM_UPDATER_CHANGED = WM_APP + 72;
    /// Posted to the hidden window to restart once the dialog has closed; @c wParam is the expected link time.
    constexpr UINT WM_UPDATER_RESTART = WM_APP + 73;

    constexpr UINT_PTR kCheckTimer = 1;
    constexpr UINT kFirstCheckDelayMs = 20 * 1000;
    constexpr UINT kFolderIntervalMs = 10 * 60 * 1000;
    constexpr UINT kLinkIntervalMs = 60 * 60 * 1000;

    /// Upper bounds of what is downloaded: a marker is a few hundred bytes, the executable a few MB.
    constexpr std::size_t kMarkerLimit = 64 * 1024;
    constexpr std::size_t kExeLimit = 256 * 1024 * 1024;

    /// Subfolder of the deploy folder for this build, as $(Platform) names it.
    constexpr wchar_t kPlatform[] =
#if defined(_M_ARM64)
        L"ARM64";
#elif defined(_M_X64)
        L"x64";
#else
        L"Win32";
#endif

    /// Where the new build is: resolved from the source by a check, used by the update.
    struct Location
    {
        enum class Kind
        {
            None,
            Folder,  ///< A folder on this machine, maybe on pCloud Drive.
            PCloud,  ///< A pCloud public link.
            Url,     ///< Any other https URL of a marker.
        };
        Kind kind = Kind::None;
        fs::path exePath;          ///< Folder: the executable.
        std::wstring apiHost;      ///< PCloud: api.pcloud.com or eapi.pcloud.com, whichever knows the link.
        std::wstring code;         ///< PCloud: the code of the link.
        std::uint64_t exeFileId = 0;  ///< PCloud: file id of the executable in a folder link; 0 if none.
        std::wstring exeUrl;       ///< Url: the executable next to the marker.
    };

    struct CheckResult
    {
        std::wstring source;
        bool interactive = false;  ///< Asked for in the dialog: no balloon, the dialog shows it.
        bool ok = false;
        std::wstring error;
        BuildInfo info;
        Location location;
    };

    struct InstallResult
    {
        bool ok = false;
        std::wstring error;
        std::uint32_t linkTime = 0;  ///< The build the restart has to come up with.
    };

    enum class Status
    {
        Idle,
        Checking,
        UpToDate,
        Available,
        Failed,
        Installing,
    };

    struct State
    {
        Status status = Status::Idle;
        BuildInfo available;   ///< Available: the newer build; UpToDate: what the source has.
        Location location;     ///< Of the last successful check.
        std::wstring message;  ///< Failed: why.
    };

    HWND g_window = nullptr;
    HWND g_dialog = nullptr;
    State g_state;
    bool g_busy = false;                ///< A check or an update runs.
    bool g_stopped = false;
    std::uint32_t g_notifiedLinkTime = 0;  ///< Build the balloon reported; reported once.

    // --- Helpers --------------------------------------------------------------

    [[nodiscard]] std::wstring Trimmed(std::wstring text)
    {
        const auto notSpace = [](wchar_t c) { return !std::iswspace(c); };
        text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
        text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
        // A path copied from Explorer comes in quotes.
        if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        {
            text = text.substr(1, text.size() - 2);
        }
        return text;
    }

    [[nodiscard]] bool StartsWithNoCase(std::wstring_view text, std::wstring_view prefix) noexcept
    {
        return text.size() >= prefix.size() && _wcsnicmp(text.data(), prefix.data(), prefix.size()) == 0;
    }

    [[nodiscard]] bool EqualsNoCase(std::wstring_view a, std::wstring_view b) noexcept
    {
        return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0;
    }

    [[nodiscard]] std::wstring SystemErrorText(DWORD error)
    {
        wchar_t* buffer = nullptr;
        const HMODULE winhttp = GetModuleHandleW(L"winhttp.dll");
        const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                                FORMAT_MESSAGE_IGNORE_INSERTS |
                                                (winhttp != nullptr ? FORMAT_MESSAGE_FROM_HMODULE : 0),
                                            winhttp, error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
        std::wstring text = length > 0 ? Trimmed(std::wstring(buffer, length)) : std::wstring();
        LocalFree(buffer);
        return text.empty() ? L"Error " + std::to_wstring(error) : text + L" (" + std::to_wstring(error) + L")";
    }

    [[nodiscard]] fs::path OwnExePath()
    {
        std::wstring path(MAX_PATH, L'\0');
        for (;;)
        {
            const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
            if (length == 0)
            {
                return {};
            }
            if (length < path.size())
            {
                path.resize(length);
                return path;
            }
            path.resize(path.size() * 2);
        }
    }

    /// @brief "25.11.2026 01:10" in local time, the way Windows formats dates for the user.
    [[nodiscard]] std::wstring FormatLinkTime(std::uint32_t linkTime)
    {
        if (linkTime == 0)
        {
            return L"unknown";
        }
        // Seconds since 1970 to 100 ns since 1601.
        const ULONGLONG ticks = (static_cast<ULONGLONG>(linkTime) + 11644473600ULL) * 10000000ULL;
        FILETIME utc{ static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32) };
        FILETIME local{};
        SYSTEMTIME time{};
        if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &time))
        {
            return L"unknown";
        }
        wchar_t date[64]{};
        wchar_t clock[32]{};
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &time, nullptr, date, ARRAYSIZE(date), nullptr);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &time, nullptr, clock, ARRAYSIZE(clock));
        return std::wstring(date) + L" " + clock;
    }

    /// @brief TimeDateStamp of the PE header in @p data, or 0.
    [[nodiscard]] std::uint32_t LinkTimeOfImage(const BYTE* data, std::size_t size) noexcept
    {
        if (size < sizeof(IMAGE_DOS_HEADER))
        {
            return 0;
        }
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(data);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
            static_cast<std::size_t>(dos->e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > size)
        {
            return 0;
        }
        const BYTE* nt = data + dos->e_lfanew;
        if (*reinterpret_cast<const DWORD*>(nt) != IMAGE_NT_SIGNATURE)
        {
            return 0;
        }
        return reinterpret_cast<const IMAGE_FILE_HEADER*>(nt + sizeof(DWORD))->TimeDateStamp;
    }

    /// @brief The link time of the running image, from memory: what was loaded, whatever the file is now.
    [[nodiscard]] std::uint32_t OwnLinkTime() noexcept
    {
        const auto* base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
        // The headers of a loaded image are at least a page.
        return base != nullptr ? LinkTimeOfImage(base, 4096) : 0;
    }

    /// @brief The link time in the header of an executable file, or 0.
    [[nodiscard]] std::uint32_t LinkTimeOfFile(const fs::path& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return 0;
        }
        BYTE header[4096]{};
        DWORD read = 0;
        const BOOL ok = ReadFile(file, header, sizeof(header), &read, nullptr);
        CloseHandle(file);
        return ok ? LinkTimeOfImage(header, read) : 0;
    }

    /// @brief The build of an executable without a marker: link time, version and FileDescription.
    [[nodiscard]] std::optional<BuildInfo> BuildInfoOfFile(const fs::path& path)
    {
        BuildInfo info;
        info.linkTime = LinkTimeOfFile(path);
        if (info.linkTime == 0)
        {
            return std::nullopt;
        }
        info.file = path.filename().wstring();
        std::error_code error;
        info.size = fs::file_size(path, error);

        DWORD handle = 0;
        const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
        std::vector<BYTE> data(size);
        if (size != 0 && GetFileVersionInfoW(path.c_str(), 0, size, data.data()))
        {
            VS_FIXEDFILEINFO* fixed = nullptr;
            UINT length = 0;
            if (VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&fixed), &length) && fixed != nullptr)
            {
                info.version = std::to_wstring(HIWORD(fixed->dwFileVersionMS)) + L"." +
                               std::to_wstring(LOWORD(fixed->dwFileVersionMS)) + L"." +
                               std::to_wstring(HIWORD(fixed->dwFileVersionLS)) + L"." +
                               std::to_wstring(LOWORD(fixed->dwFileVersionLS));
                info.dirty = (fixed->dwFileFlags & VS_FF_PRIVATEBUILD) != 0;
            }
            // "ClipWatch - <branch>: <commit>[ (dirty)]", see ClipWatch.rc.
            wchar_t* text = nullptr;
            if (VerQueryValueW(data.data(), L"\\StringFileInfo\\040904b0\\FileDescription",
                               reinterpret_cast<void**>(&text), &length) &&
                text != nullptr)
            {
                std::wstring description(text);
                if (const std::size_t dash = description.find(L" - "); dash != std::wstring::npos)
                {
                    description.erase(0, dash + 3);
                }
                if (const std::size_t dirty = description.find(L" (dirty)"); dirty != std::wstring::npos)
                {
                    description.erase(dirty);
                }
                if (const std::size_t colon = description.rfind(L": "); colon != std::wstring::npos)
                {
                    info.branch = description.substr(0, colon);
                    info.commit = description.substr(colon + 2);
                }
            }
        }
        if (info.version.empty())
        {
            info.version = L"?";
        }
        return info;
    }

    /// @brief Reads ClipWatch.version.json.
    [[nodiscard]] std::optional<BuildInfo> ParseMarker(std::string_view text, std::wstring& error)
    {
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed || !parsed.value.IsObject())
        {
            error = L"The version marker is no valid JSON" +
                    (parsed.message.empty() ? std::wstring() : L": " + FromUtf8(parsed.message));
            return std::nullopt;
        }
        const Json::Value& root = parsed.value;
        BuildInfo info;
        info.version = FromUtf8(root.GetString("version", "?"));
        info.branch = FromUtf8(root.GetString("branch", ""));
        info.commit = FromUtf8(root.GetString("commit", ""));
        info.dirty = root.GetBoolean("dirty", false);
        const double linkTime = root.GetNumber("linkTime", 0);
        info.linkTime = linkTime > 0 && linkTime < 4294967296.0 ? static_cast<std::uint32_t>(linkTime) : 0;
        info.file = FromUtf8(root.GetString("file", "ClipWatch.exe"));
        const double size = root.GetNumber("size", 0);
        info.size = size > 0 ? static_cast<std::uint64_t>(size) : 0;
        info.sha256 = root.GetString("sha256", "");
        std::transform(info.sha256.begin(), info.sha256.end(), info.sha256.begin(),
                       [](char c) { return static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c); });
        if (info.linkTime == 0)
        {
            error = L"The version marker has no link time.";
            return std::nullopt;
        }
        // Only a name: a marker must not point the update anywhere else.
        if (info.file.empty() || info.file.find_first_of(L"\\/:") != std::wstring::npos)
        {
            info.file = L"ClipWatch.exe";
        }
        return info;
    }

    [[nodiscard]] std::optional<std::string> ReadSmallFile(const fs::path& path, std::size_t limit)
    {
        std::ifstream stream(path, std::ios::binary);
        if (!stream)
        {
            return std::nullopt;
        }
        std::string text(limit, '\0');
        stream.read(text.data(), static_cast<std::streamsize>(limit));
        text.resize(static_cast<std::size_t>(stream.gcount()));
        return text;
    }

    [[nodiscard]] std::string Sha256Hex(const BYTE* data, std::size_t size)
    {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
        {
            return {};
        }
        BYTE digest[32]{};
        const NTSTATUS status = BCryptHash(algorithm, nullptr, 0, const_cast<PUCHAR>(data),
                                           static_cast<ULONG>(size), digest, sizeof(digest));
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (!BCRYPT_SUCCESS(status))
        {
            return {};
        }
        static constexpr char kHex[] = "0123456789abcdef";
        std::string text;
        for (const BYTE byte : digest)
        {
            text += kHex[byte >> 4];
            text += kHex[byte & 0x0F];
        }
        return text;
    }

    // --- HTTP -----------------------------------------------------------------

    /// @brief Closes a WinHTTP handle on scope exit.
    struct HttpHandle
    {
        HINTERNET handle = nullptr;
        explicit HttpHandle(HINTERNET value) noexcept : handle(value) {}
        HttpHandle(const HttpHandle&) = delete;
        HttpHandle& operator=(const HttpHandle&) = delete;
        ~HttpHandle()
        {
            if (handle != nullptr)
            {
                WinHttpCloseHandle(handle);
            }
        }
    };

    /// @brief GET of an https URL; follows redirects. @return @c false with @p error set on failure or if not 200.
    bool HttpGet(const std::wstring& url, std::string& body, std::size_t limit, std::wstring& error)
    {
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwHostNameLength = static_cast<DWORD>(-1);
        parts.dwUrlPathLength = static_cast<DWORD>(-1);
        parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
        {
            error = L"Not an https URL: " + url;
            return false;
        }
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

        HINTERNET opened = WinHttpOpen(L"ClipWatch", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0);
        if (opened == nullptr)
        {
            // Before Windows 8.1 there is no automatic proxy.
            opened = WinHttpOpen(L"ClipWatch", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0);
        }
        const HttpHandle session(opened);
        if (session.handle == nullptr)
        {
            error = L"WinHTTP: " + SystemErrorText(GetLastError());
            return false;
        }
        WinHttpSetTimeouts(session.handle, 15000, 15000, 15000, 60000);

        const HttpHandle connection(WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0));
        if (connection.handle == nullptr)
        {
            error = L"Connecting to " + host + L": " + SystemErrorText(GetLastError());
            return false;
        }
        const HttpHandle request(WinHttpOpenRequest(connection.handle, L"GET", path.c_str(), nullptr,
                                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                    WINHTTP_FLAG_SECURE));
        if (request.handle == nullptr ||
            !WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.handle, nullptr))
        {
            error = host + L": " + SystemErrorText(GetLastError());
            return false;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);

        body.clear();
        for (;;)
        {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request.handle, &available))
            {
                error = host + L": " + SystemErrorText(GetLastError());
                return false;
            }
            if (available == 0)
            {
                break;
            }
            if (body.size() + available > limit)
            {
                error = host + L": the answer is larger than expected.";
                return false;
            }
            const std::size_t offset = body.size();
            body.resize(offset + available);
            DWORD read = 0;
            if (!WinHttpReadData(request.handle, body.data() + offset, available, &read))
            {
                error = host + L": " + SystemErrorText(GetLastError());
                return false;
            }
            body.resize(offset + read);
        }

        if (status != 200)
        {
            error = host + L": HTTP " + std::to_wstring(status);
            return false;
        }
        return true;
    }

    // --- pCloud ---------------------------------------------------------------

    /// @brief The value of @c code in a pCloud public link, e.g. https://u.pcloud.link/publink/show?code=XZ...
    [[nodiscard]] std::wstring PCloudCode(const std::wstring& url)
    {
        std::size_t start = url.find(L"?code=");
        if (start == std::wstring::npos)
        {
            start = url.find(L"&code=");
        }
        if (start == std::wstring::npos)
        {
            return {};
        }
        start += 6;
        const std::size_t end = url.find_first_of(L"&#", start);
        std::wstring code = url.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        // A code consists of letters and digits; anything else does not belong in a query.
        if (code.empty() || !std::all_of(code.begin(), code.end(), [](wchar_t c) { return std::iswalnum(c) != 0; }))
        {
            return {};
        }
        return code;
    }

    /// @brief Calls a method of the pCloud API; @c false with @p error unless the answer has result 0.
    bool PCloudCall(const std::wstring& apiHost, const std::wstring& method, Json::Value& answer, std::wstring& error)
    {
        std::string body;
        if (!HttpGet(L"https://" + apiHost + L"/" + method, body, 4 * 1024 * 1024, error))
        {
            return false;
        }
        Json::ParseResult parsed = Json::Parse(body);
        if (!parsed)
        {
            error = apiHost + L": the answer is no JSON.";
            return false;
        }
        if (const int result = parsed.value.GetInt("result", -1); result != 0)
        {
            error = L"pCloud: " + FromUtf8(parsed.value.GetString("error", "error " + std::to_string(result)));
            return false;
        }
        answer = std::move(parsed.value);
        return true;
    }

    /// @brief File id of the file @p name in the contents of a folder, or 0.
    [[nodiscard]] std::uint64_t FindFileId(const Json::Value& folder, std::wstring_view name)
    {
        const Json::Value* contents = folder.Find("contents");
        if (contents == nullptr)
        {
            return 0;
        }
        for (std::size_t i = 0; i < contents->Size(); ++i)
        {
            const Json::Value* entry = contents->At(i);
            if (entry != nullptr && !entry->GetBoolean("isfolder", false) &&
                EqualsNoCase(FromUtf8(entry->GetString("name", "")), name))
            {
                return static_cast<std::uint64_t>(entry->GetNumber("fileid", 0));
            }
        }
        return 0;
    }

    /// @brief The subfolder @p name in the contents of a folder, or @c nullptr.
    [[nodiscard]] const Json::Value* FindFolder(const Json::Value& folder, std::wstring_view name)
    {
        const Json::Value* contents = folder.Find("contents");
        if (contents == nullptr)
        {
            return nullptr;
        }
        for (std::size_t i = 0; i < contents->Size(); ++i)
        {
            const Json::Value* entry = contents->At(i);
            if (entry != nullptr && entry->GetBoolean("isfolder", false) &&
                EqualsNoCase(FromUtf8(entry->GetString("name", "")), name))
            {
                return entry;
            }
        }
        return nullptr;
    }

    /// @brief Downloads a file of a public link: getpublinkdownload names a content server and a path.
    bool PCloudDownload(const Location& location, std::uint64_t fileId, std::string& body, std::size_t limit,
                        std::wstring& error)
    {
        std::wstring method = L"getpublinkdownload?code=" + location.code;
        if (fileId != 0)
        {
            method += L"&fileid=" + std::to_wstring(fileId);
        }
        Json::Value answer;
        if (!PCloudCall(location.apiHost, method, answer, error))
        {
            return false;
        }
        const std::wstring path = FromUtf8(answer.GetString("path", ""));
        const std::wstring host = FromUtf8(answer.GetString("hosts.0", ""));
        if (path.empty() || host.empty())
        {
            error = L"pCloud did not name a download server.";
            return false;
        }
        return HttpGet(L"https://" + host + path, body, limit, error);
    }

    /// @brief Resolves a pCloud public link and reads the marker in it.
    void CheckPCloud(const std::wstring& url, CheckResult& result)
    {
        Location location;
        location.kind = Location::Kind::PCloud;
        location.code = PCloudCode(url);
        if (location.code.empty())
        {
            result.error = L"The link has no code=..., copy it from \"Share link\" in pCloud.";
            return;
        }

        // A link of the EU region (e.pcloud.link) is only known to eapi, one of the US region only to api.
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwHostNameLength = static_cast<DWORD>(-1);
        std::wstring linkHost;
        if (WinHttpCrackUrl(url.c_str(), 0, 0, &parts) && parts.lpszHostName != nullptr)
        {
            linkHost.assign(parts.lpszHostName, parts.dwHostNameLength);
        }
        std::vector<std::wstring> apiHosts = { L"api.pcloud.com", L"eapi.pcloud.com" };
        if (StartsWithNoCase(linkHost, L"e"))
        {
            std::swap(apiHosts[0], apiHosts[1]);
        }

        Json::Value answer;
        std::wstring error;
        bool found = false;
        for (const std::wstring& apiHost : apiHosts)
        {
            std::wstring attempt;
            if (PCloudCall(apiHost, L"showpublink?code=" + location.code, answer, attempt))
            {
                location.apiHost = apiHost;
                found = true;
                break;
            }
            if (error.empty())
            {
                error = attempt;
            }
        }
        if (!found)
        {
            result.error = error;
            return;
        }

        const Json::Value* metadata = answer.Find("metadata");
        if (metadata == nullptr)
        {
            result.error = L"pCloud did not describe the link.";
            return;
        }

        std::uint64_t markerId = 0;
        if (metadata->GetBoolean("isfolder", false))
        {
            // The deploy folder itself, or the folder above it with one subfolder per platform.
            const Json::Value* folder = metadata;
            markerId = FindFileId(*folder, Updater::kMarkerName);
            if (markerId == 0)
            {
                if (const Json::Value* platform = FindFolder(*metadata, kPlatform))
                {
                    folder = platform;
                    markerId = FindFileId(*folder, Updater::kMarkerName);
                }
            }
            if (markerId == 0)
            {
                result.error = std::wstring(L"No ") + Updater::kMarkerName + L" in the shared folder, nor in its " +
                               kPlatform + L" subfolder.";
                return;
            }
            result.location = location;
            std::string marker;
            if (!PCloudDownload(location, markerId, marker, kMarkerLimit, result.error))
            {
                return;
            }
            std::optional<BuildInfo> info = ParseMarker(marker, result.error);
            if (!info)
            {
                return;
            }
            result.location.exeFileId = FindFileId(*folder, info->file);
            result.info = std::move(*info);
            result.ok = true;
            return;
        }

        // A link to the marker alone: enough to tell, not to update.
        if (!EqualsNoCase(FromUtf8(metadata->GetString("name", "")), Updater::kMarkerName))
        {
            result.error = std::wstring(L"The link is for a single file; share the folder with ") +
                           Updater::kMarkerName + L" instead.";
            return;
        }
        std::string marker;
        if (!PCloudDownload(location, 0, marker, kMarkerLimit, result.error))
        {
            return;
        }
        std::optional<BuildInfo> info = ParseMarker(marker, result.error);
        if (!info)
        {
            return;
        }
        result.location = location;
        result.info = std::move(*info);
        result.ok = true;
    }

    // --- Checking -------------------------------------------------------------

    /// @brief Reads the marker of a folder, or the executable in it: the folder itself, then its platform subfolder.
    void CheckFolder(fs::path folder, CheckResult& result)
    {
        std::error_code error;
        if (!fs::is_directory(folder, error))
        {
            // A path to the marker or to the executable itself.
            if (fs::is_regular_file(folder, error))
            {
                folder = folder.parent_path();
            }
            else
            {
                result.error = L"Not found: " + folder.wstring();
                return;
            }
        }

        const fs::path exeName = OwnExePath().filename();
        for (const fs::path& candidate : { folder, folder / kPlatform })
        {
            const fs::path markerPath = candidate / Updater::kMarkerName;
            if (fs::is_regular_file(markerPath, error))
            {
                const std::optional<std::string> text = ReadSmallFile(markerPath, kMarkerLimit);
                if (!text)
                {
                    result.error = L"Cannot read " + markerPath.wstring();
                    return;
                }
                std::optional<BuildInfo> info = ParseMarker(*text, result.error);
                if (!info)
                {
                    return;
                }
                result.location.kind = Location::Kind::Folder;
                result.location.exePath = candidate / info->file;
                result.info = std::move(*info);
                result.ok = true;
                return;
            }

            const fs::path exePath = candidate / exeName;
            if (fs::is_regular_file(exePath, error))
            {
                std::optional<BuildInfo> info = BuildInfoOfFile(exePath);
                if (!info)
                {
                    result.error = L"Cannot read the version of " + exePath.wstring();
                    return;
                }
                result.location.kind = Location::Kind::Folder;
                result.location.exePath = exePath;
                result.info = std::move(*info);
                result.ok = true;
                return;
            }
        }
        result.error = std::wstring(L"Neither ") + Updater::kMarkerName + L" nor " + exeName.wstring() + L" in " +
                       folder.wstring();
    }

    void CheckUrl(const std::wstring& url, CheckResult& result)
    {
        std::string marker;
        if (!HttpGet(url, marker, kMarkerLimit, result.error))
        {
            return;
        }
        std::optional<BuildInfo> info = ParseMarker(marker, result.error);
        if (!info)
        {
            return;
        }
        result.location.kind = Location::Kind::Url;
        // The executable next to the marker: replace the last path segment, drop a query.
        std::wstring base = url.substr(0, url.find_first_of(L"?#"));
        base.erase(base.rfind(L'/') + 1);
        result.location.exeUrl = base + info->file;
        result.info = std::move(*info);
        result.ok = true;
    }

    /// @brief One check; runs on a worker thread.
    void Check(CheckResult& result)
    {
        const std::wstring source = Trimmed(result.source);
        if (source.empty())
        {
            CheckFolder(OwnExePath().parent_path(), result);
        }
        else if (StartsWithNoCase(source, L"https://") || StartsWithNoCase(source, L"http://"))
        {
            const std::wstring code = PCloudCode(source);
            if (source.find(L"pcloud") != std::wstring::npos && !code.empty())
            {
                CheckPCloud(source, result);
            }
            else
            {
                CheckUrl(source, result);
            }
        }
        else
        {
            wchar_t expanded[32768]{};
            const DWORD length = ExpandEnvironmentStringsW(source.c_str(), expanded, ARRAYSIZE(expanded));
            CheckFolder(length > 0 && length <= ARRAYSIZE(expanded) ? fs::path(expanded) : fs::path(source), result);
        }
    }

    // --- Updating -------------------------------------------------------------

    /// @brief Gets the new executable to ClipWatch.exe.new, checks it, swaps it in; runs on a worker thread.
    void Install(const Location& location, const BuildInfo& info, InstallResult& result)
    {
        const fs::path ownExe = OwnExePath();
        result.linkTime = info.linkTime;
        std::error_code error;

        // The source is the running file: it is the new one already, or pCloud is about to make it so.
        if (location.kind == Location::Kind::Folder && fs::equivalent(location.exePath, ownExe, error))
        {
            result.ok = true;
            return;
        }

        std::string data;
        switch (location.kind)
        {
        case Location::Kind::Folder:
        {
            const std::optional<std::string> file = ReadSmallFile(location.exePath, kExeLimit);
            if (!file)
            {
                result.error = L"Cannot read " + location.exePath.wstring();
                return;
            }
            data = *file;
            break;
        }
        case Location::Kind::PCloud:
            if (location.exeFileId == 0)
            {
                result.error = L"The link shows no " + info.file + L"; share the folder that holds it.";
                return;
            }
            if (!PCloudDownload(location, location.exeFileId, data, kExeLimit, result.error))
            {
                return;
            }
            break;
        case Location::Kind::Url:
            if (!HttpGet(location.exeUrl, data, kExeLimit, result.error))
            {
                return;
            }
            break;
        case Location::Kind::None:
            result.error = L"No update source.";
            return;
        }

        // Only what the marker announced: not a half synced file, not another build.
        const auto* bytes = reinterpret_cast<const BYTE*>(data.data());
        if (info.size != 0 && data.size() != info.size)
        {
            result.error = L"The new executable has " + std::to_wstring(data.size()) + L" bytes instead of " +
                           std::to_wstring(info.size) + L"; it may still be syncing, try again later.";
            return;
        }
        if (!info.sha256.empty() && Sha256Hex(bytes, data.size()) != info.sha256)
        {
            result.error = L"The SHA-256 of the new executable does not match the marker; it may still be syncing.";
            return;
        }
        if (LinkTimeOfImage(bytes, data.size()) != info.linkTime)
        {
            result.error = L"The executable in the source is not the build the marker describes; try again later.";
            return;
        }

        fs::path newExe = ownExe;
        newExe += L".new";
        fs::path oldExe = ownExe;
        oldExe += L".old";
        {
            std::ofstream stream(newExe, std::ios::binary | std::ios::trunc);
            stream.write(data.data(), static_cast<std::streamsize>(data.size()));
            if (!stream)
            {
                result.error = L"Cannot write " + newExe.wstring() + L" (no write access to the folder?).";
                stream.close();
                DeleteFileW(newExe.c_str());
                return;
            }
        }

        // A running image cannot be overwritten, but renamed.
        DeleteFileW(oldExe.c_str());
        if (!MoveFileExW(ownExe.c_str(), oldExe.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            result.error = L"Cannot rename the running executable: " + SystemErrorText(GetLastError());
            DeleteFileW(newExe.c_str());
            return;
        }
        if (!MoveFileExW(newExe.c_str(), ownExe.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            result.error = L"Cannot put the new executable in place: " + SystemErrorText(GetLastError());
            MoveFileExW(oldExe.c_str(), ownExe.c_str(), MOVEFILE_REPLACE_EXISTING);
            DeleteFileW(newExe.c_str());
            return;
        }
        result.ok = true;
    }

    void NotifyDialog();

    /// @brief Starts @p exe with @p arguments. @return An empty string, or why it failed.
    std::wstring Launch(const fs::path& exe, const std::wstring& arguments)
    {
        std::wstring commandLine = L"\"" + exe.wstring() + L"\" " + arguments;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                            &process))
        {
            return SystemErrorText(GetLastError());
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        LOG_DETAILED_MESSAGE(Info, L"Update: started", commandLine);
        return {};
    }

    /// @brief Prefix of the copies in %TEMP% that wait for a file pCloud has not replaced yet.
    constexpr wchar_t kWaiterPrefix[] = L"ClipWatch-update-";

    [[nodiscard]] fs::path TempFolder()
    {
        wchar_t temp[MAX_PATH + 1]{};
        const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
        return length > 0 && length <= MAX_PATH ? fs::path(temp) : fs::path();
    }

    /**
     * @brief Starts the new build with --updated and closes all windows; the new process waits for this one.
     *
     * If the executable on disk is not yet the new build (the source is the
     * own folder on pCloud Drive, and pCloud may replace a file only once no
     * process maps it), a copy of it in %TEMP% is started instead: it waits
     * for this process to end and for the file to change, then starts it.
     */
    void Restart(std::uint32_t linkTime)
    {
        const fs::path exe = OwnExePath();
        const std::wstring pid = std::to_wstring(GetCurrentProcessId());
        std::wstring arguments = L"--updated " + pid + L" " + std::to_wstring(linkTime);
        fs::path launcher = exe;
        if (linkTime != 0 && LinkTimeOfFile(exe) != linkTime)
        {
            if (const fs::path temp = TempFolder(); !temp.empty())
            {
                const fs::path waiter = temp / (kWaiterPrefix + pid + L".exe");
                if (CopyFileW(exe.c_str(), waiter.c_str(), FALSE))
                {
                    launcher = waiter;
                    arguments += L" --launch \"" + exe.wstring() + L"\"";
                }
            }
        }

        if (const std::wstring error = Launch(launcher, arguments); !error.empty())
        {
            LOG_DETAILED_MESSAGE(Error, L"Update: restart failed", error);
            g_state.status = Status::Failed;
            g_state.message = L"Cannot start the new version: " + error;
            NotifyDialog();
            MessageBoxW(nullptr, g_state.message.c_str(), L"ClipWatch", MB_OK | MB_ICONWARNING);
            return;
        }
        MainWindow::CloseAll();
    }

    /// How long the waiting copy waits for pCloud before it starts whatever file is there.
    constexpr ULONGLONG kArrivalTimeoutMs = 10 * 60 * 1000;
    /// How often it looks; between looks it keeps no handle open, so pCloud can replace the file.
    constexpr ULONGLONG kArrivalPollMs = 2000;

    /// @brief State of the waiting copy: what the marker announces and what the file looks like.
    class ArrivalWatch
    {
    public:
        ArrivalWatch(fs::path target, std::uint32_t expected) : m_target(std::move(target)), m_expected(expected)
        {
            m_announced.linkTime = expected;
        }

        /// @brief Looks once. @return @c true once the file is the build the marker in its folder describes.
        bool Arrived()
        {
            // The marker is small and read without touching the executable; it may announce a still newer build.
            for (const fs::path& folder : { m_target.parent_path(), m_target.parent_path() / kPlatform })
            {
                const fs::path markerPath = folder / Updater::kMarkerName;
                if (const std::optional<std::string> text = ReadSmallFile(markerPath, kMarkerLimit))
                {
                    std::wstring error;
                    if (std::optional<BuildInfo> info = ParseMarker(*text, error);
                        info && EqualsNoCase(info->file, m_target.filename().wstring()) &&
                        info->linkTime >= m_expected)
                    {
                        m_announced = std::move(*info);
                    }
                    break;
                }
            }

            // Size and time from the directory entry: no handle that could keep pCloud from replacing the file.
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            if (!GetFileAttributesExW(m_target.c_str(), GetFileExInfoStandard, &attributes))
            {
                m_seen = L"not readable: " + SystemErrorText(GetLastError());
                return false;
            }
            const std::uint64_t size = (static_cast<std::uint64_t>(attributes.nFileSizeHigh) << 32) |
                                       attributes.nFileSizeLow;
            const std::uint64_t written = (static_cast<std::uint64_t>(attributes.ftLastWriteTime.dwHighDateTime) << 32) |
                                          attributes.ftLastWriteTime.dwLowDateTime;
            m_seen = std::to_wstring(size) + L" bytes";
            if (m_announced.size != 0 && size != m_announced.size)
            {
                return false;
            }
            // Same entry as at the last look: already found to be the old one.
            if (size == m_checkedSize && written == m_checkedWritten)
            {
                return false;
            }

            // Looks right: now open it once and compare what the marker promises.
            m_checkedSize = size;
            m_checkedWritten = written;
            bool same = false;
            if (!m_announced.sha256.empty())
            {
                if (const std::optional<std::string> data = ReadSmallFile(m_target, kExeLimit))
                {
                    same = Sha256Hex(reinterpret_cast<const BYTE*>(data->data()), data->size()) == m_announced.sha256;
                }
            }
            else
            {
                same = LinkTimeOfFile(m_target) >= m_announced.linkTime;
            }
            m_seen += same ? L", the new build" : L", still the old build";
            LOG_DETAILED_MESSAGE(Debug, L"Update: looked at the file", m_seen);
            return same;
        }

        [[nodiscard]] const BuildInfo& Announced() const noexcept { return m_announced; }
        [[nodiscard]] const std::wstring& Seen() const noexcept { return m_seen; }

    private:
        fs::path m_target;
        std::uint32_t m_expected = 0;
        BuildInfo m_announced;
        std::wstring m_seen;
        std::uint64_t m_checkedSize = static_cast<std::uint64_t>(-1);
        std::uint64_t m_checkedWritten = 0;
    };

    /// @brief What the waiting dialog needs in its callback.
    struct ArrivalDialog
    {
        ArrivalWatch* watch = nullptr;
        ULONGLONG started = 0;
        ULONGLONG lastLook = 0;
        bool arrived = false;
        bool timedOut = false;
    };

    constexpr int kStartNowButton = 100;

    [[nodiscard]] std::wstring ArrivalText(const ArrivalDialog& state)
    {
        const ULONGLONG seconds = (GetTickCount64() - state.started) / 1000;
        std::wstring text = L"ClipWatch " + state.watch->Announced().version +
                            L" is announced in the folder, but pCloud has not brought the executable yet.\n\n";
        text += L"Waiting " + std::to_wstring(seconds / 60) + L":" + (seconds % 60 < 10 ? L"0" : L"") +
                std::to_wstring(seconds % 60) + L" of " + std::to_wstring(kArrivalTimeoutMs / 60000) +
                L" minutes. The file has " + state.watch->Seen() + L".\n\n";
        text += L"ClipWatch starts as soon as it is there; \"Start now\" starts the file as it is.";
        return text;
    }

    HRESULT CALLBACK ArrivalCallback(HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR data)
    {
        auto* state = reinterpret_cast<ArrivalDialog*>(data);
        switch (notification)
        {
        case TDN_CREATED:
            SendMessageW(dialog, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
            break;
        case TDN_TIMER:
        {
            const ULONGLONG now = GetTickCount64();
            if (now - state->lastLook >= kArrivalPollMs)
            {
                state->lastLook = now;
                if (state->watch->Arrived())
                {
                    state->arrived = true;
                    SendMessageW(dialog, TDM_CLICK_BUTTON, kStartNowButton, 0);
                    break;
                }
                if (now - state->started >= kArrivalTimeoutMs)
                {
                    state->timedOut = true;
                    SendMessageW(dialog, TDM_CLICK_BUTTON, kStartNowButton, 0);
                    break;
                }
            }
            const std::wstring text = ArrivalText(*state);
            SendMessageW(dialog, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, reinterpret_cast<LPARAM>(text.c_str()));
            break;
        }
        default:
            break;
        }
        return S_OK;
    }

    /**
     * @brief Waits until the file in the folder is the build its marker announces, at most kArrivalTimeoutMs.
     *
     * Runs in the copy in %TEMP% after the old ClipWatch has ended. Shows a
     * small window while it waits, so the wait is visible and can be cut short.
     *
     * @return The link time of the build that will start, for --updated.
     */
    std::uint32_t WaitForNewFile(const fs::path& target, std::uint32_t expected)
    {
        ArrivalWatch watch(target, expected);
        if (watch.Arrived())
        {
            LOG_DETAILED_MESSAGE(Info, L"Update: the new file is there", target.wstring());
            return watch.Announced().linkTime;
        }
        LOG_DETAILED_MESSAGE(Info, L"Update: waiting for the new file", target.wstring() + L", " + watch.Seen());

        ArrivalDialog state;
        state.watch = &watch;
        state.started = GetTickCount64();
        state.lastLook = state.started;
        const std::wstring content = ArrivalText(state);

        TASKDIALOG_BUTTON buttons[] = { { kStartNowButton, L"&Start now" } };
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.dwFlags = TDF_CALLBACK_TIMER | TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_ALLOW_DIALOG_CANCELLATION |
                         TDF_POSITION_RELATIVE_TO_WINDOW;
        config.pszWindowTitle = L"ClipWatch update";
        config.pszMainIcon = TD_INFORMATION_ICON;
        config.pszMainInstruction = L"Waiting for the new ClipWatch";
        config.pszContent = content.c_str();
        config.cButtons = ARRAYSIZE(buttons);
        config.pButtons = buttons;
        config.nDefaultButton = kStartNowButton;
        config.pfCallback = ArrivalCallback;
        config.lpCallbackData = reinterpret_cast<LONG_PTR>(&state);
        if (FAILED(TaskDialogIndirect(&config, nullptr, nullptr, nullptr)))
        {
            // No dialog (no common controls 6): wait without one.
            while (!state.arrived && GetTickCount64() - state.started < kArrivalTimeoutMs)
            {
                Sleep(static_cast<DWORD>(kArrivalPollMs));
                state.arrived = watch.Arrived();
            }
            state.timedOut = !state.arrived;
        }

        if (state.arrived)
        {
            LOG_DETAILED_MESSAGE(Info, L"Update: the new file arrived", watch.Seen());
            return watch.Announced().linkTime;
        }
        LOG_DETAILED_MESSAGE(Warning,
                             state.timedOut ? L"Update: the new file did not arrive in time, starting the file as it is"
                                            : L"Update: started without waiting for the new file",
                             watch.Seen());
        return LinkTimeOfFile(target);
    }

    // --- State and UI ---------------------------------------------------------

    void NotifyDialog()
    {
        if (g_dialog != nullptr)
        {
            SendMessageW(g_dialog, WM_UPDATER_CHANGED, 0, 0);
        }
    }

    void ScheduleNext(const std::wstring& source)
    {
        if (g_window == nullptr || g_stopped)
        {
            return;
        }
        const bool link = StartsWithNoCase(Trimmed(source), L"http");
        SetTimer(g_window, kCheckTimer, link ? kLinkIntervalMs : kFolderIntervalMs, nullptr);
    }

    /// @brief Starts a check of @p source on a thread of its own, unless one runs.
    void StartCheck(const std::wstring& source, bool interactive)
    {
        if (g_busy || g_window == nullptr)
        {
            return;
        }
        g_busy = true;
        if (interactive)
        {
            g_state.status = Status::Checking;
        }
        NotifyDialog();
        auto result = std::make_unique<CheckResult>();
        result->source = source;
        result->interactive = interactive;
        const HWND window = g_window;
        std::thread([window, result = std::move(result)]() mutable
        {
            Log::NameCurrentThread(L"UpdateCheck");
            Check(*result);
            CheckResult* raw = result.release();
            if (!PostMessageW(window, WM_UPDATER_CHECKED, 0, reinterpret_cast<LPARAM>(raw)))
            {
                delete raw;
            }
        }).detach();
    }

    void OnChecked(std::unique_ptr<CheckResult> result)
    {
        g_busy = false;
        ScheduleNext(Updater::StoredSource());

        if (!result->ok)
        {
            if (result->interactive)
            {
                LOG_DETAILED_MESSAGE(Info, L"Update check failed", result->error);
            }
            else
            {
                LOG_DETAILED_MESSAGE(Debug, L"Update check failed", result->error);
            }
            // A failing background check (offline, pCloud Drive not mounted) keeps what was found before.
            if (result->interactive || g_state.status != Status::Available)
            {
                g_state.status = Status::Failed;
                g_state.message = result->error;
            }
            NotifyDialog();
            return;
        }

        const BuildInfo& running = Updater::Running();
        g_state.location = result->location;
        g_state.available = result->info;
        g_state.message.clear();
        if (result->info.linkTime > running.linkTime)
        {
            g_state.status = Status::Available;
            LOG_DETAILED_MESSAGE(Info, L"Update available", result->info.Describe());
            if (!result->interactive && g_notifiedLinkTime != result->info.linkTime)
            {
                g_notifiedLinkTime = result->info.linkTime;
                TrayIcon::ShowUpdateBalloon(L"ClipWatch " + result->info.version + L" is available",
                                            L"Built " + FormatLinkTime(result->info.linkTime) +
                                                L". Click here to update and restart.");
            }
        }
        else
        {
            g_state.status = Status::UpToDate;
            LOG_DETAILED_MESSAGE(Debug, L"No update", result->info.Describe());
        }
        NotifyDialog();
    }

    void StartInstall()
    {
        if (g_busy || g_state.status != Status::Available)
        {
            return;
        }
        g_busy = true;
        g_state.status = Status::Installing;
        NotifyDialog();

        auto result = std::make_unique<InstallResult>();
        const HWND window = g_window;
        std::thread([window, location = g_state.location, info = g_state.available,
                     result = std::move(result)]() mutable
        {
            Log::NameCurrentThread(L"Update");
            Install(location, info, *result);
            InstallResult* raw = result.release();
            if (!PostMessageW(window, WM_UPDATER_INSTALLED, 0, reinterpret_cast<LPARAM>(raw)))
            {
                delete raw;
            }
        }).detach();
    }

    void OnInstalled(std::unique_ptr<InstallResult> result)
    {
        g_busy = false;
        if (!result->ok)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Update failed", result->error);
            // Still available: another try may work once pCloud has synced.
            g_state.status = Status::Available;
            g_state.message = result->error;
            NotifyDialog();
            if (g_dialog == nullptr)
            {
                MessageBoxW(nullptr, (L"The update failed:\n\n" + result->error).c_str(), L"ClipWatch",
                            MB_OK | MB_ICONWARNING);
            }
            return;
        }
        // Not from within the dialog's message loop: closing all windows would pull it away from under it.
        if (g_dialog != nullptr)
        {
            EndDialog(g_dialog, IDOK);
        }
        PostMessageW(g_window, WM_UPDATER_RESTART, result->linkTime, 0);
    }

    LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_TIMER:
            if (wParam == kCheckTimer)
            {
                KillTimer(hwnd, kCheckTimer);
                StartCheck(Updater::StoredSource(), false);
                return 0;
            }
            break;
        case WM_UPDATER_CHECKED:
            OnChecked(std::unique_ptr<CheckResult>(reinterpret_cast<CheckResult*>(lParam)));
            return 0;
        case WM_UPDATER_INSTALLED:
            OnInstalled(std::unique_ptr<InstallResult>(reinterpret_cast<InstallResult*>(lParam)));
            return 0;
        case WM_UPDATER_RESTART:
            Restart(static_cast<std::uint32_t>(wParam));
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    void ShowState(HWND dialog)
    {
        std::wstring text;
        switch (g_state.status)
        {
        case Status::Idle:
            text = L"Not checked yet.";
            break;
        case Status::Checking:
            text = L"Checking...";
            break;
        case Status::UpToDate:
            text = L"Up to date. The source has " + g_state.available.Describe() + L".";
            break;
        case Status::Available:
            text = L"New version: " + g_state.available.Describe() + L".";
            if (!g_state.message.empty())
            {
                text += L"\r\nThe last update failed: " + g_state.message;
            }
            break;
        case Status::Failed:
            text = L"Check failed: " + g_state.message;
            break;
        case Status::Installing:
            text = L"Updating...";
            break;
        }
        SetDlgItemTextW(dialog, IDC_UPDATE_STATUS, text.c_str());
        EnableWindow(GetDlgItem(dialog, IDC_UPDATE_INSTALL), g_state.status == Status::Available && !g_busy);
        EnableWindow(GetDlgItem(dialog, IDC_UPDATE_CHECK), !g_busy);
    }

    [[nodiscard]] std::wstring DialogSource(HWND dialog)
    {
        const HWND edit = GetDlgItem(dialog, IDC_UPDATE_SOURCE);
        std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(edit)) + 1, L'\0');
        text.resize(static_cast<std::size_t>(GetWindowTextW(edit, text.data(), static_cast<int>(text.size()))));
        return Trimmed(text);
    }

    INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
    {
        UNREFERENCED_PARAMETER(lParam);
        switch (message)
        {
        case WM_INITDIALOG:
        {
            g_dialog = dialog;
            SetDlgItemTextW(dialog, IDC_UPDATE_SOURCE, Updater::StoredSource().c_str());
            SendDlgItemMessageW(dialog, IDC_UPDATE_SOURCE, EM_SETCUEBANNER, TRUE,
                                reinterpret_cast<LPARAM>(L"Folder of the running ClipWatch.exe"));
            SetDlgItemTextW(dialog, IDC_UPDATE_RUNNING, (L"Running: " + Updater::Running().Describe()).c_str());
            ShowState(dialog);
            Theme::ApplyToDialog(dialog);
            // Opened from the balloon or the menu with a build found: the button is what was asked for.
            if (g_state.status == Status::Available)
            {
                SetFocus(GetDlgItem(dialog, IDC_UPDATE_INSTALL));
                return FALSE;
            }
            if (g_state.status == Status::Idle)
            {
                StartCheck(Updater::StoredSource(), true);
            }
            return TRUE;
        }

        case WM_UPDATER_CHANGED:
            ShowState(dialog);
            return TRUE;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
            if (LRESULT brush = 0; Theme::HandleCtlColor(message, wParam, brush))
            {
                return static_cast<INT_PTR>(brush);
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
            case IDC_UPDATE_CHECK:
                StartCheck(DialogSource(dialog), true);
                return TRUE;
            case IDC_UPDATE_INSTALL:
                StartInstall();
                return TRUE;
            case IDOK:
            {
                const std::wstring source = DialogSource(dialog);
                if (source != Updater::StoredSource())
                {
                    if (!Credentials::Write(kCredentialName, source))
                    {
                        MessageBoxW(dialog, L"The update source could not be stored in the Credential Manager.",
                                    L"ClipWatch", MB_OK | MB_ICONWARNING);
                        return TRUE;
                    }
                    LOG_DETAILED_MESSAGE(Info, L"Update source changed", source.empty() ? L"(own folder)" : source);
                    g_notifiedLinkTime = 0;
                    StartCheck(source, false);
                }
                EndDialog(dialog, IDOK);
                return TRUE;
            }
            case IDCANCEL:
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            default:
                break;
            }
            break;

        case WM_DESTROY:
            g_dialog = nullptr;
            break;

        default:
            break;
        }
        return FALSE;
    }
}

std::wstring BuildInfo::Describe() const
{
    std::wstring text = version;
    if (!branch.empty() || !commit.empty())
    {
        text += L" (" + branch + L": " + commit + (dirty ? L", dirty" : L"") + L")";
    }
    else if (dirty)
    {
        text += L" (dirty)";
    }
    text += L", built " + FormatLinkTime(linkTime);
    return text;
}

bool Updater::HandleStartup(const wchar_t* commandLine)
{
    const std::wstring arguments = commandLine != nullptr ? commandLine : L"";
    const std::size_t at = arguments.find(L"--updated ");
    if (at == std::wstring::npos)
    {
        return true;
    }

    unsigned long pid = 0;
    unsigned long expected = 0;
    if (swscanf_s(arguments.c_str() + at + 10, L"%lu %lu", &pid, &expected) < 1)
    {
        return true;
    }

    // Started as a copy in %TEMP%: the file to start once it is the new build.
    fs::path target;
    if (const std::size_t launch = arguments.find(L"--launch \""); launch != std::wstring::npos)
    {
        const std::size_t begin = launch + 10;
        const std::size_t end = arguments.find(L'"', begin);
        if (end != std::wstring::npos)
        {
            target = arguments.substr(begin, end - begin);
        }
    }

    // The old process saves its settings while it closes; wait for it before reading them.
    if (pid != 0)
    {
        if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid))
        {
            if (WaitForSingleObject(process, 30000) == WAIT_TIMEOUT)
            {
                LOG_DETAILED_MESSAGE(Warning, L"Update: the old process did not end", std::to_wstring(pid));
            }
            CloseHandle(process);
        }
    }

    if (!target.empty())
    {
        expected = WaitForNewFile(target, expected);
        if (const std::wstring error = Launch(target, L"--updated 0 " + std::to_wstring(expected)); !error.empty())
        {
            LOG_DETAILED_MESSAGE(Error, L"Update: the new version could not be started", error);
            MessageBoxW(nullptr, (L"ClipWatch could not be started after the update:\n\n" + error).c_str(),
                        L"ClipWatch", MB_OK | MB_ICONWARNING);
        }
        return false;
    }

    // What an update leaves behind: the renamed old executable, the waiting copy.
    const fs::path exe = OwnExePath();
    fs::path oldExe = exe;
    oldExe += L".old";
    for (int attempt = 0; attempt < 20 && GetFileAttributesW(oldExe.c_str()) != INVALID_FILE_ATTRIBUTES; ++attempt)
    {
        if (DeleteFileW(oldExe.c_str()))
        {
            break;
        }
        Sleep(250);
    }
    if (const fs::path temp = TempFolder(); !temp.empty())
    {
        WIN32_FIND_DATAW found{};
        const fs::path pattern = temp / (std::wstring(kWaiterPrefix) + L"*.exe");
        if (HANDLE search = FindFirstFileW(pattern.c_str(), &found); search != INVALID_HANDLE_VALUE)
        {
            do
            {
                // The waiter may still be ending; a later update removes it then.
                DeleteFileW((temp / found.cFileName).c_str());
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
    }

    if (expected != 0 && OwnLinkTime() != expected)
    {
        LOG_DETAILED_MESSAGE(Warning, L"Update: the new file did not arrive, running this version",
                             Running().Describe());
    }
    else
    {
        LOG_DETAILED_MESSAGE(Info, L"Update: running the new version", Running().Describe());
    }
    return true;
}

void Updater::Start(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kWindowClass;
    RegisterClassExW(&windowClass);
    g_window = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    if (g_window == nullptr)
    {
        LOG_DETAILED_MESSAGE(Warning, L"Update check not available",
                             L"GetLastError: " + std::to_wstring(GetLastError()));
        return;
    }
    SetTimer(g_window, kCheckTimer, kFirstCheckDelayMs, nullptr);
}

void Updater::Stop() noexcept
{
    g_stopped = true;
    if (g_window != nullptr)
    {
        DestroyWindow(g_window);
        g_window = nullptr;
    }
}

const BuildInfo& Updater::Running()
{
    static const BuildInfo running = []
    {
        BuildInfo info;
        info.version = VER_WIDEN(VER_VERSION_STR);
        info.branch = VER_WIDEN(VER_BRANCH);
        info.commit = VER_WIDEN(VER_COMMIT_SHORT);
        info.dirty = VER_DIRTY != 0;
        info.linkTime = OwnLinkTime();
        info.file = OwnExePath().filename().wstring();
        return info;
    }();
    return running;
}

bool Updater::IsUpdateAvailable() noexcept
{
    return g_state.status == Status::Available ||
           (g_state.status == Status::Installing && g_state.available.linkTime != 0);
}

const BuildInfo& Updater::Available()
{
    return g_state.available;
}

std::wstring Updater::StoredSource()
{
    return Credentials::Read(kCredentialName).value_or(std::wstring());
}

void Updater::ShowDialog(HWND parent)
{
    if (g_dialog != nullptr)
    {
        SetForegroundWindow(g_dialog);
        return;
    }
    DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_UPDATE), parent, DialogProc, 0);
}
