/**
 * @file Log.cpp
 * @brief Implementation of the tab separated log with a background writer.
 */

#include "pch.h"
#include "framework.h"
#include "Log.h"

#include <DbgHelp.h>
#include <ShellAPI.h>
#include <ShlObj.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#pragma comment(lib, "DbgHelp.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")

namespace Log
{
namespace
{
    /// Whether log entries are produced at all; see CLIPWATCH_LOGGING.
    constexpr bool kLoggingEnabled = CLIPWATCH_LOGGING != 0;

    /// Number of stack frames captured per entry.
    constexpr USHORT kMaxFrames = 24;

    /// Frames to skip: the capture helper and the Entry call operator.
    constexpr USHORT kSkipFrames = 2;

    /// Upper bound of queued entries before new ones are dropped.
    constexpr size_t kMaxQueuedRecords = 20000;

    /// Number of previous runs kept beside the current log file.
    constexpr int kKeptLogFiles = 9;

    /// Sub directory below %LOCALAPPDATA% holding the log files.
    constexpr wchar_t kLogFolder[] = LR"(ClipWatch\Logs)";

    /// Column header, exactly what Debug-Log.ps1 expects.
    constexpr wchar_t kHeader[] =
        L"Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack";

    /// One queued log entry, resolved and formatted by the writer thread.
    struct Record
    {
        SYSTEMTIME                    time{};
        std::wstring                  thread;
        Level                         level = Level::Info;
        long long                     duration = -1;   ///< -1 when there is none.
        std::wstring                  message;
        std::wstring                  detail;
        std::string                   file;
        int                           line = 0;
        std::string                   function;
        std::array<void*, kMaxFrames> frames{};
        USHORT                        frameCount = 0;
    };

    /// Everything the logger shares between the callers and the writer.
    struct State
    {
        std::mutex              mutex;
        std::condition_variable condition;
        std::deque<Record>      queue;
        std::thread             writer;
        bool                    running = false;
        size_t                  dropped = 0;

        HANDLE                  file = INVALID_HANDLE_VALUE;  ///< Append-only, shared with other instances.
        HANDLE                  instances = nullptr;          ///< Named mutex; exists while any instance logs.
        std::string             pending;                      ///< UTF-8 of the batch being written.
        std::filesystem::path   filePath;
        std::wstring            processColumn;
    };

    /**
     * @brief The logger state, intentionally never destroyed.
     *
     * Entries can still arrive while static objects are being torn down at
     * the end of the process. A destroyed mutex or stream would turn such a
     * late entry into a crash, so the state is leaked on purpose; the
     * operating system reclaims it.
     */
    State& GetState()
    {
        static State* state = new State();
        return *state;
    }

    // --- Text conversion ---------------------------------------------------

    /// @brief Converts ANSI text to wide text.
    std::wstring Widen(std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int needed = MultiByteToWideChar(CP_ACP, 0, text.data(),
                                               static_cast<int>(text.size()), nullptr, 0);
        if (needed <= 0)
        {
            return {};
        }

        std::wstring result(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()),
                            result.data(), needed);
        return result;
    }

    /// @brief Converts wide text to UTF-8, which is what the file holds.
    std::string ToUtf8(std::wstring_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                               static_cast<int>(text.size()),
                                               nullptr, 0, nullptr, nullptr);
        if (needed <= 0)
        {
            return {};
        }

