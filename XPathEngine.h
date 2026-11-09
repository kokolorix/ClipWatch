/**
 * @file XPathEngine.h
 * @brief Evaluates XPath 3.1 on XML, JSON and plain text, with SaxonC-HE.
 *
 * ClipWatch has no XPath engine of its own. It uses SaxonC-HE (Saxonica,
 * MPL 2.0): its C++ API is compiled from the SDK's sources into ClipWatch,
 * as Saxonica recommends, and Saxon itself, compiled with GraalVM, is one
 * DLL of about 100 MB next to ClipWatch.exe, @c saxonc-core-he.dll.
 * ClipWatch links it with @c /DELAYLOAD and loads it only for the first
 * query, so it starts and runs as before without it; the filter window
 * then says what is missing. Builds without the SaxonC SDK (ARM64, x86, or
 * x64 without @c ThirdParty\\saxonc) have no XPath at all, see IsCompiledIn().
 *
 * The input decides what the context item of the expression is:
 *
 * | Input | Context item | Example |
 * |---|---|---|
 * | XML  | the document node | @c //book[price > 10]/title |
 * | JSON | the parsed value: a map, an array or an atomic value, as @c parse-json gives it | @c ?store?book?*[?price > 10]?title |
 * | Text | the text as one @c xs:string | @c tokenize(., '\\r?\\n')[contains(., 'ERROR')] |
 *
 * For XML the namespace prefixes declared on the root element can be used
 * in the expression as they are, and with "any namespace" an unprefixed
 * name such as @c book also matches elements in a namespace, so a default
 * namespace (@c xmlns="...") needs no prefix.
 *
 * The result is shown as text: nodes as indented XML, maps and arrays as
 * indented JSON, attributes as @c name="value", atomic values as their
 * string value, one item after the other.
 *
 * All evaluation runs on one worker thread, which owns the Saxon
 * processor (Saxon's objects belong to the thread that made them). Submit()
 * returns at once; the result is posted to a window. Per window only the
 * newest query is evaluated, older ones still waiting are dropped, so
 * typing quickly does not pile up work. A running evaluation cannot be
 * interrupted.
 */

#pragma once

#include "SyntaxHighlighter.h"
#include <windows.h>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

/// What the source text is parsed as.
enum class XPathInput
{
    Auto,  ///< From the language of the text: XML, JSON, otherwise text.
    Xml,
    Json,
    Text
};

/// @brief "Auto", "XML", "JSON" or "Text".
[[nodiscard]] const wchar_t* XPathInputName(XPathInput input) noexcept;

/// One evaluation request.
struct XPathQuery
{
    /// The source text. Shared, so that a long text is not copied per query;
    /// the parsed document is kept as long as the same text comes again.
    std::shared_ptr<const std::wstring> source;
    Language     sourceLanguage = Language::None;  ///< Decides XPathInput::Auto.
    XPathInput   input = XPathInput::Auto;
    std::wstring expression;                       ///< XPath 3.1.
    bool         anyNamespace = true;              ///< Unprefixed element names match any namespace.
};

/// The outcome of a query, posted to the window that submitted it.
struct XPathResult
{
    unsigned     id = 0;              ///< As given to Submit().
    bool         ok = false;          ///< @c false: see error; text is empty.
    std::wstring text;                ///< The items, serialized, separated by line ends.
    Language     language = Language::None;  ///< Xml if all items are nodes, Json if all are maps or arrays.
    std::size_t  items = 0;           ///< Number of items of the result sequence.
    std::size_t  shownItems = 0;      ///< Items in text; fewer than items if the result was cut off.
    XPathInput   input = XPathInput::Auto;   ///< What the source was parsed as (never Auto).
    std::wstring error;               ///< Error code and message, e.g. "XPST0003: ...".
    bool         unavailable = false; ///< The engine is missing: error tells why, nothing was evaluated.
    double       milliseconds = 0;    ///< Time of parsing and evaluation.
};

namespace XPathEngine
{
    /// @brief @c true if this build contains the SaxonC binding (x64 with the SDK).
    [[nodiscard]] bool IsCompiledIn() noexcept;

    /**
     * @brief What @p input stands for with this text: XPathInput::Auto resolved, never Auto.
     *
     * Auto follows the language detection of the main window (JSON; XML
     * or HTML), otherwise the first character: @c < is XML, @c { or @c [
     * JSON, anything else text.
     */
    [[nodiscard]] XPathInput ResolveInput(XPathInput input, Language language, std::wstring_view text) noexcept;

    /**
     * @brief Queues a query; the result comes back as a posted message.
     *
     * A query still waiting for the same @p target is replaced. The result
     * is posted with @c PostMessage(target, message, id, result), where
     * @c lParam is an @c XPathResult* the receiver owns (wrap it in a
     * @c std::unique_ptr). Nothing is posted for a target given to Cancel().
     *
     * @param target  Window that receives the result.
     * @param message Message to post.
     * @param id      Returned in XPathResult::id and @c wParam, to match
     *                results to requests.
     * @param query   What to evaluate.
     */
    void Submit(HWND target, UINT message, unsigned id, XPathQuery query);

    /// @brief Drops a waiting query of @p target and posts nothing more to it; call when it closes.
    void Cancel(HWND target);

    /**
     * @brief Stops the worker thread and releases Saxon; call once at the end.
     *
     * Waits a moment for an evaluation still running; one that takes longer
     * is abandoned, the process ends anyway.
     */
    void Shutdown();
}
