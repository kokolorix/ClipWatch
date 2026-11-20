/**
 * @file ExplorerScan.cpp
 * @brief Implementation of the explorer's filter and search.
 */

#include "pch.h"  // first: MSVC skips everything before the precompiled header
#ifdef _WIN32
#include <windows.h>
#endif
#include "ExplorerScan.h"
#include "ZipArchive.h"
#include <algorithm>
#include <chrono>
#include <cwchar>
#include <cwctype>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace
{
    /// Hits are handed over in batches of this size, or after this time.
    constexpr std::size_t kBatchSize = 200;
    constexpr auto kBatchTime = std::chrono::milliseconds(150);

    /// Characters of a line shown around a match.
    constexpr std::size_t kPreviewBefore = 40;
    constexpr std::size_t kPreviewLength = 200;

    /// Lines longer than this are searched only in their first part: std::regex recurses.
    constexpr std::size_t kMaxLineLength = 64 * 1024;

    [[nodiscard]] bool Skipped(const std::wstring& folder)
    {
        return folder == L".git" || folder == L".svn" || folder == L".hg";
    }

    [[nodiscard]] bool LessName(const std::wstring& a, const std::wstring& b)
    {
#ifdef _WIN32
        const int result = CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(),
                                                static_cast<int>(b.size()), TRUE);
        if (result != CSTR_EQUAL)
        {
            return result == CSTR_LESS_THAN;
        }
        return a < b;
#else
        std::wstring x = a;
        std::wstring y = b;
        for (wchar_t& c : x) c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
        for (wchar_t& c : y) c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
        return x != y ? x < y : a < b;
#endif
    }

    /// @brief Appends code point @p c to @p text, as a surrogate pair where wchar_t has 16 bits.
    void AppendCodePoint(std::wstring& text, char32_t c)
    {
        if constexpr (sizeof(wchar_t) == 2)
        {
            if (c >= 0x10000)
            {
                c -= 0x10000;
                text.push_back(static_cast<wchar_t>(0xD800 + (c >> 10)));
                text.push_back(static_cast<wchar_t>(0xDC00 + (c & 0x3FF)));
                return;
            }
        }
        text.push_back(static_cast<wchar_t>(c));
    }

    /// @brief Strict UTF-8; @c false at the first invalid sequence.
    bool DecodeUtf8(const std::uint8_t* data, std::size_t size, std::wstring& text)
    {
        text.clear();
        text.reserve(size);
        std::size_t i = 0;
        while (i < size)
        {
            const std::uint8_t lead = data[i];
            if (lead < 0x80)
            {
                text.push_back(static_cast<wchar_t>(lead));
                ++i;
                continue;
            }
            int length = 0;
            char32_t c = 0;
            if ((lead & 0xE0) == 0xC0) { length = 2; c = lead & 0x1F; }
            else if ((lead & 0xF0) == 0xE0) { length = 3; c = lead & 0x0F; }
            else if ((lead & 0xF8) == 0xF0) { length = 4; c = lead & 0x07; }
            else { return false; }
            if (size - i < static_cast<std::size_t>(length))
            {
                return false;
            }
            for (int k = 1; k < length; ++k)
            {
                const std::uint8_t next = data[i + static_cast<std::size_t>(k)];
                if ((next & 0xC0) != 0x80)
                {
                    return false;
                }
                c = (c << 6) | (next & 0x3F);
            }
            if ((length == 2 && c < 0x80) || (length == 3 && c < 0x800) || (length == 4 && (c < 0x10000 || c > 0x10FFFF)) ||
                (c >= 0xD800 && c <= 0xDFFF))
            {
                return false;
            }
            AppendCodePoint(text, c);
            i += static_cast<std::size_t>(length);
        }
        return true;
    }

    std::wstring DecodeAnsi(const std::uint8_t* data, std::size_t size)
    {
#ifdef _WIN32
        if (size == 0 || size > 0x7FFFFFFF)
        {
            return {};
        }
        const auto* text = reinterpret_cast<const char*>(data);
        const int count = MultiByteToWideChar(CP_ACP, 0, text, static_cast<int>(size), nullptr, 0);
        std::wstring result(static_cast<std::size_t>(std::max(count, 0)), L'\0');
        MultiByteToWideChar(CP_ACP, 0, text, static_cast<int>(size), result.data(), count);
        return result;
#else
        return std::wstring(data, data + size);  // Latin-1
#endif
    }

    std::wstring DecodeUtf16(const std::uint8_t* data, std::size_t size, bool bigEndian)
    {
        std::wstring text;
        text.reserve(size / 2);
        for (std::size_t i = 0; i + 1 < size; i += 2)
        {
            const auto unit = static_cast<char16_t>(bigEndian ? (data[i] << 8) | data[i + 1] : data[i] | (data[i + 1] << 8));
            if constexpr (sizeof(wchar_t) == 2)
            {
                text.push_back(static_cast<wchar_t>(unit));
            }
            else
            {
                // Pairs joined where wchar_t holds whole code points.
                if (unit >= 0xD800 && unit <= 0xDBFF && i + 3 < size)
                {
                    const auto low = static_cast<char16_t>(bigEndian ? (data[i + 2] << 8) | data[i + 3]
                                                                     : data[i + 2] | (data[i + 3] << 8));
                    if (low >= 0xDC00 && low <= 0xDFFF)
                    {
                        AppendCodePoint(text, 0x10000 + ((static_cast<char32_t>(unit) - 0xD800) << 10) + (low - 0xDC00));
                        i += 2;
                        continue;
                    }
                }
                text.push_back(static_cast<wchar_t>(unit));
            }
        }
        return text;
    }

    /// @brief @p text with the characters that mean something in ECMAScript escaped.
    std::wstring Escape(std::wstring_view text)
    {
        std::wstring escaped;
        for (const wchar_t c : text)
        {
            if (std::wcschr(L"\\^$.|?*+()[]{}/", c) != nullptr && c != L'\0')
            {
                escaped += L'\\';
            }
            escaped += c;
        }
        return escaped;
    }

    struct Walker
    {
        const ExplorerScan::Query& query;
        std::stop_token stop;
        const ExplorerScan::Sink& sink;
        ExplorerScan::Summary summary;
        std::wregex names;
        std::wregex content;
        bool hasNames = false;
        bool hasContent = false;
        std::vector<ExplorerScan::Hit> batch;
        std::chrono::steady_clock::time_point lastFlush = std::chrono::steady_clock::now();

        [[nodiscard]] bool Stopped()
        {
            if (stop.stop_requested())
            {
                summary.cancelled = true;
                return true;
            }
            if (summary.visited >= ExplorerScan::kMaxVisited || summary.matches >= ExplorerScan::kMaxMatches ||
                summary.hits >= ExplorerScan::kMaxHits)
            {
                summary.limited = true;
                return true;
            }
            return false;
        }

        void Flush(bool force)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!batch.empty() && (force || batch.size() >= kBatchSize || now - lastFlush >= kBatchTime))
            {
                sink(std::move(batch));
                batch.clear();
                lastFlush = now;
            }
        }

        void Report(ExplorerScan::Hit&& hit)
        {
            ++summary.hits;
            batch.push_back(std::move(hit));
            Flush(false);
        }

        [[nodiscard]] bool NameMatches(const std::wstring& name) const
        {
            if (!hasNames)
            {
                return true;
            }
            try
            {
                return std::regex_search(name, names);
            }
            catch (const std::regex_error&)
            {
                return false;
            }
        }

        /// @brief The name filter, or the search on @p data (read on demand).
        template <typename ReadData>
        void Consider(ExplorerScan::Hit&& hit, const std::wstring& name, bool searchable, ReadData&& read)
        {
            if (!NameMatches(name))
            {
                return;
            }
            if (!hasContent)
            {
                Report(std::move(hit));
                return;
            }
            if (!searchable)
            {
                return;
            }
            std::vector<std::uint8_t> data;
            if (!read(data))
            {
                return;
            }
            bool binary = false;
            const std::wstring text = ExplorerScan::DecodeText(data.data(), data.size(), binary);
            if (binary)
            {
                return;
            }
            ++summary.searched;
            std::size_t total = 0;
            const std::size_t room = ExplorerScan::kMaxMatches - std::min(summary.matches, ExplorerScan::kMaxMatches);
            hit.matches = ExplorerScan::SearchText(text, content, std::min(room, ExplorerScan::kMaxMatchesPerFile), total);
            summary.matches += total;
            if (total > hit.matches.size())
            {
                summary.limited = true;
            }
            if (!hit.matches.empty())
            {
                Report(std::move(hit));
            }
        }

        void VisitArchive(std::size_t root, const std::vector<std::wstring>& parts, const fs::path& archive)
        {
            const Zip::Directory directory = Zip::ReadDirectory(archive, stop);
            const Zip::Tree tree = Zip::BuildTree(directory);
            const std::size_t archivePart = parts.empty() ? static_cast<std::size_t>(-1) : parts.size() - 1;

            // Depth first in the order of the tree, as the explorer shows it.
            struct Pending
            {
                int node;
                std::vector<std::wstring> parts;
            };
            std::vector<Pending> stack;
            const Zip::Tree::Node& top = tree.nodes.front();
            for (auto it = top.children.rbegin(); it != top.children.rend(); ++it)
            {
                stack.push_back({ *it, parts });
            }
            while (!stack.empty() && !Stopped())
            {
                Pending current = std::move(stack.back());
                stack.pop_back();
                const Zip::Tree::Node& node = tree.nodes[static_cast<std::size_t>(current.node)];
                ++summary.visited;
                current.parts.push_back(node.name);

                ExplorerScan::Hit hit;
                hit.root = root;
                hit.parts = current.parts;
                hit.archivePart = archivePart;
                hit.folder = node.folder;
                hit.file = archive;
                hit.entry = node.path;
                if (node.folder)
                {
                    if (!hasContent && NameMatches(node.name))
                    {
                        Report(std::move(hit));
                    }
                    for (auto it = node.children.rbegin(); it != node.children.rend(); ++it)
                    {
                        stack.push_back({ *it, current.parts });
                    }
                    continue;
                }
                const Zip::Entry& entry = directory.entries[static_cast<std::size_t>(node.entry)];
                Consider(std::move(hit), node.name, entry.Readable() && entry.size <= ExplorerScan::kMaxSearchBytes,
                         [&](std::vector<std::uint8_t>& data)
                         {
                             std::wstring problem;
                             return Zip::Read(archive, directory, entry, ExplorerScan::kMaxSearchBytes, data, problem);
                         });
            }
        }

        void VisitFile(std::size_t root, const std::vector<std::wstring>& parts, const fs::path& path)
        {
            ++summary.visited;
            const bool archive = Zip::HasArchiveExtension(path);
            std::error_code error;
            const std::uint64_t size = fs::file_size(path, error);

            ExplorerScan::Hit hit;
            hit.root = root;
            hit.parts = parts;
            hit.file = path;
            hit.archive = archive;
            hit.archivePart = archive && !parts.empty() ? parts.size() - 1 : static_cast<std::size_t>(-1);
            const std::wstring name = path.filename().wstring();
            Consider(std::move(hit), name, !error && size <= ExplorerScan::kMaxSearchBytes,
                     [&](std::vector<std::uint8_t>& data)
                     {
                         std::ifstream file(path, std::ios::binary);
                         if (!file)
                         {
                             return false;
                         }
                         data.resize(static_cast<std::size_t>(size));
                         file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
                         data.resize(static_cast<std::size_t>(std::max<std::streamsize>(file.gcount(), 0)));
                         return true;
                     });
            if (archive && !Stopped())
            {
                VisitArchive(root, parts, path);
            }
        }

        void VisitFolder(std::size_t root, const std::vector<std::wstring>& parts, const fs::path& folder)
        {
            std::vector<std::pair<std::wstring, bool>> children;  // name, folder
            std::error_code error;
            for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end;
                 !error && it != end; it.increment(error))
            {
                std::error_code typeError;
                const bool link = it->is_symlink(typeError);
                const bool directory = !link && it->is_directory(typeError);
                if (link && fs::is_directory(it->path(), typeError))
                {
                    continue;  // not followed: it could lead in a circle
                }
                children.emplace_back(it->path().filename().wstring(), directory);
                if (stop.stop_requested())
                {
                    return;
                }
            }
            std::sort(children.begin(), children.end(),
                      [](const auto& a, const auto& b)
                      {
                          if (a.second != b.second)
                          {
                              return a.second;
                          }
                          return LessName(a.first, b.first);
                      });
            for (const auto& [name, directory] : children)
            {
                if (Stopped())
                {
                    return;
                }
                std::vector<std::wstring> childParts = parts;
                childParts.push_back(name);
                const fs::path path = folder / name;
                if (!directory)
                {
                    VisitFile(root, childParts, path);
                    continue;
                }
                if (Skipped(name))
                {
                    continue;
                }
                ++summary.visited;
                if (!hasContent && NameMatches(name))
                {
                    ExplorerScan::Hit hit;
                    hit.root = root;
                    hit.parts = childParts;
                    hit.folder = true;
                    hit.file = path;
                    Report(std::move(hit));
                }
                VisitFolder(root, childParts, path);
            }
        }
    };
}