        std::string result(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            result.data(), needed, nullptr, nullptr);
        return result;
    }

    /**
     * @brief Quotes a field the way the viewer expects it.
     *
     * Line breaks would end the record, so they become spaces; embedded
     * quotes are doubled. Empty fields stay empty instead of becoming "".
     */
    std::wstring Quote(std::wstring_view text)
    {
        if (text.empty())
        {
            return {};
        }

        std::wstring result;
        result.reserve(text.size() + 2);
        result.push_back(L'"');

        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'"':  result += L"\"\""; break;
            case L'\r':
            case L'\n':
            case L'\t': result.push_back(L' '); break;   // would break the row
            default:    result.push_back(c);    break;
            }
        }

        result.push_back(L'"');
        return result;
    }

    /// @brief Formats the time column as HH:mm:ss.fff.
    std::wstring FormatTime(const SYSTEMTIME& time)
    {
        wchar_t buffer[16] = {};
        swprintf(buffer, std::size(buffer), L"%02u:%02u:%02u.%03u",
                 time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
        return buffer;
    }

    /// @brief Spelling of a level in the file.
    const wchar_t* LevelText(Level level) noexcept
    {
        switch (level)
        {
        case Level::Trace:   return L"TRACE";
        case Level::Debug:   return L"DEBUG";
        case Level::Info:    return L"INFO";
        case Level::Warning: return L"WARNING";
        case Level::Error:   return L"ERROR";
        }
        return L"INFO";
    }

    /// @brief Full path of the running executable.
    std::filesystem::path ExecutablePath()
    {
        wchar_t buffer[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        if (length == 0 || length >= std::size(buffer))
        {
            return {};
        }
        return buffer;
    }

    /// @brief "1234 (ClipWatch)" for the process column.
    std::wstring BuildProcessColumn()
    {
        const std::filesystem::path exe = ExecutablePath();
        std::wstring name = exe.empty() ? L"?" : exe.stem().wstring();
        return std::to_wstring(GetCurrentProcessId()) + L" (" + name + L")";
    }

    /**
     * @brief "1234" or "1234 (MainThread)" for the thread column.
     *
     * GetThreadDescription only exists from Windows 10 1607 on, so it is
     * resolved dynamically. The result is cached per thread.
     */
    const std::wstring& ThreadColumn()
    {
        thread_local std::wstring column;
        if (!column.empty())
        {
            return column;
        }

        column = std::to_wstring(GetCurrentThreadId());

        using GetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
        static const auto getDescription = reinterpret_cast<GetThreadDescriptionFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                   "GetThreadDescription")));

        if (getDescription != nullptr)
        {
            PWSTR description = nullptr;
            if (SUCCEEDED(getDescription(GetCurrentThread(), &description)) && description != nullptr)
            {
                if (description[0] != L'\0')
                {
                    column += L" (";
                    column += description;
                    column += L")";
                }
                LocalFree(description);
            }
        }

        return column;
    }

    // --- Call stack --------------------------------------------------------

    /// @brief Captures the current call stack into @p record.
    void CaptureStack(Record& record)
    {
        record.frameCount = RtlCaptureStackBackTrace(kSkipFrames, kMaxFrames,
                                                     record.frames.data(), nullptr);
    }

    /// @brief Starts the symbol handler; called on the writer thread only.
    void InitialiseSymbols()
    {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
        SymInitializeW(GetCurrentProcess(), nullptr, TRUE);
    }

    /// @brief Stops the symbol handler.
    void CleanUpSymbols()
    {
        SymCleanup(GetCurrentProcess());
    }

    /**
     * @brief Turns captured addresses into "N  # Module  Symbol  File(Line)".
     *
     * Frames are separated by a single carriage return inside the quoted
     * field, which is what the viewer splits on. dbghelp is not thread safe,
     * so this runs on the writer thread only.
     */
    std::wstring ResolveStack(const Record& record)
    {
        const HANDLE process = GetCurrentProcess();
        std::wstring result;

        // SYMBOL_INFOW needs room for the name behind the structure.
        alignas(SYMBOL_INFOW) std::array<unsigned char,
            sizeof(SYMBOL_INFOW) + MAX_SYM_NAME * sizeof(wchar_t)> symbolBuffer{};
        auto* symbol = reinterpret_cast<SYMBOL_INFOW*>(symbolBuffer.data());

        for (USHORT i = 0; i < record.frameCount; ++i)
        {
            if (record.frames[i] == nullptr)
            {
                break;   // End of the usable part of the stack.
            }

            const DWORD64 address = reinterpret_cast<DWORD64>(record.frames[i]);

            std::wstring module = L"?";
            IMAGEHLP_MODULEW64 moduleInfo{};
            moduleInfo.SizeOfStruct = sizeof(moduleInfo);
            if (SymGetModuleInfoW64(process, address, &moduleInfo))
            {
                const std::filesystem::path image = moduleInfo.LoadedImageName;
                module = image.empty() ? moduleInfo.ModuleName : image.filename().wstring();
            }

            symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
            symbol->MaxNameLen   = MAX_SYM_NAME;

            std::wstring name;
            DWORD64 displacement = 0;
            if (SymFromAddrW(process, address, &displacement, symbol))
            {
                name = symbol->Name;
            }
            else
            {
                wchar_t hex[32] = {};
                swprintf(hex, std::size(hex), L"0x%llX", static_cast<unsigned long long>(address));
                name = hex;
            }

            std::wstring location;
            IMAGEHLP_LINEW64 lineInfo{};
            lineInfo.SizeOfStruct = sizeof(lineInfo);
            DWORD lineDisplacement = 0;
            if (SymGetLineFromAddrW64(process, address, &lineDisplacement, &lineInfo) &&
                lineInfo.FileName != nullptr)
            {
                location = L"  ";
                location += lineInfo.FileName;
                location += L"(" + std::to_wstring(lineInfo.LineNumber) + L")";
            }

            if (!result.empty())
            {
                result.push_back(L'\r');
            }

            result += std::to_wstring(i + 1);
            result += L"  # ";
            result += module;
            result += L"  ";
            result += name;
            result += location;
        }

        return result;
    }

    // --- Writing -----------------------------------------------------------

    /**
     * @brief Appends @p bytes to the end of the log file in one call.
     *
     * The handle has FILE_APPEND_DATA access only, so every WriteFile lands
     * at the current end of the file, atomically with respect to other
     * processes appending to the same file on a local volume. A batch of
     * lines therefore never interleaves with the lines of another instance.
     */
    void AppendToFile(HANDLE file, std::string_view bytes)
    {
        while (!bytes.empty())
        {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 16u * 1024 * 1024));
            DWORD written = 0;
            if (!WriteFile(file, bytes.data(), chunk, &written, nullptr) || written == 0)
            {
                return;
            }
            bytes.remove_prefix(written);
        }
    }

    /// @brief Formats one record as a tab separated line into the pending batch.
    void WriteRecord(State& state, const Record& record)
    {
        std::wstring line;
        line.reserve(512);

        line += FormatTime(record.time);
        line += L'\t';
        line += state.processColumn;
        line += L'\t';
        line += record.thread;
        line += L'\t';
        line += LevelText(record.level);
        line += L'\t';
        if (record.duration >= 0)
        {
            line += std::to_wstring(record.duration);
        }
        line += L'\t';
        line += Quote(record.message);
        line += L'\t';
        line += Widen(record.function);
        line += L'\t';
        line += Widen(record.file);
        line += L"(" + std::to_wstring(record.line) + L")";
        line += L'\t';
        line += Quote(record.detail);
        line += L'\t';

        const std::wstring stack = ResolveStack(record);
        if (!stack.empty())
        {
            // Quoted by hand: the carriage returns between frames have to
            // survive, so Quote() cannot be used here.
            line += L'"';
            line += stack;
            line += L'"';
        }
        line += L"\r\n";

        state.pending += ToUtf8(line);
    }

    /// @brief Body of the background writer thread.
    void WriterThread()
    {
        State& state = GetState();
        InitialiseSymbols();

        for (;;)
        {
            std::deque<Record> batch;
            {
                std::unique_lock<std::mutex> lock(state.mutex);
                state.condition.wait(lock,
                    [&state] { return !state.queue.empty() || !state.running; });

                if (state.queue.empty() && !state.running)
                {
                    break;
                }
                batch.swap(state.queue);
            }

            // The whole batch in one write: a line can never be split by the
            // lines of another instance writing to the same file.
            state.pending.clear();
            for (const Record& record : batch)
            {
                WriteRecord(state, record);
            }
            AppendToFile(state.file, state.pending);
        }

        CleanUpSymbols();
    }

    /// @brief Appends a record to the queue, dropping it when the queue is full.
    void Enqueue(Record&& record)
    {
        State& state = GetState();
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (!state.running)
            {
                return;
            }
            if (state.queue.size() >= kMaxQueuedRecords)
            {
                ++state.dropped;
                return;
            }
            state.queue.push_back(std::move(record));
        }
        state.condition.notify_one();
    }

    /**
     * @brief Builds a record from a call site, ready to be queued.
     */
    Record MakeRecord(Level level, const char* file, int line, const char* function,
                      std::wstring message, std::wstring detail, long long duration)
    {
        Record record;
        GetLocalTime(&record.time);
        record.thread   = ThreadColumn();
        record.level    = level;
        record.duration = duration;
        record.message  = std::move(message);
        record.detail   = std::move(detail);
        record.file     = file != nullptr ? file : "";
        record.line     = line;
        record.function = function != nullptr ? function : "";
        CaptureStack(record);
        return record;
    }

    // --- Files -------------------------------------------------------------

    /// @brief Path of the log file of run @p index; 0 is the current one.
    std::filesystem::path LogFileName(const std::filesystem::path& folder, int index)
    {
        const std::filesystem::path exe = ExecutablePath();
        std::wstring name = exe.empty() ? L"ClipWatch.exe" : exe.filename().wstring();
        name += L"-Debug";
        if (index > 0)
        {
            name += std::to_wstring(index);
        }
        name += L".log";
        return folder / name;
    }

    /**
     * @brief Shifts the previous log files one position up.
     *
     * -Debug9 is discarded, -Debug becomes -Debug1. Files that cannot be
     * moved, for instance because a viewer holds them open, are left alone.
     */
    void RotateLogFiles(const std::filesystem::path& folder)
    {
        std::error_code ec;
        std::filesystem::remove(LogFileName(folder, kKeptLogFiles), ec);

        for (int index = kKeptLogFiles - 1; index >= 0; --index)
        {
            const std::filesystem::path from = LogFileName(folder, index);
            if (std::filesystem::exists(from, ec))
            {
                std::filesystem::rename(from, LogFileName(folder, index + 1), ec);
            }
        }
    }

    /// @brief Most recently written *.log in @p folder, or an empty path.
    std::filesystem::path NewestLogFile(const std::filesystem::path& folder)
    {
        std::error_code ec;
        std::filesystem::path newest;
        std::filesystem::file_time_type newestTime{};

        for (const auto& item : std::filesystem::directory_iterator(folder, ec))
        {
            if (ec)
            {
                break;
            }
            if (!item.is_regular_file(ec) || item.path().extension() != L".log")
            {
                continue;
            }

            const auto time = item.last_write_time(ec);
            if (!ec && (newest.empty() || time > newestTime))
            {
                newest = item.path();
                newestTime = time;
            }
        }

        return newest;
    }

    /// Longest wait for another instance that is just starting its log.
    constexpr DWORD kStartTimeoutMs = 5000;

    /**
     * @brief Name of the mutex shared by all instances writing @p path.
     *
     * Object names must not contain backslashes, so the path is hashed.
     * "Local\\" limits it to the session, like the per-user log folder.
     */
    std::wstring InstanceMutexName(const std::filesystem::path& path)
    {
        std::wstring key = path.wstring();
        CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));

        wchar_t hash[17] = {};
        swprintf_s(hash, L"%016llx", static_cast<unsigned long long>(std::hash<std::wstring>{}(key)));
        return std::wstring(LR"(Local\ClipWatch.Log.)") + hash;
    }

    /**
     * @brief Opens the log file for appending, shared with other instances.
     *
     * The file is never truncated. The first instance has moved the previous
     * file away already (RotateLogFiles); if that failed, because a viewer
     * holds it without FILE_SHARE_DELETE, this run is appended to it. An
     * instance that wrongly takes itself for the first one (the mutex is per
     * session) can therefore split the log, but never erase lines that
     * another instance has written.
     *
     * @param path The log file.
     * @return The handle, or INVALID_HANDLE_VALUE.
     */
    HANDLE OpenLogFile(const std::filesystem::path& path)
    {
        constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

        // FILE_APPEND_DATA without FILE_WRITE_DATA: every write goes to the
        // end. FILE_READ_ATTRIBUTES for the size check of the header.
        return CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, kShare, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }

    // --- Viewers -----------------------------------------------------------

    /// @brief Reads a string value from the registry.
    std::wstring ReadRegistryString(HKEY root, const wchar_t* key, const wchar_t* value)
    {
        DWORD bytes = 0;
        if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS)
        {
            return {};
        }

        std::wstring result(bytes / sizeof(wchar_t), L'\0');
        if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, result.data(), &bytes) != ERROR_SUCCESS)
        {
            return {};
        }

        result.resize(wcslen(result.c_str()));
        if (result.size() >= 2 && result.front() == L'"' && result.back() == L'"')
        {
            result = result.substr(1, result.size() - 2);
        }
        return result;
    }

    /**
     * @brief Looks an executable up in the registry's App Paths.
     *
     * @return The full path, or an empty path when the program is not installed.
     */
    std::filesystem::path FindInstalledProgram(const wchar_t* executable)
    {
        std::wstring key = LR"(Software\Microsoft\Windows\CurrentVersion\App Paths\)";
        key += executable;

        for (const HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE })
        {
            const std::wstring path = ReadRegistryString(root, key.c_str(), nullptr);
            std::error_code ec;
            if (!path.empty() && std::filesystem::exists(path, ec))
            {
                return path;
            }
        }

        return {};
    }

    /// @brief @p path when it names an existing file, otherwise an empty path.
    std::filesystem::path ExistingFile(const std::filesystem::path& path)
    {
        std::error_code ec;
        return !path.empty() && std::filesystem::is_regular_file(path, ec) ? path : std::filesystem::path();
    }

    /**
     * @brief Looks a program up in the uninstall entries of the registry.
     *
     * Every installer registers there, wherever it puts the files, so this
     * finds per-user installations as well (HKCU, e.g. below
     * %LOCALAPPDATA%). The executable is taken from InstallLocation, or else
     * from DisplayIcon, which usually points at it ("C:\...\App.exe,0").
     *
     * @param displayName Start of the entry's DisplayName, case-insensitive.
     * @param executable  File name of the program.
     */
    std::filesystem::path FindUninstallEntry(std::wstring_view displayName, const wchar_t* executable)
    {
        struct Root
        {
            HKEY           key;
            const wchar_t* path;
        };
        static const Root kRoots[] = {
            { HKEY_CURRENT_USER,  LR"(Software\Microsoft\Windows\CurrentVersion\Uninstall)" },
            { HKEY_LOCAL_MACHINE, LR"(Software\Microsoft\Windows\CurrentVersion\Uninstall)" },
            { HKEY_LOCAL_MACHINE, LR"(Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall)" },
        };

        for (const Root& root : kRoots)
        {
            HKEY uninstall = nullptr;
            if (RegOpenKeyExW(root.key, root.path, 0, KEY_READ, &uninstall) != ERROR_SUCCESS)
            {
                continue;
            }

            std::filesystem::path found;
            wchar_t name[256];
            for (DWORD index = 0; found.empty(); ++index)
            {
                DWORD length = static_cast<DWORD>(std::size(name));
                const LSTATUS status = RegEnumKeyExW(uninstall, index, name, &length, nullptr, nullptr, nullptr, nullptr);
                if (status == ERROR_NO_MORE_ITEMS)
                {
                    break;
                }
                if (status != ERROR_SUCCESS)
                {
                    continue;
                }

                const std::wstring entry = std::wstring(root.path) + L"\\" + name;
                const std::wstring title = ReadRegistryString(root.key, entry.c_str(), L"DisplayName");
                if (title.size() < displayName.size() ||
                    CompareStringOrdinal(title.c_str(), static_cast<int>(displayName.size()),
                                         displayName.data(), static_cast<int>(displayName.size()), TRUE) != CSTR_EQUAL)
                {
                    continue;
                }

                const std::wstring location = ReadRegistryString(root.key, entry.c_str(), L"InstallLocation");
                if (!location.empty())
                {
                    found = ExistingFile(std::filesystem::path(location) / executable);
                }
                if (found.empty())
                {
                    std::wstring icon = ReadRegistryString(root.key, entry.c_str(), L"DisplayIcon");
                    if (const std::size_t comma = icon.rfind(L','); comma != std::wstring::npos &&
                        icon.find_first_not_of(L"-0123456789", comma + 1) == std::wstring::npos)
                    {
                        icon.erase(comma);  // icon index
                    }
                    if (!icon.empty() && icon.front() == L'"' && icon.back() == L'"' && icon.size() >= 2)
                    {
                        icon = icon.substr(1, icon.size() - 2);
                    }
                    const std::filesystem::path iconPath(icon);
                    if (_wcsicmp(iconPath.filename().c_str(), executable) == 0)
                    {
                        found = ExistingFile(iconPath);
                    }
                }
            }

            RegCloseKey(uninstall);
            if (!found.empty())
            {
                return found;
            }
        }
        return {};
    }

    /// @brief A known folder, or an empty path.
    std::filesystem::path KnownFolder(REFKNOWNFOLDERID id)
    {
        PWSTR folder = nullptr;
        if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &folder)))
        {
            return {};
        }
        std::filesystem::path path(folder);
        CoTaskMemFree(folder);
        return path;
    }

    /**
     * @brief LogViewPlus, which often installs outside the App Paths key.
     *
     * Tried in turn: App Paths, the uninstall entries, then the folders the
     * per-user and per-machine installers use.
     */
    std::filesystem::path FindLogViewPlus()
    {
        constexpr wchar_t kExecutable[] = L"LogViewPlus.exe";

        if (std::filesystem::path path = FindInstalledProgram(kExecutable); !path.empty())
        {
            return path;
        }
        if (std::filesystem::path path = FindUninstallEntry(L"LogViewPlus", kExecutable); !path.empty())
        {
            return path;
        }

        const std::filesystem::path localAppData = KnownFolder(FOLDERID_LocalAppData);
        const std::filesystem::path candidates[] = {
            localAppData.empty() ? std::filesystem::path() : localAppData / L"LogViewPlus",
            localAppData.empty() ? std::filesystem::path() : localAppData / LR"(Programs\LogViewPlus)",
            KnownFolder(FOLDERID_ProgramFiles) / L"LogViewPlus",
            KnownFolder(FOLDERID_ProgramFilesX86) / L"LogViewPlus",
        };
        for (const std::filesystem::path& folder : candidates)
        {
            if (!folder.empty() && folder.has_root_path())
            {
                if (std::filesystem::path path = ExistingFile(folder / kExecutable); !path.empty())
                {
                    return path;
                }
            }
        }
        return {};
    }

    /**
     * @brief Environment block for a child process with the PATH read afresh.
     *
     * A process keeps the PATH it was started with (under the debugger that is
     * the one of Visual Studio), so directories added to the machine or user
     * PATH since then would be missing. They are appended from the registry.
     */
    std::wstring FreshEnvironment()
    {
        std::wstring path;
        if (const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0); size > 0)
        {
            path.resize(size);
            path.resize(GetEnvironmentVariableW(L"PATH", path.data(), size));
        }

        const std::pair<HKEY, const wchar_t*> sources[] = {
            { HKEY_LOCAL_MACHINE, LR"(SYSTEM\CurrentControlSet\Control\Session Manager\Environment)" },
            { HKEY_CURRENT_USER, L"Environment" },
        };
        for (const auto& [root, key] : sources)
        {
            DWORD bytes = 0;
            constexpr DWORD kTypes = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;  // expanded by RegGetValue
            if (RegGetValueW(root, key, L"Path", kTypes, nullptr, nullptr, &bytes) != ERROR_SUCCESS)
            {
                continue;
            }
            std::wstring value(bytes / sizeof(wchar_t), L'\0');
            if (RegGetValueW(root, key, L"Path", kTypes, nullptr, value.data(), &bytes) != ERROR_SUCCESS)
            {
                continue;
            }
            value.resize(wcslen(value.c_str()));
            if (!value.empty())
            {
                if (!path.empty() && path.back() != L';')
                {
                    path += L';';
                }
                path += value;
            }
        }

        std::wstring block;
        if (wchar_t* variables = GetEnvironmentStringsW(); variables != nullptr)
        {
            for (const wchar_t* entry = variables; *entry != L'\0'; entry += wcslen(entry) + 1)
            {
                if (_wcsnicmp(entry, L"PATH=", 5) != 0)
                {
                    block += entry;
                    block += L'\0';
                }
            }
            FreeEnvironmentStringsW(variables);
        }
        block += L"PATH=" + path;
        block += L'\0';
        block += L'\0';
        return block;
    }

    /**
     * @brief Looks a program up on the PATH with "where".
     *
     * @return The first hit, or an empty path when nothing was found.
     */
    std::filesystem::path FindWithWhere(const wchar_t* name)
    {
        SECURITY_ATTRIBUTES inheritable = { sizeof(inheritable), nullptr, TRUE };
        HANDLE read = nullptr;
        HANDLE write = nullptr;
        if (!CreatePipe(&read, &write, &inheritable, 0))
        {
            return {};
        }
        SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);

        // A GUI process may have no usable stdin, so give "where" an empty one.
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

        wchar_t systemDirectory[MAX_PATH] = {};
        const UINT length = GetSystemDirectoryW(systemDirectory, static_cast<UINT>(std::size(systemDirectory)));
        std::wstring commandLine = L"\"";
        commandLine += length > 0 && length < std::size(systemDirectory) ? std::wstring(systemDirectory) + L"\\" : std::wstring();
        commandLine += L"where.exe\" ";
        commandLine += name;

        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
        startup.hStdInput = input != INVALID_HANDLE_VALUE ? input : nullptr;
        startup.hStdOutput = write;
        startup.hStdError = write;

        std::wstring environment = FreshEnvironment();
        PROCESS_INFORMATION process = {};
        const BOOL started = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                            environment.data(), nullptr, &startup, &process);
        CloseHandle(write);  // otherwise ReadFile never ends
        if (input != INVALID_HANDLE_VALUE)
        {
            CloseHandle(input);
        }
        if (!started)
        {
            CloseHandle(read);
            return {};
        }

        std::string output;
        char buffer[512];
        DWORD count = 0;
        while (ReadFile(read, buffer, static_cast<DWORD>(sizeof(buffer)), &count, nullptr) && count > 0)
        {
            output.append(buffer, count);
        }
        WaitForSingleObject(process.hProcess, 5000);
        DWORD exitCode = 1;
        GetExitCodeProcess(process.hProcess, &exitCode);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
        CloseHandle(read);

        if (const std::size_t end = output.find_first_of("\r\n"); end != std::string::npos)
        {
            output.resize(end);  // first hit only
        }
        if (exitCode != 0 || output.empty())
        {
            return {};
        }

        const int wide = MultiByteToWideChar(CP_OEMCP, 0, output.data(), static_cast<int>(output.size()), nullptr, 0);
        if (wide <= 0)
        {
            return {};
        }
        std::wstring path(static_cast<std::size_t>(wide), L'\0');
        MultiByteToWideChar(CP_OEMCP, 0, output.data(), static_cast<int>(output.size()), path.data(), wide);
        return ExistingFile(path);
    }

    /// @brief Shows a message box owned by @p owner.
    void ShowMessage(HWND owner, const std::wstring& text)
    {
        MessageBoxW(owner, text.c_str(), L"ClipWatch", MB_OK | MB_ICONINFORMATION);
    }

    /// @brief Starts @p application with @p arguments.
    bool Launch(HWND owner, const std::filesystem::path& application,
                const std::wstring& arguments, const std::filesystem::path& workingDirectory)
    {
        const HINSTANCE result = ShellExecuteW(owner, L"open", application.c_str(),
                                               arguments.empty() ? nullptr : arguments.c_str(),
                                               workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
                                               SW_SHOWNORMAL);
        return reinterpret_cast<INT_PTR>(result) > 32;
    }

    /// @brief Wraps a path in quotes for use as a command line argument.
    std::wstring QuoteArgument(const std::filesystem::path& path)
    {
        return L"\"" + path.wstring() + L"\"";
    }
}

