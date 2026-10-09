/**
 * @file Log.h
 * @brief Tab separated logging with a background writer thread.
 *
 * Log entries are produced through macros so they vanish completely when
 * logging is not compiled in:
 *
 * @code
 * LOG_MESSAGE(Info, L"Window created");
 * LOG_DETAILED_MESSAGE(Warning, L"Settings not found", path.wstring());
 * {
 *     LOG_DURATION(Debug, L"GetClipboardTextContent");
 *     ...                                  // measured until the scope ends
 * }
 * @endcode
 *
 * All three go through Log::Entry, a helper whose call operators are
 * overloaded for the message-only and the message-plus-detail case;
 * Log::ScopeTimer adds the elapsed time.
 *
 * Logging is always on in Debug builds. In Release it is compiled in only
 * when @c CLIPWATCH_ENABLE_LOG is defined, for instance through the project's
 * preprocessor definitions.
 *
 * The file is written to
 * @code
 * %LOCALAPPDATA%\ClipWatch\Logs\ClipWatch.exe-Debug.log
 * @endcode
 * as tab separated UTF-8 with the column layout the Debug-Log.ps1 viewer
 * expects. Each run starts a new file; the previous nine are kept as
 * -Debug1 to -Debug9.
 *
 * Instances running at the same time share the file: only the first one
 * rotates and starts it, the others append (the Prozess column tells them
 * apart). Each batch of lines goes to the end of the file in one append-only
 * write, so lines of different instances never cut into each other. That
 * holds for local volumes; logs on network shares are not supported.
 *
 * Calling a macro only captures data and appends to a queue; formatting,
 * symbol resolution for the call stack and disk I/O happen on one background
 * thread, so the calling thread is never blocked by the file system.
 */

#pragma once

#include <windows.h>
#include <filesystem>
#include <string>
#include <string_view>

/**
 * @def CLIPWATCH_LOGGING
 * @brief 1 when log macros produce code, 0 when they compile to nothing.
 */
#if defined(_DEBUG) || defined(CLIPWATCH_ENABLE_LOG)
#define CLIPWATCH_LOGGING 1
#else
#define CLIPWATCH_LOGGING 0
#endif

namespace Log
{
    /// @brief Severity of a log entry, spelled as the viewer expects it.
    enum class Level
    {
        Trace,
        Debug,
        Info,
        Warning,
        Error
    };

    /**
     * @brief Accepts narrow and wide strings at a call site.
     *
     * Narrow text is converted using the active ANSI code page, which is what
     * narrow literals in this project are encoded in. Everything ends up as
     * UTF-8 in the file.
     */
    class Text
    {
    public:
        Text() = default;
        Text(const wchar_t* text);
        Text(std::wstring_view text);
        Text(const std::wstring& text);
        Text(std::wstring&& text) noexcept;
        Text(const char* text);
        Text(std::string_view text);
        Text(const std::string& text);

        [[nodiscard]] const std::wstring& Value() const noexcept { return m_value; }

    private:
        std::wstring m_value;
    };

    /**
     * @brief Produces a single log entry.
     *
     * Constructed by the log macros with the call site, then invoked: one
     * argument writes a message, two arguments add the detail column.
     * Instances are throw-away temporaries and hold no state of their own.
     */
    class Entry
    {
    public:
        /**
         * @param level    Severity of the entry.
         * @param file     Source file, from @c __FILE__.
         * @param line     Source line, from @c __LINE__.
         * @param function Function name, from @c __FUNCTION__.
         */
        constexpr Entry(Level level, const char* file, int line, const char* function) noexcept
            : m_level(level), m_file(file), m_line(line), m_function(function)
        {
        }

        /// @brief Writes an entry with a message.
        void operator()(const Text& message) const;

        /// @brief Writes an entry with a message and a detail.
        void operator()(const Text& message, const Text& detail) const;

    private:
        Level       m_level;
        const char* m_file;
        int         m_line;
        const char* m_function;
    };

    /**
     * @brief Measures its own lifetime and logs it when the scope ends.
     *
     * The entry is written in the destructor, so the duration covers
     * everything between the macro and the closing brace.
     */
    class ScopeTimer
    {
    public:
        ScopeTimer(Level level, const char* file, int line, const char* function,
                   const Text& message);
        ScopeTimer(Level level, const char* file, int line, const char* function,
                   const Text& message, const Text& detail);
        ~ScopeTimer();

