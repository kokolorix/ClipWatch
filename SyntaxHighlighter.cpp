/**
 * @file SyntaxHighlighter.cpp
 * @brief Implementation of the language detection and the scanners.
 */

#include "pch.h"
#include "SyntaxHighlighter.h"
#include "Theme.h"
#include <algorithm>
#include <array>
#include <cwchar>
#include <cwctype>
#include <unordered_set>

using namespace std::string_view_literals;

namespace
{
    using KeywordSet = std::unordered_set<std::wstring_view>;
    constexpr std::size_t npos = std::wstring_view::npos;

    /// Characters of a text the detection looks at.
    constexpr std::size_t kDetectionSample = 8000;

    /// Lines of a text the detection looks at.
    constexpr int kDetectionLines = 200;

    // ------------------------------------------------------------------
    // Keyword lists
    // ------------------------------------------------------------------

    const KeywordSet& CppKeywords()
    {
        static const KeywordSet set = {
            L"alignas", L"alignof", L"and", L"asm", L"auto", L"bool", L"break", L"case", L"catch", L"char",
            L"char8_t", L"char16_t", L"char32_t", L"class", L"concept", L"const", L"consteval", L"constexpr",
            L"constinit", L"const_cast", L"continue", L"co_await", L"co_return", L"co_yield", L"decltype",
            L"default", L"delete", L"do", L"double", L"dynamic_cast", L"else", L"enum", L"explicit", L"export",
            L"extern", L"false", L"final", L"float", L"for", L"friend", L"goto", L"if", L"inline", L"int",
            L"long", L"mutable", L"namespace", L"new", L"noexcept", L"not", L"nullptr", L"operator", L"or",
            L"override", L"private", L"protected", L"public", L"register", L"reinterpret_cast", L"requires",
            L"return", L"short", L"signed", L"sizeof", L"static", L"static_assert", L"static_cast", L"struct",
            L"switch", L"template", L"this", L"thread_local", L"throw", L"true", L"try", L"typedef", L"typeid",
            L"typename", L"union", L"unsigned", L"using", L"virtual", L"void", L"volatile", L"wchar_t", L"while",
        };
        return set;
    }

    const KeywordSet& CSharpKeywords()
    {
        static const KeywordSet set = {
            L"abstract", L"as", L"async", L"await", L"base", L"bool", L"break", L"byte", L"case", L"catch",
            L"char", L"checked", L"class", L"const", L"continue", L"decimal", L"default", L"delegate", L"do",
            L"double", L"dynamic", L"else", L"enum", L"event", L"explicit", L"extern", L"false", L"finally",
            L"fixed", L"float", L"for", L"foreach", L"get", L"goto", L"if", L"implicit", L"in", L"init", L"int",
            L"interface", L"internal", L"is", L"lock", L"long", L"nameof", L"namespace", L"new", L"null",
            L"object", L"operator", L"out", L"override", L"params", L"private", L"protected", L"public",
            L"readonly", L"record", L"ref", L"required", L"return", L"sbyte", L"sealed", L"set", L"short",
            L"sizeof", L"stackalloc", L"static", L"string", L"struct", L"switch", L"this", L"throw", L"true",
            L"try", L"typeof", L"uint", L"ulong", L"unchecked", L"unsafe", L"ushort", L"using", L"value",
            L"var", L"virtual", L"void", L"volatile", L"when", L"where", L"while", L"yield",
        };
        return set;
    }

    const KeywordSet& JavaScriptKeywords()
    {
        static const KeywordSet set = {
            L"abstract", L"any", L"as", L"async", L"await", L"boolean", L"break", L"case", L"catch", L"class",
            L"const", L"continue", L"debugger", L"declare", L"default", L"delete", L"do", L"else", L"enum",
            L"export", L"extends", L"false", L"finally", L"for", L"from", L"function", L"get", L"if",
            L"implements", L"import", L"in", L"instanceof", L"interface", L"let", L"new", L"null", L"number",
            L"of", L"private", L"protected", L"public", L"readonly", L"return", L"set", L"static", L"string",
            L"super", L"switch", L"this", L"throw", L"true", L"try", L"type", L"typeof", L"undefined", L"var",
            L"void", L"while", L"with", L"yield",
        };
        return set;
    }

    /// Lower case; SQL is matched without regard to case. T-SQL and ANSI SQL,
    /// plus the common words of PostgreSQL and MySQL.
    const KeywordSet& SqlKeywords()
    {
        static const KeywordSet set = {
            L"add", L"all", L"alter", L"and", L"any", L"as", L"asc", L"authorization", L"auto_increment",
            L"backup", L"begin", L"between", L"bigint", L"binary", L"bit", L"boolean", L"break", L"bulk", L"by",
            L"cascade", L"case", L"catch", L"char", L"check", L"checkpoint", L"close", L"clustered", L"collate",
            L"column", L"commit", L"constraint", L"continue", L"create", L"cross", L"current",
            L"current_date", L"current_time", L"current_timestamp", L"current_user", L"cursor", L"database",
            L"date", L"datetime", L"datetime2", L"datetimeoffset", L"deallocate", L"decimal", L"declare",
            L"default", L"delete", L"deny", L"desc", L"distinct", L"double", L"drop", L"else", L"end",
            L"escape", L"except", L"exec", L"execute", L"exists", L"explain", L"false", L"fetch", L"first",
            L"float", L"for", L"foreign", L"from", L"full", L"function", L"go", L"goto", L"grant", L"group",
            L"having", L"holdlock", L"identity", L"if", L"ilike", L"image", L"in", L"index", L"inner",
            L"insert", L"int", L"integer", L"intersect", L"interval", L"into", L"is", L"join", L"key",
            L"lateral", L"left", L"like", L"limit", L"lock", L"matched", L"merge", L"money", L"natural",
            L"nchar", L"next", L"nocount", L"nolock", L"nonclustered", L"not", L"ntext", L"null", L"nulls",
            L"numeric", L"nvarchar", L"of", L"off", L"offset", L"on", L"only", L"open", L"option", L"or",
            L"order", L"outer", L"output", L"over", L"partition", L"percent", L"pivot", L"precision",
            L"primary", L"print", L"proc", L"procedure", L"raiserror", L"real", L"recursive", L"references",
            L"return", L"returning", L"returns", L"revoke", L"right", L"rollback", L"row", L"rows",
            L"rowversion", L"schema", L"select", L"sequence", L"serial", L"set", L"smalldatetime",
            L"smallint", L"smallmoney", L"table", L"temp", L"temporary", L"text", L"then", L"throw", L"time",
            L"timestamp", L"tinyint", L"to", L"top", L"tran", L"transaction", L"trigger", L"true",
            L"truncate", L"try", L"union", L"unique", L"uniqueidentifier", L"unpivot", L"update", L"use",
            L"using", L"values", L"varbinary", L"varchar", L"view", L"waitfor", L"when", L"where", L"while",
            L"window", L"with", L"xml",
        };
        return set;
    }

    /// Lower case; built-in functions of SQL Server and the common ANSI ones.
    const KeywordSet& SqlFunctions()
    {
        static const KeywordSet set = {
            L"abs", L"avg", L"cast", L"ceiling", L"charindex", L"coalesce", L"concat", L"concat_ws",
            L"convert", L"count", L"count_big", L"cume_dist", L"date_trunc", L"dateadd", L"datediff",
            L"datefromparts", L"datename", L"datepart", L"day", L"db_name", L"dense_rank", L"eomonth",
            L"error_line", L"error_message", L"error_number", L"exp", L"extract", L"first_value", L"floor",
            L"format", L"getdate", L"getutcdate", L"iif", L"isnull", L"isnumeric", L"json_query",
            L"json_value", L"lag", L"last_value", L"lead", L"len", L"length", L"lower", L"ltrim", L"max",
            L"min", L"month", L"newid", L"now", L"ntile", L"nullif", L"object_id", L"patindex", L"power",
            L"quotename", L"rank", L"replace", L"replicate", L"reverse", L"round", L"row_number", L"rtrim",
            L"scope_identity", L"sign", L"space", L"sqrt", L"stdev", L"str", L"string_agg", L"string_split",
            L"stuff", L"substring", L"sum", L"suser_sname", L"sysdatetime", L"to_char", L"to_date", L"trim",
            L"try_cast", L"try_convert", L"upper", L"user_name", L"year",
        };
        return set;
    }

    /// Lower case; PowerShell keywords are case insensitive.
    const KeywordSet& PowerShellKeywords()
    {
        static const KeywordSet set = {
            L"begin", L"break", L"catch", L"class", L"continue", L"data", L"do", L"dynamicparam", L"else",
            L"elseif", L"end", L"enum", L"exit", L"filter", L"finally", L"for", L"foreach", L"function",
            L"if", L"in", L"param", L"process", L"return", L"switch", L"throw", L"trap", L"try", L"until",
            L"using", L"while",
        };
        return set;
    }

    /// Comparison and other operators written as "-name".
    const KeywordSet& PowerShellOperators()
    {
        static const KeywordSet set = {
            L"eq", L"ne", L"gt", L"ge", L"lt", L"le", L"like", L"notlike", L"match", L"notmatch",
            L"contains", L"notcontains", L"in", L"notin", L"replace", L"and", L"or", L"not", L"xor",
            L"band", L"bor", L"bxor", L"bnot", L"is", L"isnot", L"as", L"f", L"split", L"join",
            L"ceq", L"cne", L"ieq", L"ine", L"clike", L"cmatch", L"creplace",
        };
        return set;
    }

    const KeywordSet& PythonKeywords()
    {
        static const KeywordSet set = {
            L"False", L"None", L"True", L"and", L"as", L"assert", L"async", L"await", L"break", L"case",
            L"class", L"continue", L"def", L"del", L"elif", L"else", L"except", L"finally", L"for", L"from",
            L"global", L"if", L"import", L"in", L"is", L"lambda", L"match", L"nonlocal", L"not", L"or",
            L"pass", L"raise", L"return", L"self", L"try", L"while", L"with", L"yield",
        };
        return set;
    }

    /// Lower case; cmd.exe matches without regard to case.
    const KeywordSet& BatchKeywords()
    {
        static const KeywordSet set = {
            L"assoc", L"aux", L"break", L"call", L"cd", L"chdir", L"cls", L"color", L"con", L"copy", L"date",
            L"defined", L"del", L"dir", L"do", L"echo", L"else", L"endlocal", L"equ", L"erase", L"errorlevel",
            L"exist", L"exit", L"for", L"ftype", L"geq", L"goto", L"gtr", L"if", L"in", L"leq", L"lss", L"md",
            L"mkdir", L"mklink", L"move", L"neq", L"not", L"nul", L"path", L"pause", L"popd", L"prn",
            L"prompt", L"pushd", L"rd", L"rem", L"ren", L"rename", L"rmdir", L"set", L"setlocal", L"shift",
            L"start", L"time", L"title", L"type", L"ver", L"verify", L"vol",
        };
        return set;
    }

    /// Lower case; Pascal is case insensitive. Up to current Delphi.
    const KeywordSet& PascalKeywords()
    {
        static const KeywordSet set = {
            L"absolute", L"abstract", L"and", L"array", L"as", L"asm", L"assembler", L"automated", L"begin",
            L"case", L"cdecl", L"class", L"const", L"constructor", L"contains", L"delayed", L"deprecated",
            L"destructor", L"dispid", L"dispinterface", L"div", L"do", L"downto", L"dynamic", L"else", L"end",
            L"except", L"experimental", L"export", L"exports", L"external", L"false", L"far", L"file",
            L"final", L"finalization", L"finally", L"for", L"forward", L"function", L"goto", L"helper", L"if",
            L"implementation", L"in", L"inherited", L"initialization", L"inline", L"interface", L"is",
            L"label", L"library", L"message", L"mod", L"near", L"nil", L"not", L"object", L"of", L"on",
            L"operator", L"or", L"out", L"overload", L"override", L"package", L"packed", L"pascal",
            L"platform", L"private", L"procedure", L"program", L"property", L"protected", L"public",
            L"published", L"raise", L"record", L"reference", L"register", L"reintroduce", L"repeat",
            L"requires", L"resourcestring", L"safecall", L"sealed", L"self", L"set", L"shl", L"shr",
            L"static", L"stdcall", L"strict", L"string", L"then", L"threadvar", L"to", L"true", L"try",
            L"type", L"unit", L"unsafe", L"until", L"uses", L"var", L"varargs", L"virtual", L"while",
            L"winapi", L"with", L"xor",
        };
        return set;
    }

    /// Keywords only in property and export declarations; for Lexilla's smart highlighting.
    const KeywordSet& PascalContextKeywords()
    {
        static const KeywordSet set = {
            L"add", L"default", L"implements", L"index", L"name", L"nodefault", L"read", L"readonly",
            L"remove", L"stored", L"write", L"writeonly",
        };
        return set;
    }