// --- Text --------------------------------------------------------------

Text::Text(const wchar_t* text) : m_value(text != nullptr ? text : L"") {}
Text::Text(std::wstring_view text) : m_value(text) {}
Text::Text(const std::wstring& text) : m_value(text) {}
Text::Text(std::wstring&& text) noexcept : m_value(std::move(text)) {}
Text::Text(const char* text) : m_value(Widen(text != nullptr ? text : "")) {}
Text::Text(std::string_view text) : m_value(Widen(text)) {}
Text::Text(const std::string& text) : m_value(Widen(text)) {}

// --- Entry -------------------------------------------------------------

void Entry::operator()(const Text& message) const
{
    Enqueue(MakeRecord(m_level, m_file, m_line, m_function, message.Value(), {}, -1));
}

void Entry::operator()(const Text& message, const Text& detail) const
{
    Enqueue(MakeRecord(m_level, m_file, m_line, m_function, message.Value(), detail.Value(), -1));
}

// --- ScopeTimer --------------------------------------------------------

ScopeTimer::ScopeTimer(Level level, const char* file, int line, const char* function,
                       const Text& message)
    : m_level(level), m_file(file), m_line(line), m_function(function),
      m_message(message.Value())
{
    QueryPerformanceCounter(&m_start);
}

ScopeTimer::ScopeTimer(Level level, const char* file, int line, const char* function,
                       const Text& message, const Text& detail)
    : m_level(level), m_file(file), m_line(line), m_function(function),
      m_message(message.Value()), m_detail(detail.Value())
{
    QueryPerformanceCounter(&m_start);
}

