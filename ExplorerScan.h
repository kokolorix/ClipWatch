/**
 * @file ExplorerScan.h
 * @brief Walks the folders and ZIP archives of the explorer for its filter and its search.
 *
 * The explorer (ExplorerWindow.h) shows its roots as a tree. With a file
 * name filter or a search text it shows only what matches, found here on a
 * worker thread:
 *
 * - the filter is a regular expression (ECMAScript syntax, case ignored)
 *   searched in the name of each file and folder, also in archives;
 * - the search is a regular expression searched line by line in the text
 *   files (and text entries of archives) whose names pass the filter, as
 *   the search of Visual Studio Code does; case is ignored unless asked.
 *
 * ZIP archives (Zip::HasArchiveExtension) count as folders. The folders
 * .git, .svn and .hg are left out, as are binary files (a NUL byte at the
 * start) and files larger than kMaxSearchBytes. Links to folders are not
 * followed.
 *
 * Only standard C++: it runs on worker threads and can be tested anywhere.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <regex>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ExplorerScan
{
    /// Files (and archive entries) larger than this are not searched, in bytes.
    constexpr std::uint64_t kMaxSearchBytes = 32ull * 1024 * 1024;

    /// Items a scan reports at most; the rest is only counted.
    constexpr std::size_t kMaxHits = 20000;

    /// Matches reported at most, in all files together.
    constexpr std::size_t kMaxMatches = 20000;

    /// Matches reported per file at most.
    constexpr std::size_t kMaxMatchesPerFile = 1000;

    /// Files and folders visited at most.
    constexpr std::size_t kMaxVisited = 1000000;

    /// What to look for, as typed; see NamePattern and TextPattern.
    struct Query
    {
        std::vector<std::filesystem::path> roots;  ///< Folders, archives or files.
        std::wstring names;                        ///< Wildcards (or a regular expression) for names; empty: all.
        bool namesRegex = false;                   ///< @c names is a regular expression.
        bool namesMatchCase = false;               ///< The name filter distinguishes case.
        std::wstring content;                      ///< Text (or a regular expression) for lines; empty: no search.
        bool contentRegex = false;                 ///< @c content is a regular expression.
        bool matchCase = false;                    ///< The search distinguishes case.
        bool wholeWord = false;                    ///< The search matches whole words only.
    };

    /**
     * @brief The name filter as an ECMAScript pattern.
     *
     * Without @p regex, @p text holds wildcards as in Explorer: @c * any
     * characters, @c ? one; several patterns are separated by @c ;. A
     * pattern with wildcards must match the whole name (@c *.cpp), one
     * without matches any name that contains it.
     */
    [[nodiscard]] std::wstring NamePattern(const std::wstring& text, bool regex);

    /// @brief The search as an ECMAScript pattern: @p text literally unless @p regex; @p wholeWord adds @c \b around it.
    [[nodiscard]] std::wstring TextPattern(const std::wstring& text, bool regex, bool wholeWord);

    /**
     * @brief Compiles the patterns of @p query.
     *
     * @param[out] names   The name filter; unset if there is none.
     * @param[out] content The search; unset if there is none.
     * @param[out] error   Why a pattern is invalid.
     * @return @c false if a pattern is invalid.
     */
    bool Prepare(const Query& query, std::wregex& names, std::wregex& content, std::wstring& error);

    /// One match in a line.
    struct Match
    {
        std::size_t  line = 0;       ///< Line, from 0.
        std::size_t  column = 0;     ///< Start in the line, in characters (UTF-16 units on Windows).
        std::size_t  length = 0;     ///< Length of the match in the line.
        std::size_t  occurrence = 0; ///< How many matches with the same text come before it in the file.
        std::wstring text;           ///< The matched text.
        std::wstring preview;        ///< The line around the match, without leading blanks, at most about 200 characters.
        std::size_t  previewStart = 0;  ///< Where the match starts in @c preview.
    };

    /// A file, folder or archive entry that matched.
    struct Hit
    {
        std::size_t root = 0;              ///< Index into Query::roots.
        std::vector<std::wstring> parts;   ///< Names from the root down to the item; empty for the root itself.
        std::size_t archivePart = static_cast<std::size_t>(-1);  ///< Index in @c parts of the archive, if the item is in one or is one.
        bool folder = false;               ///< A folder (on disk or in an archive).
        bool archive = false;              ///< The item is an archive itself.
        std::vector<Match> matches;        ///< Lines found by the search; empty for the name filter.

        /// @brief The file on disk: the item, or the archive it is in.
        std::filesystem::path file;
        /// @brief Path inside the archive ('/' separated, folders end with '/'); empty if not in one.
        std::wstring entry;
    };

    /// How it went.
    struct Summary
    {
        std::size_t visited = 0;    ///< Files and folders looked at.
        std::size_t searched = 0;   ///< Files whose text was searched.
        std::size_t hits = 0;       ///< Items that matched (also those not reported).
        std::size_t matches = 0;    ///< Lines matched (also those not reported).
        bool        limited = false;   ///< A limit was reached; not everything was reported.
        bool        cancelled = false;
    };

    /// Receives the hits in batches, on the scanning thread.
    using Sink = std::function<void(std::vector<Hit>&& hits)>;

    /**
     * @brief Compiles @p pattern as ECMAScript.
     *
     * @param[out] regex  The expression.
     * @param[out] error  Why it is invalid.
     * @return @c false if the pattern is invalid.
     */
    bool Compile(const std::wstring& pattern, bool matchCase, std::wregex& regex, std::wstring& error);

    /**
     * @brief Walks the roots and reports what matches.
     *
     * The patterns must be valid (Compile). Without either pattern nothing is reported.
     *
     * @param query What to look for.
     * @param stop  Ends the scan early; @c cancelled is set then.
     * @param sink  Gets the hits, a batch at a time.
     * @return The counts.
     */
    Summary Run(const Query& query, std::stop_token stop, const Sink& sink);

    /**
     * @brief Decodes the bytes of a file to text: BOM, otherwise UTF-8 if valid, otherwise the ANSI code page.
     *
     * @param[out] binary @c true (and nothing decoded) if the data look binary: a NUL in the first 8000 bytes.
     */
    [[nodiscard]] std::wstring DecodeText(const std::uint8_t* data, std::size_t size, bool& binary);

    /**
     * @brief Searches @p text line by line.
     *
     * @param limit Matches returned at most.
     * @param[out] total Number of matches, also those beyond @p limit.
     */
    [[nodiscard]] std::vector<Match> SearchText(std::wstring_view text, const std::wregex& regex, std::size_t limit,
                                                std::size_t& total);
}