    /// Literals of YAML 1.1 and 1.2 in their usual spellings; case sensitive.
    const KeywordSet& YamlKeywords()
    {
        static const KeywordSet set = {
            L"true", L"True", L"TRUE", L"false", L"False", L"FALSE", L"yes", L"Yes", L"YES", L"no", L"No",
            L"NO", L"on", L"On", L"ON", L"off", L"Off", L"OFF", L"null", L"Null", L"NULL", L"~",
            L".inf", L"-.inf", L".nan",
        };
        return set;
    }

    /// The words of a set, sorted and separated by spaces, for SCI_SETKEYWORDS.
    std::string SortedList(const KeywordSet& set)
    {
        // The sets are unordered; a sorted list is easier to compare and debug.
        std::vector<std::wstring_view> words(set.begin(), set.end());
        std::sort(words.begin(), words.end());

        std::string list;
        for (const std::wstring_view word : words)
        {
            if (!list.empty())
            {
                list += ' ';
            }
            for (const wchar_t c : word)
            {
                list += static_cast<char>(c);  // keywords are ASCII
            }
        }
        return list;
    }

    // ------------------------------------------------------------------
    // Character helpers
    // ------------------------------------------------------------------

    bool IsDigit(wchar_t c) noexcept { return c >= L'0' && c <= L'9'; }
    bool IsIdentifierStart(wchar_t c) noexcept { return std::iswalpha(c) || c == L'_'; }
    bool IsIdentifierChar(wchar_t c) noexcept { return std::iswalnum(c) || c == L'_'; }
    bool IsBlank(wchar_t c) noexcept { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\f' || c == L'\v'; }

    std::wstring Lower(std::wstring_view text)
    {
        std::wstring result(text);
        for (wchar_t& c : result)
        {
            c = static_cast<wchar_t>(std::towlower(c));
        }
        return result;
    }

    bool StartsWith(std::wstring_view text, std::size_t at, std::wstring_view prefix) noexcept
    {
        return at <= text.size() && text.size() - at >= prefix.size() && text.compare(at, prefix.size(), prefix) == 0;
    }

    bool StartsWithNoCase(std::wstring_view text, std::wstring_view prefix)
    {
        if (text.size() < prefix.size())
        {
            return false;
        }
        for (std::size_t i = 0; i < prefix.size(); ++i)
        {
            if (std::towlower(text[i]) != std::towlower(prefix[i]))
            {
                return false;
            }
        }
        return true;
    }

    bool ContainsNoCase(std::wstring_view text, std::wstring_view part)
    {
        return Lower(text).find(Lower(part)) != std::wstring::npos;
    }

    bool EndsWith(std::wstring_view text, std::wstring_view suffix) noexcept
    {
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    std::size_t LineEnd(std::wstring_view t, std::size_t i, std::size_t end) noexcept
    {
        while (i < end && t[i] != L'\n' && t[i] != L'\r')
        {
            ++i;
        }
        return i;
    }

    /// Position after @p terminator, or @p end if it does not occur.
    std::size_t After(std::wstring_view t, std::size_t from, std::size_t end, std::wstring_view terminator) noexcept
    {
        const std::size_t found = t.substr(0, end).find(terminator, from);
        return found == npos ? end : found + terminator.size();
    }

    /// Position after a quoted string starting at @p i (the quote).
    std::size_t ScanQuoted(std::wstring_view t, std::size_t i, std::size_t end, wchar_t quote,
                           bool multiline, wchar_t escape) noexcept
    {
        std::size_t j = i + 1;
        while (j < end)
        {
            const wchar_t c = t[j];
            if (escape != 0 && c == escape && j + 1 < end)
            {
                j += 2;
                continue;
            }
            if (c == quote)
            {
                return j + 1;
            }
            if (!multiline && (c == L'\n' || c == L'\r'))
            {
                return j;
            }
            ++j;
        }
        return end;
    }

    /// Position after a string in which the quote is escaped by doubling it.
    std::size_t ScanDoubledQuote(std::wstring_view t, std::size_t i, std::size_t end, wchar_t quote) noexcept
    {
        std::size_t j = i + 1;
        while (j < end)
        {
            if (t[j] == quote)
            {
                if (j + 1 < end && t[j + 1] == quote)
                {
                    j += 2;
                    continue;
                }
                return j + 1;
            }
            ++j;
        }
        return end;
    }

    /// Position after a number starting at @p i.
    std::size_t ScanNumber(std::wstring_view t, std::size_t i, std::size_t end, bool digitSeparators) noexcept
    {
        std::size_t j = i;
        const bool hex = j + 1 < end && t[j] == L'0' && (t[j + 1] == L'x' || t[j + 1] == L'X');
        while (j < end)
        {
            const wchar_t c = t[j];
            if (!hex && (c == L'e' || c == L'E') && j + 1 < end && (t[j + 1] == L'+' || t[j + 1] == L'-'))
            {
                j += 2;
                continue;
            }
            if (std::iswalnum(c) || c == L'.' || c == L'_' || (digitSeparators && c == L'\'' && j + 1 < end &&
                                                               std::iswalnum(t[j + 1])))
            {
                ++j;
                continue;
            }
            break;
        }
        return j;
    }

    // ------------------------------------------------------------------
    // Output
    // ------------------------------------------------------------------

    /// Collects runs in text order and merges neighbours of the same kind.
    class Emitter
    {
    public:
        explicit Emitter(std::vector<SyntaxRun>& runs) noexcept : m_runs(runs) {}

        void Add(std::size_t begin, std::size_t end, TokenKind kind)
        {
            if (end <= begin || kind == TokenKind::Plain)
            {
                return;
            }
            if (!m_runs.empty())
            {
                SyntaxRun& last = m_runs.back();
                if (last.kind == kind && last.start + last.length == begin)
                {
                    last.length += static_cast<std::uint32_t>(end - begin);
                    return;
                }
            }
            m_runs.push_back({ static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end - begin), kind });
        }

    private:
        std::vector<SyntaxRun>& m_runs;
    };

    // ------------------------------------------------------------------
    // Scanners
    // ------------------------------------------------------------------

    /// Variants of the C family scanner.
    struct CLikeOptions
    {
        const KeywordSet* keywords = nullptr;
        bool preprocessor = false;   ///< # directives (C, C++, C#).
        bool cppStrings = false;     ///< Raw strings, L/u8 prefixes, digit separators.
        bool csharpStrings = false;  ///< @"verbatim" and $"interpolated".
        bool templates = false;      ///< `template strings` (JavaScript).
        bool dollar = false;         ///< $ in identifiers (JavaScript).
    };

    const CLikeOptions& CppOptions()
    {
        static const CLikeOptions options{ &CppKeywords(), true, true, false, false, false };
        return options;
    }

    const CLikeOptions& CSharpOptions()
    {
        static const CLikeOptions options{ &CSharpKeywords(), true, false, true, false, false };
        return options;
    }

    const CLikeOptions& JavaScriptOptions()
    {
        static const CLikeOptions options{ &JavaScriptKeywords(), false, false, false, true, true };
        return options;
    }

    /// Raw string R"delimiter( ... )delimiter", @p q at the quote.
    std::size_t ScanRawString(std::wstring_view t, std::size_t q, std::size_t end)
    {
        const std::size_t open = t.substr(0, end).find(L'(', q + 1);
        if (open == npos || open - q > 17)
        {
            return ScanQuoted(t, q, end, L'"', false, L'\\');
        }
        std::wstring terminator = L")";
        terminator += t.substr(q + 1, open - q - 1);
        terminator += L'"';
        return After(t, open + 1, end, terminator);
    }

    void ScanCLike(std::wstring_view t, std::size_t begin, std::size_t end, const CLikeOptions& options, Emitter& out)
    {
        std::size_t i = begin;
        bool lineStart = true;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'\n')
            {
                lineStart = true;
                ++i;
                continue;
            }
            if (IsBlank(c))
            {
                ++i;
                continue;
            }
            const bool atLineStart = lineStart;
            lineStart = false;

            if (c == L'/' && i + 1 < end && t[i + 1] == L'/')
            {
                const std::size_t e = LineEnd(t, i, end);
                out.Add(i, e, TokenKind::Comment);
                i = e;
                continue;
            }
            if (c == L'/' && i + 1 < end && t[i + 1] == L'*')
            {
                const std::size_t e = After(t, i + 2, end, L"*/");
                out.Add(i, e, TokenKind::Comment);
                i = e;
                continue;
            }

            if (options.preprocessor && c == L'#' && atLineStart)
            {
                // Up to the end of the line, following backslash continuations,
                // but a trailing comment keeps its own colour.
                std::size_t e = i;
                while (e < end)
                {
                    if (t[e] == L'\n')
                    {
                        std::size_t k = e;
                        while (k > i && IsBlank(t[k - 1]))
                        {
                            --k;
                        }
                        if (k > i && t[k - 1] == L'\\')
                        {
                            ++e;
                            continue;
                        }
                        break;
                    }
                    if (t[e] == L'/' && e + 1 < end && (t[e + 1] == L'/' || t[e + 1] == L'*'))
                    {
                        break;
                    }
                    ++e;
                }
                while (e > i && IsBlank(t[e - 1]))
                {
                    --e;
                }
                out.Add(i, e, TokenKind::Preprocessor);
                i = e;
                continue;
            }

            if (c == L'"' || c == L'\'' || (options.templates && c == L'`'))
            {
                const std::size_t e = ScanQuoted(t, i, end, c, c == L'`', L'\\');
                out.Add(i, e, TokenKind::String);
                i = e;
                continue;
            }

            if (options.csharpStrings && (c == L'@' || c == L'$'))
            {
                std::size_t k = i;
                bool verbatim = false;
                while (k < end && k - i < 3 && (t[k] == L'@' || t[k] == L'$'))
                {
                    verbatim = verbatim || t[k] == L'@';
                    ++k;
                }
                if (k < end && t[k] == L'"')
                {
                    const std::size_t e = verbatim ? ScanDoubledQuote(t, k, end, L'"')
                                                   : ScanQuoted(t, k, end, L'"', false, L'\\');
                    out.Add(i, e, TokenKind::String);
                    i = e;
                    continue;
                }
            }

            if (IsDigit(c) || (c == L'.' && i + 1 < end && IsDigit(t[i + 1])))
            {
                const std::size_t e = ScanNumber(t, i, end, options.cppStrings);
                out.Add(i, e, TokenKind::Number);
                i = e;
                continue;
            }

            if (IsIdentifierStart(c) || (options.dollar && c == L'$'))
            {
                std::size_t e = i + 1;
                while (e < end && (IsIdentifierChar(t[e]) || (options.dollar && t[e] == L'$')))
                {
                    ++e;
                }
                const std::wstring_view word = t.substr(i, e - i);

                // L"...", u8"...", R"(...)" and friends.
                if (options.cppStrings && e < end && (t[e] == L'"' || t[e] == L'\'') &&
                    (word == L"L" || word == L"u" || word == L"U" || word == L"u8" || word == L"R" ||
                     word == L"LR" || word == L"uR" || word == L"UR" || word == L"u8R"))
                {
                    const std::size_t s = (word.back() == L'R' && t[e] == L'"') ? ScanRawString(t, e, end)
                                                                                : ScanQuoted(t, e, end, t[e], false, L'\\');
                    out.Add(i, s, TokenKind::String);
                    i = s;
                    continue;
                }

                if (options.keywords->contains(word))
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                i = e;
                continue;
            }

            ++i;
        }
    }

    void ScanJson(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'/' && i + 1 < end && t[i + 1] == L'/')
            {
                const std::size_t e = LineEnd(t, i, end);
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'/' && i + 1 < end && t[i + 1] == L'*')
            {
                const std::size_t e = After(t, i + 2, end, L"*/");
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'"' || c == L'\'')
            {
                const std::size_t e = ScanQuoted(t, i, end, c, false, L'\\');
                std::size_t k = e;
                while (k < end && std::iswspace(t[k]))
                {
                    ++k;
                }
                out.Add(i, e, k < end && t[k] == L':' ? TokenKind::Key : TokenKind::String);
                i = e;
            }
            else if (IsDigit(c) || ((c == L'-' || c == L'.') && i + 1 < end && IsDigit(t[i + 1])))
            {
                const std::size_t e = ScanNumber(t, i + 1, end, false);
                out.Add(i, e, TokenKind::Number);
                i = e;
            }
            else if (IsIdentifierStart(c))
            {
                std::size_t e = i + 1;
                while (e < end && IsIdentifierChar(t[e]))
                {
                    ++e;
                }
                const std::wstring_view word = t.substr(i, e - i);
                if (word == L"true" || word == L"false" || word == L"null" || word == L"NaN" || word == L"Infinity")
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                i = e;
            }
            else
            {
                ++i;
            }
        }
    }

    /// Attributes up to the end of a tag; returns the position after it.
    std::size_t ScanAttributes(std::wstring_view t, std::size_t j, std::size_t end, Emitter& out, bool& selfClosing)
    {
        selfClosing = false;
        while (j < end)
        {
            const wchar_t c = t[j];
            if (std::iswspace(c))
            {
                ++j;
            }
            else if (c == L'>')
            {
                out.Add(j, j + 1, TokenKind::TagBracket);
                return j + 1;
            }
            else if ((c == L'/' || c == L'?') && j + 1 < end && t[j + 1] == L'>')
            {
                selfClosing = true;
                out.Add(j, j + 2, TokenKind::TagBracket);
                return j + 2;
            }
            else if (c == L'<')
            {
                return j;  // Malformed: the tag never closed.
            }
            else if (c == L'"' || c == L'\'')
            {
                const std::size_t e = ScanQuoted(t, j, end, c, true, 0);
                out.Add(j, e, TokenKind::AttributeValue);
                j = e;
            }
            else if (c == L'=' || c == L'/' || c == L'?')
            {
                ++j;
            }
            else
            {
                std::size_t e = j;
                while (e < end && !std::iswspace(t[e]) && t[e] != L'=' && t[e] != L'>' && t[e] != L'/' &&
                       t[e] != L'<' && t[e] != L'"' && t[e] != L'\'')
                {
                    ++e;
                }
                std::size_t k = e;
                while (k < end && std::iswspace(t[k]))
                {
                    ++k;
                }
                // A name followed by "=" is an attribute, otherwise a bare value
                // (e.g. in a DOCTYPE).
                out.Add(j, e, k < end && t[k] == L'=' ? TokenKind::AttributeName : TokenKind::AttributeValue);
                if (k < end && t[k] == L'=')
                {
                    ++k;
                    while (k < end && std::iswspace(t[k]))
                    {
                        ++k;
                    }
                    if (k < end && t[k] != L'"' && t[k] != L'\'' && t[k] != L'>')
                    {
                        std::size_t v = k;
                        while (v < end && !std::iswspace(t[v]) && t[v] != L'>')
                        {
                            ++v;
                        }
                        out.Add(k, v, TokenKind::AttributeValue);
                        k = v;
                    }
                }
                j = std::max(e, k);
            }
        }
        return end;
    }

    void ScanMarkup(std::wstring_view t, bool html, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'&')
            {
                std::size_t e = i + 1;
                while (e < end && e - i < 12 && (std::iswalnum(t[e]) || t[e] == L'#'))
                {
                    ++e;
                }
                if (e < end && t[e] == L';' && e > i + 1)
                {
                    out.Add(i, e + 1, TokenKind::Entity);
                    i = e + 1;
                }
                else
                {
                    ++i;
                }
                continue;
            }
            if (c != L'<')
            {
                ++i;
                continue;
            }

            if (StartsWith(t, i, L"<!--"))
            {
                const std::size_t e = After(t, i + 4, end, L"-->");
                out.Add(i, e, TokenKind::Comment);
                i = e;
                continue;
            }
            if (StartsWith(t, i, L"<![CDATA["))
            {
                const std::size_t close = t.find(L"]]>", i + 9);
                const std::size_t contentEnd = close == npos ? end : close;
                out.Add(i, i + 9, TokenKind::TagBracket);
                out.Add(i + 9, contentEnd, TokenKind::CData);
                out.Add(contentEnd, std::min(end, contentEnd + 3), TokenKind::TagBracket);
                i = std::min(end, contentEnd + 3);
                continue;
            }

            std::size_t j = i + 1;
            bool closing = false;
            if (j < end && (t[j] == L'/' || t[j] == L'?' || t[j] == L'!'))
            {
                closing = t[j] == L'/';
                ++j;
            }

            std::size_t nameEnd = j;
            while (nameEnd < end && (std::iswalnum(t[nameEnd]) || t[nameEnd] == L':' || t[nameEnd] == L'-' ||
                                     t[nameEnd] == L'_' || t[nameEnd] == L'.'))
            {
                ++nameEnd;
            }
            if (nameEnd == j)
            {
                ++i;  // A lone "<" in text.
                continue;
            }

            out.Add(i, j, TokenKind::TagBracket);
            out.Add(j, nameEnd, TokenKind::TagName);

            bool selfClosing = false;
            std::size_t after = ScanAttributes(t, nameEnd, end, out, selfClosing);

            // Script and style content is not markup.
            const std::wstring name = Lower(t.substr(j, nameEnd - j));
            if (html && !closing && !selfClosing && (name == L"script" || name == L"style"))
            {
                const std::wstring lowered = Lower(t.substr(after));
                const std::size_t close = lowered.find(L"</" + name);
                const std::size_t contentEnd = close == std::wstring::npos ? end : after + close;
                if (name == L"script")
                {
                    ScanCLike(t, after, contentEnd, JavaScriptOptions(), out);
                }
                after = contentEnd;
            }
            i = std::max(after, i + 1);
        }
    }

    void ScanSql(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'-' && i + 1 < end && t[i + 1] == L'-')
            {
                const std::size_t e = LineEnd(t, i, end);
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'/' && i + 1 < end && t[i + 1] == L'*')
            {
                const std::size_t e = After(t, i + 2, end, L"*/");
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'\'' || ((c == L'N' || c == L'n') && i + 1 < end && t[i + 1] == L'\'' &&
                                    (i == 0 || !IsIdentifierChar(t[i - 1]))))
            {
                const std::size_t quote = c == L'\'' ? i : i + 1;
                const std::size_t e = ScanDoubledQuote(t, quote, end, L'\'');
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'"' || c == L'[')
            {
                // Quoted identifiers are plain.
                i = ScanDoubledQuote(t, i, end, c == L'[' ? L']' : L'"');
            }
            else if (c == L'@')
            {
                std::size_t e = i + 1;
                if (e < end && t[e] == L'@')
                {
                    ++e;
                }
                while (e < end && IsIdentifierChar(t[e]))
                {
                    ++e;
                }
                out.Add(i, e, TokenKind::Variable);
                i = std::max(e, i + 1);
            }
            else if (IsDigit(c))
            {
                const std::size_t e = ScanNumber(t, i, end, false);
                out.Add(i, e, TokenKind::Number);
                i = e;
            }
            else if (IsIdentifierStart(c))
            {
                std::size_t e = i + 1;
                while (e < end && IsIdentifierChar(t[e]))
                {
                    ++e;
                }
                const std::wstring word = Lower(t.substr(i, e - i));
                if (SqlKeywords().contains(word))
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                else if (SqlFunctions().contains(word))
                {
                    out.Add(i, e, TokenKind::Function);
                }
                i = e;
            }
            else
            {
                ++i;
            }
        }
    }

    /// Next character after blanks from @p i on the same line, 0 at its end.
    wchar_t NextOnLine(std::wstring_view t, std::size_t i) noexcept
    {
        while (i < t.size() && (t[i] == L' ' || t[i] == L'\t'))
        {
            ++i;
        }
        return i < t.size() && t[i] != L'\r' && t[i] != L'\n' ? t[i] : L'\0';
    }

    /**
     * Delphi form, text form:
     *
     *     object Button1: TButton          keyword, component name, class
     *       Caption = 'OK'#13#10'Cancel'   property, strings and character codes
     *       Anchors = [akLeft, akTop]
     *       Items.Strings = (              lists, collections, binary data
     *         'a')
     *       Columns = <
     *         item
     *         end>
     *       Picture.Data = { 0954... }
     *     end
     *
     * Same rules as the Lexilla lexer in DfmLexer.cpp.
     */
    void ScanDfm(std::wstring_view t, Emitter& out)
    {
        enum class Expect { None, Name, Colon, Class };

        const std::size_t end = t.size();
        std::size_t i = 0;
        bool lineStart = true;  // only blanks so far on this line
        Expect expect = Expect::None;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'\r' || c == L'\n')
            {
                lineStart = true;
                expect = Expect::None;
                ++i;
                continue;
            }
            if (c == L' ' || c == L'\t')
            {
                ++i;
                continue;
            }

            const bool first = lineStart;
            lineStart = false;
            if (c == L'\'')
            {
                // A doubled quote ends one string and starts the next; the runs merge.
                const std::size_t e = ScanQuoted(t, i, end, L'\'', false, 0);
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'#')
            {
                std::size_t e = i + 1;
                if (e < end && t[e] == L'$')
                {
                    ++e;
                }
                while (e < end && std::iswxdigit(t[e]))
                {
                    ++e;
                }
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'{')
            {
                const std::size_t e = After(t, i + 1, end, L"}");
                out.Add(i, e, TokenKind::CData);
                i = e;
            }
            else if (IsDigit(c) || ((c == L'-' || c == L'+') && i + 1 < end && IsDigit(t[i + 1])) ||
                     (c == L'$' && i + 1 < end && std::iswxdigit(t[i + 1])))
            {
                const std::size_t e = ScanNumber(t, i + 1, end, false);
                out.Add(i, e, TokenKind::Number);
                i = e;
            }
            else if (IsIdentifierStart(c))
            {
                std::size_t e = i + 1;
                while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'.'))
                {
                    ++e;
                }
                const std::wstring word = Lower(t.substr(i, e - i));
                TokenKind kind = TokenKind::Plain;
                if (first && (word == L"object" || word == L"inherited" || word == L"inline"))
                {
                    kind = TokenKind::Keyword;
                    expect = Expect::Name;
                }
                else if (first && (word == L"item" || word == L"end"))
                {
                    kind = TokenKind::Keyword;
                }
                else if (expect == Expect::Name)
                {
                    kind = TokenKind::TagName;
                    expect = Expect::Colon;
                }
                else if (expect == Expect::Class)
                {
                    kind = TokenKind::Function;
                    expect = Expect::None;
                }
                else if (first && NextOnLine(t, e) == L'=')
                {
                    kind = TokenKind::Key;
                }
                else if (word == L"true" || word == L"false" || word == L"nil")
                {
                    kind = TokenKind::Keyword;
                }
                out.Add(i, e, kind);
                i = e;
            }
            else
            {
                if (c == L':' && expect == Expect::Colon)
                {
                    expect = Expect::Class;
                }
                ++i;
            }
        }
    }

    /// Position after the blanks from @p i on, at most up to @p end.
    std::size_t SkipBlanks(std::wstring_view t, std::size_t i, std::size_t end) noexcept
    {
        while (i < end && (t[i] == L' ' || t[i] == L'\t'))
        {
            ++i;
        }
        return i;
    }

    /// Start of the next line after @p lineEnd.
    std::size_t NextLine(std::wstring_view t, std::size_t lineEnd) noexcept
    {
        while (lineEnd < t.size() && (t[lineEnd] == L'\r' || t[lineEnd] == L'\n'))
        {
            ++lineEnd;
        }
        return lineEnd;
    }

    /**
     * Windows batch files, like Lexilla's LexBatch: rem and :: comments,
     * labels, the @ that hides a command, %variables%, %%i, %~dp0 and
     * !delayed! variables, keywords at any place except after echo.
     */
    void ScanBatch(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        for (std::size_t i = 0; i < end;)
        {
            const std::size_t lineEnd = LineEnd(t, i, end);
            std::size_t s = SkipBlanks(t, i, lineEnd);
            if (s < lineEnd && t[s] == L'@')
            {
                out.Add(s, s + 1, TokenKind::Preprocessor);
                s = SkipBlanks(t, s + 1, lineEnd);
            }

            const auto wordEnd = [&](std::size_t from)
            {
                while (from < lineEnd && !IsBlank(t[from]) && std::wcschr(L"&|<>()=,;\"%!", t[from]) == nullptr)
                {
                    ++from;
                }
                return from;
            };

            if (StartsWith(t, s, L"::") ||
                (StartsWithNoCase(t.substr(s), L"rem") && (s + 3 == lineEnd || IsBlank(t[s + 3]))))
            {
                out.Add(s, lineEnd, TokenKind::Comment);
            }
            else if (s < lineEnd && t[s] == L':')
            {
                // A label; cmd ignores what follows it.
                const std::size_t e = wordEnd(s + 1);
                out.Add(s, e, TokenKind::Function);
                out.Add(SkipBlanks(t, e, lineEnd), lineEnd, TokenKind::Comment);
            }
            else
            {
                bool text = false;  // after echo, title: the rest is text
                for (std::size_t p = s; p < lineEnd;)
                {
                    const wchar_t c = t[p];
                    if (c == L'%')
                    {
                        std::size_t e = p + 1;
                        if (e < lineEnd && t[e] == L'%')
                        {
                            e = std::min(e + 2, lineEnd);  // %%i
                        }
                        else if (e < lineEnd && t[e] == L'~')
                        {
                            ++e;
                            while (e < lineEnd && (std::iswalpha(t[e]) || t[e] == L'$' || t[e] == L':'))
                            {
                                ++e;
                            }
                            if (e < lineEnd && (IsDigit(t[e]) || t[e] == L'*'))
                            {
                                ++e;
                            }
                        }
                        else if (e < lineEnd && (IsDigit(t[e]) || t[e] == L'*'))
                        {
                            ++e;
                        }
                        else
                        {
                            const std::size_t close = t.substr(0, lineEnd).find(L'%', e);
                            e = close == npos || close == e ? p + 1 : close + 1;
                        }
                        out.Add(p, e, e > p + 1 ? TokenKind::Variable : TokenKind::Plain);
                        p = e;
                    }
                    else if (c == L'!')
                    {
                        const std::size_t close = t.substr(0, lineEnd).find(L'!', p + 1);
                        const bool variable = close != npos && close > p + 1 &&
                                              t.substr(p + 1, close - p - 1).find(L' ') == npos;
                        out.Add(p, variable ? close + 1 : p + 1, variable ? TokenKind::Variable : TokenKind::Plain);
                        p = variable ? close + 1 : p + 1;
                    }
                    else if (c == L'&' || c == L'|' || c == L'(')
                    {
                        text = false;  // a new command follows
                        ++p;
                    }
                    else if (IsBlank(c) || std::wcschr(L"<>)=,;\"", c) != nullptr)
                    {
                        ++p;
                    }
                    else
                    {
                        const std::size_t e = std::max(wordEnd(p), p + 1);
                        if (!text)
                        {
                            const std::wstring word = Lower(t.substr(p, e - p));
                            if (BatchKeywords().contains(word))
                            {
                                out.Add(p, e, TokenKind::Keyword);
                                text = word == L"echo" || word == L"title" || word == L"goto";
                            }
                        }
                        p = e;
                    }
                }
            }
            i = NextLine(t, lineEnd);
        }
    }

    /**
     * Markdown: headings, fenced code, list and quote markers, rules, code
     * spans, strong and emphasis, strike-through and links. Lexilla's
     * LexMarkdown has the same classes.
     */
    void ScanMarkdown(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::wstring_view fence;  // the open code fence, empty outside one
        for (std::size_t i = 0; i < end;)
        {
            const std::size_t lineEnd = LineEnd(t, i, end);
            std::size_t s = SkipBlanks(t, i, lineEnd);
            const std::wstring_view line = t.substr(s, lineEnd - s);

            if (!fence.empty())
            {
                out.Add(i, lineEnd, TokenKind::CData);
                if (StartsWith(line, 0, fence))
                {
                    fence = {};
                }
                i = NextLine(t, lineEnd);
                continue;
            }
            if (StartsWith(line, 0, L"```") || StartsWith(line, 0, L"~~~"))
            {
                fence = line.substr(0, 3);
                out.Add(s, lineEnd, TokenKind::CData);
                i = NextLine(t, lineEnd);
                continue;
            }

            // Headings, also "===" under a line of text.
            std::size_t hashes = 0;
            while (hashes < line.size() && line[hashes] == L'#')
            {
                ++hashes;
            }
            const bool rule = line.size() >= 3 && line.find_first_not_of(L"-* _") == npos &&
                              (line.find_first_not_of(L" -") == npos || line.find_first_not_of(L" *") == npos ||
                               line.find_first_not_of(L" _") == npos);
            if ((hashes >= 1 && hashes <= 6 && (hashes == line.size() || line[hashes] == L' ')) ||
                (line.size() >= 3 && line.find_first_not_of(L'=') == npos))
            {
                out.Add(s, lineEnd, TokenKind::Keyword);
                i = NextLine(t, lineEnd);
                continue;
            }
            if (rule)
            {
                out.Add(s, lineEnd, TokenKind::Preprocessor);
                i = NextLine(t, lineEnd);
                continue;
            }

            // Markers: quote, bullet, number.
            while (s < lineEnd && t[s] == L'>')
            {
                out.Add(s, s + 1, TokenKind::Preprocessor);
                s = SkipBlanks(t, s + 1, lineEnd);
            }
            if (s + 1 < lineEnd && (t[s] == L'-' || t[s] == L'*' || t[s] == L'+') && t[s + 1] == L' ')
            {
                out.Add(s, s + 1, TokenKind::Preprocessor);
                s += 2;
            }
            else
            {
                std::size_t d = s;
                while (d < lineEnd && IsDigit(t[d]))
                {
                    ++d;
                }
                if (d > s && d + 1 < lineEnd && (t[d] == L'.' || t[d] == L')') && t[d + 1] == L' ')
                {
                    out.Add(s, d + 1, TokenKind::Preprocessor);
                    s = d + 2;
                }
            }

            // Inline elements.
            const std::wstring_view rest = t.substr(0, lineEnd);
            for (std::size_t p = s; p < lineEnd;)
            {
                const wchar_t c = t[p];
                if (c == L'\\' && p + 1 < lineEnd)
                {
                    p += 2;
                }
                else if (c == L'`')
                {
                    std::size_t n = p;
                    while (n < lineEnd && t[n] == L'`')
                    {
                        ++n;
                    }
                    const std::wstring_view ticks = t.substr(p, n - p);
                    const std::size_t close = rest.find(ticks, n);
                    const std::size_t e = close == npos ? n : close + ticks.size();
                    out.Add(p, e, close == npos ? TokenKind::Plain : TokenKind::CData);
                    p = e;
                }
                else if ((c == L'*' || c == L'_' || c == L'~') && p + 1 < lineEnd && t[p + 1] == c)
                {
                    const std::wstring_view mark = t.substr(p, 2);
                    const std::size_t close = rest.find(mark, p + 2);
                    if (close != npos && close > p + 2)
                    {
                        out.Add(p, close + 2, c == L'~' ? TokenKind::Preprocessor : TokenKind::TagName);
                        p = close + 2;
                    }
                    else
                    {
                        p += 2;
                    }
                }
                else if ((c == L'*' || c == L'_') && p + 1 < lineEnd && !IsBlank(t[p + 1]) &&
                         (c == L'*' || p == s || !IsIdentifierChar(t[p - 1])))
                {
                    const std::size_t close = rest.find(c, p + 1);
                    const bool ok = close != npos && !IsBlank(t[close - 1]) &&
                                    (c == L'*' || close + 1 >= lineEnd || !IsIdentifierChar(t[close + 1]));
                    out.Add(p, ok ? close + 1 : p + 1, ok ? TokenKind::TagName : TokenKind::Plain);
                    p = ok ? close + 1 : p + 1;
                }
                else if (c == L'[' || (c == L'!' && p + 1 < lineEnd && t[p + 1] == L'['))
                {
                    // [text](target) or [text][ref]
                    const std::size_t open = c == L'!' ? p + 1 : p;
                    const std::size_t close = rest.find(L']', open + 1);
                    std::size_t e = p + 1;
                    if (close != npos && close + 1 < lineEnd && (t[close + 1] == L'(' || t[close + 1] == L'['))
                    {
                        const std::size_t target = rest.find(t[close + 1] == L'(' ? L')' : L']', close + 2);
                        if (target != npos)
                        {
                            e = target + 1;
                            out.Add(p, e, TokenKind::Function);
                        }
                    }
                    p = e;
                }
                else if (c == L'<' && (StartsWith(t, p + 1, L"http://") || StartsWith(t, p + 1, L"https://")))
                {
                    const std::size_t close = rest.find(L'>', p);
                    const std::size_t e = close == npos ? p + 1 : close + 1;
                    out.Add(p, e, close == npos ? TokenKind::Plain : TokenKind::Function);
                    p = e;
                }
                else
                {
                    ++p;
                }
            }
            i = NextLine(t, lineEnd);
        }
    }

    /**
     * YAML, like Lexilla's LexYAML: comments, keys, document markers, anchors
     * and aliases, tags, numbers and literals as whole values, and the text
     * of block scalars (| and >).
     */
    void ScanYaml(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t blockParent = npos;  // indentation of the line that opened a block scalar
        for (std::size_t i = 0; i < end;)
        {
            const std::size_t lineEnd = LineEnd(t, i, end);
            std::size_t s = SkipBlanks(t, i, lineEnd);
            const std::size_t indent = s - i;

            if (blockParent != npos)
            {
                if (s == lineEnd)
                {
                    i = NextLine(t, lineEnd);
                    continue;
                }
                if (indent > blockParent)
                {
                    out.Add(s, lineEnd, TokenKind::String);
                    i = NextLine(t, lineEnd);
                    continue;
                }
                blockParent = npos;
            }
            if (s == lineEnd)
            {
                i = NextLine(t, lineEnd);
                continue;
            }

            if (t[s] == L'#')
            {
                out.Add(s, lineEnd, TokenKind::Comment);
                i = NextLine(t, lineEnd);
                continue;
            }
            if (s == i && (StartsWith(t, s, L"---") || StartsWith(t, s, L"...")) &&
                (s + 3 == lineEnd || IsBlank(t[s + 3])))
            {
                out.Add(s, s + 3, TokenKind::Preprocessor);
                s = SkipBlanks(t, s + 3, lineEnd);
            }
            while (s < lineEnd && t[s] == L'-' && (s + 1 == lineEnd || IsBlank(t[s + 1])))
            {
                s = SkipBlanks(t, s + 1, lineEnd);  // sequence entries
            }

            // The end of the value: a comment starts with " #".
            std::size_t valueEnd = lineEnd;
            for (std::size_t p = s; p < lineEnd; ++p)
            {
                if (t[p] == L'"' || t[p] == L'\'')
                {
                    p = ScanDoubledQuote(t, p, lineEnd, t[p]) - 1;
                }
                else if (t[p] == L'#' && p > s && IsBlank(t[p - 1]))
                {
                    valueEnd = p;
                    break;
                }
            }

            // key: value
            std::size_t v = s;
            for (std::size_t p = s; p < valueEnd; ++p)
            {
                if (t[p] == L'"' || t[p] == L'\'')
                {
                    p = ScanDoubledQuote(t, p, valueEnd, t[p]) - 1;
                }
                else if (t[p] == L':' && (p + 1 == valueEnd || IsBlank(t[p + 1])))
                {
                    if (t[s] != L'{' && t[s] != L'[')
                    {
                        out.Add(s, p, TokenKind::Key);
                        v = SkipBlanks(t, p + 1, valueEnd);
                    }
                    break;
                }
                else if (t[p] == L'{' || t[p] == L'[')
                {
                    break;
                }
            }

            // Anchors, aliases, tags before the value.
            while (v < valueEnd && (t[v] == L'&' || t[v] == L'*' || t[v] == L'!'))
            {
                std::size_t e = v + 1;
                while (e < valueEnd && !IsBlank(t[e]))
                {
                    ++e;
                }
                out.Add(v, e, t[v] == L'!' ? TokenKind::Preprocessor : TokenKind::Variable);
                v = SkipBlanks(t, e, valueEnd);
            }

            std::size_t valueTrim = valueEnd;
            while (valueTrim > v && IsBlank(t[valueTrim - 1]))
            {
                --valueTrim;
            }
            const std::wstring_view value = t.substr(v, valueTrim - v);
            if (!value.empty() && (value[0] == L'|' || value[0] == L'>'))
            {
                blockParent = indent;
            }
            else if (!value.empty())
            {
                const bool number = (IsDigit(value[0]) || ((value[0] == L'-' || value[0] == L'+' || value[0] == L'.') &&
                                                           value.size() > 1 && IsDigit(value[1]))) &&
                                    ScanNumber(value, value[0] == L'-' || value[0] == L'+' ? 1 : 0, value.size(),
                                               true) == value.size();
                if (number)
                {
                    out.Add(v, valueTrim, TokenKind::Number);
                }
                else if (YamlKeywords().contains(value))
                {
                    out.Add(v, valueTrim, TokenKind::Keyword);
                }
            }
            out.Add(valueEnd, lineEnd, TokenKind::Comment);
            i = NextLine(t, lineEnd);
        }
    }

    /**
     * Object Pascal (Delphi, Free Pascal): //, { } and (* *) comments,
     * {$ } compiler directives, strings with '' and #13 character codes,
     * $hex numbers, keywords without regard to case.
     */
    void ScanPascal(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'/' && i + 1 < end && t[i + 1] == L'/')
            {
                const std::size_t e = LineEnd(t, i, end);
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'{')
            {
                const std::size_t e = After(t, i + 1, end, L"}");
                out.Add(i, e, i + 1 < end && t[i + 1] == L'$' ? TokenKind::Preprocessor : TokenKind::Comment);
                i = e;
            }
            else if (c == L'(' && i + 1 < end && t[i + 1] == L'*')
            {
                const std::size_t e = After(t, i + 2, end, L"*)");
                out.Add(i, e, i + 2 < end && t[i + 2] == L'$' ? TokenKind::Preprocessor : TokenKind::Comment);
                i = e;
            }
            else if (c == L'\'')
            {
                const std::size_t e = ScanQuoted(t, i, end, L'\'', false, 0);
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'#' && i + 1 < end && (IsDigit(t[i + 1]) || t[i + 1] == L'$'))
            {
                std::size_t e = i + 1;
                if (t[e] == L'$')
                {
                    ++e;
                }
                while (e < end && std::iswxdigit(t[e]))
                {
                    ++e;
                }
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (IsDigit(c) || (c == L'$' && i + 1 < end && std::iswxdigit(t[i + 1])))
            {
                const std::size_t e = ScanNumber(t, i + 1, end, false);
                out.Add(i, e, TokenKind::Number);
                i = e;
            }
            else if (IsIdentifierStart(c) || (c == L'&' && i + 1 < end && IsIdentifierStart(t[i + 1])))
            {
                // &begin is an identifier named begin.
                std::size_t e = i + 1;
                while (e < end && IsIdentifierChar(t[e]))
                {
                    ++e;
                }
                if (c != L'&' && (i == 0 || t[i - 1] != L'.') && PascalKeywords().contains(Lower(t.substr(i, e - i))))
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                i = e;
            }
            else
            {
                ++i;
            }
        }
    }

    /**
     * CSS, like Lexilla's LexCSS: selectors (element, .class, #id,
     * :pseudo, [attribute]), at-rules, property names, strings, comments
     * and !important. Values stay plain.
     */
    void ScanCss(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        // One entry per open brace: true for a block of declarations,
        // false for one of rules (@media, @supports, ...).
        std::vector<bool> blocks;
        bool atRulePrelude = false;  // the rule being read starts with a block of rules
        bool inValue = false;
        bool declarationStart = false;
        std::size_t i = 0;
        while (i < end)
        {
            const wchar_t c = t[i];
            const bool inDeclarations = !blocks.empty() && blocks.back();
            if (c == L'/' && i + 1 < end && t[i + 1] == L'*')
            {
                const std::size_t e = After(t, i + 2, end, L"*/");
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'"' || c == L'\'')
            {
                const std::size_t e = ScanQuoted(t, i, end, c, false, L'\\');
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'@')
            {
                std::size_t e = i + 1;
                while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'-'))
                {
                    ++e;
                }
                const std::wstring name = Lower(t.substr(i + 1, e - i - 1));
                atRulePrelude = name == L"media" || name == L"supports" || name == L"document" ||
                                name == L"layer" || name == L"container" || name == L"scope";
                out.Add(i, e, TokenKind::Preprocessor);
                i = e;
            }
            else if (c == L'{')
            {
                blocks.push_back(!atRulePrelude);
                atRulePrelude = false;
                inValue = false;
                declarationStart = blocks.back();
                ++i;
            }
            else if (c == L'}')
            {
                if (!blocks.empty())
                {
                    blocks.pop_back();
                }
                inValue = false;
                declarationStart = !blocks.empty() && blocks.back();
                ++i;
            }
            else if (inDeclarations)
            {
                if (c == L';')
                {
                    inValue = false;
                    declarationStart = true;
                    ++i;
                }
                else if (c == L':' && !inValue)
                {
                    inValue = true;
                    ++i;
                }
                else if (inValue && c == L'!')
                {
                    std::size_t e = SkipBlanks(t, i + 1, end);
                    const std::size_t word = e;
                    while (e < end && std::iswalpha(t[e]))
                    {
                        ++e;
                    }
                    out.Add(i, e, Lower(t.substr(word, e - word)) == L"important" ? TokenKind::Keyword
                                                                                    : TokenKind::Plain);
                    i = std::max(e, i + 1);
                }
                else if (!inValue && declarationStart && (IsIdentifierStart(c) || c == L'-'))
                {
                    std::size_t e = i + 1;
                    while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'-'))
                    {
                        ++e;
                    }
                    out.Add(i, e, TokenKind::Key);
                    declarationStart = false;
                    i = e;
                }
                else
                {
                    ++i;
                }
            }
            else
            {
                // Selectors.
                if ((c == L'.' || c == L'#') && i + 1 < end && (IsIdentifierStart(t[i + 1]) || t[i + 1] == L'-'))
                {
                    std::size_t e = i + 1;
                    while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'-'))
                    {
                        ++e;
                    }
                    out.Add(i, e, TokenKind::AttributeName);
                    i = e;
                }
                else if (c == L':')
                {
                    std::size_t e = i + 1;
                    if (e < end && t[e] == L':')
                    {
                        ++e;
                    }
                    while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'-'))
                    {
                        ++e;
                    }
                    out.Add(i, e, TokenKind::Function);
                    i = e;
                }
                else if (c == L'[')
                {
                    const std::size_t e = After(t, i + 1, end, L"]");
                    out.Add(i, e, TokenKind::AttributeName);
                    i = e;
                }
                else if (IsIdentifierStart(c) || c == L'*')
                {
                    std::size_t e = i + 1;
                    while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'-'))
                    {
                        ++e;
                    }
                    out.Add(i, e, atRulePrelude ? TokenKind::Plain : TokenKind::TagName);
                    i = e;
                }
                else
                {
                    ++i;
                }
            }
        }
    }

    void ScanPowerShell(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'<' && i + 1 < end && t[i + 1] == L'#')
            {
                const std::size_t e = After(t, i + 2, end, L"#>");
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'#')
            {
                const std::size_t e = LineEnd(t, i, end);
                out.Add(i, e, TokenKind::Comment);
                i = e;
            }
            else if (c == L'@' && i + 1 < end && (t[i + 1] == L'"' || t[i + 1] == L'\''))
            {
                // Here-string: ends with the quote and @ at the start of a line.
                const std::wstring terminator = std::wstring(L"\n") + t[i + 1] + L"@";
                const std::size_t e = After(t, i + 2, end, terminator);
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'"')
            {
                const std::size_t e = ScanQuoted(t, i, end, L'"', true, L'`');
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'\'')
            {
                const std::size_t e = ScanDoubledQuote(t, i, end, L'\'');
                out.Add(i, e, TokenKind::String);
                i = e;
            }
            else if (c == L'$')
            {
                std::size_t e = i + 1;
                if (e < end && t[e] == L'{')
                {
                    e = After(t, e, end, L"}");
                }
                else if (e < end && (t[e] == L'_' || t[e] == L'?' || t[e] == L'$' || t[e] == L'^') &&
                         (e + 1 >= end || !IsIdentifierChar(t[e + 1])))
                {
                    ++e;
                }
                else
                {
                    while (e < end && (IsIdentifierChar(t[e]) || t[e] == L':'))
                    {
                        ++e;
                    }
                }
                out.Add(i, e, TokenKind::Variable);
                i = std::max(e, i + 1);
            }
            else if (c == L'-' && i + 1 < end && std::iswalpha(t[i + 1]) && (i == 0 || !IsIdentifierChar(t[i - 1])))
            {
                std::size_t e = i + 1;
                while (e < end && std::iswalpha(t[e]))
                {
                    ++e;
                }
                if (PowerShellOperators().contains(Lower(t.substr(i + 1, e - i - 1))))
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                i = e;
            }
            else if (IsDigit(c))
            {
                const std::size_t e = ScanNumber(t, i, end, false);
                out.Add(i, e, TokenKind::Number);
                i = e;
            }
            else if (IsIdentifierStart(c))
            {
                // Verb-Noun: a dash between letters belongs to the name.
                std::size_t e = i + 1;
                bool cmdlet = false;
                while (e < end && (IsIdentifierChar(t[e]) ||
                                   (t[e] == L'-' && e + 1 < end && std::iswalpha(t[e + 1]))))
                {
                    cmdlet = cmdlet || t[e] == L'-';
                    ++e;
                }
                if (cmdlet)
                {
                    out.Add(i, e, TokenKind::Function);
                }
                else if (PowerShellKeywords().contains(Lower(t.substr(i, e - i))))
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                i = e;
            }
            else
            {
                ++i;
            }
        }
    }

    void ScanPython(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        bool lineStart = true;
        while (i < end)
        {
            const wchar_t c = t[i];
            if (c == L'\n')
            {
                lineStart = true;
                ++i;
                continue;
            }
            if (IsBlank(c))
            {
                ++i;
                continue;
            }
            const bool atLineStart = lineStart;
            lineStart = false;

            if (c == L'#')
            {
                const std::size_t e = LineEnd(t, i, end);
                out.Add(i, e, TokenKind::Comment);
                i = e;
                continue;
            }
            if (c == L'@' && atLineStart)
            {
                std::size_t e = i + 1;
                while (e < end && (IsIdentifierChar(t[e]) || t[e] == L'.'))
                {
                    ++e;
                }
                out.Add(i, e, TokenKind::Preprocessor);
                i = e;
                continue;
            }

            // Strings, optionally with prefixes such as r, b, f, rb.
            std::size_t quote = npos;
            if (c == L'"' || c == L'\'')
            {
                quote = i;
            }
            else if (IsIdentifierStart(c))
            {
                std::size_t e = i;
                while (e < end && e - i < 2 && std::wcschr(L"rRbBfFuU", t[e]) != nullptr)
                {
                    ++e;
                }
                if (e > i && e < end && (t[e] == L'"' || t[e] == L'\''))
                {
                    quote = e;
                }
            }
            if (quote != npos)
            {
                const wchar_t q = t[quote];
                const std::wstring triple(3, q);
                const std::size_t e = StartsWith(t, quote, triple) ? After(t, quote + 3, end, triple)
                                                                   : ScanQuoted(t, quote, end, q, false, L'\\');
                out.Add(i, e, TokenKind::String);
                i = e;
                continue;
            }

            if (IsDigit(c) || (c == L'.' && i + 1 < end && IsDigit(t[i + 1])))
            {
                const std::size_t e = ScanNumber(t, i, end, false);
                out.Add(i, e, TokenKind::Number);
                i = e;
                continue;
            }
            if (IsIdentifierStart(c))
            {
                std::size_t e = i + 1;
                while (e < end && IsIdentifierChar(t[e]))
                {
                    ++e;
                }
                if (PythonKeywords().contains(t.substr(i, e - i)))
                {
                    out.Add(i, e, TokenKind::Keyword);
                }
                i = e;
                continue;
            }
            ++i;
        }
    }

    void ScanCsv(std::wstring_view t, wchar_t delimiter, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        std::size_t column = 0;
        while (i < end)
        {
            // One field: quoted (may span lines) or up to the next separator.
            const std::size_t start = i;
            if (t[i] == L'"')
            {
                i = ScanDoubledQuote(t, i, end, L'"');
            }
            while (i < end && t[i] != delimiter && t[i] != L'\r' && t[i] != L'\n')
            {
                ++i;
            }
            out.Add(start, i, static_cast<TokenKind>(static_cast<int>(TokenKind::Column0) + column % 6));

            if (i < end && t[i] == delimiter)
            {
                ++column;
                ++i;
            }
            else
            {
                column = 0;
                while (i < end && (t[i] == L'\r' || t[i] == L'\n'))
                {
                    ++i;
                }
            }
        }
    }

    /**
     * @brief Separators outside quotes in one record; -1 for an empty one.
     *
     * A separator at the very end does not count: "x = f(a);" is a
     * statement, not two fields.
     */
    int CountSeparators(std::wstring_view record, wchar_t delimiter)
    {
        const std::size_t last = record.find_last_not_of(L" \t\r\n");
        if (last == npos)
        {
            return -1;
        }
        record = record.substr(0, last + 1);
        if (record.back() == delimiter && delimiter != L'\t')
        {
            record.remove_suffix(1);
        }

        int count = 0;
        bool quoted = false;
        for (const wchar_t c : record)
        {
            if (c == L'"')
            {
                quoted = !quoted;
            }
            else if (c == delimiter && !quoted)
            {
                ++count;
            }
        }
        return count;
    }

    /// @brief Splits CSV into records; line breaks inside quotes do not end one.
    std::vector<std::wstring_view> CsvRecords(std::wstring_view text, std::size_t maxRecords)
    {
        std::vector<std::wstring_view> records;
        std::size_t start = 0;
        bool quoted = false;
        for (std::size_t i = 0; i < text.size() && records.size() < maxRecords; ++i)
        {
            const wchar_t c = text[i];
            if (c == L'"')
            {
                quoted = !quoted;
            }
            else if ((c == L'\n' || c == L'\r') && !quoted)
            {
                const std::wstring_view record = text.substr(start, i - start);
                if (record.find_first_not_of(L" \t\xFEFF") != npos)
                {
                    records.push_back(record);
                }
                start = i + 1;
            }
        }
        if (records.size() < maxRecords && start < text.size())
        {
            const std::wstring_view record = text.substr(start);
            if (record.find_first_not_of(L" \t\r\n\xFEFF") != npos)
            {
                records.push_back(record);
            }
        }
        return records;
    }

    void ScanIni(std::wstring_view t, Emitter& out)
    {
        const std::size_t end = t.size();
        std::size_t i = 0;
        while (i < end)
        {
            const std::size_t lineEnd = LineEnd(t, i, end);
            std::size_t s = i;
            while (s < lineEnd && IsBlank(t[s]))
            {
                ++s;
            }

            if (s < lineEnd && (t[s] == L';' || t[s] == L'#'))
            {
                out.Add(s, lineEnd, TokenKind::Comment);
            }
            else if (s < lineEnd && t[s] == L'[')
            {
                const std::size_t close = t.substr(0, lineEnd).find(L']', s);
                out.Add(s, close == npos ? lineEnd : close + 1, TokenKind::Keyword);
            }
            else if (s < lineEnd)
            {
                const std::size_t equals = t.substr(0, lineEnd).find_first_of(L"=:", s);
                if (equals != npos)
                {
                    std::size_t keyEnd = equals;
                    while (keyEnd > s && IsBlank(t[keyEnd - 1]))
                    {
                        --keyEnd;
                    }
                    out.Add(s, keyEnd, TokenKind::Key);

                    std::size_t v = equals + 1;
                    while (v < lineEnd && IsBlank(t[v]))
                    {
                        ++v;
                    }
                    if (v < lineEnd && (t[v] == L'"' || t[v] == L'\''))
                    {
                        out.Add(v, ScanQuoted(t, v, lineEnd, t[v], false, 0), TokenKind::String);
                    }
                    else if (v < lineEnd && (IsDigit(t[v]) || t[v] == L'-'))
                    {
                        const std::size_t e = ScanNumber(t, v + 1, lineEnd, false);
                        if (e == lineEnd || IsBlank(t[e]))
                        {
                            out.Add(v, e, TokenKind::Number);
                        }
                    }
                }
            }

            i = lineEnd;
            while (i < end && (t[i] == L'\r' || t[i] == L'\n'))
            {
                ++i;
            }
        }
    }

    // ------------------------------------------------------------------
    // Detection
    // ------------------------------------------------------------------

    std::wstring_view Trim(std::wstring_view line) noexcept
    {
        while (!line.empty() && std::iswspace(line.front()))
        {
            line.remove_prefix(1);
        }
        while (!line.empty() && std::iswspace(line.back()))
        {
            line.remove_suffix(1);
        }
        return line;
    }

    bool LooksLikeIniSection(std::wstring_view line)
    {
        line = Trim(line);
        return line.size() > 2 && line.front() == L'[' && line.back() == L']' &&
               line.find_first_of(L"\"{},:") == npos;
    }

    bool LooksLikeIniPair(std::wstring_view line)
    {
        line = Trim(line);
        const std::size_t equals = line.find(L'=');
        if (equals == npos || equals == 0)
        {
            return false;
        }
        const std::wstring_view key = Trim(line.substr(0, equals));
        return std::all_of(key.begin(), key.end(), [](wchar_t c)
                           { return std::iswalnum(c) || c == L'_' || c == L'.' || c == L'-' || c == L' '; }) &&
               !EndsWith(line, L";");
    }
}

