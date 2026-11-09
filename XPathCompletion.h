/**
 * @file XPathCompletion.h
 * @brief Suggestions for the XPath filter: what may come next at the caret (Ctrl+Space).
 *
 * Two parts, both without Windows or Saxon, so they can be tested alone:
 *
 * - XPathNames collects the names of a document: for XML the element
 *   names with the names of their child elements and attributes, for JSON
 *   the keys of the objects with the keys of the objects below them. It
 *   is a quick scan of the text, not a parser: it does not check that the
 *   text is well-formed and needs no Saxon.
 * - Complete() looks at the expression before the caret and returns what
 *   fits there, with the start of the word that is replaced.
 *
 * Complete() does not parse XPath either. It reads the expression backwards
 * from the caret, as far as it needs to:
 *
 * | Before the caret | Suggested |
 * |---|---|
 * | @c / or @c // after a path | child elements of what the path selects (@c //: all below), their attributes as @c \@name, axes, node tests, functions (@c /name()) |
 * | @c \@ or @c attribute:: | attributes of the elements the path selects |
 * | @c ? after a value (JSON) | keys of the objects the lookup chain selects, and @c * |
 * | @c ? at the start or in a predicate | keys of the context item |
 * | @c [, @c (, @c , , an operator or the start | names valid there (in a predicate the children and attributes of its element), functions, axes, @c for / @c let / @c if ... |
 * | a complete operand, e.g. after @c price or @c ) | operators: @c = @c eq @c and @c div @c | ... and @c return, @c then ... where they belong |
 * | @c $ | variables of the expression |
 * | @c => | functions |
 * | @c instance of, @c cast as ... | types |
 *
 * Names are matched by name only, not by their place in the document: the
 * children of @c book are those of every @c book element. Steps the scan
 * cannot follow (other axes, functions in the path) fall back to all names.
 * Inside a string literal or a comment nothing is suggested.
 */

#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace XPathCompletion
{
    /// What a suggestion is; shown next to it and used to order the list.
    enum class Kind
    {
        Element,
        Attribute,
        Key,       ///< JSON object key.
        Variable,
        Axis,
        NodeTest,  ///< @c text(), @c node(), @c * ...
        Function,
        Keyword,   ///< @c for, @c let, @c return, @c then ...
        Operator,
        Type       ///< After @c instance of, @c cast as ...
    };

    /// @brief "element", "attribute", "key", ... for the list.
    [[nodiscard]] const wchar_t* KindName(Kind kind) noexcept;

    /// One suggestion.
    struct Item
    {
        std::wstring label;   ///< What the list shows.
        std::wstring insert;  ///< What replaces the word before the caret.
        std::size_t  caret = 0;  ///< Caret position in @c insert after inserting (e.g. inside "()").
        Kind         kind = Kind::Element;
    };

    /// The suggestions for one caret position.
    struct Result
    {
        std::size_t start = 0;    ///< Start of the word before the caret that an item replaces.
        std::wstring prefix;      ///< That word; the items match it.
        std::vector<Item> items;  ///< Items that start with prefix first, then those that contain it.
    };

    /// What the document is.
    enum class Source
    {
        Xml,
        Json,
        Text
    };

    /**
     * @brief The names of one document.
     */
    class Names
    {
    public:
        /// Names of an XML element, by name.
        struct Element
        {
            std::set<std::wstring> children;    ///< Names of child elements.
            std::set<std::wstring> attributes;  ///< Names of attributes, without xmlns.
            std::set<std::wstring> parents;     ///< Names of parent elements.
        };

        /// What the objects below a JSON key hold, by key name ("" is the top-level value).
        struct Key
        {
            std::set<std::wstring> keys;  ///< Keys of objects that are its value, directly or in arrays.
            bool object = false;          ///< A value is an object.
            bool array = false;           ///< A value is an array.
        };

        /// @brief Scans @p text as @p source; Text collects nothing.
        [[nodiscard]] static Names Scan(std::wstring_view text, Source source);

        [[nodiscard]] Source SourceKind() const noexcept { return m_source; }

        std::set<std::wstring>               roots;     ///< XML: names of the root elements.
        std::map<std::wstring, Element>      elements;  ///< XML.
        std::map<std::wstring, Key>          keys;      ///< JSON; always has "" once scanned.

    private:
        Source m_source = Source::Text;
    };

    /**
     * @brief What may come at @p caret in @p expression.
     *
     * @param expression The expression.
     * @param caret      Position in it, at most its length.
     * @param names      Names of the document the expression is evaluated on.
     * @return The suggestions; no items if nothing fits (e.g. in a string).
     */
    [[nodiscard]] Result Complete(std::wstring_view expression, std::size_t caret, const Names& names);
}
