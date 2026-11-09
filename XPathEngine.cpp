/**
 * @file XPathEngine.cpp
 * @brief Implementation of XPathEngine: the worker thread and the SaxonC binding.
 */

#include "pch.h"
#include "XPathEngine.h"
#include "Log.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if CLIPWATCH_SAXON
#include <delayimp.h>
// Saxon's headers call getenv in inline functions; /sdl makes C4996 an error.
#pragma warning(push)
#pragma warning(disable : 4996)
#include <saxonc/SaxonApiException.h>
#include <saxonc/SaxonProcessor.h>
#include <saxonc/XPathProcessor.h>
#include <saxonc/XdmAtomicValue.h>
#include <saxonc/XdmItem.h>
#include <saxonc/XdmNode.h>
#include <saxonc/XdmValue.h>
#pragma warning(pop)
#pragma comment(lib, "delayimp.lib")
#endif

const wchar_t* XPathInputName(XPathInput input) noexcept
{
    switch (input)
    {
    case XPathInput::Xml:  return L"XML";
    case XPathInput::Json: return L"JSON";
    case XPathInput::Text: return L"Text";
    default:               return L"Auto";
    }
}

namespace
{
    [[nodiscard]] std::string ToUtf8(std::wstring_view text)
    {
        if (text.empty())
        {
            return {};
        }
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                             nullptr, nullptr);
        std::string result(static_cast<std::size_t>(std::max(size, 0)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr,
                            nullptr);
        return result;
    }