ScopeTimer::~ScopeTimer()
{
    LARGE_INTEGER end{};
    LARGE_INTEGER frequency{};
    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&frequency);

    long long milliseconds = 0;
    if (frequency.QuadPart > 0)
    {
        milliseconds = ((end.QuadPart - m_start.QuadPart) * 1000) / frequency.QuadPart;
    }

    // The entry carries a duration, so it is built here rather than through
    // the call operators of Entry.
    Enqueue(MakeRecord(m_level, m_file, m_line, m_function,
                       std::move(m_message), std::move(m_detail), milliseconds));
}

// --- Life cycle --------------------------------------------------------

bool Start()
{
    // Compiled out: no file is created, but the menu entries still reach the
    // logs of earlier runs. Checked at run time rather than with #if, so the
    // whole implementation keeps compiling in every configuration.
    if (!kLoggingEnabled)
    {
        return true;
    }

    const std::filesystem::path folder = FolderPath();
    if (folder.empty())
    {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec)
    {
        return false;
    }

    State& state = GetState();
    state.filePath = LogFileName(folder, 0);

    // Several instances share one file. A named mutex, created with initial
    // ownership, tells whether another instance is logging already and
    // serialises the start: only the first one rotates and starts a new
    // file, the others wait for that and then append.
    state.instances = CreateMutexW(nullptr, TRUE, InstanceMutexName(state.filePath).c_str());
    const bool first = state.instances == nullptr || GetLastError() != ERROR_ALREADY_EXISTS;
    bool owned = state.instances != nullptr && first;
    if (!first)
    {
        // WAIT_ABANDONED (an instance died while starting) grants ownership too.
        const DWORD wait = WaitForSingleObject(state.instances, kStartTimeoutMs);
        owned = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
    }

    if (first)
    {
        RotateLogFiles(folder);
    }
    state.file = OpenLogFile(state.filePath);

    if (state.file != INVALID_HANDLE_VALUE)
    {
        // Header only in a new file; the waiting instances find it written.
        LARGE_INTEGER size{};
        if (GetFileSizeEx(state.file, &size) && size.QuadPart == 0)
        {
            AppendToFile(state.file, ToUtf8(std::wstring(kHeader) + L"\r\n"));
        }
    }

    if (owned)
    {
        ReleaseMutex(state.instances);
    }

    if (state.file == INVALID_HANDLE_VALUE)
    {
        state.filePath.clear();
        if (state.instances != nullptr)
        {
            CloseHandle(state.instances);
            state.instances = nullptr;
        }
        return false;
    }

    state.processColumn = BuildProcessColumn();

    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.running = true;
    }
    state.writer = std::thread(WriterThread);

    return true;
}