namespace ExplorerScan
{
    bool Compile(const std::wstring& pattern, bool matchCase, std::wregex& regex, std::wstring& error)
    {
        try
        {
            auto flags = std::regex_constants::ECMAScript | std::regex_constants::optimize;
            if (!matchCase)
            {
                flags |= std::regex_constants::icase;
            }
            regex.assign(pattern, flags);
            return true;
        }
        catch (const std::regex_error& problem)
        {
            const std::string what = problem.what();
            error = L"Invalid regular expression: " + std::wstring(what.begin(), what.end());
            return false;
        }
    }

    std::wstring NamePattern(const std::wstring& text, bool regex)
    {
        if (regex)
        {
            return text;
        }
        std::wstring pattern;
        std::size_t start = 0;
        while (start <= text.size())
        {
            const std::size_t end = std::min(text.find(L';', start), text.size());
            std::wstring_view part(text.data() + start, end - start);
            while (!part.empty() && part.front() == L' ')
            {
                part.remove_prefix(1);
            }
            while (!part.empty() && part.back() == L' ')
            {
                part.remove_suffix(1);
            }
            if (!part.empty())
            {
                const bool wild = part.find_first_of(L"*?") != std::wstring_view::npos;
                std::wstring alternative = wild ? L"^" : L"";
                for (const wchar_t c : part)
                {
                    if (c == L'*')
                    {
                        alternative += L".*";
                    }
                    else if (c == L'?')
                    {
                        alternative += L'.';
                    }
                    else
                    {
                        alternative += Escape(std::wstring_view(&c, 1));
                    }
                }
                if (wild)
                {
                    alternative += L'$';
                }
                pattern += (pattern.empty() ? L"" : L"|") + alternative;
            }
            start = end + 1;
        }
        return pattern;
    }