const wchar_t* LanguageName(Language language) noexcept
{
    switch (language)
    {
    case Language::Json:       return L"JSON";
    case Language::Xml:        return L"XML";
    case Language::Html:       return L"HTML";
    case Language::Cpp:        return L"C/C++";
    case Language::CSharp:     return L"C#";
    case Language::JavaScript: return L"JavaScript";
    case Language::Sql:        return L"SQL";
    case Language::PowerShell: return L"PowerShell";
    case Language::Python:     return L"Python";
    case Language::Ini:        return L"INI";
    case Language::Csv:        return L"CSV";
    case Language::Dfm:        return L"DFM";
    case Language::Batch:      return L"Batch";
    case Language::Markdown:   return L"Markdown";
    case Language::Yaml:       return L"YAML";
    case Language::Pascal:     return L"Pascal";
    case Language::Css:        return L"CSS";
    default:                   return L"Plain text";
    }
}

COLORREF TokenColour(TokenKind kind) noexcept
{
    // Dark: the colours of Visual Studio Code's "Dark+" theme.
    if (Theme::IsDark())
    {
        switch (kind)
        {
        case TokenKind::Comment:        return RGB(106, 153, 85);   // green
        case TokenKind::String:         return RGB(206, 145, 120);  // orange
        case TokenKind::Number:         return RGB(181, 206, 168);  // pale green
        case TokenKind::Keyword:        return RGB(86, 156, 214);   // blue
        case TokenKind::Key:            return RGB(156, 220, 254);  // light blue
        case TokenKind::Preprocessor:   return RGB(155, 155, 155);  // gray
        case TokenKind::Variable:       return RGB(156, 220, 254);  // light blue
        case TokenKind::Function:       return RGB(220, 220, 170);  // pale yellow
        case TokenKind::TagBracket:     return RGB(128, 128, 128);  // gray
        case TokenKind::TagName:        return RGB(86, 156, 214);   // blue
        case TokenKind::AttributeName:  return RGB(156, 220, 254);  // light blue
        case TokenKind::AttributeValue: return RGB(206, 145, 120);  // orange
        case TokenKind::Entity:         return RGB(215, 186, 125);  // gold
        case TokenKind::CData:          return RGB(155, 155, 155);  // gray
        case TokenKind::Column0:        return RGB(86, 156, 214);   // blue
        case TokenKind::Column1:        return RGB(206, 145, 120);  // orange
        case TokenKind::Column2:        return RGB(106, 153, 85);   // green
        case TokenKind::Column3:        return RGB(197, 134, 192);  // purple
        case TokenKind::Column4:        return RGB(78, 201, 176);   // teal
        case TokenKind::Column5:        return RGB(215, 186, 125);  // gold
        default:                        return Theme::Colors().text;
        }
    }

    switch (kind)
    {
    case TokenKind::Comment:        return RGB(0, 128, 0);      // green
    case TokenKind::String:         return RGB(165, 42, 42);    // brown
    case TokenKind::Number:         return RGB(255, 0, 255);    // magenta
    case TokenKind::Keyword:        return RGB(0, 0, 255);      // blue
    case TokenKind::Key:            return RGB(128, 0, 0);      // maroon
    case TokenKind::Preprocessor:   return RGB(128, 128, 128);  // gray
    case TokenKind::Variable:       return RGB(128, 0, 0);      // maroon
    case TokenKind::Function:       return RGB(43, 145, 175);   // teal
    case TokenKind::TagBracket:     return RGB(0, 0, 255);      // blue
    case TokenKind::TagName:        return RGB(128, 0, 0);      // maroon
    case TokenKind::AttributeName:  return RGB(255, 0, 0);      // red
    case TokenKind::AttributeValue: return RGB(0, 0, 255);      // blue
    case TokenKind::Entity:         return RGB(255, 0, 0);      // red
    case TokenKind::CData:          return RGB(128, 128, 128);  // gray
    case TokenKind::Column0:        return RGB(0, 0, 192);      // blue
    case TokenKind::Column1:        return RGB(163, 21, 21);    // dark red
    case TokenKind::Column2:        return RGB(0, 128, 0);      // green
    case TokenKind::Column3:        return RGB(128, 0, 128);    // purple
    case TokenKind::Column4:        return RGB(0, 128, 128);    // teal
    case TokenKind::Column5:        return RGB(153, 102, 0);    // ochre
    default:                        return Theme::Colors().text;
    }
}

