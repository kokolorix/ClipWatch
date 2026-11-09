/**
 * @file XPathCompletion.cpp
 * @brief Implementation of XPathCompletion.
 */

#include "pch.h"
#include "XPathCompletion.h"
#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <utility>

namespace XPathCompletion
{
    namespace
    {
        /// Appended to a JSON key for the items of the array that is its value.
        constexpr wchar_t kItems[] = L"\x1F[]";

        [[nodiscard]] bool IsNameStart(wchar_t c) noexcept
        {
            return c == L'_' || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= 0xC0 && c != 0xD7 && c != 0xF7);
        }

        [[nodiscard]] bool IsNameChar(wchar_t c) noexcept
        {
            return IsNameStart(c) || (c >= L'0' && c <= L'9') || c == L'-' || c == L'.' || c == 0xB7;
        }

        [[nodiscard]] bool IsSpace(wchar_t c) noexcept
        {
            return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
        }

        /// An NCName, so a JSON key can follow ? without quotes.
        [[nodiscard]] bool IsNCName(std::wstring_view text) noexcept
        {
            if (text.empty() || !IsNameStart(text.front()))
            {
                return false;
            }
            return std::all_of(text.begin() + 1, text.end(), [](wchar_t c) { return IsNameChar(c); });
        }

        [[nodiscard]] wchar_t Lower(wchar_t c) noexcept
        {
            return static_cast<wchar_t>(std::towlower(static_cast<std::wint_t>(c)));
        }