void Stop()
{
    State& state = GetState();
    if (!state.writer.joinable())
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.running = false;
    }
    state.condition.notify_one();
    state.writer.join();

    CloseHandle(state.file);
    state.file = INVALID_HANDLE_VALUE;
    if (state.instances != nullptr)
    {
        CloseHandle(state.instances);
        state.instances = nullptr;
    }
}

void NameCurrentThread(const wchar_t* name)
{
    if (name == nullptr)
    {
        return;
    }

    using SetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static const auto setDescription = reinterpret_cast<SetThreadDescriptionFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                               "SetThreadDescription")));

    if (setDescription != nullptr)
    {
        setDescription(GetCurrentThread(), name);
    }
}

std::filesystem::path FolderPath()
{
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &folder)))
    {
        return {};
    }

    std::filesystem::path path(folder);
    CoTaskMemFree(folder);
    return path / kLogFolder;
}

std::filesystem::path FilePath()
{
    State& state = GetState();

    std::error_code ec;
    if (!state.filePath.empty() && std::filesystem::exists(state.filePath, ec))
    {
        return state.filePath;
    }

    const std::filesystem::path folder = FolderPath();
    if (folder.empty() || !std::filesystem::exists(folder, ec))
    {
        return {};
    }

    return NewestLogFile(folder);
}