bool TokenItalic(TokenKind kind) noexcept
{
    return kind == TokenKind::Comment || kind == TokenKind::String;
}

Language LanguageFromExtension(const std::filesystem::path& path)
{
    std::wstring extension = Lower(path.extension().wstring());
    if (!extension.empty() && extension.front() == L'.')
    {
        extension.erase(0, 1);
    }

    struct Mapping
    {
        const wchar_t* extension;
        Language       language;
    };
    static constexpr Mapping kMappings[] = {
        { L"json", Language::Json }, { L"jsonc", Language::Json }, { L"json5", Language::Json },
        { L"geojson", Language::Json }, { L"webmanifest", Language::Json }, { L"har", Language::Json },
        { L"xml", Language::Xml }, { L"xsd", Language::Xml }, { L"xsl", Language::Xml }, { L"xslt", Language::Xml },
        { L"xaml", Language::Xml }, { L"csproj", Language::Xml }, { L"vcxproj", Language::Xml },
        { L"vbproj", Language::Xml }, { L"props", Language::Xml }, { L"targets", Language::Xml },
        { L"filters", Language::Xml }, { L"config", Language::Xml }, { L"resx", Language::Xml },
        { L"svg", Language::Xml }, { L"manifest", Language::Xml }, { L"nuspec", Language::Xml },
        { L"plist", Language::Xml }, { L"wsdl", Language::Xml }, { L"rss", Language::Xml },
        { L"atom", Language::Xml }, { L"gpx", Language::Xml }, { L"kml", Language::Xml },
        { L"html", Language::Html }, { L"htm", Language::Html }, { L"xhtml", Language::Html },
        { L"c", Language::Cpp }, { L"h", Language::Cpp }, { L"cpp", Language::Cpp }, { L"cxx", Language::Cpp },
        { L"cc", Language::Cpp }, { L"hpp", Language::Cpp }, { L"hxx", Language::Cpp }, { L"hh", Language::Cpp },
        { L"inl", Language::Cpp }, { L"ipp", Language::Cpp }, { L"ixx", Language::Cpp }, { L"cppm", Language::Cpp },
        { L"rc", Language::Cpp },
        { L"cs", Language::CSharp }, { L"csx", Language::CSharp },
        { L"js", Language::JavaScript }, { L"mjs", Language::JavaScript }, { L"cjs", Language::JavaScript },
        { L"jsx", Language::JavaScript }, { L"ts", Language::JavaScript }, { L"tsx", Language::JavaScript },
        { L"sql", Language::Sql },
        { L"ps1", Language::PowerShell }, { L"psm1", Language::PowerShell }, { L"psd1", Language::PowerShell },
        { L"py", Language::Python }, { L"pyw", Language::Python },
        { L"ini", Language::Ini }, { L"cfg", Language::Ini }, { L"inf", Language::Ini }, { L"reg", Language::Ini },
        { L"editorconfig", Language::Ini }, { L"gitconfig", Language::Ini }, { L"properties", Language::Ini },
        { L"url", Language::Ini }, { L"desktop", Language::Ini }, { L"dox", Language::Ini },
        { L"doxyfile", Language::Ini },
        { L"csv", Language::Csv }, { L"tsv", Language::Csv }, { L"tab", Language::Csv },
        { L"dfm", Language::Dfm }, { L"lfm", Language::Dfm }, { L"fmx", Language::Dfm }, { L"xfm", Language::Dfm },
        { L"bat", Language::Batch }, { L"cmd", Language::Batch },
        { L"md", Language::Markdown }, { L"markdown", Language::Markdown }, { L"mdown", Language::Markdown },
        { L"mkd", Language::Markdown }, { L"mdx", Language::Markdown },
        { L"yml", Language::Yaml }, { L"yaml", Language::Yaml },
        { L"pas", Language::Pascal }, { L"dpr", Language::Pascal }, { L"dpk", Language::Pascal },
        { L"pp", Language::Pascal }, { L"lpr", Language::Pascal }, { L"inc", Language::Pascal },
        { L"css", Language::Css },
    };

    for (const Mapping& mapping : kMappings)
    {
        if (extension == mapping.extension)
        {
            return mapping.language;
        }
    }
    return Language::None;
}