        [[nodiscard]] bool LessNoCase(const std::wstring& a, const std::wstring& b)
        {
            const auto order = [](wchar_t x, wchar_t y) { return Lower(x) < Lower(y); };
            if (std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), order))
            {
                return true;
            }
            if (std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end(), order))
            {
                return false;
            }
            return a < b;
        }

        /// Position of @p needle in @p text ignoring case, or npos.
        [[nodiscard]] std::size_t FindNoCase(std::wstring_view text, std::wstring_view needle)
        {
            if (needle.empty())
            {
                return 0;
            }
            const auto it = std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                                        [](wchar_t x, wchar_t y) { return Lower(x) == Lower(y); });
            return it == text.end() ? std::wstring_view::npos : static_cast<std::size_t>(it - text.begin());
        }

        /// A word starts at @p at in @p label: "date" in "format-date", "Time" in "dateTime".
        [[nodiscard]] bool IsWordStart(std::wstring_view label, std::size_t at) noexcept
        {
            const wchar_t before = label[at - 1];
            if (before == L'-' || before == L':' || before == L'_' || before == L'@' || before == L'?' || before == L'.')
            {
                return true;
            }
            return std::iswupper(static_cast<std::wint_t>(label[at])) && std::iswlower(static_cast<std::wint_t>(before));
        }

        // ---------------------------------------------------------------- scanning documents

        /// Reads an XML name at @p i; empty if there is none.
        [[nodiscard]] std::wstring_view XmlName(std::wstring_view text, std::size_t& i)
        {
            const std::size_t start = i;
            while (i < text.size() && !IsSpace(text[i]) && text[i] != L'>' && text[i] != L'/' && text[i] != L'=' &&
                   text[i] != L'<' && text[i] != L'"' && text[i] != L'\'')
            {
                ++i;
            }
            return text.substr(start, i - start);
        }

        void ScanXml(std::wstring_view text, Names& names)
        {
            std::vector<std::wstring> open;
            std::size_t i = 0;
            const auto skipTo = [&](std::wstring_view end)
            {
                const std::size_t at = text.find(end, i);
                i = at == std::wstring_view::npos ? text.size() : at + end.size();
            };
            while ((i = text.find(L'<', i)) != std::wstring_view::npos)
            {
                ++i;
                if (text.substr(i, 3) == L"!--")
                {
                    skipTo(L"-->");
                    continue;
                }
                if (text.substr(i, 8) == L"![CDATA[")
                {
                    skipTo(L"]]>");
                    continue;
                }
                if (i < text.size() && text[i] == L'?')
                {
                    skipTo(L"?>");
                    continue;
                }
                if (i < text.size() && text[i] == L'!')
                {
                    // <!DOCTYPE ...>, possibly with an internal subset in [ ].
                    int depth = 0;
                    for (; i < text.size(); ++i)
                    {
                        if (text[i] == L'[')
                        {
                            ++depth;
                        }
                        else if (text[i] == L']')
                        {
                            --depth;
                        }
                        else if (text[i] == L'>' && depth <= 0)
                        {
                            ++i;
                            break;
                        }
                    }
                    continue;
                }
                if (i < text.size() && text[i] == L'/')
                {
                    ++i;
                    const std::wstring_view name = XmlName(text, i);
                    // Up to the element it closes; tolerates text that is not well-formed.
                    const auto it = std::find(open.rbegin(), open.rend(), name);
                    if (it != open.rend())
                    {
                        open.erase(std::next(it).base(), open.end());
                    }
                    skipTo(L">");
                    continue;
                }

                const std::wstring name(XmlName(text, i));
                if (name.empty())
                {
                    continue;
                }
                Names::Element& element = names.elements[name];
                if (open.empty())
                {
                    names.roots.insert(name);
                }
                else
                {
                    names.elements[open.back()].children.insert(name);
                    element.parents.insert(open.back());
                }

                bool selfClosing = false;
                while (i < text.size())
                {
                    while (i < text.size() && IsSpace(text[i]))
                    {
                        ++i;
                    }
                    if (i >= text.size())
                    {
                        break;
                    }
                    if (text[i] == L'>')
                    {
                        ++i;
                        break;
                    }
                    if (text[i] == L'/')
                    {
                        selfClosing = true;
                        ++i;
                        continue;
                    }
                    if (text[i] == L'<')
                    {
                        break;  // not well-formed; the next tag starts here
                    }
                    const std::wstring_view attribute = XmlName(text, i);
                    if (attribute.empty())
                    {
                        ++i;
                        continue;
                    }
                    if (attribute != L"xmlns" && attribute.substr(0, 6) != L"xmlns:")
                    {
                        names.elements[name].attributes.insert(std::wstring(attribute));
                    }
                    while (i < text.size() && IsSpace(text[i]))
                    {
                        ++i;
                    }
                    if (i < text.size() && text[i] == L'=')
                    {
                        ++i;
                        while (i < text.size() && IsSpace(text[i]))
                        {
                            ++i;
                        }
                        if (i < text.size() && (text[i] == L'"' || text[i] == L'\''))
                        {
                            const std::size_t end = text.find(text[i], i + 1);
                            i = end == std::wstring_view::npos ? text.size() : end + 1;
                        }
                    }
                }
                if (!selfClosing)
                {
                    open.push_back(name);
                }
            }
        }

        /// Reads a JSON string at @p i (on the opening quote), decoding the simple escapes.
        [[nodiscard]] std::wstring JsonString(std::wstring_view text, std::size_t& i)
        {
            std::wstring value;
            for (++i; i < text.size() && text[i] != L'"'; ++i)
            {
                if (text[i] != L'\\' || i + 1 >= text.size())
                {
                    value += text[i];
                    continue;
                }
                const wchar_t c = text[++i];
                switch (c)
                {
                case L'n': value += L'\n'; break;
                case L't': value += L'\t'; break;
                case L'r': value += L'\r'; break;
                case L'b': value += L'\b'; break;
                case L'f': value += L'\f'; break;
                case L'u':
                    if (i + 4 < text.size())
                    {
                        value += static_cast<wchar_t>(std::wcstoul(std::wstring(text.substr(i + 1, 4)).c_str(), nullptr, 16));
                        i += 4;
                    }
                    break;
                default: value += c; break;
                }
            }
            ++i;
            return value;
        }

        void ScanJson(std::wstring_view text, Names& names)
        {
            struct Frame
            {
                bool object = false;
                std::wstring owner;    ///< Key whose value this container is.
                std::wstring lastKey;
                bool expectKey = false;
            };
            std::vector<Frame> stack;
            names.keys[L""];

            const auto valueOwner = [&]() -> std::wstring
            {
                if (stack.empty())
                {
                    return L"";
                }
                return stack.back().object ? stack.back().lastKey : stack.back().owner + kItems;
            };

            for (std::size_t i = 0; i < text.size();)
            {
                const wchar_t c = text[i];
                switch (c)
                {
                case L'{':
                case L'[':
                {
                    std::wstring owner = valueOwner();
                    Names::Key& key = names.keys[owner];
                    (c == L'{' ? key.object : key.array) = true;
                    stack.push_back(Frame{ c == L'{', std::move(owner), {}, c == L'{' });
                    ++i;
                    break;
                }
                case L'}':
                case L']':
                    if (!stack.empty())
                    {
                        stack.pop_back();
                    }
                    ++i;
                    break;
                case L',':
                    if (!stack.empty() && stack.back().object)
                    {
                        stack.back().expectKey = true;
                    }
                    ++i;
                    break;
                case L'"':
                {
                    std::wstring value = JsonString(text, i);
                    if (!stack.empty() && stack.back().object && stack.back().expectKey)
                    {
                        names.keys[stack.back().owner].keys.insert(value);
                        stack.back().lastKey = std::move(value);
                        stack.back().expectKey = false;
                    }
                    break;
                }
                default:
                    ++i;
                    break;
                }
            }
        }

        // ---------------------------------------------------------------- tokens of the expression

        enum class TokenType
        {
            Name,
            Number,
            String,
            Symbol
        };

        struct Token
        {
            TokenType    type = TokenType::Symbol;
            std::size_t  begin = 0;
            std::size_t  end = 0;
            std::wstring text;  ///< For a string its content.

            [[nodiscard]] bool Is(std::wstring_view symbol) const
            {
                return type == TokenType::Symbol && text == symbol;
            }
            [[nodiscard]] bool IsName(std::wstring_view name) const
            {
                return type == TokenType::Name && text == name;
            }
        };

        /// Splits @p text into tokens; @c false if it ends inside a string or a comment.
        [[nodiscard]] bool Tokenize(std::wstring_view text, std::vector<Token>& tokens)
        {
            static constexpr std::wstring_view kPairs[] = { L"//", L"::", L"=>", L"!=", L"<=", L">=",
                                                            L"||", L":=", L"<<", L">>", L".." };
            std::size_t i = 0;
            while (i < text.size())
            {
                const wchar_t c = text[i];
                if (IsSpace(c))
                {
                    ++i;
                    continue;
                }
                if (text.substr(i, 2) == L"(:")
                {
                    int depth = 0;
                    while (i < text.size())
                    {
                        if (text.substr(i, 2) == L"(:")
                        {
                            ++depth;
                            i += 2;
                        }
                        else if (text.substr(i, 2) == L":)")
                        {
                            i += 2;
                            if (--depth == 0)
                            {
                                break;
                            }
                        }
                        else
                        {
                            ++i;
                        }
                    }
                    if (depth > 0)
                    {
                        return false;
                    }
                    continue;
                }
                Token token;
                token.begin = i;
                if (c == L'"' || c == L'\'')
                {
                    token.type = TokenType::String;
                    ++i;
                    bool closed = false;
                    while (i < text.size())
                    {
                        if (text[i] == c)
                        {
                            if (i + 1 < text.size() && text[i + 1] == c)
                            {
                                token.text += c;  // doubled quote
                                i += 2;
                                continue;
                            }
                            ++i;
                            closed = true;
                            break;
                        }
                        token.text += text[i++];
                    }
                    if (!closed)
                    {
                        return false;
                    }
                }
                else if ((c >= L'0' && c <= L'9') ||
                         (c == L'.' && i + 1 < text.size() && text[i + 1] >= L'0' && text[i + 1] <= L'9'))
                {
                    token.type = TokenType::Number;
                    while (i < text.size() && (IsNameChar(text[i]) || ((text[i] == L'+' || text[i] == L'-') &&
                                                                        (text[i - 1] == L'e' || text[i - 1] == L'E'))))
                    {
                        ++i;
                    }
                    token.text = text.substr(token.begin, i - token.begin);
                }
                else if (IsNameStart(c))
                {
                    token.type = TokenType::Name;
                    bool colon = false;
                    while (i < text.size())
                    {
                        if (IsNameChar(text[i]))
                        {
                            ++i;
                        }
                        else if (text[i] == L':' && !colon && i + 1 < text.size() && IsNameStart(text[i + 1]))
                        {
                            colon = true;  // prefix:local, but not axis:: or :=
                            ++i;
                        }
                        else
                        {
                            break;
                        }
                    }
                    token.text = text.substr(token.begin, i - token.begin);
                }
                else
                {
                    token.type = TokenType::Symbol;
                    const auto pair = std::find(std::begin(kPairs), std::end(kPairs), text.substr(i, 2));
                    i += pair != std::end(kPairs) ? 2 : 1;
                    token.text = text.substr(token.begin, i - token.begin);
                }
                token.end = i;
                tokens.push_back(std::move(token));
            }
            return true;
        }

        /// Keywords that take an operand on their right once something is on their left.
        [[nodiscard]] bool IsBinaryKeyword(std::wstring_view word) noexcept
        {
            static constexpr std::wstring_view kWords[] = {
                L"and", L"or", L"eq", L"ne", L"lt", L"le", L"gt", L"ge", L"div", L"idiv", L"mod", L"union",
                L"intersect", L"except", L"to", L"is", L"return", L"in", L"satisfies", L"then", L"else"
            };
            return std::find(std::begin(kWords), std::end(kWords), word) != std::end(kWords);
        }

        // ---------------------------------------------------------------- fixed vocabulary

        struct Function
        {
            const wchar_t* name;
            bool           arguments;  ///< Has parameters: the caret goes between the parentheses.
        };

        constexpr Function kFunctions[] = {
            { L"abs", true }, { L"analyze-string", true }, { L"avg", true }, { L"base-uri", true },
            { L"boolean", true }, { L"ceiling", true }, { L"codepoints-to-string", true }, { L"compare", true },
            { L"concat", true }, { L"contains", true }, { L"contains-token", true }, { L"count", true },
            { L"current-date", false }, { L"current-dateTime", false }, { L"current-time", false },
            { L"data", true }, { L"day-from-date", true }, { L"deep-equal", true }, { L"distinct-values", true },
            { L"empty", true }, { L"ends-with", true }, { L"exactly-one", true }, { L"exists", true },
            { L"false", false }, { L"filter", true }, { L"floor", true }, { L"fold-left", true },
            { L"fold-right", true }, { L"for-each", true }, { L"for-each-pair", true }, { L"format-date", true },
            { L"format-dateTime", true }, { L"format-integer", true }, { L"format-number", true },
            { L"generate-id", true }, { L"has-children", true }, { L"head", true }, { L"hours-from-time", true },
            { L"index-of", true }, { L"innermost", true }, { L"insert-before", true }, { L"json-to-xml", true },
            { L"lang", true }, { L"last", false }, { L"local-name", true }, { L"lower-case", true },
            { L"matches", true }, { L"max", true }, { L"min", true }, { L"minutes-from-time", true },
            { L"month-from-date", true }, { L"name", true }, { L"namespace-uri", true }, { L"node-name", true },
            { L"normalize-space", true }, { L"not", true }, { L"number", true }, { L"one-or-more", true },
            { L"outermost", true }, { L"parse-json", true }, { L"path", true }, { L"position", false },
            { L"remove", true }, { L"replace", true }, { L"reverse", true }, { L"root", true }, { L"round", true },
            { L"serialize", true }, { L"sort", true }, { L"starts-with", true }, { L"string", true },
            { L"string-join", true }, { L"string-length", true }, { L"string-to-codepoints", true },
            { L"subsequence", true }, { L"substring", true }, { L"substring-after", true },
            { L"substring-before", true }, { L"sum", true }, { L"tail", true }, { L"tokenize", true },
            { L"translate", true }, { L"true", false }, { L"upper-case", true }, { L"xml-to-json", true },
            { L"year-from-date", true }, { L"zero-or-one", true },
            { L"array:append", true }, { L"array:filter", true }, { L"array:flatten", true },
            { L"array:for-each", true }, { L"array:get", true }, { L"array:head", true }, { L"array:join", true },
            { L"array:reverse", true }, { L"array:size", true }, { L"array:sort", true },
            { L"array:subarray", true }, { L"array:tail", true },
            { L"map:contains", true }, { L"map:entry", true }, { L"map:find", true }, { L"map:for-each", true },
            { L"map:get", true }, { L"map:keys", true }, { L"map:merge", true }, { L"map:put", true },
            { L"map:remove", true }, { L"map:size", true },
            { L"math:exp", true }, { L"math:log", true }, { L"math:pi", false }, { L"math:pow", true },
            { L"math:sqrt", true },
            { L"xs:boolean", true }, { L"xs:date", true }, { L"xs:dateTime", true }, { L"xs:decimal", true },
            { L"xs:double", true }, { L"xs:integer", true }, { L"xs:string", true },
        };

        /// Functions whose argument defaults to the context item: name() is complete as it is.
        constexpr std::wstring_view kContextFunctions[] = {
            L"base-uri", L"data", L"generate-id", L"has-children", L"local-name", L"name", L"namespace-uri",
            L"node-name", L"normalize-space", L"number", L"path", L"root", L"string", L"string-length"
        };

        constexpr const wchar_t* kAxes[] = {
            L"ancestor", L"ancestor-or-self", L"attribute", L"child", L"descendant", L"descendant-or-self",
            L"following", L"following-sibling", L"parent", L"preceding", L"preceding-sibling", L"self"
        };

        constexpr const wchar_t* kNodeTests[] = { L"*", L"node()", L"text()", L"comment()", L"processing-instruction()" };

        constexpr const wchar_t* kTypes[] = {
            L"xs:string", L"xs:integer", L"xs:decimal", L"xs:double", L"xs:boolean", L"xs:date", L"xs:dateTime",
            L"xs:time", L"xs:duration", L"xs:anyURI", L"xs:QName", L"xs:untypedAtomic", L"item()", L"node()",
            L"element()", L"attribute()", L"text()", L"map(*)", L"array(*)", L"function(*)", L"empty-sequence()"
        };

        constexpr const wchar_t* kOperators[] = {
            L"=", L"!=", L"<", L"<=", L">", L">=", L"and", L"or", L"eq", L"ne", L"lt", L"le", L"gt", L"ge",
            L"+", L"-", L"*", L"div", L"idiv", L"mod", L"|", L"union", L"intersect", L"except", L"to", L"||",
            L"!", L"=>", L"is", L"<<", L">>", L"instance of", L"cast as", L"castable as", L"treat as"
        };

        // ---------------------------------------------------------------- the analysis

        /// A set of XML elements, by name.
        struct ElementSet
        {
            bool document = false;  ///< The document node.
            bool all = false;       ///< Not known: any element.
            std::set<std::wstring> names;
        };

        /// A set of JSON values, by the key they are the value of (see Names::Key).
        struct ValueSet
        {
            bool all = false;
            std::set<std::wstring> owners;
        };

        class Completer
        {
        public:
            Completer(const Names& names, std::vector<Token> tokens) : m_names(names), m_tokens(std::move(tokens)) {}

            void Run(std::size_t count, bool spaceBefore, std::vector<Item>& items);

        private:
            [[nodiscard]] const Token* At(std::size_t i) const { return i < m_tokens.size() ? &m_tokens[i] : nullptr; }

            /// The token at @p i ends an operand: a name, number, string, ")", "]", "." ...
            [[nodiscard]] bool EndsOperand(std::size_t i) const;
            /// The token at @p i ends a step of a path.
            [[nodiscard]] bool EndsStep(std::size_t i) const;
            /// The "*" at @p i is a wildcard, not a multiplication.
            [[nodiscard]] bool IsWildcard(std::size_t i) const;
            /// Index of the "[" or "(" that the "]" or ")" at @p close matches, or npos.
            [[nodiscard]] std::size_t Opening(std::size_t close) const;

            /// The context item at token @p i: the elements of the innermost predicate, else the document.
            [[nodiscard]] ElementSet Context(std::size_t i) const;
            /// The elements the path that ends before token @p end selects.
            [[nodiscard]] ElementSet Path(std::size_t end) const;
            /// The elements a step at token @p i is applied to, and whether it looks at all descendants.
            [[nodiscard]] ElementSet StepBase(std::size_t i, bool& descendants) const;
            /// The elements "." at token @p i stands for.
            [[nodiscard]] ElementSet StepBaseOf(std::size_t i) const;

            [[nodiscard]] ValueSet JsonContext(std::size_t i) const;
            [[nodiscard]] ValueSet JsonPath(std::size_t end) const;

            [[nodiscard]] ElementSet Children(const ElementSet& set) const;
            [[nodiscard]] ElementSet Descendants(const ElementSet& set) const;
            [[nodiscard]] ElementSet Parents(const ElementSet& set) const;
            [[nodiscard]] ElementSet Closure(ElementSet set, bool up) const;
            [[nodiscard]] ElementSet Axis(std::wstring_view axis, const ElementSet& base) const;
            [[nodiscard]] std::set<std::wstring> Attributes(const ElementSet& set) const;
            [[nodiscard]] std::set<std::wstring> ElementNames(const ElementSet& set) const;
            [[nodiscard]] std::set<std::wstring> Keys(const ValueSet& set, bool& wildcard) const;

            void AddNames(const std::set<std::wstring>& names, Kind kind, std::wstring_view before, std::vector<Item>& items) const;
            void AddKeys(const ValueSet& set, bool lookup, std::vector<Item>& items) const;
            void AddStep(const ElementSet& base, bool descendants, std::vector<Item>& items) const;
            void AddOperand(std::size_t count, std::vector<Item>& items) const;
            void AddOperators(std::size_t count, bool spaceBefore, std::vector<Item>& items) const;
            static void AddFunctions(std::vector<Item>& items);

            const Names&       m_names;
            std::vector<Token> m_tokens;
        };

        bool Completer::EndsOperand(std::size_t i) const
        {
            const Token* token = At(i);
            if (token == nullptr)
            {
                return false;
            }
            switch (token->type)
            {
            case TokenType::Number:
            case TokenType::String:
                return true;
            case TokenType::Name:
                // "a and": "and" is an operator, "and" alone an element name.
                return !(IsBinaryKeyword(token->text) && i > 0 && EndsOperand(i - 1));
            case TokenType::Symbol:
                return token->text == L")" || token->text == L"]" || token->text == L"}" || token->text == L"." ||
                       token->text == L".." || (token->text == L"*" && IsWildcard(i));
            }
            return false;
        }

        bool Completer::EndsStep(std::size_t i) const
        {
            const Token* token = At(i);
            if (token == nullptr || token->type == TokenType::Number || token->type == TokenType::String)
            {
                return false;
            }
            return EndsOperand(i);
        }

        bool Completer::IsWildcard(std::size_t i) const
        {
            if (i == 0)
            {
                return true;
            }
            const Token& before = m_tokens[i - 1];
            if (before.type != TokenType::Symbol)
            {
                // "prefix:*" is not tokenized as one; "price *" multiplies.
                return false;
            }
            return before.text == L"/" || before.text == L"//" || before.text == L"@" || before.text == L"::" ||
                   before.text == L"?" || before.text == L"(" || before.text == L"[" || before.text == L",";
        }

        std::size_t Completer::Opening(std::size_t close) const
        {
            int depth = 0;
            for (std::size_t i = close + 1; i-- > 0;)
            {
                const Token& token = m_tokens[i];
                if (token.Is(L")") || token.Is(L"]") || token.Is(L"}"))
                {
                    ++depth;
                }
                else if (token.Is(L"(") || token.Is(L"[") || token.Is(L"{"))
                {
                    if (--depth == 0)
                    {
                        return i;
                    }
                }
            }
            return std::wstring::npos;
        }

        ElementSet Completer::Context(std::size_t i) const
        {
            int depth = 0;
            for (std::size_t j = i; j-- > 0;)
            {
                const Token& token = m_tokens[j];
                if (token.Is(L")") || token.Is(L"]") || token.Is(L"}"))
                {
                    ++depth;
                }
                else if (token.Is(L"(") || token.Is(L"[") || token.Is(L"{"))
                {
                    if (depth > 0)
                    {
                        --depth;
                    }
                    else if (token.Is(L"[") && j > 0 && EndsStep(j - 1))
                    {
                        return Path(j);  // in a predicate: its elements
                    }
                    // In parentheses or a constructor the context stays that of outside.
                }
            }
            ElementSet document;
            document.document = true;
            return document;
        }

        ElementSet Completer::StepBase(std::size_t i, bool& descendants) const
        {
            descendants = false;
            if (i > 0 && (m_tokens[i - 1].Is(L"/") || m_tokens[i - 1].Is(L"//")))
            {
                descendants = m_tokens[i - 1].Is(L"//");
                if (i - 1 > 0 && EndsStep(i - 2))
                {
                    return Path(i - 1);
                }
                ElementSet document;
                document.document = true;
                return document;
            }
            return Context(i);
        }

        ElementSet Completer::Path(std::size_t end) const
        {
            if (end == 0)
            {
                return Context(0);
            }
            std::size_t i = end - 1;
            // Predicates do not change the names.
            while (m_tokens[i].Is(L"]"))
            {
                const std::size_t open = Opening(i);
                if (open == std::wstring::npos || open == 0)
                {
                    ElementSet all;
                    all.all = true;
                    return all;
                }
                i = open - 1;
            }
            const Token& step = m_tokens[i];
            ElementSet unknown;
            unknown.all = true;
            if (step.Is(L")"))
            {
                return unknown;  // a function or parentheses
            }
            if (step.Is(L"."))
            {
                return StepBaseOf(i);
            }
            if (step.Is(L".."))
            {
                return Parents(StepBaseOf(i));
            }
            if (step.type != TokenType::Name && !step.Is(L"*"))
            {
                return unknown;
            }

            std::size_t first = i;  // first token of the step
            std::wstring axis = L"child";
            if (first > 0 && m_tokens[first - 1].Is(L"@"))
            {
                return {};  // attributes have no children
            }
            if (first > 1 && m_tokens[first - 1].Is(L"::") && m_tokens[first - 2].type == TokenType::Name)
            {
                axis = m_tokens[first - 2].text;
                first -= 2;
            }
            if (axis == L"attribute")
            {
                return {};
            }
            bool descendants = false;
            const ElementSet base = StepBase(first, descendants);
            ElementSet candidates = descendants ? Descendants(base) : Axis(axis, base);
            if (descendants && axis != L"child")
            {
                candidates = Axis(axis, candidates);
            }
            if (step.Is(L"*"))
            {
                candidates.document = false;
                return candidates;
            }
            ElementSet named;
            named.names.insert(step.text);
            return named;
        }

        ElementSet Completer::StepBaseOf(std::size_t i) const
        {
            bool descendants = false;
            ElementSet base = StepBase(i, descendants);
            return descendants ? Descendants(base) : base;
        }

        ElementSet Completer::Children(const ElementSet& set) const
        {
            ElementSet result;
            if (set.all)
            {
                result.all = true;
                return result;
            }
            if (set.document)
            {
                result.names = m_names.roots;
            }
            for (const std::wstring& name : set.names)
            {
                const auto it = m_names.elements.find(name);
                if (it != m_names.elements.end())
                {
                    result.names.insert(it->second.children.begin(), it->second.children.end());
                }
            }
            return result;
        }

        ElementSet Completer::Descendants(const ElementSet& set) const
        {
            if (set.all || set.document)
            {
                ElementSet all;
                all.all = true;
                return all;
            }
            return Closure(Children(set), false);
        }

        ElementSet Completer::Parents(const ElementSet& set) const
        {
            ElementSet result;
            if (set.all)
            {
                result.all = true;
                return result;
            }
            for (const std::wstring& name : set.names)
            {
                const auto it = m_names.elements.find(name);
                if (it != m_names.elements.end())
                {
                    result.names.insert(it->second.parents.begin(), it->second.parents.end());
                }
                result.document = result.document || m_names.roots.count(name) > 0;
            }
            return result;
        }

        ElementSet Completer::Closure(ElementSet set, bool up) const
        {
            std::vector<std::wstring> work(set.names.begin(), set.names.end());
            while (!work.empty() && !set.all)
            {
                const std::wstring name = std::move(work.back());
                work.pop_back();
                ElementSet one;
                one.names.insert(name);
                const ElementSet next = up ? Parents(one) : Children(one);
                set.document = set.document || next.document;
                for (const std::wstring& found : next.names)
                {
                    if (set.names.insert(found).second)
                    {
                        work.push_back(found);
                    }
                }
            }
            return set;
        }

        ElementSet Completer::Axis(std::wstring_view axis, const ElementSet& base) const
        {
            if (axis == L"child")
            {
                return Children(base);
            }
            if (axis == L"descendant")
            {
                return Descendants(base);
            }
            if (axis == L"descendant-or-self" || axis == L"self")
            {
                ElementSet result = axis == L"self" ? base : Descendants(base);
                if (!result.all)
                {
                    result.names.insert(base.names.begin(), base.names.end());
                }
                return result;
            }
            if (axis == L"parent")
            {
                return Parents(base);
            }
            if (axis == L"ancestor" || axis == L"ancestor-or-self")
            {
                ElementSet result = Closure(Parents(base), true);
                if (axis == L"ancestor-or-self")
                {
                    result.names.insert(base.names.begin(), base.names.end());
                }
                return result;
            }
            if (axis == L"following-sibling" || axis == L"preceding-sibling")
            {
                return Children(Parents(base));
            }
            ElementSet all;
            all.all = true;
            return all;
        }

        std::set<std::wstring> Completer::ElementNames(const ElementSet& set) const
        {
            if (!set.all)
            {
                return set.names;
            }
            std::set<std::wstring> names;
            for (const auto& [name, element] : m_names.elements)
            {
                names.insert(name);
            }
            return names;
        }

        std::set<std::wstring> Completer::Attributes(const ElementSet& set) const
        {
            std::set<std::wstring> attributes;
            for (const std::wstring& name : ElementNames(set))
            {
                const auto it = m_names.elements.find(name);
                if (it != m_names.elements.end())
                {
                    attributes.insert(it->second.attributes.begin(), it->second.attributes.end());
                }
            }
            return attributes;
        }

        ValueSet Completer::JsonContext(std::size_t i) const
        {
            int depth = 0;
            for (std::size_t j = i; j-- > 0;)
            {
                const Token& token = m_tokens[j];
                if (token.Is(L")") || token.Is(L"]") || token.Is(L"}"))
                {
                    ++depth;
                }
                else if (token.Is(L"(") || token.Is(L"[") || token.Is(L"{"))
                {
                    if (depth > 0)
                    {
                        --depth;
                    }
                    else if (token.Is(L"[") && j > 0 && EndsOperand(j - 1))
                    {
                        return JsonPath(j);  // in a predicate: each value of what is before it
                    }
                }
            }
            ValueSet root;
            root.owners.insert(L"");
            return root;
        }

        ValueSet Completer::JsonPath(std::size_t end) const
        {
            ValueSet unknown;
            unknown.all = true;
            // The lookups from the right to the left, then applied from the left.
            std::vector<std::wstring> steps;  // a key, "*" or "#" for an integer
            std::size_t i = end;
            ValueSet set;
            for (;;)
            {
                if (i == 0)
                {
                    return unknown;
                }
                const Token& token = m_tokens[i - 1];
                if (token.Is(L"]"))
                {
                    const std::size_t open = Opening(i - 1);
                    if (open == std::wstring::npos)
                    {
                        return unknown;
                    }
                    i = open;
                    continue;
                }
                if (token.Is(L"."))
                {
                    set = JsonContext(i - 1);
                    break;
                }
                std::size_t keyStart = i - 1;
                if (token.type == TokenType::Name)
                {
                    steps.push_back(token.text);
                }
                else if (token.type == TokenType::Number)
                {
                    steps.push_back(L"#");
                }
                else if (token.Is(L"*"))
                {
                    steps.push_back(L"*");
                }
                else if (token.Is(L")") && i >= 4 && m_tokens[i - 2].type == TokenType::String &&
                         m_tokens[i - 3].Is(L"(") && m_tokens[i - 4].Is(L"?"))
                {
                    steps.push_back(m_tokens[i - 2].text);  // ?("a key")
                    keyStart = i - 3;
                }
                else
                {
                    return unknown;
                }
                if (keyStart == 0 || !m_tokens[keyStart - 1].Is(L"?"))
                {
                    return unknown;  // $variable?key, f()?key: not followed
                }
                const std::size_t lookup = keyStart - 1;
                if (lookup > 0 && EndsOperand(lookup - 1))
                {
                    i = lookup;
                    continue;
                }
                set = JsonContext(lookup);  // unary lookup on the context item
                break;
            }
            for (auto step = steps.rbegin(); step != steps.rend() && !set.all; ++step)
            {
                ValueSet next;
                for (const std::wstring& owner : set.owners)
                {
                    const auto it = m_names.keys.find(owner);
                    if (it == m_names.keys.end())
                    {
                        continue;
                    }
                    if (*step == L"*" || *step == L"#")
                    {
                        if (it->second.array)
                        {
                            next.owners.insert(owner + kItems);
                        }
                        if (*step == L"*" && it->second.object)
                        {
                            next.owners.insert(it->second.keys.begin(), it->second.keys.end());
                        }
                    }
                    else if (it->second.object)
                    {
                        next.owners.insert(*step);
                    }
                }
                if (next.owners.empty() && *step != L"*" && *step != L"#")
                {
                    next.owners.insert(*step);
                }
                set = std::move(next);
            }
            return set;
        }

        std::set<std::wstring> Completer::Keys(const ValueSet& set, bool& wildcard) const
        {
            std::set<std::wstring> keys;
            wildcard = false;
            if (set.all)
            {
                for (const auto& [owner, key] : m_names.keys)
                {
                    keys.insert(key.keys.begin(), key.keys.end());
                }
                wildcard = true;
                return keys;
            }
            for (const std::wstring& owner : set.owners)
            {
                const auto it = m_names.keys.find(owner);
                if (it != m_names.keys.end())
                {
                    keys.insert(it->second.keys.begin(), it->second.keys.end());
                    wildcard = wildcard || it->second.array || it->second.object;
                }
            }
            return keys;
        }

        void Completer::AddNames(const std::set<std::wstring>& names, Kind kind, std::wstring_view before,
                                 std::vector<Item>& items) const
        {
            std::vector<std::wstring> sorted(names.begin(), names.end());
            std::sort(sorted.begin(), sorted.end(), LessNoCase);
            for (std::wstring& name : sorted)
            {
                Item item;
                item.label = std::wstring(before) + name;
                item.insert = item.label;
                item.caret = item.insert.size();
                item.kind = kind;
                items.push_back(std::move(item));
            }
        }

        void Completer::AddKeys(const ValueSet& set, bool lookup, std::vector<Item>& items) const
        {
            bool wildcard = false;
            std::vector<std::wstring> keys;
            for (const std::wstring& key : Keys(set, wildcard))
            {
                keys.push_back(key);
            }
            std::sort(keys.begin(), keys.end(), LessNoCase);
            const std::wstring before = lookup ? L"" : L"?";
            for (const std::wstring& key : keys)
            {
                Item item;
                item.kind = Kind::Key;
                item.label = before + key;
                if (IsNCName(key))
                {
                    item.insert = item.label;
                }
                else
                {
                    std::wstring quoted;
                    for (const wchar_t c : key)
                    {
                        quoted += c;
                        if (c == L'"')
                        {
                            quoted += c;
                        }
                    }
                    item.insert = before + L"(\"" + quoted + L"\")";
                }
                item.caret = item.insert.size();
                items.push_back(std::move(item));
            }
            if (wildcard && lookup)
            {
                items.push_back(Item{ L"*", L"*", 1, Kind::Key });
            }
        }

        void Completer::AddStep(const ElementSet& base, bool descendants, std::vector<Item>& items) const
        {
            const ElementSet elements = descendants ? Descendants(base) : Children(base);
            AddNames(ElementNames(elements), Kind::Element, L"", items);
            AddNames(Attributes(descendants ? Closure(elements, false) : base), Kind::Attribute, L"@", items);
            for (const wchar_t* axis : kAxes)
            {
                const std::wstring insert = std::wstring(axis) + L"::";
                items.push_back(Item{ insert, insert, insert.size(), Kind::Axis });
            }
            for (const wchar_t* test : kNodeTests)
            {
                items.push_back(Item{ test, test, std::wcslen(test), Kind::NodeTest });
            }
            // XPath 3 allows a function as the last step: /name(), /string(), /data().
            AddFunctions(items);
        }

        void Completer::AddFunctions(std::vector<Item>& items)
        {
            for (const Function& function : kFunctions)
            {
                Item item;
                item.kind = Kind::Function;
                item.label = std::wstring(function.name) + L"()";
                item.insert = item.label;
                const bool context = std::find(std::begin(kContextFunctions), std::end(kContextFunctions),
                                               std::wstring_view(function.name)) != std::end(kContextFunctions);
                item.caret = item.insert.size() - (function.arguments && !context ? 1 : 0);
                items.push_back(std::move(item));
            }
        }

        void Completer::AddOperand(std::size_t count, std::vector<Item>& items) const
        {
            switch (m_names.SourceKind())
            {
            case Source::Xml:
            {
                const ElementSet context = Context(count);
                AddNames(ElementNames(Children(context)), Kind::Element, L"", items);
                AddNames(Attributes(context), Kind::Attribute, L"@", items);
                for (const wchar_t* axis : kAxes)
                {
                    const std::wstring insert = std::wstring(axis) + L"::";
                    items.push_back(Item{ insert, insert, insert.size(), Kind::Axis });
                }
                for (const wchar_t* test : kNodeTests)
                {
                    items.push_back(Item{ test, test, std::wcslen(test), Kind::NodeTest });
                }
                break;
            }
            case Source::Json:
                AddKeys(JsonContext(count), false, items);
                break;
            case Source::Text:
                break;
            }
            AddFunctions(items);
            for (const wchar_t* keyword : { L"for $", L"let $", L"some $", L"every $", L"if (" })
            {
                std::wstring label = keyword;
                items.push_back(Item{ label, label, label.size(), Kind::Keyword });
            }
        }

        void Completer::AddOperators(std::size_t count, bool spaceBefore, std::vector<Item>& items) const
        {
            bool loop = false;
            bool let = false;
            bool quantified = false;
            bool condition = false;
            for (std::size_t i = 0; i < count; ++i)
            {
                const Token& token = m_tokens[i];
                loop = loop || token.IsName(L"for");
                let = let || token.IsName(L"let");
                quantified = quantified || token.IsName(L"some") || token.IsName(L"every");
                condition = condition || token.IsName(L"if");
            }
            const std::wstring lead = spaceBefore ? L"" : L" ";
            const auto add = [&](std::wstring_view word, Kind kind)
            {
                Item item;
                item.label = word;
                item.insert = lead + std::wstring(word) + L" ";
                item.caret = item.insert.size();
                item.kind = kind;
                items.push_back(std::move(item));
            };
            // After "let $x" first of all :=, after "for $x" in.
            if (count >= 2 && m_tokens[count - 2].Is(L"$"))
            {
                if (let)
                {
                    add(L":=", Kind::Keyword);
                }
                if (loop || quantified)
                {
                    add(L"in", Kind::Keyword);
                }
            }
            if (loop || let)
            {
                add(L"return", Kind::Keyword);
            }
            if (quantified)
            {
                add(L"satisfies", Kind::Keyword);
            }
            if (condition)
            {
                add(L"then", Kind::Keyword);
                add(L"else", Kind::Keyword);
            }
            for (const wchar_t* op : kOperators)
            {
                add(op, Kind::Operator);
            }
        }

        void Completer::Run(std::size_t count, bool spaceBefore, std::vector<Item>& items)
        {
            if (count == 0)
            {
                AddOperand(0, items);
                return;
            }
            const Token& last = m_tokens[count - 1];
            const Token* before = count >= 2 ? &m_tokens[count - 2] : nullptr;
            const bool xml = m_names.SourceKind() == Source::Xml;

            if (last.Is(L"$"))
            {
                std::set<std::wstring> variables;
                for (std::size_t i = 0; i + 1 < m_tokens.size(); ++i)
                {
                    if (m_tokens[i].Is(L"$") && m_tokens[i + 1].type == TokenType::Name && i + 1 < count)
                    {
                        variables.insert(m_tokens[i + 1].text);
                    }
                }
                AddNames(variables, Kind::Variable, L"", items);
                return;
            }
            if (last.Is(L"=>"))
            {
                AddFunctions(items);
                return;
            }
            if (last.Is(L"@") && xml)
            {
                bool descendants = false;
                const ElementSet base = StepBase(count - 1, descendants);
                AddNames(Attributes(descendants ? Closure(Descendants(base), false) : base), Kind::Attribute, L"", items);
                return;
            }
            if (last.Is(L"::") && before != nullptr && before->type == TokenType::Name && xml)
            {
                bool descendants = false;
                ElementSet base = StepBase(count - 2, descendants);
                if (descendants)
                {
                    base = Descendants(base);
                }
                if (before->text == L"attribute")
                {
                    AddNames(Attributes(base), Kind::Attribute, L"", items);
                    return;
                }
                AddNames(ElementNames(Axis(before->text, base)), Kind::Element, L"", items);
                for (const wchar_t* test : kNodeTests)
                {
                    items.push_back(Item{ test, test, std::wcslen(test), Kind::NodeTest });
                }
                return;
            }
            if ((last.Is(L"/") || last.Is(L"//")) && xml)
            {
                bool descendants = false;
                const ElementSet base = StepBase(count, descendants);
                AddStep(base, descendants, items);
                return;
            }
            if (last.Is(L"?"))
            {
                if (m_names.SourceKind() == Source::Json)
                {
                    const bool postfix = count >= 2 && EndsOperand(count - 2);
                    AddKeys(postfix ? JsonPath(count - 1) : JsonContext(count - 1), true, items);
                }
                return;
            }
            // "instance of", "cast as" ...: a type.
            if (before != nullptr && ((last.IsName(L"of") && before->IsName(L"instance")) ||
                                      (last.IsName(L"as") && (before->IsName(L"cast") || before->IsName(L"castable") ||
                                                              before->IsName(L"treat")))))
            {
                for (const wchar_t* type : kTypes)
                {
                    items.push_back(Item{ type, type, std::wcslen(type), Kind::Type });
                }
                return;
            }
            if (EndsOperand(count - 1))
            {
                AddOperators(count, spaceBefore, items);
                return;
            }
            AddOperand(count, items);
        }
    }

    const wchar_t* KindName(Kind kind) noexcept
    {
        switch (kind)
        {
        case Kind::Element:   return L"element";
        case Kind::Attribute: return L"attribute";
        case Kind::Key:       return L"key";
        case Kind::Variable:  return L"variable";
        case Kind::Axis:      return L"axis";
        case Kind::NodeTest:  return L"node test";
        case Kind::Function:  return L"function";
        case Kind::Keyword:   return L"keyword";
        case Kind::Operator:  return L"operator";
        case Kind::Type:      return L"type";
        }
        return L"";
    }

    Names Names::Scan(std::wstring_view text, Source source)
    {
        Names names;
        names.m_source = source;
        switch (source)
        {
        case Source::Xml:
            ScanXml(text, names);
            break;
        case Source::Json:
            ScanJson(text, names);
            break;
        case Source::Text:
            break;
        }
        return names;
    }

    Result Complete(std::wstring_view expression, std::size_t caret, const Names& names)
    {
        Result result;
        caret = std::min(caret, expression.size());
        result.start = caret;

        std::vector<Token> tokens;
        if (!Tokenize(expression.substr(0, caret), tokens))
        {
            return result;  // in a string or a comment
        }

        // The word at the caret is what the items replace.
        std::size_t count = tokens.size();
        if (count > 0 && tokens.back().end == caret)
        {
            const Token& word = tokens.back();
            if (word.type == TokenType::Number)
            {
                return result;
            }
            if (word.type == TokenType::Name)
            {
                result.start = word.begin;
                result.prefix = word.text;
                --count;
            }
        }
        const bool spaceBefore = result.start > 0 && IsSpace(expression[result.start - 1]);

        std::vector<Item> all;
        Completer(names, std::move(tokens)).Run(count, spaceBefore || result.start == 0, all);

        // Those that start with the word, then those that contain it; each label once.
        std::vector<Item> starting;
        std::vector<Item> containing;
        std::set<std::wstring> seen;
        for (Item& item : all)
        {
            if (!seen.insert(item.label).second)
            {
                continue;
            }
            const std::size_t at = FindNoCase(item.label, result.prefix);
            if (at == std::wstring::npos || (at > 0 && !IsWordStart(item.label, at)))
            {
                continue;
            }
            // "@id" and "?key" also start with "id" and "key".
            const bool marked = !item.label.empty() && (item.label.front() == L'@' || item.label.front() == L'?');
            (at == 0 || (marked && at == 1) ? starting : containing).push_back(std::move(item));
        }
        const auto byKind = [](const Item& a, const Item& b) { return a.kind < b.kind; };
        std::stable_sort(starting.begin(), starting.end(), byKind);
        std::stable_sort(containing.begin(), containing.end(), byKind);
        result.items = std::move(starting);
        result.items.insert(result.items.end(), std::make_move_iterator(containing.begin()),
                            std::make_move_iterator(containing.end()));
        return result;
    }
}