// --- Menu actions ------------------------------------------------------

bool OpenFolder(HWND owner)
{
    const std::filesystem::path folder = FolderPath();
    std::error_code ec;
    if (folder.empty() || !std::filesystem::exists(folder, ec))
    {
        ShowMessage(owner, L"There is no log folder yet.");
        return false;
    }

    // Select the current log file inside the folder when there is one.
    const std::filesystem::path log = FilePath();
    if (!log.empty())
    {
        return Launch(owner, L"explorer.exe", L"/select," + QuoteArgument(log), {});
    }

    return Launch(owner, folder, {}, {});
}

bool OpenLog(HWND owner)
{
    const std::filesystem::path log = FilePath();
    if (log.empty())
    {
        ShowMessage(owner, L"There is no log file yet.");
        return false;
    }

    const std::filesystem::path logViewer = FindWithWhere(L"LogViewer");
    if (!logViewer.empty())
    {
        return Launch(owner, logViewer, QuoteArgument(log), log.parent_path());
    }

    const std::filesystem::path logViewPlus = FindLogViewPlus();
    if (!logViewPlus.empty())
    {
        return Launch(owner, logViewPlus, QuoteArgument(log), log.parent_path());
    }

    const std::filesystem::path excel = FindInstalledProgram(L"excel.exe");
    if (!excel.empty())
    {
        return Launch(owner, excel, QuoteArgument(log), log.parent_path());
    }

    // Neither is installed: hand the file to whatever is associated with it.
    return Launch(owner, log, {}, log.parent_path());
}
}
