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

#include <array>
#include <cwchar>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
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
    constexpr wchar_t kLogFolder[] = L"ClipWatch\\Logs";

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

        std::ofstream           file;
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

    /// @brief Writes one record as a tab separated line.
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

        const std::string utf8 = ToUtf8(line);
        state.file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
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

            for (const Record& record : batch)
            {
                WriteRecord(state, record);
            }
            state.file.flush();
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
        std::wstring key = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\";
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

    /// @brief LogViewPlus, which also installs outside the App Paths key.
    std::filesystem::path FindLogViewPlus()
    {
        const std::filesystem::path registered = FindInstalledProgram(L"LogViewPlus.exe");
        if (!registered.empty())
        {
            return registered;
        }

        PWSTR folder = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder)))
        {
            return {};
        }

        std::filesystem::path candidate(folder);
        CoTaskMemFree(folder);
        candidate /= L"Programs\\LogViewPlus\\LogViewPlus.exe";

        std::error_code ec;
        return std::filesystem::exists(candidate, ec) ? candidate : std::filesystem::path();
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

    RotateLogFiles(folder);
    state.filePath = LogFileName(folder, 0);

    state.file.open(state.filePath, std::ios::binary | std::ios::trunc);
    if (!state.file)
    {
        state.filePath.clear();
        return false;
    }

    state.processColumn = BuildProcessColumn();

    const std::string header = ToUtf8(std::wstring(kHeader) + L"\r\n");
    state.file.write(header.data(), static_cast<std::streamsize>(header.size()));
    state.file.flush();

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

    state.file.flush();
    state.file.close();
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

bool OpenHtmlView(HWND owner)
{
    const std::filesystem::path log = FilePath();
    if (log.empty())
    {
        ShowMessage(owner, L"There is no log file yet.");
        return false;
    }

    const std::filesystem::path folder = ExecutablePath().parent_path();

    // Debug-Log.cmd is the intended entry point: it starts the PowerShell
    // viewer with -Serve and opens the browser once the URL is known.
    const std::filesystem::path command = folder / L"Debug-Log.cmd";
    std::error_code ec;
    if (std::filesystem::exists(command, ec))
    {
        return Launch(owner, command, QuoteArgument(log), folder);
    }

    // Fall back to the script itself, through PowerShell 7 or Windows PowerShell.
    const std::filesystem::path script = folder / L"Debug-Log.ps1";
    if (!std::filesystem::exists(script, ec))
    {
        ShowMessage(owner, L"Debug-Log.cmd was not found next to ClipWatch.exe.\n"
                           L"The build copies it there; check the post-build step.");
        return false;
    }

    std::filesystem::path shell = FindInstalledProgram(L"pwsh.exe");
    if (shell.empty())
    {
        shell = L"powershell.exe";
    }

    const std::wstring arguments = L"-NoProfile -ExecutionPolicy Bypass -File " +
                                   QuoteArgument(script) + L" -Serve " + QuoteArgument(log);
    return Launch(owner, shell, arguments, folder);
}
}