wchar_t DetectCsvDelimiter(std::wstring_view text)
{
    // The first 50 records that are not empty.
    std::vector<std::wstring_view> lines = CsvRecords(text.substr(0, kDetectionSample), 50);
    // A cut off last record would spoil the statistics.
    if (text.size() > kDetectionSample && lines.size() > 2)
    {
        lines.pop_back();
    }
    if (lines.size() < 2)
    {
        return 0;
    }

    // Tabs at the start of most lines are indentation (code), not empty cells.
    const auto indented = std::count_if(lines.begin(), lines.end(),
                                        [](std::wstring_view line) { return line.front() == L'\t'; });
    const bool tabIndented = static_cast<std::size_t>(indented) * 2 > lines.size();

    for (const wchar_t delimiter : { L'\t', L';', L',' })
    {
        if (delimiter == L'\t' && tabIndented)
        {
            continue;
        }

        std::vector<int> counts;
        for (const std::wstring_view line : lines)
        {
            counts.push_back(CountSeparators(line, delimiter));
        }

        // The header decides the expected number of separators.
        const int expected = counts.front();
        if (expected < 1)
        {
            continue;
        }

        // Loggers and some exports leave out empty fields at the end of a
        // record, so with tabs and semicolons a shorter record still agrees
        // if it has at least half the fields. Commas stay strict: prose has
        // a varying number of them on every line.
        const bool ragged = delimiter != L',' && expected >= 2;
        const int fewest = ragged ? std::max(1, (expected + 1) / 2) : expected;
        const auto agreeing = std::count_if(counts.begin(), counts.end(),
                                            [&](int count) { return count >= fewest && count <= expected; });
        if (static_cast<std::size_t>(agreeing) * 10 < counts.size() * 8)
        {
            continue;
        }

        // Prose has commas and the odd semicolon too: ask for more.
        const std::size_t rows = lines.size();
        if (delimiter == L',' && !(rows >= 3 && expected >= 2) && rows < 5)
        {
            continue;
        }
        if (delimiter == L';' && expected < 2 && rows < 3)
        {
            continue;
        }
        return delimiter;
    }
    return 0;
}

