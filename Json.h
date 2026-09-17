/**
 * @file Json.h
 * @brief Minimal, dependency-free JSON reader, writer and value tree.
 *
 * The module implements RFC 8259 for the subset that matters in practice:
 * objects, arrays, strings (including @c \\uXXXX escapes and surrogate
 * pairs), numbers, @c true, @c false and @c null. Numbers are stored as
 * @c double, so integers beyond 2^53 lose precision - the same trade-off
 * JavaScript makes.
 *
 * Design notes:
 * - Objects keep their insertion order, which makes generated files stable
 *   and diff-friendly.
 * - Nothing throws on malformed input; Json::Parse() reports the offset and
 *   a message instead.
 * - The module is platform neutral: it does not include @c windows.h.
 *
 * @code
 * const Json::ParseResult result = Json::ParseFile(path);
 * if (result)
 * {
 *     const int width = result.value.GetInt("window.width", 800);
 * }
 *
 * Json::Value root;
 * root.Set("window", Json::Value::Object{});
 * root.Find("window")->Set("width", 1024);
 * Json::SaveFile(path, root);
 * @endcode
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace Json
{
    /**
     * @brief A JSON value: null, boolean, number, string, array or object.
     *
     * Copyable and movable. Default-constructed values are @c null.
     */
    class Value
    {
    public:
        /// @brief Discriminator for the stored alternative.
        enum class Type
        {
            Null,
            Boolean,
            Number,
            String,
            Array,
            Object
        };

        struct Member;                        ///< Key/value pair of an object.
        using Array  = std::vector<Value>;    ///< JSON array.
        using Object = std::vector<Member>;   ///< JSON object, insertion ordered.

        Value() noexcept;                     ///< Creates a @c null value.
        Value(std::nullptr_t) noexcept;       ///< Creates a @c null value.
        Value(bool value) noexcept;           ///< Creates a boolean.
        Value(double value) noexcept;         ///< Creates a number.
        Value(std::string value);             ///< Creates a string.
        Value(std::string_view value);        ///< Creates a string.
        Value(const char* value);             ///< Creates a string.
        Value(Array values);                  ///< Creates an array.
        Value(Object members);                ///< Creates an object.

        /// @brief Creates a number from any integral type except @c bool.
        template <typename T,
                  typename = std::enable_if_t<std::is_integral_v<T> &&
                                              !std::is_same_v<std::remove_cv_t<T>, bool>>>
        Value(T value) noexcept : m_value(static_cast<double>(value)) {}

        // Declared here and defaulted in the .cpp, because the variant
        // alternatives are only complete once Value itself is complete.
        Value(const Value& other);
        Value(Value&& other) noexcept;
        Value& operator=(const Value& other);
        Value& operator=(Value&& other) noexcept;
        ~Value();

        [[nodiscard]] Type GetType() const noexcept;

        [[nodiscard]] bool IsNull()    const noexcept { return GetType() == Type::Null; }
        [[nodiscard]] bool IsBoolean() const noexcept { return GetType() == Type::Boolean; }
        [[nodiscard]] bool IsNumber()  const noexcept { return GetType() == Type::Number; }
        [[nodiscard]] bool IsString()  const noexcept { return GetType() == Type::String; }
        [[nodiscard]] bool IsArray()   const noexcept { return GetType() == Type::Array; }
        [[nodiscard]] bool IsObject()  const noexcept { return GetType() == Type::Object; }

        /// @name Typed access
        /// Return an empty optional / @c nullptr if the value has another type.
        /// @{
        [[nodiscard]] std::optional<bool>   AsBoolean() const noexcept;
        [[nodiscard]] std::optional<double> AsNumber() const noexcept;

        /**
         * @brief Returns the value as @c int.
         *
         * Fails for non-numbers, for fractional numbers and for values
         * outside the range of @c int.
         */
        [[nodiscard]] std::optional<int> AsInt() const noexcept;

        [[nodiscard]] const std::string* AsString() const noexcept;
        [[nodiscard]] const Array*       AsArray() const noexcept;
        [[nodiscard]] const Object*      AsObject() const noexcept;
        /// @}

        /// @name Navigation
        /// @{

        /**
         * @brief Looks up a direct member of an object.
         * @param key Member name.
         * @return The member, or @c nullptr if absent or if @c this is no object.
         */
        [[nodiscard]] const Value* Find(std::string_view key) const noexcept;
        [[nodiscard]] Value*       Find(std::string_view key) noexcept;

        /**
         * @brief Looks up a value through a dot-separated path.
         *
         * Numeric segments index into arrays, so both @c "window.width" and
         * @c "monitors.0.name" work.
         *
         * @param path Dot-separated path; an empty path yields @c this.
         * @return The value, or @c nullptr if any segment does not resolve.
         */
        [[nodiscard]] const Value* FindPath(std::string_view path) const noexcept;

        /// @brief Returns the array element at @p index, or @c nullptr.
        [[nodiscard]] const Value* At(std::size_t index) const noexcept;

        /// @brief Number of members of an object or elements of an array; 0 otherwise.
        [[nodiscard]] std::size_t Size() const noexcept;
        /// @}

        /// @name Convenience readers
        /// Resolve a dot-separated path and fall back to @p fallback on any
        /// mismatch (missing path, wrong type, non-representable number).
        /// @{
        [[nodiscard]] bool        GetBoolean(std::string_view path, bool fallback) const noexcept;
        [[nodiscard]] double      GetNumber(std::string_view path, double fallback) const noexcept;
        [[nodiscard]] int         GetInt(std::string_view path, int fallback) const noexcept;
        [[nodiscard]] std::string GetString(std::string_view path, std::string_view fallback) const;
        /// @}

        /// @name Building
        /// @{

        /**
         * @brief Inserts or replaces an object member.
         *
         * A @c null value is turned into an object first; for any other
         * non-object type the call is ignored and @c *this is returned.
         *
         * @param key   Member name.
         * @param value Member value.
         * @return Reference to the stored member value, for chaining.
         */
        Value& Set(std::string key, Value value);

        /**
         * @brief Appends an element to an array.
         *
         * A @c null value is turned into an array first; for any other
         * non-array type the call is ignored.
         *
         * @param value Element to append.
         * @return Reference to the appended element, or @c *this on mismatch.
         */
        Value& Add(Value value);

        /// @brief Removes an object member. @return @c true if it existed.
        bool Remove(std::string_view key) noexcept;
        /// @}

        /**
         * @brief Renders the value as JSON text.
         * @param pretty @c true for two-space indentation, @c false for one line.
         */
        [[nodiscard]] std::string Serialize(bool pretty = true) const;

    private:
        std::variant<std::nullptr_t, bool, double, std::string, Array, Object> m_value;
    };

    /// @brief One key/value pair of a JSON object.
    struct Value::Member
    {
        std::string key;    ///< Member name.
        Value       value;  ///< Member value.
    };

    /**
     * @brief Outcome of a parse attempt.
     *
     * Convertible to @c bool, so @c if (result) tests for success.
     */
    struct ParseResult
    {
        Value       value;         ///< Parsed document; @c null on failure.
        bool        ok = false;    ///< @c true if the input was valid JSON.
        std::size_t offset = 0;    ///< Byte offset of the first error.
        std::string message;       ///< Human readable error description.

        explicit operator bool() const noexcept { return ok; }
    };

    /**
     * @brief Parses a JSON document.
     *
     * A leading UTF-8 BOM is tolerated. Nesting is limited to guard against
     * stack exhaustion on hostile input.
     *
     * @param text The document to parse.
     * @return The result; check ParseResult::ok before using the value.
     */
    ParseResult Parse(std::string_view text);

    /**
     * @brief Reads and parses a JSON file.
     *
     * @param path Path of the file to read.
     * @return The result; a file that cannot be opened is reported as an error.
     */
    ParseResult ParseFile(const std::filesystem::path& path);

    /**
     * @brief Writes a JSON value to a file.
     *
     * Creates missing parent directories and writes atomically through a
     * temporary file, so an interrupted write cannot truncate the previous
     * content.
     *
     * @param path   Target file.
     * @param value  Value to write.
     * @param pretty @c true for indented output.
     * @return @c true on success; otherwise @c false.
     */
    bool SaveFile(const std::filesystem::path& path, const Value& value, bool pretty = true);
}
