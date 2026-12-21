/**
 * @file Updater.cpp
 * @brief Implementation of Updater.
 */

#include "pch.h"
#include "Updater.h"
#include "ClipWatch.h"
#include "CodeStyles.h"
#include "Credentials.h"
#include "GitHubRelease.h"
#include "Json.h"
#include "Log.h"
#include "MainWindow.h"
#include "Theme.h"
#include "TrayIcon.h"
#include "Version.h"
#include "ZipArchive.h"
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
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

    /// The newest release that is neither a draft nor a pre-release.
    constexpr wchar_t kLatestReleaseUrl[] = L"https://api.github.com/repos/kokolorix/ClipWatch/releases/latest";
    /// Shown when the release names no page of its own.
    constexpr wchar_t kReleasesPage[] = L"https://github.com/kokolorix/ClipWatch/releases";
    /// Only pages there are opened in the browser.
    constexpr wchar_t kGitHubPrefix[] = L"https://github.com/";
    /// Typed into the source field, this means the GitHub releases, as an empty field does.
    constexpr wchar_t kGitHubKeyword[] = L"github";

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
    /// GitHub allows 60 requests an hour without signing in; a release is much rarer than that.
    constexpr UINT kGitHubIntervalMs = 6 * 60 * 60 * 1000;

    /// Upper bounds of what is downloaded: a marker is a few hundred bytes, the answer of the
    /// GitHub API a few kilobytes, the executable or the ZIP a few MB.
    constexpr std::size_t kMarkerLimit = 64 * 1024;
    constexpr std::size_t kApiLimit = 4 * 1024 * 1024;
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
            GitHub,  ///< The latest release of kokolorix/ClipWatch.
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
        GitHubRelease::Release release;  ///< GitHub: the latest release and its ZIP for this platform.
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
        std::vector<std::wstring> warnings;  ///< GitHub: files beside the executable that could not be replaced.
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
    bool g_automatic = true;            ///< Periodic checks; the dialog checks either way.
    std::wstring g_notified;            ///< Build the balloon reported (version or link time); reported once.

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

    /// @brief An empty source or the keyword "github" means the GitHub releases.
    [[nodiscard]] bool IsGitHubSource(const std::wstring& source)
    {
        const std::wstring text = Trimmed(source);
        return text.empty() || EqualsNoCase(text, kGitHubKeyword);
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

    /// @brief Machine of the PE header in @p data (IMAGE_FILE_MACHINE_...), or 0.
    [[nodiscard]] WORD MachineOfImage(const BYTE* data, std::size_t size) noexcept
    {
        if (size < sizeof(IMAGE_DOS_HEADER))
        {
            return 0;
        }
        IMAGE_DOS_HEADER dos{};
        memcpy(&dos, data, sizeof(dos));
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
            static_cast<std::size_t>(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > size)
        {
            return 0;
        }
        IMAGE_FILE_HEADER header{};
        memcpy(&header, data + dos.e_lfanew + sizeof(DWORD), sizeof(header));
        return header.Machine;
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

    /**
     * @brief GET of an https URL; follows redirects (a release asset to its storage host).
     *
     * @param headers   Additional request headers, CRLF separated, or @c nullptr.
     * @param statusOut The HTTP status if there was an answer, else 0; may be @c nullptr.
     * @return @c false with @p error set on failure or if not 200.
     */
    bool HttpGet(const std::wstring& url, std::string& body, std::size_t limit, std::wstring& error,
                 const wchar_t* headers = nullptr, DWORD* statusOut = nullptr)
    {
        if (statusOut != nullptr)
        {
            *statusOut = 0;
        }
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

        // GitHub's API refuses requests without a User-Agent.
        static const std::wstring agent = L"ClipWatch/" VER_WIDEN(VER_VERSION_STR);
        HINTERNET opened = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0);
        if (opened == nullptr)
        {
            // Before Windows 8.1 there is no automatic proxy.
            opened = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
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
            !WinHttpSendRequest(request.handle, headers != nullptr ? headers : WINHTTP_NO_ADDITIONAL_HEADERS,
                                headers != nullptr ? static_cast<DWORD>(-1L) : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.handle, nullptr))
        {
            error = host + L": " + SystemErrorText(GetLastError());
            return false;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (statusOut != nullptr)
        {
            *statusOut = status;
        }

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

    /// @brief Asks GitHub for the latest release and its ZIP for this platform.
    void CheckGitHub(CheckResult& result)
    {
        std::string body;
        DWORD status = 0;
        if (!HttpGet(kLatestReleaseUrl, body, kApiLimit, result.error,
                     L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28", &status))
        {
            if (status == 404)
            {
                result.error = L"No release of ClipWatch has been published on GitHub yet.";
            }
            else if (status == 403 || status == 429)
            {
                result.error = L"GitHub refuses more requests from this network for now (rate limit); try again later.";
            }
            return;
        }
        GitHubRelease::Release release;
        std::string why;
        if (!GitHubRelease::ParseLatestRelease(body, ToUtf8(kPlatform), release, why))
        {
            result.error = FromUtf8(why);
            return;
        }
        result.info = BuildInfo{};
        result.info.version = FromUtf8(release.version);
        result.info.file = OwnExePath().filename().wstring();
        result.location.kind = Location::Kind::GitHub;
        result.location.release = std::move(release);
        result.ok = true;
    }

    /// @brief One check; runs on a worker thread.
    void Check(CheckResult& result)
    {
        const std::wstring source = Trimmed(result.source);
        if (IsGitHubSource(source))
        {
            CheckGitHub(result);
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

    [[nodiscard]] fs::path WithSuffix(fs::path path, const wchar_t* suffix)
    {
        path += suffix;
        return path;
    }

    /// @brief Puts @p target.new in place of @p target, which becomes @p target.old. Empty, or why it failed.
    [[nodiscard]] std::wstring SwapIn(const fs::path& target)
    {
        const fs::path fresh = WithSuffix(target, L".new");
        const fs::path old = WithSuffix(target, L".old");
        DeleteFileW(old.c_str());
        const bool existed = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
        // A running image (or an open PDB) cannot be overwritten, but renamed.
        if (existed && !MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            return L"Cannot rename " + target.filename().wstring() + L": " + SystemErrorText(GetLastError());
        }
        if (!MoveFileExW(fresh.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            std::wstring why = L"Cannot put the new " + target.filename().wstring() + L" in place: " +
                               SystemErrorText(GetLastError());
            if (existed)
            {
                MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
            return why;
        }
        return {};
    }

    /// @brief A plain file name from the archive: no folder, no drive, no "." or "..".
    [[nodiscard]] bool IsPlainName(std::wstring_view name) noexcept
    {
        return !name.empty() && name != L"." && name != L".." && name.find_first_of(L"/\\:") == std::wstring_view::npos;
    }

    [[nodiscard]] fs::path TempFolder();

    /// @brief Deletes a file when it goes out of scope.
    struct TempFile
    {
        fs::path path;
        TempFile() = default;
        TempFile(const TempFile&) = delete;
        TempFile& operator=(const TempFile&) = delete;
        ~TempFile()
        {
            if (!path.empty())
            {
                DeleteFileW(path.c_str());
            }
        }
    };

    /**
     * @brief Downloads the ZIP of the release, checks it and puts its platform folder in place of the
     *        running files (ClipWatch.exe, .pdb, .version.json); runs on a worker thread.
     *
     * The ZIP is read by Zip (ZipArchive.h) from a file in %TEMP%, deleted afterwards.
     */
    void InstallFromGitHub(const GitHubRelease::Release& release, InstallResult& result)
    {
        if (release.assetUrl.empty())
        {
            result.error = std::wstring(L"The release has no ZIP for ") + kPlatform + L"; see the release page.";
            return;
        }
        std::string zipData;
        if (!HttpGet(FromUtf8(release.assetUrl), zipData, kExeLimit, result.error, L"Accept: application/octet-stream"))
        {
            return;
        }
        if (release.assetSize != 0 && zipData.size() != release.assetSize)
        {
            result.error = L"The download has " + std::to_wstring(zipData.size()) + L" bytes instead of " +
                           std::to_wstring(release.assetSize) + L".";
            return;
        }
        if (!release.assetSha256.empty() &&
            Sha256Hex(reinterpret_cast<const BYTE*>(zipData.data()), zipData.size()) != release.assetSha256)
        {
            result.error = L"The SHA-256 of the download does not match the one GitHub publishes.";
            return;
        }

        TempFile zipFile;
        {
            const fs::path temp = TempFolder();
            if (temp.empty())
            {
                result.error = L"No folder for temporary files.";
                return;
            }
            zipFile.path = temp / (L"ClipWatch-update-" + std::to_wstring(GetCurrentProcessId()) + L".zip");
            std::ofstream stream(zipFile.path, std::ios::binary | std::ios::trunc);
            stream.write(zipData.data(), static_cast<std::streamsize>(zipData.size()));
            if (!stream)
            {
                result.error = L"Cannot write " + zipFile.path.wstring();
                return;
            }
        }
        zipData = std::string();

        const Zip::Directory directory = Zip::ReadDirectory(zipFile.path);
        if (!directory.problem.empty())
        {
            result.error = L"The download is no readable ZIP: " + directory.problem;
            return;
        }
        const auto find = [&directory](const std::wstring& name) -> const Zip::Entry*
        {
            for (const Zip::Entry& entry : directory.entries)
            {
                if (EqualsNoCase(entry.name, name))
                {
                    return &entry;
                }
            }
            return nullptr;
        };
        const auto extract = [&](const Zip::Entry& entry, std::string& data) -> bool
        {
            std::vector<std::uint8_t> bytes;
            if (!Zip::Read(zipFile.path, directory, entry, kExeLimit, bytes, result.error))
            {
                result.error = entry.name + L": " + result.error;
                return false;
            }
            data.assign(bytes.begin(), bytes.end());
            return true;
        };

        // The platform folder, as Tools/PublishRelease.ps1 packs it, or the root of the archive.
        std::wstring folder;
        for (const std::wstring& candidate : { std::wstring(kPlatform) + L"/", std::wstring() })
        {
            if (find(candidate + Updater::kMarkerName) != nullptr || find(candidate + L"ClipWatch.exe") != nullptr)
            {
                folder = candidate;
                break;
            }
        }
        const Zip::Entry* markerEntry = find(folder + Updater::kMarkerName);
        if (markerEntry == nullptr)
        {
            result.error = L"The download has no " + std::wstring(Updater::kMarkerName) + L" for " + kPlatform + L".";
            return;
        }
        std::string markerText;
        if (!extract(*markerEntry, markerText))
        {
            return;
        }
        const std::optional<BuildInfo> info = ParseMarker(markerText, result.error);
        if (!info)
        {
            return;
        }

        const fs::path ownExe = OwnExePath();
        const fs::path ownFolder = ownExe.parent_path();
        struct File
        {
            fs::path target;
            std::string data;
        };
        std::optional<File> exe;
        std::vector<File> others;
        for (const Zip::Entry& entry : directory.entries)
        {
            if (entry.Directory() || entry.name.size() <= folder.size() ||
                !StartsWithNoCase(entry.name, folder))
            {
                continue;
            }
            const std::wstring name = entry.name.substr(folder.size());
            if (!IsPlainName(name))
            {
                continue;  // nested folders and odd names stay out
            }
            File file;
            if (!extract(entry, file.data))
            {
                return;
            }
            if (EqualsNoCase(name, info->file))
            {
                file.target = ownExe;  // under the name it runs with, even if renamed
                exe = std::move(file);
            }
            else
            {
                file.target = ownFolder / name;
                others.push_back(std::move(file));
            }
        }
        if (!exe)
        {
            result.error = L"The download has no " + info->file + L" for " + kPlatform + L".";
            return;
        }

        // Only what the marker announces, built for this processor.
        const auto* bytes = reinterpret_cast<const BYTE*>(exe->data.data());
        const WORD machine = MachineOfImage(bytes, exe->data.size());
        const auto* own = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
        if (machine == 0)
        {
            result.error = L"The executable in the download is no Windows program.";
            return;
        }
        if (own != nullptr && machine != MachineOfImage(own, 4096))
        {
            result.error = std::wstring(L"The executable in the download is not built for ") + kPlatform + L".";
            return;
        }
        if (info->size != 0 && exe->data.size() != info->size)
        {
            result.error = L"The executable in the download does not have the size its marker names.";
            return;
        }
        if (!info->sha256.empty() && Sha256Hex(bytes, exe->data.size()) != info->sha256)
        {
            result.error = L"The SHA-256 of the executable in the download does not match its marker.";
            return;
        }
        if (LinkTimeOfImage(bytes, exe->data.size()) != info->linkTime)
        {
            result.error = L"The executable in the download is not the build its marker describes.";
            return;
        }

        // Write everything first, so a full disk or a read-only folder changes nothing.
        std::vector<fs::path> written;
        const auto writeNew = [&](const File& file) -> bool
        {
            const fs::path fresh = WithSuffix(file.target, L".new");
            std::ofstream stream(fresh, std::ios::binary | std::ios::trunc);
            stream.write(file.data.data(), static_cast<std::streamsize>(file.data.size()));
            stream.close();
            if (stream)
            {
                written.push_back(fresh);
                return true;
            }
            result.error = L"Cannot write " + fresh.wstring() +
                           L". Without write access to this folder, download the ZIP from the release page and "
                           L"unpack it by hand.";
            for (const fs::path& path : written)
            {
                DeleteFileW(path.c_str());
            }
            DeleteFileW(fresh.c_str());
            return false;
        };
        if (!writeNew(*exe))
        {
            return;
        }
        for (const File& file : others)
        {
            if (!writeNew(file))
            {
                return;
            }
        }

        // The executable decides; a PDB held open by a debugger only costs symbols.
        if (std::wstring why = SwapIn(exe->target); !why.empty())
        {
            result.error = why;
            for (const fs::path& path : written)
            {
                DeleteFileW(path.c_str());
            }
            return;
        }
        for (const File& file : others)
        {
            if (std::wstring why = SwapIn(file.target); !why.empty())
            {
                result.warnings.push_back(why);
                DeleteFileW(WithSuffix(file.target, L".new").c_str());
            }
        }
        result.linkTime = info->linkTime;
        result.ok = true;
    }

    /// @brief Gets the new executable to ClipWatch.exe.new, checks it, swaps it in; runs on a worker thread.
    void Install(const Location& location, const BuildInfo& info, InstallResult& result)
    {
        if (location.kind == Location::Kind::GitHub)
        {
            InstallFromGitHub(location.release, result);
            return;
        }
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
        case Location::Kind::GitHub:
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

    /**
     * @brief Starts @p exe with @p arguments, in @p folder if given (else in the current one).
     * @return An empty string, or why it failed.
     */
    std::wstring Launch(const fs::path& exe, const std::wstring& arguments, const fs::path& folder = {})
    {
        std::wstring commandLine = L"\"" + exe.wstring() + L"\" " + arguments;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                            folder.empty() ? nullptr : folder.c_str(), &startup, &process))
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
     * own folder on pCloud Drive, and pCloud replaces a file only once no
     * process has it loaded or open), a copy of it in %TEMP% is started
     * instead, with %TEMP% as its current folder so that it holds nothing in
     * the deploy folder: it waits for this process to end and for the file to
     * change, then starts it, see WaitForNewFile().
     */
    void Restart(std::uint32_t linkTime)
    {
        const fs::path exe = OwnExePath();
        const std::wstring pid = std::to_wstring(GetCurrentProcessId());
        std::wstring arguments = L"--updated " + pid + L" " + std::to_wstring(linkTime);
        fs::path launcher = exe;
        fs::path folder;
        if (linkTime != 0 && LinkTimeOfFile(exe) != linkTime)
        {
            if (const fs::path temp = TempFolder(); !temp.empty())
            {
                const fs::path waiter = temp / (kWaiterPrefix + pid + L".exe");
                if (CopyFileW(exe.c_str(), waiter.c_str(), FALSE))
                {
                    launcher = waiter;
                    folder = temp;
                    arguments += L" --launch \"" + exe.wstring() + L"\"";
                }
            }
        }

        if (const std::wstring error = Launch(launcher, arguments, folder); !error.empty())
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

    // --- Waiting for pCloud Drive ---------------------------------------------

    /// @brief What the directory says about a file: size and last write time.
    struct FileStamp
    {
        std::uint64_t size = 0;
        FILETIME written{};

        [[nodiscard]] bool operator==(const FileStamp& other) const noexcept
        {
            return size == other.size && CompareFileTime(&written, &other.written) == 0;
        }
    };

    /**
     * @brief Size and write time of @p path from the directory listing of its folder.
     *
     * Unlike CreateFile (and GetFileAttributesEx, which opens the file as
     * well), this opens the folder, not the file: pCloud Drive sees no open
     * handle on it and can replace it.
     */
    [[nodiscard]] std::optional<FileStamp> PeekFile(const fs::path& path)
    {
        WIN32_FIND_DATAW found{};
        const HANDLE search =
            FindFirstFileExW(path.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0);
        if (search == INVALID_HANDLE_VALUE)
        {
            return std::nullopt;
        }
        FindClose(search);
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            return std::nullopt;
        }
        FileStamp stamp;
        stamp.size = (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        stamp.written = found.ftLastWriteTime;
        return stamp;
    }

    /// @brief Shared by the polling thread and the dialog of WaitForNewFile().
    struct WaitState
    {
        fs::path target;
        std::uint32_t expected = 0;
        HANDLE stop = nullptr;          ///< Manual reset: end polling.
        HANDLE arrivedEvent = nullptr;  ///< Manual reset: set once the new build is there.
        std::atomic<bool> arrived{ false };
        ULONGLONG started = 0;
        ULONGLONG shown = 0;            ///< Second of the wait the dialog shows.
    };

    /**
     * @brief Polls the directory once a second until the file is the new build or @c stop is set.
     *
     * Opens the file itself (to read the link time) only after its size or
     * write time has changed and stayed so for two seconds, so once per
     * replacement instead of at every look; the first look right after the
     * old process ended counts as a change.
     */
    void PollForBuild(WaitState& wait)
    {
        constexpr DWORD kPollMs = 1000;
        constexpr ULONGLONG kStableMs = 2000;
        std::optional<FileStamp> last;      // seen in the previous poll
        std::optional<FileStamp> examined;  // last one whose link time was read
        ULONGLONG since = 0;
        do
        {
            const std::optional<FileStamp> now = PeekFile(wait.target);
            if (!now)
            {
                // Gone while pCloud swaps it.
                last.reset();
                continue;
            }
            if (!last || !(*last == *now))
            {
                last = now;
                since = GetTickCount64();
                continue;
            }
            if (GetTickCount64() - since < kStableMs || (examined && *examined == *now))
            {
                continue;
            }
            examined = now;
            const std::uint32_t found = LinkTimeOfFile(wait.target);
            LOG_DETAILED_MESSAGE(Debug, L"Update: looked at the file",
                                 wait.target.wstring() + L", link time " + std::to_wstring(found));
            if (found >= wait.expected)
            {
                wait.arrived = true;
                SetEvent(wait.arrivedEvent);
                return;
            }
        } while (WaitForSingleObject(wait.stop, kPollMs) == WAIT_TIMEOUT);
    }

    constexpr int kStartOldButton = 100;

    [[nodiscard]] std::wstring WaitText(const WaitState& wait)
    {
        const ULONGLONG seconds = (GetTickCount64() - wait.started) / 1000;
        wchar_t elapsed[32]{};
        swprintf_s(elapsed, L"%llu:%02llu", seconds / 60, seconds % 60);
        return L"pCloud Drive has not replaced the file yet:\n" + wait.target.wstring() +
               L"\n\nClipWatch starts by itself as soon as the new version is there. Waiting for " + elapsed +
               L".";
    }

    HRESULT CALLBACK WaitCallback(HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR data)
    {
        auto& wait = *reinterpret_cast<WaitState*>(data);
        switch (notification)
        {
        case TDN_CREATED:
            SendMessageW(dialog, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
            break;
        case TDN_TIMER:
            if (wait.arrived)
            {
                PostMessageW(dialog, WM_CLOSE, 0, 0);
                break;
            }
            if (const ULONGLONG second = (GetTickCount64() - wait.started) / 1000; second != wait.shown)
            {
                wait.shown = second;
                const std::wstring text = WaitText(wait);
                SendMessageW(dialog, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, reinterpret_cast<LPARAM>(text.c_str()));
            }
            break;
        default:
            break;
        }
        return S_OK;
    }

    /**
     * @brief Waits in the copy in %TEMP% until @p target is the expected build.
     *
     * Keeps no handle on the file in between: pCloud Drive does not replace
     * an open file and retries only minutes later. There is no time limit;
     * after a few seconds a dialog shows the wait, where one can start the
     * file as it is or cancel.
     *
     * @return @c true: start @p target (the new build, or the old one on request).
     */
    bool WaitForNewFile(const fs::path& target, std::uint32_t expected)
    {
        WaitState wait;
        wait.target = target;
        wait.expected = expected;
        wait.started = GetTickCount64();
        wait.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wait.arrivedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (wait.stop == nullptr || wait.arrivedEvent == nullptr)
        {
            if (wait.stop != nullptr)
            {
                CloseHandle(wait.stop);
            }
            if (wait.arrivedEvent != nullptr)
            {
                CloseHandle(wait.arrivedEvent);
            }
            return true;
        }
        LOG_DETAILED_MESSAGE(Info, L"Update: waiting for the new file", target.wstring());
        std::thread poller([&wait] { PollForBuild(wait); });

        bool start = true;
        if (WaitForSingleObject(wait.arrivedEvent, 5000) == WAIT_TIMEOUT)
        {
            const TASKDIALOG_BUTTON buttons[] = { { kStartOldButton, L"Start the current file now" } };
            const std::wstring text = WaitText(wait);
            TASKDIALOGCONFIG config{};
            config.cbSize = sizeof(config);
            config.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
            config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
            config.pszWindowTitle = L"ClipWatch update";
            config.pszMainIcon = TD_INFORMATION_ICON;
            config.pszMainInstruction = L"Waiting for the new version";
            config.pszContent = text.c_str();
            config.pButtons = buttons;
            config.cButtons = ARRAYSIZE(buttons);
            config.pfCallback = WaitCallback;
            config.lpCallbackData = reinterpret_cast<LONG_PTR>(&wait);
            int pressed = IDCANCEL;
            if (SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)))
            {
                if (!wait.arrived)
                {
                    start = pressed == kStartOldButton;
                }
            }
            else
            {
                // No dialog (no common controls 6): wait a quarter of an hour, then start whatever is there.
                WaitForSingleObject(wait.arrivedEvent, 15 * 60 * 1000);
            }
        }
        SetEvent(wait.stop);
        poller.join();
        CloseHandle(wait.stop);
        CloseHandle(wait.arrivedEvent);

        if (wait.arrived)
        {
            LOG_DETAILED_MESSAGE(Info, L"Update: the new file is there", target.wstring());
        }
        else if (start)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Update: starting without the new file", target.wstring());
        }
        else
        {
            LOG_DETAILED_MESSAGE(Info, L"Update: waiting for the new file cancelled", target.wstring());
        }
        return start;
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
        if (!g_automatic)
        {
            KillTimer(g_window, kCheckTimer);
            return;
        }
        const UINT interval = IsGitHubSource(source)                         ? kGitHubIntervalMs
                              : StartsWithNoCase(Trimmed(source), L"http") ? kLinkIntervalMs
                                                                             : kFolderIntervalMs;
        SetTimer(g_window, kCheckTimer, interval, nullptr);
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
        // A release is newer by its version (the tag), a build by its link time, see Updater.h.
        const bool github = result->location.kind == Location::Kind::GitHub;
        const bool newer = github ? GitHubRelease::CompareVersions(ToUtf8(result->info.version),
                                                                   ToUtf8(running.version)) > 0
                                  : result->info.linkTime > running.linkTime;
        if (newer)
        {
            g_state.status = Status::Available;
            LOG_DETAILED_MESSAGE(Info, L"Update available", github ? result->info.version : result->info.Describe());
            const std::wstring found = github ? result->info.version : std::to_wstring(result->info.linkTime);
            if (!result->interactive && g_notified != found)
            {
                g_notified = found;
                const std::string& published = result->location.release.published;
                const std::wstring when = !github            ? L"Built " + FormatLinkTime(result->info.linkTime) + L". "
                                          : published.empty() ? std::wstring()
                                                              : L"Published " + FromUtf8(published) + L". ";
                TrayIcon::ShowUpdateBalloon(L"ClipWatch " + result->info.version + L" is available",
                                            when + L"Click here to update and restart.");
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
        for (const std::wstring& warning : result->warnings)
        {
            LOG_DETAILED_MESSAGE(Warning, L"Update: file not replaced", warning);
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

    [[nodiscard]] std::wstring FormatSize(std::uint64_t bytes)
    {
        wchar_t text[32]{};
        swprintf_s(text, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        return text;
    }

    void ShowState(HWND dialog)
    {
        const bool github = g_state.location.kind == Location::Kind::GitHub;
        const GitHubRelease::Release& release = g_state.location.release;
        const std::wstring published =
            github && !release.published.empty() ? L", published " + FromUtf8(release.published) : std::wstring();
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
            text = github ? L"Up to date. The latest release on GitHub is " + g_state.available.version + published +
                                L"."
                          : L"Up to date. The source has " + g_state.available.Describe() + L".";
            break;
        case Status::Available:
            if (!github)
            {
                text = L"New version: " + g_state.available.Describe() + L".";
            }
            else
            {
                text = L"Version " + g_state.available.version + L" is available on GitHub" + published + L".\r\n";
                text += release.assetUrl.empty()
                            ? std::wstring(L"The release has no ZIP for ") + kPlatform + L"; see the release page."
                            : L"\"Update and restart\" downloads " + FromUtf8(release.assetName) +
                                  (release.assetSize != 0 ? L" (" + FormatSize(release.assetSize) + L")" : L"") + L".";
            }
            if (!g_state.message.empty())
            {
                text += L"\r\nThe last update failed: " + g_state.message;
            }
            break;
        case Status::Failed:
            text = L"Check failed: " + g_state.message;
            break;
        case Status::Installing:
            text = github ? L"Downloading " + FromUtf8(release.assetName) + L" and installing it..." : L"Updating...";
            break;
        }
        SetDlgItemTextW(dialog, IDC_UPDATE_STATUS, text.c_str());
        const bool canInstall = g_state.status == Status::Available && !g_busy && !(github && release.assetUrl.empty());
        EnableWindow(GetDlgItem(dialog, IDC_UPDATE_INSTALL), canInstall);
        EnableWindow(GetDlgItem(dialog, IDC_UPDATE_CHECK), !g_busy);
    }

    /// @brief Opens the page of the release found, or the list of releases, in the browser.
    void OpenReleasePage(HWND dialog)
    {
        const std::wstring page = FromUtf8(g_state.location.release.page);
        const std::wstring url = StartsWithNoCase(page, kGitHubPrefix) ? page : std::wstring(kReleasesPage);
        ShellExecuteW(dialog, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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
                                reinterpret_cast<LPARAM>(L"GitHub releases of kokolorix/ClipWatch"));
            CheckDlgButton(dialog, IDC_UPDATE_AUTOMATIC, g_automatic ? BST_CHECKED : BST_UNCHECKED);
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
            case IDC_UPDATE_PAGE:
                OpenReleasePage(dialog);
                return TRUE;
            case IDOK:
            {
                if (const bool automatic = IsDlgButtonChecked(dialog, IDC_UPDATE_AUTOMATIC) == BST_CHECKED;
                    automatic != g_automatic)
                {
                    // Through the main window: it keeps the setting in the settings file.
                    MainWindow::SetCheckForUpdates(automatic);
                }
                const std::wstring source = DialogSource(dialog);
                if (source != Updater::StoredSource())
                {
                    if (!Credentials::Write(kCredentialName, source))
                    {
                        MessageBoxW(dialog, L"The update source could not be stored in the Credential Manager.",
                                    L"ClipWatch", MB_OK | MB_ICONWARNING);
                        return TRUE;
                    }
                    LOG_DETAILED_MESSAGE(Info, L"Update source changed", source.empty() ? L"(GitHub)" : source);
                    g_notified.clear();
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
        // pCloud replaces the file now that nobody has it loaded.
        if (!WaitForNewFile(target, expected))
        {
            return false;  // cancelled: start nothing
        }
        // The new process waits for this one; then it can delete this copy.
        const std::wstring arguments =
            L"--updated " + std::to_wstring(GetCurrentProcessId()) + L" " + std::to_wstring(expected);
        if (const std::wstring error = Launch(target, arguments); !error.empty())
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
    // ... and from a GitHub release the old PDB and version marker beside it.
    for (const fs::path& other : { fs::path(exe).replace_extension(L".pdb"), exe.parent_path() / kMarkerName })
    {
        DeleteFileW(WithSuffix(other, L".old").c_str());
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
    if (g_automatic)
    {
        SetTimer(g_window, kCheckTimer, kFirstCheckDelayMs, nullptr);
    }
}

bool Updater::IsAutomatic() noexcept
{
    return g_automatic;
}

void Updater::SetAutomatic(bool on) noexcept
{
    if (on == g_automatic)
    {
        return;
    }
    g_automatic = on;
    if (g_window == nullptr || g_stopped)
    {
        return;
    }
    if (!on)
    {
        KillTimer(g_window, kCheckTimer);
    }
    else if (!g_busy)
    {
        // A check that runs schedules the next one itself.
        SetTimer(g_window, kCheckTimer, kFirstCheckDelayMs, nullptr);
    }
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
           (g_state.status == Status::Installing && !g_state.available.version.empty());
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

std::wstring Updater::FormatLinkTime(std::uint32_t linkTime)
{
    return ::FormatLinkTime(linkTime);
}