wchar_t GuessCsvDelimiter(std::wstring_view text)
{
    if (const wchar_t delimiter = DetectCsvDelimiter(text); delimiter != 0)
    {
        return delimiter;
    }

    const std::wstring_view first = text.substr(0, LineEnd(text, 0, text.size()));
    wchar_t best = L',';
    int bestCount = 0;
    for (const wchar_t delimiter : { L'\t', L';', L',' })
    {
        const int count = CountSeparators(first, delimiter);
        if (count > bestCount)
        {
            best = delimiter;
            bestCount = count;
        }
    }
    return best;
}

namespace
{
    /// "object Name: TClass", also "inherited" and "inline", optionally with
    /// an order index ("[2]"); without regard to case, as Lazarus writes it.
    bool LooksLikeDfmHeader(std::wstring_view line)
    {
        line = Trim(line);
        std::size_t i = 0;
        for (const std::wstring_view keyword : { L"object "sv, L"inherited "sv, L"inline "sv })
        {
            if (StartsWithNoCase(line, keyword))
            {
                i = keyword.size();
                break;
            }
        }
        if (i == 0)
        {
            return false;
        }

        auto skipBlanks = [&] { while (i < line.size() && line[i] == L' ') ++i; };
        auto identifier = [&](bool dotted)
        {
            if (i >= line.size() || !IsIdentifierStart(line[i]))
            {
                return false;
            }
            while (i < line.size() && (IsIdentifierChar(line[i]) || (dotted && line[i] == L'.')))
            {
                ++i;
            }
            return true;
        };

        skipBlanks();
        if (!identifier(false))
        {
            return false;
        }
        skipBlanks();
        if (i >= line.size() || line[i] != L':')
        {
            return false;
        }
        ++i;
        skipBlanks();
        if (!identifier(true))
        {
            return false;
        }
        skipBlanks();
        return i == line.size() || line[i] == L'[';
    }

