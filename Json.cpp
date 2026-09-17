/**
 * @file Json.cpp
 * @brief Implementation of the JSON value tree, parser and serializer.
 */

#include "pch.h"
#include "framework.h"
#include "Json.h"

#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>

namespace Json
{
namespace
{
    /// Maximum nesting depth accepted by the parser.
    constexpr int kMaxDepth = 128;

    /// Number of spaces per indentation level in pretty mode.
    constexpr int kIndentWidth = 2;

    /// Unicode replacement character, used for malformed \\u sequences.
    constexpr char32_t kReplacementChar = 0xFFFD;

    constexpr bool IsWhitespace(char c) noexcept
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    constexpr bool IsDigit(char c) noexcept
    {
        return c >= '0' && c <= '9';
    }

    /// @brief Appends @p codePoint to @p out as UTF-8.
    void AppendUtf8(std::string& out, char32_t codePoint)
    {
        if (codePoint <= 0x7F)
        {
            out.push_back(static_cast<char>(codePoint));
        }
        else if (codePoint <= 0x7FF)
        {
            out.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
        else if (codePoint <= 0xFFFF)
        {
            out.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
    }

    /**
     * @brief Recursive-descent JSON parser over a string view.
     *
     * Reports failures through an offset/message pair instead of throwing.
     */
    class Parser
    {
    public:
        explicit Parser(std::string_view text) noexcept : m_text(text) {}

        ParseResult Run()
        {
            SkipByteOrderMark();
            SkipWhitespace();

            Value root;
            if (!ParseValue(root, 0))
            {
                return Failure();
            }

            SkipWhitespace();
            if (m_pos != m_text.size())
            {
                Fail("trailing characters after the document");
                return Failure();
            }

            ParseResult result;
            result.value = std::move(root);
            result.ok    = true;
            return result;
        }

    private:
        ParseResult Failure() const
        {
            ParseResult result;
            result.ok      = false;
            result.offset  = m_errorOffset;
            result.message = m_errorMessage;
            return result;
        }

        bool Fail(std::string message)
        {
            if (m_errorMessage.empty())
            {
                m_errorOffset  = m_pos;
                m_errorMessage = std::move(message);
            }
            return false;
        }

        void SkipByteOrderMark() noexcept
        {
            if (m_text.size() >= 3 &&
                static_cast<unsigned char>(m_text[0]) == 0xEF &&
                static_cast<unsigned char>(m_text[1]) == 0xBB &&
                static_cast<unsigned char>(m_text[2]) == 0xBF)
            {
                m_pos = 3;
            }
        }

        void SkipWhitespace() noexcept
        {
            while (m_pos < m_text.size() && IsWhitespace(m_text[m_pos]))
            {
                ++m_pos;
            }
        }

        bool AtEnd() const noexcept { return m_pos >= m_text.size(); }
        char Peek() const noexcept { return m_text[m_pos]; }

        bool Consume(char expected) noexcept
        {
            if (!AtEnd() && m_text[m_pos] == expected)
            {
                ++m_pos;
                return true;
            }
            return false;
        }

        bool ConsumeLiteral(std::string_view literal) noexcept
        {
            if (m_text.compare(m_pos, literal.size(), literal) == 0)
            {
                m_pos += literal.size();
                return true;
            }
            return false;
        }

        bool ParseValue(Value& out, int depth)
        {
            if (depth > kMaxDepth)
            {
                return Fail("maximum nesting depth exceeded");
            }

            if (AtEnd())
            {
                return Fail("unexpected end of input");
            }

            switch (Peek())
            {
            case '{': return ParseObject(out, depth);
            case '[': return ParseArray(out, depth);
            case '"':
            {
                std::string text;
                if (!ParseString(text))
                {
                    return false;
                }
                out = std::move(text);
                return true;
            }
            case 't':
                if (!ConsumeLiteral("true"))
                {
                    return Fail("invalid literal");
                }
                out = true;
                return true;
            case 'f':
                if (!ConsumeLiteral("false"))
                {
                    return Fail("invalid literal");
                }
                out = false;
                return true;
            case 'n':
                if (!ConsumeLiteral("null"))
                {
                    return Fail("invalid literal");
                }
                out = nullptr;
                return true;
            default:
                return ParseNumber(out);
            }
        }

        bool ParseObject(Value& out, int depth)
        {
            if (!Consume('{'))
            {
                return Fail("expected '{'");
            }

            out = Value::Object{};

            SkipWhitespace();
            if (Consume('}'))
            {
                return true;
            }

            for (;;)
            {
                SkipWhitespace();

                std::string key;
                if (!ParseString(key))
                {
                    return Fail("expected a member name");
                }

                SkipWhitespace();
                if (!Consume(':'))
                {
                    return Fail("expected ':' after the member name");
                }

                SkipWhitespace();
                Value member;
                if (!ParseValue(member, depth + 1))
                {
                    return false;
                }

                // Last duplicate wins, which is what most JSON readers do.
                out.Set(std::move(key), std::move(member));

                SkipWhitespace();
                if (Consume(','))
                {
                    continue;
                }
                if (Consume('}'))
                {
                    return true;
                }
                return Fail("expected ',' or '}'");
            }
        }

        bool ParseArray(Value& out, int depth)
        {
            if (!Consume('['))
            {
                return Fail("expected '['");
            }

            out = Value::Array{};

            SkipWhitespace();
            if (Consume(']'))
            {
                return true;
            }

            for (;;)
            {
                SkipWhitespace();

                Value element;
                if (!ParseValue(element, depth + 1))
                {
                    return false;
                }
                out.Add(std::move(element));

                SkipWhitespace();
                if (Consume(','))
                {
                    continue;
                }
                if (Consume(']'))
                {
                    return true;
                }
                return Fail("expected ',' or ']'");
            }
        }

        bool ParseString(std::string& out)
        {
            if (!Consume('"'))
            {
                return Fail("expected '\"'");
            }

            out.clear();
            while (!AtEnd())
            {
                const char c = m_text[m_pos++];

                if (c == '"')
                {
                    return true;
                }

                if (static_cast<unsigned char>(c) < 0x20)
                {
                    --m_pos;
                    return Fail("unescaped control character in string");
                }

                if (c != '\\')
                {
                    out.push_back(c);
                    continue;
                }

                if (AtEnd())
                {
                    return Fail("unterminated escape sequence");
                }

                switch (m_text[m_pos++])
                {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u':
                    if (!ParseUnicodeEscape(out))
                    {
                        return false;
                    }
                    break;
                default:
                    --m_pos;
                    return Fail("unknown escape sequence");
                }
            }

            return Fail("unterminated string");
        }

        /// @brief Parses the four hex digits of a @c \\uXXXX escape.
        bool ParseHexQuad(char32_t& value)
        {
            if (m_pos + 4 > m_text.size())
            {
                return Fail("truncated \\u escape");
            }

            value = 0;
            for (int i = 0; i < 4; ++i)
            {
                const char c = m_text[m_pos++];
                int digit = 0;

                if (IsDigit(c))               { digit = c - '0'; }
                else if (c >= 'a' && c <= 'f') { digit = c - 'a' + 10; }
                else if (c >= 'A' && c <= 'F') { digit = c - 'A' + 10; }
                else
                {
                    --m_pos;
                    return Fail("invalid hex digit in \\u escape");
                }

                value = (value << 4) | static_cast<char32_t>(digit);
            }

            return true;
        }

        /// @brief Decodes a @c \\uXXXX escape, joining surrogate pairs.
        bool ParseUnicodeEscape(std::string& out)
        {
            char32_t first = 0;
            if (!ParseHexQuad(first))
            {
                return false;
            }

            // High surrogate: expect a following low surrogate.
            if (first >= 0xD800 && first <= 0xDBFF)
            {
                const std::size_t saved = m_pos;
                char32_t second = 0;

                if (m_pos + 2 <= m_text.size() &&
                    m_text[m_pos] == '\\' && m_text[m_pos + 1] == 'u')
                {
                    m_pos += 2;
                    if (ParseHexQuad(second) && second >= 0xDC00 && second <= 0xDFFF)
                    {
                        const char32_t combined =
                            0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00);
                        AppendUtf8(out, combined);
                        return true;
                    }
                }

                // Lone high surrogate: keep the text, substitute the character.
                m_pos = saved;
                m_errorMessage.clear();
                AppendUtf8(out, kReplacementChar);
                return true;
            }

            if (first >= 0xDC00 && first <= 0xDFFF)
            {
                // Lone low surrogate.
                AppendUtf8(out, kReplacementChar);
                return true;
            }

            AppendUtf8(out, first);
            return true;
        }

        /**
         * @brief Parses a number according to the JSON grammar.
         *
         * The grammar is validated first (no leading @c +, no leading zeros,
         * no trailing dot), then handed to @c std::from_chars.
         */
        bool ParseNumber(Value& out)
        {
            const std::size_t start = m_pos;

            Consume('-');

            if (AtEnd())
            {
                return Fail("expected a number");
            }

            if (Consume('0'))
            {
                if (!AtEnd() && IsDigit(Peek()))
                {
                    return Fail("leading zeros are not allowed");
                }
            }
            else if (IsDigit(Peek()))
            {
                while (!AtEnd() && IsDigit(Peek()))
                {
                    ++m_pos;
                }
            }
            else
            {
                return Fail("expected a number");
            }

            if (Consume('.'))
            {
                if (AtEnd() || !IsDigit(Peek()))
                {
                    return Fail("expected a digit after the decimal point");
                }
                while (!AtEnd() && IsDigit(Peek()))
                {
                    ++m_pos;
                }
            }

            if (!AtEnd() && (Peek() == 'e' || Peek() == 'E'))
            {
                ++m_pos;
                if (!AtEnd() && (Peek() == '+' || Peek() == '-'))
                {
                    ++m_pos;
                }
                if (AtEnd() || !IsDigit(Peek()))
                {
                    return Fail("expected a digit in the exponent");
                }
                while (!AtEnd() && IsDigit(Peek()))
                {
                    ++m_pos;
                }
            }

            const std::string_view token = m_text.substr(start, m_pos - start);

            double number = 0.0;
            const auto [end, error] = std::from_chars(
                token.data(), token.data() + token.size(), number);

            if (error == std::errc::result_out_of_range)
            {
                m_pos = start;
                return Fail("number is not representable as a double");
            }
            if (error != std::errc{} || end != token.data() + token.size())
            {
                m_pos = start;
                return Fail("malformed number");
            }

            out = number;
            return true;
        }

        std::string_view m_text;
        std::size_t      m_pos = 0;
        std::size_t      m_errorOffset = 0;
        std::string      m_errorMessage;
    };

    /// @brief Appends @p text as a quoted, escaped JSON string.
    void SerializeString(std::string& out, std::string_view text)
    {
        static constexpr std::array<char, 16> kHexDigits = {
            '0', '1', '2', '3', '4', '5', '6', '7',
            '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
        };

        out.push_back('"');
        for (const char c : text)
        {
            switch (c)
            {
            case '"':  out += "\\\"";  break;
            case '\\': out += "\\\\";  break;
            case '\b': out += "\\b";   break;
            case '\f': out += "\\f";   break;
            case '\n': out += "\\n";   break;
            case '\r': out += "\\r";   break;
            case '\t': out += "\\t";   break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                {
                    const auto byte = static_cast<unsigned char>(c);
                    out += "\\u00";
                    out.push_back(kHexDigits[(byte >> 4) & 0x0F]);
                    out.push_back(kHexDigits[byte & 0x0F]);
                }
                else
                {
                    // Bytes >= 0x80 are passed through, assuming valid UTF-8.
                    out.push_back(c);
                }
                break;
            }
        }
        out.push_back('"');
    }

    /// @brief Appends a number in the shortest round-trippable form.
    void SerializeNumber(std::string& out, double number)
    {
        if (!std::isfinite(number))
        {
            // JSON has no representation for NaN or infinity.
            out += "null";
            return;
        }

        // Print integral values without a decimal point, which keeps
        // settings files readable.
        if (number == std::floor(number) && std::fabs(number) < 1e15)
        {
            std::array<char, 32> buffer{};
            const auto [end, error] = std::to_chars(
                buffer.data(), buffer.data() + buffer.size(),
                static_cast<long long>(number));
            if (error == std::errc{})
            {
                out.append(buffer.data(), end);
                return;
            }
        }

        std::array<char, 64> buffer{};
        const auto [end, error] = std::to_chars(
            buffer.data(), buffer.data() + buffer.size(), number);
        if (error == std::errc{})
        {
            out.append(buffer.data(), end);
        }
        else
        {
            out += "null";
        }
    }

    void SerializeValue(std::string& out, const Value& value, bool pretty, int depth);

    /// @brief Writes a line break plus indentation in pretty mode.
    void NewLine(std::string& out, bool pretty, int depth)
    {
        if (pretty)
        {
            out.push_back('\n');
            out.append(static_cast<std::size_t>(depth) * kIndentWidth, ' ');
        }
    }

    void SerializeValue(std::string& out, const Value& value, bool pretty, int depth)
    {
        switch (value.GetType())
        {
        case Value::Type::Null:
            out += "null";
            break;

        case Value::Type::Boolean:
            out += value.AsBoolean().value_or(false) ? "true" : "false";
            break;

        case Value::Type::Number:
            SerializeNumber(out, value.AsNumber().value_or(0.0));
            break;

        case Value::Type::String:
            SerializeString(out, *value.AsString());
            break;

        case Value::Type::Array:
        {
            const Value::Array& elements = *value.AsArray();
            if (elements.empty())
            {
                out += "[]";
                break;
            }

            out.push_back('[');
            bool first = true;
            for (const Value& element : elements)
            {
                if (!first)
                {
                    out.push_back(',');
                }
                first = false;
                NewLine(out, pretty, depth + 1);
                SerializeValue(out, element, pretty, depth + 1);
            }
            NewLine(out, pretty, depth);
            out.push_back(']');
            break;
        }

        case Value::Type::Object:
        {
            const Value::Object& members = *value.AsObject();
            if (members.empty())
            {
                out += "{}";
                break;
            }

            out.push_back('{');
            bool first = true;
            for (const Value::Member& member : members)
            {
                if (!first)
                {
                    out.push_back(',');
                }
                first = false;
                NewLine(out, pretty, depth + 1);
                SerializeString(out, member.key);
                out.push_back(':');
                if (pretty)
                {
                    out.push_back(' ');
                }
                SerializeValue(out, member.value, pretty, depth + 1);
            }
            NewLine(out, pretty, depth);
            out.push_back('}');
            break;
        }
        }
    }

    /// @brief Splits off the first segment of a dot-separated path.
    std::string_view NextSegment(std::string_view& path) noexcept
    {
        const std::size_t dot = path.find('.');
        if (dot == std::string_view::npos)
        {
            const std::string_view segment = path;
            path = std::string_view();
            return segment;
        }

        const std::string_view segment = path.substr(0, dot);
        path = path.substr(dot + 1);
        return segment;
    }

    /// @brief Converts a path segment into an array index.
    bool TryParseIndex(std::string_view segment, std::size_t& index) noexcept
    {
        if (segment.empty())
        {
            return false;
        }

        std::size_t parsed = 0;
        const auto [end, error] = std::from_chars(
            segment.data(), segment.data() + segment.size(), parsed);
        if (error != std::errc{} || end != segment.data() + segment.size())
        {
            return false;
        }

        index = parsed;
        return true;
    }
}

Value::Value() noexcept : m_value(nullptr) {}
Value::Value(std::nullptr_t) noexcept : m_value(nullptr) {}
Value::Value(bool value) noexcept : m_value(value) {}
Value::Value(double value) noexcept : m_value(value) {}
Value::Value(std::string value) : m_value(std::move(value)) {}
Value::Value(std::string_view value) : m_value(std::string(value)) {}
Value::Value(const char* value) : m_value(std::string(value != nullptr ? value : "")) {}
Value::Value(Array values) : m_value(std::move(values)) {}
Value::Value(Object members) : m_value(std::move(members)) {}

Value::Value(const Value& other) = default;
Value::Value(Value&& other) noexcept = default;
Value& Value::operator=(const Value& other) = default;
Value& Value::operator=(Value&& other) noexcept = default;
Value::~Value() = default;

Value::Type Value::GetType() const noexcept
{
    return static_cast<Type>(m_value.index());
}

std::optional<bool> Value::AsBoolean() const noexcept
{
    if (const bool* value = std::get_if<bool>(&m_value))
    {
        return *value;
    }
    return std::nullopt;
}

std::optional<double> Value::AsNumber() const noexcept
{
    if (const double* value = std::get_if<double>(&m_value))
    {
        return *value;
    }
    return std::nullopt;
}

std::optional<int> Value::AsInt() const noexcept
{
    const double* value = std::get_if<double>(&m_value);
    if (value == nullptr || !std::isfinite(*value) || *value != std::floor(*value))
    {
        return std::nullopt;
    }

    constexpr double kMin = static_cast<double>(std::numeric_limits<int>::min());
    constexpr double kMax = static_cast<double>(std::numeric_limits<int>::max());
    if (*value < kMin || *value > kMax)
    {
        return std::nullopt;
    }

    return static_cast<int>(*value);
}

const std::string* Value::AsString() const noexcept
{
    return std::get_if<std::string>(&m_value);
}

const Value::Array* Value::AsArray() const noexcept
{
    return std::get_if<Array>(&m_value);
}

const Value::Object* Value::AsObject() const noexcept
{
    return std::get_if<Object>(&m_value);
}

const Value* Value::Find(std::string_view key) const noexcept
{
    const Object* members = std::get_if<Object>(&m_value);
    if (members == nullptr)
    {
        return nullptr;
    }

    for (const Member& member : *members)
    {
        if (member.key == key)
        {
            return &member.value;
        }
    }

    return nullptr;
}

Value* Value::Find(std::string_view key) noexcept
{
    Object* members = std::get_if<Object>(&m_value);
    if (members == nullptr)
    {
        return nullptr;
    }

    for (Member& member : *members)
    {
        if (member.key == key)
        {
            return &member.value;
        }
    }

    return nullptr;
}

const Value* Value::At(std::size_t index) const noexcept
{
    const Array* elements = std::get_if<Array>(&m_value);
    if (elements == nullptr || index >= elements->size())
    {
        return nullptr;
    }

    return &(*elements)[index];
}

const Value* Value::FindPath(std::string_view path) const noexcept
{
    const Value* current = this;

    while (!path.empty() && current != nullptr)
    {
        const std::string_view segment = NextSegment(path);

        if (current->IsObject())
        {
            current = current->Find(segment);
            continue;
        }

        std::size_t index = 0;
        if (current->IsArray() && TryParseIndex(segment, index))
        {
            current = current->At(index);
            continue;
        }

        return nullptr;
    }

    return current;
}

std::size_t Value::Size() const noexcept
{
    if (const Object* members = std::get_if<Object>(&m_value))
    {
        return members->size();
    }
    if (const Array* elements = std::get_if<Array>(&m_value))
    {
        return elements->size();
    }
    return 0;
}

bool Value::GetBoolean(std::string_view path, bool fallback) const noexcept
{
    const Value* value = FindPath(path);
    return value != nullptr ? value->AsBoolean().value_or(fallback) : fallback;
}

double Value::GetNumber(std::string_view path, double fallback) const noexcept
{
    const Value* value = FindPath(path);
    return value != nullptr ? value->AsNumber().value_or(fallback) : fallback;
}

int Value::GetInt(std::string_view path, int fallback) const noexcept
{
    const Value* value = FindPath(path);
    return value != nullptr ? value->AsInt().value_or(fallback) : fallback;
}

std::string Value::GetString(std::string_view path, std::string_view fallback) const
{
    const Value* value = FindPath(path);
    if (value != nullptr)
    {
        if (const std::string* text = value->AsString())
        {
            return *text;
        }
    }
    return std::string(fallback);
}

Value& Value::Set(std::string key, Value value)
{
    if (IsNull())
    {
        m_value = Object{};
    }

    Object* members = std::get_if<Object>(&m_value);
    if (members == nullptr)
    {
        return *this;
    }

    for (Member& member : *members)
    {
        if (member.key == key)
        {
            member.value = std::move(value);
            return member.value;
        }
    }

    members->push_back(Member{ std::move(key), std::move(value) });
    return members->back().value;
}

Value& Value::Add(Value value)
{
    if (IsNull())
    {
        m_value = Array{};
    }

    Array* elements = std::get_if<Array>(&m_value);
    if (elements == nullptr)
    {
        return *this;
    }

    elements->push_back(std::move(value));
    return elements->back();
}

bool Value::Remove(std::string_view key) noexcept
{
    Object* members = std::get_if<Object>(&m_value);
    if (members == nullptr)
    {
        return false;
    }

    for (auto it = members->begin(); it != members->end(); ++it)
    {
        if (it->key == key)
        {
            members->erase(it);
            return true;
        }
    }

    return false;
}

std::string Value::Serialize(bool pretty) const
{
    std::string out;
    SerializeValue(out, *this, pretty, 0);
    if (pretty)
    {
        out.push_back('\n');
    }
    return out;
}

ParseResult Parse(std::string_view text)
{
    return Parser(text).Run();
}

ParseResult ParseFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        ParseResult result;
        result.ok      = false;
        result.message = "the file could not be opened";
        return result;
    }

    const std::string text((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
    return Parse(text);
}

bool SaveFile(const std::filesystem::path& path, const Value& value, bool pretty)
{
    std::error_code ec;

    if (path.has_parent_path())
    {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
        {
            return false;
        }
    }

    // Write to a temporary file and replace the target in one step, so an
    // interrupted write cannot corrupt the previous content.
    std::filesystem::path tempPath = path;
    tempPath += ".tmp";

    {
        std::ofstream file(tempPath, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            return false;
        }

        file << value.Serialize(pretty);
        if (!file)
        {
            return false;
        }
    }

    // std::filesystem::rename replaces an existing target file.
    std::filesystem::rename(tempPath, path, ec);
    if (ec)
    {
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        return false;
    }

    return true;
}
}