    std::wstring TextPattern(const std::wstring& text, bool regex, bool wholeWord)
    {
        if (text.empty())
        {
            return text;
        }
        const std::wstring pattern = regex ? text : Escape(text);
        return wholeWord ? L"\\b(?:" + pattern + L")\\b" : pattern;
    }

    bool Prepare(const Query& query, std::wregex& names, std::wregex& content, std::wstring& error)
    {
        const std::wstring namePattern = NamePattern(query.names, query.namesRegex);
        const std::wstring textPattern = TextPattern(query.content, query.contentRegex, query.wholeWord);
        if (!namePattern.empty() && !Compile(namePattern, query.namesMatchCase, names, error))
        {
            return false;
        }
        if (!textPattern.empty() && !Compile(textPattern, query.matchCase, content, error))
        {
            return false;
        }
        return true;
    }

    Summary Run(const Query& query, std::stop_token stop, const Sink& sink)
    {
        Walker walker{ query, stop, sink, {}, {}, {}, false, false, {} };
        std::wstring error;
        if (!Prepare(query, walker.names, walker.content, error))
        {
            return walker.summary;
        }
        walker.hasNames = !NamePattern(query.names, query.namesRegex).empty();
        walker.hasContent = !query.content.empty();
        if (!walker.hasNames && !walker.hasContent)
        {
            return walker.summary;
        }
        for (std::size_t root = 0; root < query.roots.size() && !walker.Stopped(); ++root)
        {
            const fs::path& path = query.roots[root];
            std::error_code typeError;
            if (fs::is_directory(path, typeError))
            {
                walker.VisitFolder(root, {}, path);
            }
            else if (fs::exists(path, typeError))
            {
                walker.VisitFile(root, {}, path);
            }
        }
        walker.Flush(true);
        return walker.summary;
    }