    /// "key: value", "key:", "- key: value"; not "a: b;" (CSS), "x: y," (code) or "f():".
    bool LooksLikeYamlPair(std::wstring_view line)
    {
        if (StartsWith(line, 0, L"- "))
        {
            line.remove_prefix(2);
        }
        if (line.empty() || EndsWith(line, L";") || EndsWith(line, L",") || EndsWith(line, L"{") ||
            line.front() == L'#' || line.front() == L'-')
        {
            return false;
        }
        std::size_t colon = npos;
        if (line.front() == L'"' || line.front() == L'\'')
        {
            const std::size_t close = line.find(line.front(), 1);
            colon = close == npos ? npos : close + 1;
        }
        else
        {
            for (std::size_t i = 0; i < line.size(); ++i)
            {
                const wchar_t c = line[i];
                if (c == L':')
                {
                    colon = i;
                    break;
                }
                if (!IsIdentifierChar(c) && c != L'-' && c != L'.' && c != L' ' && c != L'/')
                {
                    return false;
                }
            }
        }
        return colon != npos && colon > 0 && colon < line.size() && line[colon] == L':' &&
               (colon + 1 == line.size() || line[colon + 1] == L' ');
    }

    /// "property: value;" with a lower case property, as in a CSS rule.
    bool LooksLikeCssDeclaration(std::wstring_view line)
    {
        if (StartsWith(line, 0, L"--"))
        {
            line.remove_prefix(2);  // custom property
        }
        std::size_t i = 0;
        while (i < line.size() && ((line[i] >= L'a' && line[i] <= L'z') || line[i] == L'-'))
        {
            ++i;
        }
        if (i == 0)
        {
            return false;
        }
        const std::wstring_view name = line.substr(0, i);
        if (name == L"case" || name == L"default" || name == L"public" || name == L"private" ||
            name == L"protected" || name == L"return")
        {
            return false;
        }
        while (i < line.size() && line[i] == L' ')
        {
            ++i;
        }
        return i + 1 < line.size() && line[i] == L':' && line[i + 1] != L':' &&
               (EndsWith(line, L";") || EndsWith(line, L";}") || EndsWith(line, L"; }"));
    }

    /// A selector line of a CSS rule: ".a, #b, body > p:hover {".
    bool LooksLikeCssSelector(std::wstring_view line)
    {
        if (!EndsWith(line, L"{") || line.size() < 2)
        {
            return false;
        }
        const wchar_t first = line.front();
        if (first == L'.' || first == L'#' || first == L'*' || StartsWith(line, 0, L":root"))
        {
            return line.find_first_of(L";=") == npos;
        }
        static const std::wstring_view kElements[] = {
            L"html", L"body", L"a", L"p", L"div", L"span", L"ul", L"ol", L"li", L"table", L"td", L"th", L"tr",
            L"img", L"input", L"button", L"nav", L"header", L"footer", L"section", L"main", L"article",
            L"h1", L"h2", L"h3", L"h4", L"h5", L"h6", L"pre", L"code", L"form", L"label", L"select",
        };
        for (const std::wstring_view element : kElements)
        {
            if (StartsWith(line, 0, element) && line.size() > element.size() &&
                std::wcschr(L" .:#,>{[", line[element.size()]) != nullptr)
            {
                return line.find_first_of(L";=(") == npos || line.find(L":not(") != npos;
            }
        }
        return false;
    }

    /// CREATE, ALTER or DROP of a table, view, procedure and the like.
    bool IsSqlDefinition(std::wstring_view lower)
    {
        std::size_t i = 0;
        for (const std::wstring_view verb : { L"create "sv, L"alter "sv, L"drop "sv })
        {
            if (StartsWith(lower, 0, verb))
            {
                i = verb.size();
                break;
            }
        }
        if (i == 0)
        {
            return false;
        }
        for (const std::wstring_view object : { L"table "sv, L"view "sv, L"procedure "sv, L"proc "sv,
                                                L"function "sv, L"trigger "sv, L"index "sv, L"unique "sv,
                                                L"clustered "sv, L"nonclustered "sv, L"schema "sv,
                                                L"database "sv, L"sequence "sv, L"type "sv, L"or alter "sv,
                                                L"or replace "sv })
        {
            if (StartsWith(lower, i, object))
            {
                return true;
            }
        }
        return false;
    }
}