    [[nodiscard]] std::wstring FromUtf8(std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }
        const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring result(static_cast<std::size_t>(std::max(size, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
        return result;
    }

    /**
     * @brief What XPathInput::Auto stands for with this text.
     *
     * The language detection of the main window first; otherwise the first
     * character: @c < is XML, @c { or @c [ JSON, anything else text.
     */
    [[nodiscard]] XPathInput ResolveAuto(XPathInput input, Language language, std::wstring_view text) noexcept
    {
        if (input != XPathInput::Auto)
        {
            return input;
        }
        switch (language)
        {
        case Language::Json:
            return XPathInput::Json;
        case Language::Xml:
        case Language::Html:  // XHTML; HTML that is not well-formed is reported
            return XPathInput::Xml;
        default:
            break;
        }
        const std::size_t first = text.find_first_not_of(L" \t\r\n\uFEFF");
        if (first == std::wstring_view::npos)
        {
            return XPathInput::Text;
        }
        switch (text[first])
        {
        case L'<':
            return XPathInput::Xml;
        case L'{':
        case L'[':
            return XPathInput::Json;
        default:
            return XPathInput::Text;
        }
    }

    /**
     * @brief Makes an XML declaration say UTF-8, which the text is when Saxon parses it.
     *
     * Text from .NET or a UTF-16 file often declares @c encoding="utf-16".
     */
    void DeclareUtf8(std::string& xml)
    {
        std::size_t start = xml.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        if (xml.compare(start, 5, "<?xml") != 0)
        {
            return;
        }
        const std::size_t end = xml.find("?>", start);
        const std::size_t encoding = xml.find("encoding", start);
        if (end == std::string::npos || encoding == std::string::npos || encoding > end)
        {
            return;
        }
        const std::size_t open = xml.find_first_of("\"'", encoding);
        if (open == std::string::npos || open > end)
        {
            return;
        }
        const std::size_t close = xml.find(xml[open], open + 1);
        if (close == std::string::npos || close > end)
        {
            return;
        }
        xml.replace(open + 1, close - open - 1, "UTF-8");
    }

    /// Result items shown at most; the status line says how many there are.
    constexpr std::size_t kMaxItems = 10000;

    /// Characters of result text at most, so a huge result cannot stall the window.
    constexpr std::size_t kMaxTextLength = 32u * 1024 * 1024;

#if CLIPWATCH_SAXON

    /// Saxon itself, compiled by GraalVM; its C++ API is compiled into ClipWatch.
    constexpr wchar_t kSaxonCoreDll[] = L"saxonc-core-he.dll";
    constexpr char    kSaxonCoreDllA[] = "saxonc-core-he.dll";  // as named in /DELAYLOAD

    /**
     * @brief Serializes the items of @c $r, the first @c $n: per item a kind and the text.
     *
     * Kinds: @c x node, @c a attribute or namespace node, @c t text node,
     * @c j map or array, @c f function, @c s atomic value. Attributes cannot
     * be serialized as XML on their own, so they are written as
     * @c name="value"; text nodes as their text, without escapes.
     */
    constexpr char kSerializer[] =
        "for $i in subsequence($r, 1, $n) return\n"
        "  if ($i instance of text()) then ('t', string($i))\n"
        "  else if ($i instance of attribute()) then\n"
        "    ('a', name($i) || '=\"' || replace(replace(string($i), '&', '&amp;'), '\"', '&quot;') || '\"')\n"
        "  else if ($i instance of namespace-node()) then\n"
        "    ('a', 'xmlns' || (if (name($i)) then ':' || name($i) else '') || '=\"' || string($i) || '\"')\n"
        "  else if ($i instance of node()) then\n"
        "    ('x', serialize($i, map { 'method': 'xml', 'indent': true(), 'omit-xml-declaration': true() }))\n"
        "  else if ($i instance of map(*) or $i instance of array(*)) then\n"
        "    ('j', serialize($i, map { 'method': 'json', 'indent': true() }))\n"
        "  else if ($i instance of function(*)) then\n"
        "    ('f', serialize($i, map { 'method': 'adaptive' }))\n"
        "  else ('s', string($i))";

    /// Fallback if kSerializer fails, e.g. for a map holding a function: everything adaptive.
    constexpr char kAdaptiveSerializer[] =
        "for $i in subsequence($r, 1, $n) return ('f', serialize($i, map { 'method': 'adaptive', 'indent': true() }))";

    /// Prefixes of the function libraries, which SaxonC's XPathProcessor does not declare by itself.
    constexpr std::pair<const char*, const char*> kStandardNamespaces[] = {
        { "fn", "http://www.w3.org/2005/xpath-functions" },
        { "map", "http://www.w3.org/2005/xpath-functions/map" },
        { "array", "http://www.w3.org/2005/xpath-functions/array" },
        { "math", "http://www.w3.org/2005/xpath-functions/math" },
        { "xs", "http://www.w3.org/2001/XMLSchema" },
        { "err", "http://www.w3.org/2005/xqt-errors" },
    };

    /// Prefixes declared on the root element and their URIs, alternating.
    constexpr char kRootNamespaces[] =
        "for $p in in-scope-prefixes(/*)[. != '' and . != 'xml'] return ($p, string(namespace-uri-for-prefix($p, /*)))";

    /**
     * @brief Holds a reference to a Saxon value, as SaxonC's Python binding does.
     *
     * Values are reference counted: whoever keeps one increments the count,
     * and the last to let go deletes it. The processors take references of
     * their own to context items and parameters, so a plain @c delete could
     * pull a value away from under them.
     */
    template <typename T>
    class Ref
    {
    public:
        Ref() noexcept = default;
        explicit Ref(T* value) noexcept { Reset(value); }
        Ref(const Ref&) = delete;
        Ref& operator=(const Ref&) = delete;
        ~Ref() { Reset(); }

        void Reset(T* value = nullptr) noexcept
        {
            if (value != nullptr)
            {
                value->incrementRefCount();
            }
            if (m_value != nullptr)
            {
                m_value->decrementRefCount();
                if (m_value->getRefCount() < 1)
                {
                    delete m_value;
                }
            }
            m_value = value;
        }

        [[nodiscard]] T* Get() const noexcept { return m_value; }
        T* operator->() const noexcept { return m_value; }
        explicit operator bool() const noexcept { return m_value != nullptr; }

    private:
        T* m_value = nullptr;
    };

    /**
     * @brief The string value of item @p index of @p value, in UTF-8.
     *
     * The item is handed over by itemAt and must be deleted, the string too.
     */
    [[nodiscard]] std::string StringValue(XdmValue& value, int index)
    {
        Ref<XdmItem> item(value.itemAt(index));
        if (!item)
        {
            return {};
        }
        const char* text = item->getStringValue("UTF-8");
        std::string result = text != nullptr ? std::string(text) : std::string();
        SaxonProcessor::deleteString(text);
        return result;
    }

    /// @brief The message of a Saxon error, with its code: "XPST0003: ...".
    [[nodiscard]] std::wstring Describe(SaxonApiException& exception)
    {
        std::wstring code;
        if (const char* raw = exception.getErrorCode(); raw != nullptr && *raw != '\0')
        {
            code = FromUtf8(raw);
            // Codes come as Clark names, {http://www.w3.org/2005/xqt-errors}XPST0003.
            if (const std::size_t brace = code.rfind(L'}'); brace != std::wstring::npos)
            {
                code.erase(0, brace + 1);
            }
        }
        const char* message = exception.getMessage();
        std::wstring body = message != nullptr ? FromUtf8(message) : std::wstring(L"Unknown error");
        body.erase(0, body.find_first_not_of(L" \t\r\n"));
        // Some messages start with the code themselves ("SXXP0003   Error reported by ...").
        if (!code.empty() && body.starts_with(code))
        {
            body.erase(0, code.size());
            body.erase(0, body.find_first_not_of(L" \t:"));
        }
        std::wstring text = code.empty() ? body : code + L": " + body;
        if (const int line = exception.getLineNumber(); line > 0)
        {
            text += L" (line " + std::to_wstring(line) + L")";
        }
        // One line in the status bar.
        std::replace(text.begin(), text.end(), L'\n', L' ');
        std::erase(text, L'\r');
        return text;
    }

    /**
     * @brief The Saxon processor and the parsed document; lives on the worker thread.
     *
     * Saxon's objects belong to the thread that created the processor, so
     * every call goes through this one thread.
     */
    class Session
    {
    public:
        Session() = default;
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        ~Session()
        {
            ReleaseDocument();
            if (m_processor != nullptr)
            {
                delete m_processor;
                m_processor = nullptr;
                SaxonProcessor::release();
            }
        }

        /**
         * @brief Loads SaxonC and creates the processor, once.
         *
         * @param[out] error Why not, if it fails.
         * @return @c true if queries can be evaluated.
         */
        bool Ready(std::wstring& error)
        {
            if (m_processor != nullptr)
            {
                return true;
            }
            if (!m_loadError.empty())
            {
                error = m_loadError;
                return false;
            }
            if (!LoadLibraries(error))
            {
                return false;  // missing files: tried again next time, they may have been copied meanwhile
            }

            try
            {
                const auto started = std::chrono::steady_clock::now();
                m_processor = new SaxonProcessor(false);
                const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started);
                const char* version = m_processor->version();
                LOG_DETAILED_MESSAGE(Info, L"SaxonC loaded",
                                     (version != nullptr ? FromUtf8(version) : std::wstring(L"?")) + L", " +
                                         std::to_wstring(static_cast<int>(elapsed.count())) + L" ms");
                return true;
            }
            catch (SaxonApiException& exception)
            {
                m_loadError = L"SaxonC could not be started: " + Describe(exception);
            }
            catch (const std::exception& exception)
            {
                m_loadError = L"SaxonC could not be started: " + FromUtf8(exception.what());
            }
            catch (...)
            {
                m_loadError = L"SaxonC could not be started.";
            }
            m_processor = nullptr;
            error = m_loadError;
            LOG_DETAILED_MESSAGE(Error, L"SaxonC could not be started", m_loadError);
            return false;
        }

        /// @brief Evaluates @p query into @p result.
        void Evaluate(const XPathQuery& query, XPathResult& result)
        {
            const auto started = std::chrono::steady_clock::now();
            result.input = ResolveAuto(query.input, query.sourceLanguage, *query.source);

            try
            {
                if (!PrepareDocument(query, result.input, result.error))
                {
                    return;
                }

                std::unique_ptr<XPathProcessor> xpath(m_processor->newXPathProcessor());
                xpath->setLanguageVersion("3.1");
                for (const auto& [prefix, uri] : kStandardNamespaces)
                {
                    xpath->declareNamespace(prefix, uri);
                }
                if (result.input == XPathInput::Xml)
                {
                    for (const auto& [prefix, uri] : m_namespaces)
                    {
                        xpath->declareNamespace(prefix.c_str(), uri.c_str());
                    }
                    if (query.anyNamespace)
                    {
                        xpath->setUnprefixedElementMatchingPolicy(UnprefixedElementMatchingPolicy::ANY_NAMESPACE);
                    }
                }
                if (m_context)
                {
                    xpath->setContextItem(m_context.Get());
                }

                const std::string expression = ToUtf8(query.expression);
                Ref<XdmValue> value(xpath->evaluate(expression.c_str(), "UTF-8"));
                result.items = value ? static_cast<std::size_t>(value->size()) : 0;
                if (result.items > 0)
                {
                    Serialize(value.Get(), result);
                }
                result.ok = true;
            }
            catch (SaxonApiException& exception)
            {
                result.error = Describe(exception);
            }
            catch (const std::exception& exception)
            {
                result.error = FromUtf8(exception.what());
            }
            catch (...)
            {
                result.error = L"Unknown error in SaxonC";
            }
            result.milliseconds =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        }

    private:
        /// @brief Finds the core DLL next to the executable or in its @c saxonc folder and loads it.
        static bool LoadLibraries(std::wstring& error)
        {
            if (GetModuleHandleW(kSaxonCoreDll) != nullptr)
            {
                return true;
            }

            wchar_t module[MAX_PATH]{};
            GetModuleFileNameW(nullptr, module, MAX_PATH);
            const std::filesystem::path folder = std::filesystem::path(module).parent_path();

            for (const std::filesystem::path& candidate : { folder, folder / L"saxonc" })
            {
                std::error_code ignored;
                if (!std::filesystem::exists(candidate / kSaxonCoreDll, ignored))
                {
                    continue;
                }

                // By its full path; the delay-load helper then finds it loaded by its name.
                constexpr DWORD flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
                if (LoadLibraryExW((candidate / kSaxonCoreDll).c_str(), nullptr, flags) == nullptr)
                {
                    error = L"SaxonC-HE could not be loaded from " + candidate.wstring() + L" (error " +
                            std::to_wstring(GetLastError()) + L"). It needs the Visual C++ runtime (x64).";
                    LOG_DETAILED_MESSAGE(Error, L"SaxonC could not be loaded", error);
                    return false;
                }

                // Binds the delay-loaded imports now, with an error code instead of an exception later.
                if (const HRESULT bound = __HrLoadAllImportsForDll(kSaxonCoreDllA); FAILED(bound))
                {
                    error = L"SaxonC-HE does not match this build of ClipWatch (HRESULT 0x" +
                            std::to_wstring(static_cast<unsigned long>(bound)) + L").";
                    LOG_DETAILED_MESSAGE(Error, L"SaxonC imports could not be bound", error);
                    return false;
                }
                LOG_DETAILED_MESSAGE(Info, L"SaxonC found", candidate.wstring());
                return true;
            }

            error = L"XPath needs SaxonC-HE: copy saxonc-core-he.dll next to ClipWatch.exe "
                    L"(see ThirdParty\\README.md).";
            return false;
        }

        void ReleaseDocument() noexcept
        {
            m_context.Reset();
            m_document.Reset();
            m_namespaces.clear();
            m_source.reset();
            m_parseError.clear();
        }

        /**
         * @brief Parses the source as @p input, unless it is the one parsed last.
         *
         * @param[out] error The parse error.
         * @return @c false if the source is not well-formed XML or JSON.
         */
        bool PrepareDocument(const XPathQuery& query, XPathInput input, std::wstring& error)
        {
            if (m_source == query.source && m_input == input)
            {
                error = m_parseError;
                return m_parseError.empty();
            }

            ReleaseDocument();
            m_source = query.source;
            m_input = input;

            std::string text = ToUtf8(*query.source);
            try
            {
                switch (input)
                {
                case XPathInput::Xml:
                {
                    DeclareUtf8(text);
                    XdmNode* document = m_processor->parseXmlFromString(text.c_str(), "UTF-8", nullptr);
                    m_document.Reset(document);
                    m_context.Reset(document);
                    ReadRootNamespaces();
                    break;
                }
                case XPathInput::Json:
                {
                    // The value parse-json gives; JSON null is the empty sequence, without context item.
                    m_document.Reset(m_processor->parseJsonFromString(text.c_str(), "UTF-8"));
                    // getHead hands the item over; for a single item it is the value itself.
                    m_context.Reset(m_document && m_document->size() > 0 ? m_document->getHead() : nullptr);
                    break;
                }
                default:
                {
                    XdmAtomicValue* string = m_processor->makeStringValue(text.c_str(), "UTF-8");
                    m_document.Reset(string);
                    m_context.Reset(string);
                    break;
                }
                }
                return true;
            }
            catch (SaxonApiException& exception)
            {
                m_parseError = std::wstring(input == XPathInput::Xml ? L"The text is not well-formed XML: "
                                            : input == XPathInput::Json ? L"The text is not valid JSON: "
                                                                         : L"") +
                               Describe(exception);
            }
            catch (const std::exception& exception)
            {
                m_parseError = FromUtf8(exception.what());
            }
            catch (...)
            {
                m_parseError = L"Unknown error in SaxonC";
            }
            m_context.Reset();
            m_document.Reset();
            error = m_parseError;
            return false;
        }

        /// @brief Remembers the prefixes declared on the root element, so the expression can use them.
        void ReadRootNamespaces()
        {
            std::unique_ptr<XPathProcessor> xpath(m_processor->newXPathProcessor());
            xpath->setContextItem(m_context.Get());
            Ref<XdmValue> pairs(xpath->evaluate(kRootNamespaces, "UTF-8"));
            if (!pairs)
            {
                return;
            }
            const int count = pairs->size();
            for (int index = 0; index + 1 < count; index += 2)
            {
                std::string prefix = StringValue(*pairs.Get(), index);
                std::string uri = StringValue(*pairs.Get(), index + 1);
                m_namespaces.emplace_back(std::move(prefix), std::move(uri));
            }
        }

        /// @brief Writes the first kMaxItems items of @p value into @p result as text.
        void Serialize(XdmValue* value, XPathResult& result)
        {
            const std::size_t shown = std::min(result.items, kMaxItems);
            Ref<XdmAtomicValue> count(m_processor->makeLongValue(static_cast<long>(shown)));

            Ref<XdmValue> parts;
            for (const char* serializer : { kSerializer, kAdaptiveSerializer })
            {
                std::unique_ptr<XPathProcessor> xpath(m_processor->newXPathProcessor());
                xpath->setLanguageVersion("3.1");
                xpath->setParameter("r", value);
                xpath->setParameter("n", count.Get());
                try
                {
                    parts.Reset(xpath->evaluate(serializer, "UTF-8"));
                    break;
                }
                catch (SaxonApiException& exception)
                {
                    if (serializer == kAdaptiveSerializer)
                    {
                        throw;
                    }
                    LOG_DETAILED_MESSAGE(Debug, L"XPath result serialized adaptively", Describe(exception));
                }
            }
            if (!parts)
            {
                return;
            }

            bool allMarkup = true;
            bool allJson = true;
            std::wstring text;
            const int partCount = parts->size();
            for (int index = 0; index + 1 < partCount; index += 2)
            {
                const std::string kind = StringValue(*parts.Get(), index);
                const std::string item = StringValue(*parts.Get(), index + 1);
                const char k = kind.empty() ? 's' : kind.front();
                allMarkup = allMarkup && (k == 'x' || k == 'a');
                allJson = allJson && k == 'j';

                if (!text.empty())
                {
                    text += L"\r\n";
                }
                // CRLF throughout, like the formatted text in the main window;
                // the serializer ends nodes with a line end of its own.
                std::wstring itemText = FromUtf8(item);
                while (!itemText.empty() && (itemText.back() == L'\n' || itemText.back() == L'\r'))
                {
                    itemText.pop_back();
                }
                for (const wchar_t c : itemText)
                {
                    if (c == L'\n')
                    {
                        text += L"\r\n";
                    }
                    else if (c != L'\r')
                    {
                        text += c;
                    }
                }
                ++result.shownItems;
                if (text.size() > kMaxTextLength)
                {
                    break;
                }
            }
            result.language = allMarkup ? Language::Xml : allJson ? Language::Json : Language::None;
            result.text = std::move(text);
        }

        SaxonProcessor* m_processor = nullptr;
        std::wstring    m_loadError;             ///< Saxon is there but failed to start; final.

        std::shared_ptr<const std::wstring> m_source;  ///< Text of the parsed document.
        XPathInput      m_input = XPathInput::Auto;    ///< What it was parsed as.
        Ref<XdmValue>   m_document;                    ///< The parsed value.
        Ref<XdmItem>    m_context;                     ///< The context item: m_document or its first item.
        std::vector<std::pair<std::string, std::string>> m_namespaces;  ///< Prefix, URI.
        std::wstring    m_parseError;                  ///< Why m_source could not be parsed.
    };

#else  // CLIPWATCH_SAXON

    /// Stands in for the Saxon session in builds without the SDK.
    class Session
    {
    public:
        bool Ready(std::wstring& error)
        {
            error = L"This build of ClipWatch has no XPath engine: it was built without the SaxonC-HE SDK.";
            return false;
        }

        void Evaluate(const XPathQuery&, XPathResult&) {}
    };

#endif  // CLIPWATCH_SAXON

    /// One queued query.
    struct Job
    {
        UINT        message = 0;
        unsigned    id = 0;
        XPathQuery  query;
    };

    /**
     * @brief The worker thread and its queue: per target window the newest query.
     */
    class Worker
    {
    public:
        void Submit(HWND target, UINT message, unsigned id, XPathQuery query)
        {
            std::lock_guard lock(m_mutex);
            m_cancelled.erase(target);
            m_pending[target] = Job{ message, id, std::move(query) };
            if (!m_thread.joinable())
            {
                m_thread = std::thread([this] { Run(); });
            }
            m_wake.notify_one();
        }

        void Cancel(HWND target)
        {
            std::lock_guard lock(m_mutex);
            m_pending.erase(target);
            m_cancelled.insert(target);
        }

        void Shutdown()
        {
            {
                std::lock_guard lock(m_mutex);
                if (!m_thread.joinable())
                {
                    return;
                }
                m_stop = true;
                m_pending.clear();
            }
            m_wake.notify_one();

            // An evaluation cannot be interrupted; a long one is left behind.
            std::unique_lock lock(m_mutex);
            if (m_done.wait_for(lock, std::chrono::seconds(2), [this] { return m_finished; }))
            {
                lock.unlock();
                m_thread.join();
            }
            else
            {
                LOG_MESSAGE(Warning, L"XPath evaluation still running at exit, abandoned");
                lock.unlock();
                m_thread.detach();
            }
        }

    private:
        void Run()
        {
            Log::NameCurrentThread(L"XPath");
            {
                Session session;
                Loop(session);
            }  // Saxon is released on this thread
            std::lock_guard lock(m_mutex);
            m_finished = true;
            m_done.notify_all();
        }

        void Loop(Session& session)
        {
            for (;;)
            {
                HWND target = nullptr;
                Job job;
                {
                    std::unique_lock lock(m_mutex);
                    m_wake.wait(lock, [this] { return m_stop || !m_pending.empty(); });
                    if (m_stop)
                    {
                        return;
                    }
                    auto first = m_pending.begin();
                    target = first->first;
                    job = std::move(first->second);
                    m_pending.erase(first);
                }

                auto result = std::make_unique<XPathResult>();
                result->id = job.id;
                if (std::wstring error; !session.Ready(error))
                {
                    result->unavailable = true;
                    result->error = std::move(error);
                }
                else
                {
                    session.Evaluate(job.query, *result);
                }

                std::lock_guard lock(m_mutex);
                // Not for a window that closed, nor if a newer query is waiting anyway.
                if (m_stop || m_cancelled.contains(target) || m_pending.contains(target))
                {
                    continue;
                }
                if (PostMessageW(target, job.message, job.id, reinterpret_cast<LPARAM>(result.get())))
                {
                    result.release();  // the window owns it now
                }
            }
        }

        std::mutex              m_mutex;
        std::condition_variable m_wake;     ///< A query was queued, or Shutdown.
        std::condition_variable m_done;     ///< Run returned.
        std::map<HWND, Job>     m_pending;  ///< The newest query per window.
        std::set<HWND>          m_cancelled;
        std::thread             m_thread;
        bool                    m_stop = false;
        bool                    m_finished = false;
    };

    /// @brief The one worker; never destroyed, so no thread is joined during static destruction.
    Worker& TheWorker()
    {
        static Worker* worker = new Worker();
        return *worker;
    }
}

namespace XPathEngine
{
    XPathInput ResolveInput(XPathInput input, Language language, std::wstring_view text) noexcept
    {
        return ResolveAuto(input, language, text);
    }

    bool IsCompiledIn() noexcept
    {
#if CLIPWATCH_SAXON
        return true;
#else
        return false;
#endif
    }

    void Submit(HWND target, UINT message, unsigned id, XPathQuery query)
    {
        if (query.source == nullptr)
        {
            query.source = std::make_shared<const std::wstring>();
        }
        TheWorker().Submit(target, message, id, std::move(query));
    }

    void Cancel(HWND target)
    {
        TheWorker().Cancel(target);
    }

    void Shutdown()
    {
        TheWorker().Shutdown();
    }
}