    std::wstring DecodeText(const std::uint8_t* data, std::size_t size, bool& binary)
    {
        binary = false;
        if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE)
        {
            return DecodeUtf16(data + 2, size - 2, false);
        }
        if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF)
        {
            return DecodeUtf16(data + 2, size - 2, true);
        }
        const std::size_t sample = std::min<std::size_t>(size, 8000);
        if (std::find(data, data + sample, std::uint8_t{ 0 }) != data + sample)
        {
            binary = true;
            return {};
        }
        std::size_t start = 0;
        if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
        {
            start = 3;
        }
        std::wstring text;
        if (DecodeUtf8(data + start, size - start, text))
        {
            return text;
        }
        return DecodeAnsi(data, size);
    }

    std::vector<Match> SearchText(std::wstring_view text, const std::wregex& regex, std::size_t limit, std::size_t& total)
    {
        std::vector<Match> matches;
        total = 0;
        std::map<std::wstring, std::size_t> seen;  // occurrences of each matched text so far
        std::size_t line = 0;
        std::size_t start = 0;
        while (start <= text.size())
        {
            std::size_t end = text.find(L'\n', start);
            if (end == std::wstring_view::npos)
            {
                end = text.size();
            }
            std::size_t lineEnd = end;
            if (lineEnd > start && text[lineEnd - 1] == L'\r')
            {
                --lineEnd;
            }
            const std::wstring_view current = text.substr(start, std::min(lineEnd - start, kMaxLineLength));
            try
            {
                using Iterator = std::regex_iterator<std::wstring_view::const_iterator>;
                for (Iterator it(current.begin(), current.end(), regex), last; it != last; ++it)
                {
                    const std::size_t column = static_cast<std::size_t>(it->position(0));
                    const std::size_t length = static_cast<std::size_t>(it->length(0));
                    if (length == 0)
                    {
                        continue;  // e.g. ^ or a*: nothing to show
                    }
                    ++total;
                    std::wstring matched(current.substr(column, length));
                    const std::size_t occurrence = seen[matched]++;
                    if (matches.size() >= limit)
                    {
                        continue;
                    }
                    Match match;
                    match.line = line;
                    match.column = column;
                    match.length = length;
                    match.occurrence = occurrence;
                    match.text = std::move(matched);

                    // The preview: some context before, leading blanks dropped.
                    std::size_t from = column > kPreviewBefore ? column - kPreviewBefore : 0;
                    while (from < column && (current[from] == L' ' || current[from] == L'\t'))
                    {
                        ++from;
                    }
                    match.preview = std::wstring(current.substr(from, kPreviewLength));
                    for (wchar_t& c : match.preview)
                    {
                        if (c == L'\t')
                        {
                            c = L' ';
                        }
                    }
                    match.previewStart = column - from;
                    if (from > 0)
                    {
                        match.preview.insert(0, L"…");  // ellipsis
                        ++match.previewStart;
                    }
                    matches.push_back(std::move(match));
                }
            }
            catch (const std::regex_error&)
            {
                // Too complex for this line (error_complexity, error_stack): go on with the next.
            }
            ++line;
            start = end + 1;
        }
        return matches;
    }
}