Language DetectLanguage(std::wstring_view text)
{
    std::wstring_view sample = text.substr(0, kDetectionSample);
    while (!sample.empty() && (std::iswspace(sample.front()) || sample.front() == L'\xFEFF'))
    {
        sample.remove_prefix(1);
    }
    if (sample.empty())
    {
        return Language::None;
    }

    // Split into lines once.
    std::vector<std::wstring_view> lines;
    for (std::size_t start = 0; start < sample.size() && static_cast<int>(lines.size()) < kDetectionLines;)
    {
        const std::size_t end = LineEnd(sample, start, sample.size());
        lines.push_back(sample.substr(start, end - start));
        start = end;
        while (start < sample.size() && (sample[start] == L'\r' || sample[start] == L'\n'))
        {
            ++start;
        }
    }

    // Like the C# ClipboardViewer: the first character decides for JSON and
    // markup. Leading comments are skipped, so JSONC with a header counts too.
    std::wstring_view body = sample;
    for (;;)
    {
        if (StartsWith(body, 0, L"//"))
        {
            body.remove_prefix(LineEnd(body, 0, body.size()));
        }
        else if (StartsWith(body, 0, L"/*"))
        {
            body.remove_prefix(After(body, 2, body.size(), L"*/"));
        }
        else
        {
            break;
        }
        while (!body.empty() && std::iswspace(body.front()))
        {
            body.remove_prefix(1);
        }
    }
    if (!body.empty() && body.front() == L'{')
    {
        return Language::Json;
    }

    const wchar_t first = sample.front();
    if (first == L'{')
    {
        return Language::Json;
    }
    if (first == L'[')
    {
        const bool ini = LooksLikeIniSection(lines.front()) && lines.size() > 1 &&
                         (LooksLikeIniPair(lines[1]) || LooksLikeIniSection(lines[1]) || Trim(lines[1]).empty());
        return ini ? Language::Ini : Language::Json;
    }
    if (first == L'<' && sample.size() > 1 &&
        (std::iswalpha(sample[1]) || sample[1] == L'?' || sample[1] == L'!' || sample[1] == L'/'))
    {
        const bool html = StartsWithNoCase(sample, L"<!doctype html") || StartsWithNoCase(sample, L"<html") ||
                          ContainsNoCase(sample.substr(0, 2000), L"<body") ||
                          ContainsNoCase(sample.substr(0, 2000), L"<div");
        return html ? Language::Html : Language::Xml;
    }

    // A Delphi form, or components copied in the form designer.
    if (LooksLikeDfmHeader(lines.front()))
    {
        return Language::Dfm;
    }

    std::array<int, static_cast<std::size_t>(Language::Count)> score{};
    auto add = [&](Language language, int points) { score[static_cast<std::size_t>(language)] += points; };

    int codeLines = 0;
    int nonEmpty = 0;
    int iniSections = 0;
    int iniPairs = 0;
    int yamlPairs = 0;
    int yamlOther = 0;        // sequence entries, comments, document markers
    int cssDeclarations = 0;
    for (std::wstring_view raw : lines)
    {
        const std::wstring_view line = Trim(raw);
        if (line.empty())
        {
            continue;
        }
        ++nonEmpty;
        const std::wstring lower = Lower(line);

        if (EndsWith(line, L";") || EndsWith(line, L"{") || line == L"}" || line == L"};")
        {
            ++codeLines;
        }

        // C and C++
        if (StartsWith(line, 0, L"#include"))                                      add(Language::Cpp, 3);
        if (StartsWith(line, 0, L"#pragma") || StartsWith(line, 0, L"#define") ||
            StartsWith(line, 0, L"#ifndef") || StartsWith(line, 0, L"#ifdef") ||
            StartsWith(line, 0, L"#endif"))                                        add(Language::Cpp, 2);
        if (line.find(L"std::") != npos)                                           add(Language::Cpp, 2);
        if (line.find(L"nullptr") != npos)                                         add(Language::Cpp, 1);
        if (line.find(L"template <") != npos || line.find(L"template<") != npos)   add(Language::Cpp, 2);

        // C#
        if (StartsWith(line, 0, L"using System"))                                  add(Language::CSharp, 3);
        if (line.find(L"{ get;") != npos)                                          add(Language::CSharp, 3);
        if (line.find(L"Console.Write") != npos)                                   add(Language::CSharp, 3);
        if (line.find(L"public class ") != npos || line.find(L"internal class ") != npos ||
            line.find(L"public sealed class ") != npos || line.find(L"static void Main") != npos)
                                                                                   add(Language::CSharp, 2);
        if (StartsWith(line, 0, L"namespace ") && (EndsWith(line, L";") || EndsWith(line, L"{")))
        {
            add(Language::CSharp, 1);
            add(Language::Cpp, 1);
        }

        // JavaScript and TypeScript
        if (line.find(L"console.log") != npos || line.find(L"module.exports") != npos)   add(Language::JavaScript, 3);
        if (StartsWith(line, 0, L"export default") || StartsWith(line, 0, L"export function") ||
            StartsWith(line, 0, L"export const") ||
            (StartsWith(line, 0, L"import ") && line.find(L" from ") != npos && EndsWith(line, L";")))
                                                                                   add(Language::JavaScript, 3);
        if ((StartsWith(line, 0, L"const ") || StartsWith(line, 0, L"let ")) && line.find(L" = ") != npos)
                                                                                   add(Language::JavaScript, 2);
        if (StartsWith(line, 0, L"function ") && line.find(L'(') != npos)         add(Language::JavaScript, 2);
        if (line.find(L"document.") != npos || line.find(L"window.") != npos ||
            line.find(L"require(") != npos)                                        add(Language::JavaScript, 2);

        // SQL, matched without regard to case
        if (StartsWith(lower, 0, L"select "))
        {
            add(Language::Sql, 2);
            if (lower.find(L" from ") != npos || EndsWith(lower, L" from"))         add(Language::Sql, 1);
            if (line.find(L'*') != npos || line.find(L',') != npos)               add(Language::Sql, 1);
        }
        if (StartsWith(lower, 0, L"insert into ") || StartsWith(lower, 0, L"delete from ") ||
            StartsWith(lower, 0, L"truncate table ") || StartsWith(lower, 0, L"merge into ") ||
            StartsWith(lower, 0, L"declare @") || StartsWith(lower, 0, L"set nocount ") ||
            StartsWith(lower, 0, L"set ansi_nulls ") || StartsWith(lower, 0, L"set quoted_identifier ") ||
            StartsWith(lower, 0, L"set transaction isolation ") || StartsWith(lower, 0, L"begin tran") ||
            StartsWith(lower, 0, L"commit tran") || StartsWith(lower, 0, L"rollback tran") ||
            StartsWith(lower, 0, L"if exists (") || StartsWith(lower, 0, L"if not exists (") ||
            StartsWith(lower, 0, L"if object_id(") || StartsWith(lower, 0, L"use [") || lower == L"go")
                                                                                   add(Language::Sql, 3);
        if (IsSqlDefinition(lower))                                                add(Language::Sql, 3);
        if (StartsWith(lower, 0, L"with ") && lower.find(L" as (") != npos)       add(Language::Sql, 3);
        if (StartsWith(lower, 0, L"update ") && lower.find(L" set ") != npos)     add(Language::Sql, 3);
        if (StartsWith(lower, 0, L"update ") && lower.find(L' ', 7) == npos)      add(Language::Sql, 2);
        if (StartsWith(lower, 0, L"exec ") || StartsWith(lower, 0, L"execute ") ||
            StartsWith(lower, 0, L"set @") || lower.find(L"@@rowcount") != npos ||
            lower.find(L"@@error") != npos || lower.find(L"@@identity") != npos ||
            lower.find(L"@@trancount") != npos || lower.find(L"[dbo].") != npos)  add(Language::Sql, 2);
        if (StartsWith(lower, 0, L"from ") || StartsWith(lower, 0, L"where ") ||
            StartsWith(lower, 0, L"group by ") || StartsWith(lower, 0, L"order by ") ||
            lower.find(L" join ") != npos || StartsWith(lower, 0, L"inner join ") ||
            StartsWith(lower, 0, L"left join ") || StartsWith(lower, 0, L"union") ||
            StartsWith(lower, 0, L"values (") || StartsWith(lower, 0, L"values(") ||
            StartsWith(lower, 0, L"--") ||
            (StartsWith(lower, 0, L"set ") && lower.find(L" = ") != npos))         add(Language::Sql, 1);

        // Batch, matched without regard to case
        if (StartsWith(lower, 0, L"@echo off") || StartsWith(lower, 0, L"setlocal") ||
            StartsWith(lower, 0, L"endlocal") || StartsWith(lower, 0, L"exit /b") ||
            lower.find(L"%~dp0") != npos || lower.find(L"%errorlevel%") != npos ||
            StartsWith(lower, 0, L"if errorlevel ") || StartsWith(lower, 0, L"if exist ") ||
            StartsWith(lower, 0, L"if not exist ") || StartsWith(lower, 0, L"if defined ") ||
            StartsWith(lower, 0, L"for /") || StartsWith(lower, 0, L"call :") || StartsWith(lower, 0, L"goto :"))
                                                                                   add(Language::Batch, 3);
        if (StartsWith(lower, 0, L"rem ") || lower == L"rem" || StartsWith(line, 0, L"::") ||
            StartsWith(lower, 0, L"pushd ") || lower == L"popd" || StartsWith(lower, 0, L"goto ") ||
            (lower.find(L"%%") != npos && lower.find(L" in (") != npos))           add(Language::Batch, 2);
        if (StartsWith(lower, 0, L"echo ") || StartsWith(lower, 0, L"@echo ") ||
            (StartsWith(lower, 0, L"set ") && line.find(L'=') != npos && line.find(L" = ") == npos &&
             line.find(L'@') == npos))                                             add(Language::Batch, 1);

        // Markdown
        if (StartsWith(line, 0, L"```") || StartsWith(line, 0, L"~~~"))           add(Language::Markdown, 3);
        if (StartsWith(line, 0, L"## ") || StartsWith(line, 0, L"### "))          add(Language::Markdown, 2);
        if (StartsWith(line, 0, L"# "))                                            add(Language::Markdown, 1);
        if (const std::size_t link = line.find(L"]("); link != npos && line.find(L'[') < link &&
            line.find(L')', link) != npos)                                         add(Language::Markdown, 2);
        if (StartsWith(line, 0, L"- [ ] ") || StartsWith(line, 0, L"- [x] "))     add(Language::Markdown, 2);
        if (line.size() >= 3 && line.front() == L'|' && line.find_first_not_of(L"|-: ") == npos)
                                                                                   add(Language::Markdown, 3);
        if (line.size() >= 3 && line.find_first_not_of(L'=') == npos)             add(Language::Markdown, 3);
        if (line.find(L"**") != npos && line.find(L"**", line.find(L"**") + 2) != npos)
                                                                                   add(Language::Markdown, 1);
        if (StartsWith(line, 0, L"> "))                                            add(Language::Markdown, 1);

        // YAML: counted below, the share of such lines decides.
        if (LooksLikeYamlPair(line))
        {
            ++yamlPairs;
        }
        else if (StartsWith(line, 0, L"- ") || line == L"-" || line.front() == L'#' || line == L"---" ||
                 line == L"...")
        {
            ++yamlOther;
        }

        // Pascal, matched without regard to case
        if ((StartsWith(lower, 0, L"unit ") || StartsWith(lower, 0, L"program ") ||
             StartsWith(lower, 0, L"library ")) && EndsWith(line, L";"))           add(Language::Pascal, 4);
        if (lower == L"interface" || lower == L"implementation" || lower == L"initialization" ||
            lower == L"finalization" || lower == L"uses" ||
            (StartsWith(lower, 0, L"uses ") && (EndsWith(line, L";") || EndsWith(line, L","))) ||
            lower.find(L"= class(") != npos || lower.find(L"= class ") != npos ||
            lower.find(L"= record") != npos || lower.find(L"= interface") != npos) add(Language::Pascal, 3);
        if (((StartsWith(lower, 0, L"procedure ") || StartsWith(lower, 0, L"function ") ||
              StartsWith(lower, 0, L"constructor ") || StartsWith(lower, 0, L"destructor ")) &&
             EndsWith(line, L";")) ||
            StartsWith(line, 0, L"{$") || lower.find(L"writeln(") != npos ||
            lower.find(L"freeandnil(") != npos || lower.find(L"showmessage(") != npos)
                                                                                   add(Language::Pascal, 2);
        if (lower == L"begin" || lower == L"end;" || lower == L"end." || lower == L"inherited;" ||
            lower == L"var" || lower == L"const" || lower == L"type" || lower == L"private" ||
            lower == L"public" || lower == L"published" || lower == L"protected" || lower.find(L" := ") != npos)
                                                                                   add(Language::Pascal, 1);

        // CSS
        if (StartsWith(lower, 0, L"@media ") || StartsWith(lower, 0, L"@import ") ||
            StartsWith(lower, 0, L"@font-face") || StartsWith(lower, 0, L"@keyframes ") ||
            StartsWith(lower, 0, L"@charset ") || StartsWith(lower, 0, L"@supports "))
                                                                                   add(Language::Css, 3);
        if (LooksLikeCssSelector(line))                                            add(Language::Css, 2);
        if (lower.find(L"!important") != npos)                                     add(Language::Css, 2);
        if (LooksLikeCssDeclaration(line))
        {
            ++cssDeclarations;
        }

        // PowerShell
        if (line.find(L"$_") != npos || line.find(L"$PSScriptRoot") != npos)      add(Language::PowerShell, 3);
        if (line.find(L"Write-Host") != npos || line.find(L"Write-Output") != npos ||
            line.find(L"Get-") != npos || line.find(L"Set-") != npos || line.find(L"New-") != npos ||
            line.find(L"Import-Module") != npos)                                   add(Language::PowerShell, 2);
        if (StartsWith(lower, 0, L"param(") || StartsWith(lower, 0, L"param ("))  add(Language::PowerShell, 2);
        if (line.find(L" -eq ") != npos || line.find(L" -ne ") != npos || line.find(L" -like ") != npos ||
            line.find(L" -match ") != npos)                                        add(Language::PowerShell, 2);
        if (StartsWith(line, 0, L"$") && line.find(L" = ") != npos)               add(Language::PowerShell, 1);

        // Python
        if (StartsWith(line, 0, L"def ") && EndsWith(line, L":"))                  add(Language::Python, 3);
        if (StartsWith(line, 0, L"class ") && EndsWith(line, L":"))                add(Language::Python, 2);
        if (StartsWith(line, 0, L"from ") && line.find(L" import ") != npos)      add(Language::Python, 3);
        if (StartsWith(line, 0, L"import ") && !EndsWith(line, L";") && line.find(L" from ") == npos)
                                                                                   add(Language::Python, 1);
        if (line.find(L"self.") != npos)                                           add(Language::Python, 2);
        if (StartsWith(line, 0, L"elif ") || line == L"else:" || line == L"try:" ||
            StartsWith(line, 0, L"except"))                                        add(Language::Python, 2);
        if (StartsWith(line, 0, L"if __name__"))                                   add(Language::Python, 3);

        // INI
        if (LooksLikeIniSection(line))
        {
            ++iniSections;
        }
        else if (LooksLikeIniPair(line))
        {
            ++iniPairs;
        }
    }

    if (iniSections > 0 && iniPairs >= iniSections)
    {
        add(Language::Ini, 2 + std::min(iniPairs, 4));
    }

    // YAML: mostly "key: value" lines, sequence entries and comments.
    if (yamlPairs >= 2 && (yamlPairs + yamlOther) * 10 >= nonEmpty * 7)
    {
        add(Language::Yaml, 3 + std::min(yamlPairs, 4));
    }
    if (cssDeclarations >= 2)
    {
        add(Language::Css, std::min(cssDeclarations, 4));
    }

    // The highest score wins, if it is clear enough. SQL needs more, because
    // "Select a file from the list" is ordinary prose.
    Language best = Language::None;
    int bestScore = 0;
    int secondScore = 0;
    for (std::size_t i = 1; i < score.size(); ++i)
    {
        if (score[i] > bestScore)
        {
            secondScore = bestScore;
            bestScore = score[i];
            best = static_cast<Language>(i);
        }
        else if (score[i] > secondScore)
        {
            secondScore = score[i];
        }
    }

    const int threshold = best == Language::Sql ? 4 : 3;
    if (bestScore >= threshold && bestScore > secondScore)
    {
        return best;
    }

    // Tables, e.g. cells copied from Excel (tab separated).
    if (DetectCsvDelimiter(sample) != 0)
    {
        return Language::Csv;
    }

    // Unspecific C-like code: braces and semicolons on many lines.
    if (codeLines >= 3 && codeLines * 10 >= nonEmpty * 3)
    {
        return Language::Cpp;
    }
    return Language::None;
}

std::vector<SyntaxRun> Highlight(std::wstring_view text, Language language)
{
    std::vector<SyntaxRun> runs;
    Emitter out(runs);

    switch (language)
    {
    case Language::Json:       ScanJson(text, out); break;
    case Language::Xml:        ScanMarkup(text, false, out); break;
    case Language::Html:       ScanMarkup(text, true, out); break;
    case Language::Cpp:        ScanCLike(text, 0, text.size(), CppOptions(), out); break;
    case Language::CSharp:     ScanCLike(text, 0, text.size(), CSharpOptions(), out); break;
    case Language::JavaScript: ScanCLike(text, 0, text.size(), JavaScriptOptions(), out); break;
    case Language::Sql:        ScanSql(text, out); break;
    case Language::PowerShell: ScanPowerShell(text, out); break;
    case Language::Python:     ScanPython(text, out); break;
    case Language::Ini:        ScanIni(text, out); break;
    case Language::Csv:        ScanCsv(text, GuessCsvDelimiter(text), out); break;
    case Language::Dfm:        ScanDfm(text, out); break;
    case Language::Batch:      ScanBatch(text, out); break;
    case Language::Markdown:   ScanMarkdown(text, out); break;
    case Language::Yaml:       ScanYaml(text, out); break;
    case Language::Pascal:     ScanPascal(text, out); break;
    case Language::Css:        ScanCss(text, out); break;
    default:                   break;
    }
    return runs;
}

std::string KeywordList(Language language)
{
    const KeywordSet* set = nullptr;
    switch (language)
    {
    case Language::Cpp:        set = &CppKeywords(); break;
    case Language::CSharp:     set = &CSharpKeywords(); break;
    case Language::JavaScript:
    case Language::Html:       set = &JavaScriptKeywords(); break;
    case Language::Sql:        set = &SqlKeywords(); break;
    case Language::PowerShell: set = &PowerShellKeywords(); break;
    case Language::Python:     set = &PythonKeywords(); break;
    case Language::Batch:      set = &BatchKeywords(); break;
    case Language::Yaml:       set = &YamlKeywords(); break;
    case Language::Pascal:
    {
        KeywordSet all = PascalKeywords();
        all.insert(PascalContextKeywords().begin(), PascalContextKeywords().end());
        return SortedList(all);
    }
    case Language::Json:       return "false null true";
    default:                   return {};
    }

    return SortedList(*set);
}

std::string FunctionList(Language language)
{
    return language == Language::Sql ? SortedList(SqlFunctions()) : std::string();
}