        ScopeTimer(const ScopeTimer&) = delete;
        ScopeTimer& operator=(const ScopeTimer&) = delete;

    private:
        Level         m_level;
        const char*   m_file;
        int           m_line;
        const char*   m_function;
        std::wstring  m_message;
        std::wstring  m_detail;
        LARGE_INTEGER m_start{};
    };

    /**
     * @brief Opens the log file and starts the writer thread.
     *
     * Creates the log folder and opens the file for appending. The first
     * instance rotates the previous files and writes the header row; later
     * instances append to its file. Safe to call when logging is compiled
     * out, where it does nothing and reports success.
     *
     * @return @c true when entries can be written.
     */
    bool Start();

    /**
     * @brief Flushes the queue, stops the writer thread and closes the file.
     */
    void Stop();

    /**
     * @brief Gives the calling thread a name for the thread column.
     *
     * Uses SetThreadDescription where available, so debuggers show the name
     * as well. Call it before the thread's first log entry, because the
     * column is built once per thread.
     */
    void NameCurrentThread(const wchar_t* name);

    /// @brief %LOCALAPPDATA%\\ClipWatch\\Logs, or an empty path on failure.
    [[nodiscard]] std::filesystem::path FolderPath();

    /**
     * @brief The log file to show the user.
     *
     * The current session's file while logging runs, otherwise the most
     * recent file in the folder, or an empty path when there is none.
     */
    [[nodiscard]] std::filesystem::path FilePath();

    /// @brief Opens the log folder in the explorer.
    bool OpenFolder(HWND owner);

    /**
     * @brief Opens the log file itself.
     *
     * Prefers LogViewPlus, falls back to Excel and finally to whatever is
     * associated with the file.
     */
    bool OpenLog(HWND owner);

    /**
     * @brief Opens the interactive HTML view through Debug-Log.cmd/.ps1.
     */
    bool OpenHtmlView(HWND owner);
}

/// @cond
#define LOG_CONCAT_IMPL(a, b) a##b
#define LOG_CONCAT(a, b)      LOG_CONCAT_IMPL(a, b)
#define LOG_UNIQUE(prefix)    LOG_CONCAT(prefix, __LINE__)
/// @endcond

#if CLIPWATCH_LOGGING

/**
 * @def LOG_MESSAGE(level, message)
 * @brief Logs a message. @p level is a Log::Level enumerator without scope.
 */
#define LOG_MESSAGE(level, message) \
    ::Log::Entry(::Log::Level::level, __FILE__, __LINE__, __FUNCTION__)(message)

 /**
  * @def LOG_DETAILED_MESSAGE(level, message, detail)
  * @brief Logs a message plus a detail, e.g. a path or a parameter list.
  */
#define LOG_DETAILED_MESSAGE(level, message, detail) \
    ::Log::Entry(::Log::Level::level, __FILE__, __LINE__, __FUNCTION__)(message, detail)

  /**
   * @def LOG_DURATION(level, message)
   * @brief Logs @p message with the time spent in the enclosing scope.
   */
#define LOG_DURATION(level, message) \
    ::Log::ScopeTimer LOG_UNIQUE(logScopeTimer_)( \
        ::Log::Level::level, __FILE__, __LINE__, __FUNCTION__, message)

   /**
    * @def LOG_DURATION_DETAILED(level, message, detail)
    * @brief LOG_DURATION() with an additional detail column.
    */
#define LOG_DURATION_DETAILED(level, message, detail) \
    ::Log::ScopeTimer LOG_UNIQUE(logScopeTimer_)( \
        ::Log::Level::level, __FILE__, __LINE__, __FUNCTION__, message, detail)

#else

#define LOG_MESSAGE(level, message)                        ((void)0)
#define LOG_DETAILED_MESSAGE(level, message, detail)        ((void)0)
#define LOG_DURATION(level, message)                        ((void)0)
#define LOG_DURATION_DETAILED(level, message, detail)       ((void)0)

#endif
