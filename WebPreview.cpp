/**
 * @file WebPreview.cpp
 * @brief Implementation of the web view, see WebPreview.h.
 */

#include "pch.h"
#include "WebPreview.h"
#include "CodeStyles.h"
#include "Json.h"
#include "Log.h"
#include "Markdown.h"
#include "Resource.h"
#include "SyntaxHighlighter.h"
#include "Theme.h"
// WebView2.h needs COM's "interface" keyword, which WIN32_LEAN_AND_MEAN leaves out of windows.h.
#include <objbase.h>
#include <WebView2.h>
#include <wrl/client.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <utility>
#include <vector>

#pragma comment(lib, "Shlwapi.lib")

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr wchar_t kClassName[] = L"ClipWatchWebPreview";
    constexpr wchar_t kOrigin[] = L"https://clipwatch.preview";  ///< Made-up host the page is served under.
    constexpr UINT    WM_SHOW_CONTEXT_MENU = WM_APP + 1;           ///< Private to the view; lParam: screen point.
    constexpr UINT    WM_RESTART = WM_APP + 2;                     ///< Private: the browser process ended.
    constexpr int     kMaxRestarts = 3;

    /// @brief Scripts do not run; frames, plug-ins and forms are not loaded either.
    constexpr wchar_t kHeaders[] =
        L"Content-Type: text/html; charset=utf-8\r\n"
        L"Cache-Control: no-store\r\n"
        L"Content-Security-Policy: object-src 'none'; frame-src 'none'; child-src 'none'; form-action 'none'; "
        L"base-uri 'none'";

    /// @brief GitHub's look, in light and dark; the page colours come from the theme.
    constexpr wchar_t kMarkdownCss[] = LR"css(
:root { --fg: #1f2328; --muted: #59636e; --link: #0969da; --bg: #ffffff; --border: #d1d9e0;
  --border-muted: #d1d9e0b3; --code-bg: #818b981f; --mark: #fff8c5; color-scheme: light; }
:root.dark { --fg: #e6edf3; --muted: #9198a1; --link: #4493f8; --bg: #0d1117; --border: #3d444d;
  --border-muted: #3d444db3; --code-bg: #656c7633; --mark: #bb800926; color-scheme: dark; }
:root { --pre-bg: color-mix(in srgb, var(--fg) 5%, var(--bg)); }
html { background: var(--bg); }
body { margin: 0 auto; padding: 24px 32px 48px; color: var(--fg); background: var(--bg);
  font: 16px/1.5 -apple-system, "Segoe UI", "Noto Sans", Helvetica, Arial, sans-serif, "Segoe UI Emoji";
  overflow-wrap: break-word; max-width: 980px; box-sizing: border-box; }
body > :first-child { margin-top: 0 !important; }
a { color: var(--link); text-decoration: none; }
a:hover { text-decoration: underline; }
p, blockquote, ul, ol, dl, table, pre, details { margin: 0 0 16px; }
h1, h2, h3, h4, h5, h6 { margin: 24px 0 16px; font-weight: 600; line-height: 1.25; }
h1 { font-size: 2em; padding-bottom: .3em; border-bottom: 1px solid var(--border-muted); }
h2 { font-size: 1.5em; padding-bottom: .3em; border-bottom: 1px solid var(--border-muted); }
h3 { font-size: 1.25em; }
h4 { font-size: 1em; }
h5 { font-size: .875em; }
h6 { font-size: .85em; color: var(--muted); }
hr { height: .25em; padding: 0; margin: 24px 0; background: var(--border); border: 0; }
blockquote { padding: 0 1em; color: var(--muted); border-left: .25em solid var(--border); }
blockquote > :last-child { margin-bottom: 0; }
ul, ol { padding-left: 2em; }
li + li { margin-top: .25em; }
li > p { margin-top: 16px; }
ul ul, ul ol, ol ol, ol ul { margin-top: 0; margin-bottom: 0; }
.contains-task-list { list-style: none; padding-left: 1.2em; }
.task-list-item input { margin: 0 .35em .25em -1.4em; vertical-align: middle; }
code, pre, kbd { font-family: ui-monospace, "Cascadia Mono", Consolas, "Liberation Mono", monospace; }
code, pre { font-size: 85%; }
code { padding: .2em .4em; margin: 0; background: var(--code-bg); border-radius: 6px; white-space: break-spaces; }
pre { padding: 16px; overflow: auto; line-height: 1.45; background: var(--pre-bg); border-radius: 6px; }
pre code { padding: 0; background: transparent; font-size: 100%; white-space: pre; border-radius: 0; }
table { border-spacing: 0; border-collapse: collapse; display: block; width: max-content; max-width: 100%;
  overflow: auto; }
th { font-weight: 600; }
th, td { padding: 6px 13px; border: 1px solid var(--border); }
tr:nth-child(2n) { background: var(--pre-bg); }
img { max-width: 100%; box-sizing: content-box; }
kbd { display: inline-block; padding: 3px 5px; font-size: 11px; line-height: 10px; border: 1px solid var(--border);
  border-bottom-width: 2px; border-radius: 6px; background: var(--pre-bg); }
mark { background: var(--mark); color: inherit; }
details summary { cursor: pointer; }
::selection { background: #388bfd66; }
)css";

    /**
     * @brief Returns the selection as {text, html}, or null if there is none.
     *
     * The fragment keeps the elements around the selection up to the body,
     * so a word from a table cell is pasted as a table and code stays code.
     * Links and images get absolute URLs.
     */
    constexpr wchar_t kCopyScript[] = LR"js((() => {
  const s = getSelection();
  if (!s || s.isCollapsed || s.rangeCount === 0) return null;
  const box = document.createElement('div');
  for (let i = 0; i < s.rangeCount; ++i) {
    const range = s.getRangeAt(i);
    let part = range.cloneContents();
    for (let n = range.commonAncestorContainer; n && n !== document.body && n.nodeType !== 9; n = n.parentNode) {
      if (n.nodeType !== 1) continue;
      const shell = n.cloneNode(false);
      shell.appendChild(part);
      part = shell;
    }
    box.appendChild(part);
  }
  for (const e of box.querySelectorAll('img[src]')) e.setAttribute('src', e.src);
  for (const e of box.querySelectorAll('a[href]')) e.setAttribute('href', e.href);
  return { text: s.toString(), html: box.innerHTML };
})())js";

    /// @brief Calls a std::function for a WebView2 handler interface with a single Invoke.
    template <typename Interface, typename = decltype(&Interface::Invoke)>
    class Handler;

    template <typename Interface, typename Class, typename... Args>
    class Handler<Interface, HRESULT (STDMETHODCALLTYPE Class::*)(Args...)> final : public Interface
    {
    public:
        explicit Handler(std::function<HRESULT(Args...)> function) : m_function(std::move(function)) {}

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
        {
            if (object == nullptr)
            {
                return E_POINTER;
            }
            if (riid == __uuidof(IUnknown) || riid == __uuidof(Interface))
            {
                *object = static_cast<Interface*>(this);
                AddRef();
                return S_OK;
            }
            *object = nullptr;
            return E_NOINTERFACE;
        }

        ULONG STDMETHODCALLTYPE AddRef() override { return ++m_references; }

        ULONG STDMETHODCALLTYPE Release() override
        {
            const ULONG left = --m_references;
            if (left == 0)
            {
                delete this;
            }
            return left;
        }

        HRESULT STDMETHODCALLTYPE Invoke(Args... args) override { return m_function ? m_function(args...) : S_OK; }

    private:
        ~Handler() = default;

        std::atomic<ULONG>               m_references{ 1 };
        std::function<HRESULT(Args...)> m_function;
    };

    /// @brief A new handler, owned by the ComPtr.
    template <typename Interface, typename Function>
    ComPtr<Interface> MakeHandler(Function&& function)
    {
        ComPtr<Interface> handler;
        handler.Attach(new Handler<Interface>(std::forward<Function>(function)));
        return handler;
    }

    /// @brief Takes a string WebView2 allocated.
    std::wstring TakeString(LPWSTR text)
    {
        std::wstring result = text != nullptr ? text : L"";
        CoTaskMemFree(text);
        return result;
    }

    std::wstring HexColour(COLORREF colour)
    {
        wchar_t text[8]{};
        swprintf_s(text, L"#%02x%02x%02x", GetRValue(colour), GetGValue(colour), GetBValue(colour));
        return text;
    }

    void AppendEscaped(std::wstring& out, std::wstring_view text)
    {
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'&': out += L"&amp;"; break;
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'"': out += L"&quot;"; break;
            default:   out += c; break;
            }
        }
    }

    /// @brief The language a fence names, e.g. "cpp", "C#", "powershell"; @c None if unknown.
    Language LanguageOfFence(std::wstring_view name)
    {
        std::wstring lower(name);
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        struct Alias
        {
            const wchar_t* name;
            const wchar_t* extension;
        };
        static constexpr Alias kAliases[] = {
            { L"c++", L"cpp" },        { L"c", L"cpp" },           { L"csharp", L"cs" },   { L"c#", L"cs" },
            { L"javascript", L"js" },  { L"typescript", L"ts" },   { L"python", L"py" },   { L"powershell", L"ps1" },
            { L"pwsh", L"ps1" },       { L"ps", L"ps1" },          { L"markdown", L"md" }, { L"delphi", L"pas" },
            { L"pascal", L"pas" },     { L"yml", L"yaml" },        { L"jsonc", L"json" },  { L"svg", L"xml" },
        };
        for (const Alias& alias : kAliases)
        {
            if (lower == alias.name)
            {
                lower = alias.extension;
                break;
            }
        }
        if (lower.empty() || lower.find_first_of(L"/\\.:") != std::wstring::npos)
        {
            return Language::None;
        }
        return LanguageFromExtension(L"code." + lower);
    }

    /// @brief Code blocks in the colours of the code view.
    std::wstring HighlightCode(std::wstring_view code, std::wstring_view language)
    {
        const Language found = LanguageOfFence(language);
        if (found == Language::None || found == Language::Markdown)
        {
            return {};
        }
        const std::vector<SyntaxRun> runs = Highlight(code, found);
        if (runs.empty())
        {
            return {};
        }
        std::wstring html;
        html.reserve(code.size() + runs.size() * 40);
        std::size_t position = 0;
        for (const SyntaxRun& run : runs)
        {
            const std::size_t start = std::min<std::size_t>(run.start, code.size());
            const std::size_t end = std::min<std::size_t>(start + run.length, code.size());
            if (start < position)
            {
                continue;
            }
            AppendEscaped(html, code.substr(position, start - position));
            if (run.kind == TokenKind::Plain)
            {
                AppendEscaped(html, code.substr(start, end - start));
            }
            else
            {
                html += L"<span style=\"color:" + HexColour(TokenColour(run.kind));
                html += TokenItalic(run.kind) ? L";font-style:italic\">" : L"\">";
                AppendEscaped(html, code.substr(start, end - start));
                html += L"</span>";
            }
            position = end;
        }
        AppendEscaped(html, code.substr(position));
        return html;
    }

    /// @brief %XX in a URL path, decoded as UTF-8.
    std::wstring DecodePath(std::wstring_view path)
    {
        std::string bytes;
        for (std::size_t i = 0; i < path.size(); ++i)
        {
            if (path[i] == L'%' && i + 2 < path.size() && std::iswxdigit(path[i + 1]) && std::iswxdigit(path[i + 2]))
            {
                bytes += static_cast<char>(std::stoi(std::wstring(path.substr(i + 1, 2)), nullptr, 16));
                i += 2;
            }
            else
            {
                bytes += ToUtf8(path.substr(i, 1));
            }
        }
        return FromUtf8(bytes);
    }

    /// @brief A file name for a URL path: unreserved characters stay, the rest becomes %XX.
    std::wstring EncodePathSegment(std::wstring_view name)
    {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::wstring result;
        for (const char c : ToUtf8(name))
        {
            const auto byte = static_cast<unsigned char>(c);
            if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
                byte == '-' || byte == '.' || byte == '_' || byte == '~')
            {
                result += static_cast<wchar_t>(byte);
            }
            else
            {
                result += L'%';
                result += static_cast<wchar_t>(kHex[byte >> 4]);
                result += static_cast<wchar_t>(kHex[byte & 15]);
            }
        }
        return result;
    }

    /// @brief The decoded path of a URL of the made-up host, without query and fragment; empty for other URLs.
    std::wstring PathOfOwnUrl(const std::wstring& uri)
    {
        const std::size_t originLength = std::size(kOrigin) - 1;
        if (uri.size() <= originLength || _wcsnicmp(uri.c_str(), kOrigin, originLength) != 0 ||
            uri[originLength] != L'/')
        {
            return {};
        }
        std::wstring_view path(uri);
        path.remove_prefix(originLength);
        path = path.substr(0, path.find_first_of(L"?#"));
        return DecodePath(path);
    }

    std::wstring ContentType(const std::filesystem::path& file)
    {
        struct Type
        {
            const wchar_t* extension;
            const wchar_t* type;
        };
        static constexpr Type kTypes[] = {
            { L".png", L"image/png" },   { L".jpg", L"image/jpeg" },     { L".jpeg", L"image/jpeg" },
            { L".gif", L"image/gif" },   { L".webp", L"image/webp" },    { L".avif", L"image/avif" },
            { L".bmp", L"image/bmp" },   { L".ico", L"image/x-icon" },   { L".svg", L"image/svg+xml" },
            { L".css", L"text/css" },    { L".woff2", L"font/woff2" },   { L".woff", L"font/woff" },
            { L".ttf", L"font/ttf" },    { L".mp4", L"video/mp4" },      { L".webm", L"video/webm" },
            { L".mp3", L"audio/mpeg" },  { L".txt", L"text/plain; charset=utf-8" },
        };
        const std::wstring extension = file.extension().wstring();
        for (const Type& type : kTypes)
        {
            if (_wcsicmp(extension.c_str(), type.extension) == 0)
            {
                return type.type;
            }
        }
        return L"application/octet-stream";
    }

    /**
     * @brief @c true if a new window a web page asks for is a popup rather than a link.
     *
     * Sign-in buttons open their popup with a size (window.open with "width=..."); the
     * sign-in pages of the big providers are recognized by their host too.
     */
    bool IsPopupWindow(ICoreWebView2NewWindowRequestedEventArgs* args, const std::wstring& uri)
    {
        Microsoft::WRL::ComPtr<ICoreWebView2WindowFeatures> features;
        if (SUCCEEDED(args->get_WindowFeatures(&features)) && features != nullptr)
        {
            BOOL hasSize = FALSE;
            BOOL hasPosition = FALSE;
            features->get_HasSize(&hasSize);
            features->get_HasPosition(&hasPosition);
            if (hasSize || hasPosition)
            {
                return true;
            }
        }
        static constexpr const wchar_t* kSignInHosts[] = {
            L"https://accounts.google.com/", L"https://appleid.apple.com/", L"https://login.microsoftonline.com/",
            L"https://login.live.com/", L"https://github.com/login",
        };
        for (const wchar_t* host : kSignInHosts)
        {
            if (_wcsnicmp(uri.c_str(), host, std::wcslen(host)) == 0)
            {
                return true;
            }
        }
        return false;
    }

    /// @brief %LOCALAPPDATA%\\ClipWatch\\WebView2: the browser's cache and settings.
    std::wstring UserDataFolder()
    {
        PWSTR folder = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &folder)))
        {
            return {};
        }
        std::filesystem::path path(folder);
        CoTaskMemFree(folder);
        return (path / L"ClipWatch" / L"WebView2").wstring();
    }

    COREWEBVIEW2_COLOR WebColour(COLORREF colour)
    {
        return COREWEBVIEW2_COLOR{ 255, GetRValue(colour), GetGValue(colour), GetBValue(colour) };
    }
}

/// @brief The WebView2 objects; empty until the runtime is ready.
struct WebPreview::Browser
{
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller>  controller;
    ComPtr<ICoreWebView2>            webView;
    ComPtr<ICoreWebView2Settings>    settings;
    HACCEL                           accelerators = nullptr;  ///< The main window's, for keys the page passes on.
};

WebPreview::WebPreview(HWND hwnd) : m_hwnd(hwnd), m_browser(std::make_unique<Browser>()), m_alive(std::make_shared<bool>(true))
{
}

WebPreview::~WebPreview()
{
    Release();
}

HWND WebPreview::Create(HWND parent, int id, HINSTANCE instance)
{
    static const bool registered = [instance]
    {
        WNDCLASSEXW windowClass{ sizeof(windowClass) };
        windowClass.lpfnWndProc = Proc;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kClassName;
        return RegisterClassExW(&windowClass) != 0;
    }();
    if (!registered)
    {
        return nullptr;
    }
    HWND hwnd = CreateWindowExW(0, kClassName, L"", WS_CHILD | WS_CLIPCHILDREN | WS_TABSTOP, 0, 0, 0, 0, parent,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    if (hwnd == nullptr)
    {
        return nullptr;
    }
    auto* view = new WebPreview(hwnd);
    view->m_browser->accelerators = LoadAcceleratorsW(instance, MAKEINTRESOURCEW(IDC_CLIPWATCH));
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(view));
    return hwnd;
}

WebPreview* WebPreview::From(HWND hwnd) noexcept
{
    wchar_t className[std::size(kClassName) + 1]{};
    if (hwnd == nullptr || GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) == 0 ||
        wcscmp(className, kClassName) != 0)
    {
        return nullptr;
    }
    return reinterpret_cast<WebPreview*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

LRESULT CALLBACK WebPreview::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    WebPreview* view = reinterpret_cast<WebPreview*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message)
    {
    case WM_SIZE:
        if (view != nullptr)
        {
            view->Resize();
        }
        return 0;

    case WM_SETFOCUS:
        if (view != nullptr && view->m_browser->controller)
        {
            view->m_browser->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        // Seen only while the runtime starts.
        PAINTSTRUCT paint;
        if (HDC dc = BeginPaint(hwnd, &paint))
        {
            FillRect(dc, &paint.rcPaint, Theme::Brush(Theme::Colors().window));
            EndPaint(hwnd, &paint);
        }
        return 0;
    }

    case WM_SHOW_CONTEXT_MENU:
        if (view != nullptr)
        {
            view->ShowContextMenu(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        }
        return 0;

    case WM_RESTART:
        if (view != nullptr && view->m_state == State::Ready)
        {
            view->Release();
            if (++view->m_restarts > kMaxRestarts)
            {
                view->Fail(L"WebView2 keeps failing", E_FAIL);
            }
            else
            {
                view->m_state = State::Idle;
                if (!view->m_source.empty())
                {
                    view->Start();
                }
            }
        }
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete view;
        break;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void WebPreview::ShowMarkdown(std::wstring_view markdown, const std::filesystem::path& file)
{
    Show(markdown, true, file);
}

void WebPreview::ShowHtml(std::wstring_view html, const std::filesystem::path& file)
{
    Show(html, false, file);
}

void WebPreview::Show(std::wstring_view source, bool markdown, const std::filesystem::path& file)
{
    const std::filesystem::path folder = file.empty() ? std::filesystem::path() : file.parent_path();
    if (!m_web && !m_document.empty() && markdown == m_markdown && source == m_source && folder == m_folder)
    {
        return;  // keeps the scroll position and the selection
    }
    m_source.assign(source);
    m_web = false;
    m_markdown = markdown;
    m_folder = folder;
    const std::wstring name =
        !file.empty() ? file.filename().wstring() : (markdown ? L"clipboard.md" : L"clipboard.html");
    m_documentPath = L"/" + name;
    m_trail.clear();
    m_position = 0;
    ++m_generation;
    Render();

    if (m_state == State::Idle)
    {
        Start();
    }
    else if (m_state == State::Ready)
    {
        ApplyColours();
        Navigate();
    }
}

void WebPreview::ShowWebPage(std::wstring_view url)
{
    if (m_web && url == m_source)
    {
        return;
    }
    m_source.assign(url);
    m_web = true;
    m_markdown = false;
    m_folder.clear();
    m_document.clear();
    m_documentPath.clear();
    m_trail.clear();
    m_position = 0;
    ++m_generation;
    LOG_DETAILED_MESSAGE(Info, L"Web page preview", m_source);

    if (m_state == State::Idle)
    {
        Start();
    }
    else if (m_state == State::Ready)
    {
        ApplyColours();
        Navigate();
    }
}

void WebPreview::Clear()
{
    if (m_source.empty())
    {
        return;
    }
    m_web = false;
    m_trail.clear();
    m_position = 0;
    m_source.clear();
    m_document.clear();
    m_documentPath.clear();
    m_folder.clear();
    if (m_state == State::Ready)
    {
        m_browser->webView->Navigate(L"about:blank");
    }
}

void WebPreview::Render()
{
    if (!m_markdown)
    {
        m_document = ToUtf8(m_source);
        return;
    }
    MarkdownStats stats;
    const std::wstring body = MarkdownToHtml(m_source, HighlightCode, &stats);
    const Palette& colours = Theme::Colors();
    std::wstring page;
    page.reserve(body.size() + std::size(kMarkdownCss) + 512);
    page += Theme::IsDark() ? L"<!DOCTYPE html>\n<html class=\"dark\">" : L"<!DOCTYPE html>\n<html>";
    page += L"<head><meta charset=\"utf-8\"><title>";
    AppendEscaped(page, stats.title.empty() ? std::wstring_view(m_documentPath).substr(1) : stats.title);
    page += L"</title><style>";
    page += kMarkdownCss;
    page += L":root.dark, :root:not(.dark) { --bg: " + HexColour(colours.window) + L"; --fg: " +
            HexColour(colours.text) + L"; }";
    page += L"</style></head>\n<body class=\"markdown-body\">\n";
    page += body;
    page += L"</body></html>\n";
    m_document = ToUtf8(page);
}

void WebPreview::ApplyTheme()
{
    InvalidateRect(m_hwnd, nullptr, FALSE);
    ApplyColours();
    if (m_markdown && !m_document.empty())
    {
        Render();
        Reload();
    }
}

void WebPreview::ApplyColours() const
{
    if (m_state != State::Ready)
    {
        return;
    }
    // HTML is shown on white, like in a browser: a page without colours of
    // its own expects that. Pages that ask for the colour scheme get the theme's.
    ComPtr<ICoreWebView2Controller2> controller;
    if (SUCCEEDED(m_browser->controller.As(&controller)))
    {
        controller->put_DefaultBackgroundColor(WebColour(m_markdown ? Theme::Colors().window : RGB(255, 255, 255)));
    }
    ComPtr<ICoreWebView2_13> webView;
    ComPtr<ICoreWebView2Profile> profile;
    if (SUCCEEDED(m_browser->webView.As(&webView)) && SUCCEEDED(webView->get_Profile(&profile)))
    {
        profile->put_PreferredColorScheme(Theme::IsDark() ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK
                                                          : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_LIGHT);
    }
}

void WebPreview::Start()
{
    m_state = State::Starting;
    const std::wstring userData = UserDataFolder();
    std::weak_ptr<bool> alive = m_alive;
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, userData.empty() ? nullptr : userData.c_str(), nullptr,
        MakeHandler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this, alive](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT
            {
                if (alive.expired())
                {
                    return S_OK;
                }
                if (FAILED(result) || environment == nullptr)
                {
                    Fail(L"WebView2 environment could not be created", result);
                    return S_OK;
                }
                m_browser->environment = environment;
                const HRESULT created = environment->CreateCoreWebView2Controller(
                    m_hwnd, MakeHandler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                                [this, alive](HRESULT done, ICoreWebView2Controller* controller) -> HRESULT
                                {
                                    if (alive.expired())
                                    {
                                        if (controller != nullptr)
                                        {
                                            controller->Close();
                                        }
                                        return S_OK;
                                    }
                                    if (FAILED(done) || controller == nullptr)
                                    {
                                        Fail(L"WebView2 controller could not be created", done);
                                        return S_OK;
                                    }
                                    OnController(controller);
                                    return S_OK;
                                })
                                .Get());
                if (FAILED(created))
                {
                    Fail(L"WebView2 controller could not be created", created);
                }
                return S_OK;
            })
            .Get());
    if (FAILED(hr))
    {
        // HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND): no runtime installed.
        Fail(L"WebView2 runtime not available", hr);
    }
}

void WebPreview::OnController(void* created)
{
    Browser& browser = *m_browser;
    browser.controller = static_cast<ICoreWebView2Controller*>(created);
    if (FAILED(browser.controller->get_CoreWebView2(&browser.webView)) || !browser.webView)
    {
        Fail(L"WebView2 could not be created", E_FAIL);
        return;
    }
    std::weak_ptr<bool> alive = m_alive;

    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(browser.webView->get_Settings(&settings)))
    {
        browser.settings = settings;
        settings->put_IsScriptEnabled(FALSE);
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        settings->put_IsWebMessageEnabled(FALSE);
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_IsStatusBarEnabled(TRUE);  // shows where a link leads
        settings->put_IsZoomControlEnabled(TRUE);
        ComPtr<ICoreWebView2Settings3> settings3;
        if (SUCCEEDED(settings.As(&settings3)))
        {
            // No printing, reloading or find bar: ClipWatch's keys apply.
            settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
        }
    }

    EventRegistrationToken token{};

    // The page and the files next to it come from here, nothing from the disk otherwise.
    std::wstring filter = std::wstring(kOrigin) + L"/*";
    browser.webView->AddWebResourceRequestedFilter(filter.c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    browser.webView->add_WebResourceRequested(
        MakeHandler<ICoreWebView2WebResourceRequestedEventHandler>(
            [this, alive](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT
            {
                if (!alive.expired())
                {
                    Serve(args);
                }
                return S_OK;
            })
            .Get(),
        &token);

    // Only the page itself is shown; links open outside.
    browser.webView->add_NavigationStarting(
        MakeHandler<ICoreWebView2NavigationStartingEventHandler>(
            [this, alive](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT
            {
                if (alive.expired())
                {
                    return S_OK;
                }
                LPWSTR raw = nullptr;
                args->get_Uri(&raw);
                const std::wstring uri = TakeString(raw);
                if (uri == L"about:blank" || (!m_documentPath.empty() && PathOfOwnUrl(uri) == m_documentPath))
                {
                    return S_OK;
                }
                // A web page may follow its links and redirects, like a browser.
                if (m_web && (_wcsnicmp(uri.c_str(), L"https:", 6) == 0 || _wcsnicmp(uri.c_str(), L"http:", 5) == 0))
                {
                    return S_OK;
                }
                args->put_Cancel(TRUE);
                BOOL byUser = FALSE;
                args->get_IsUserInitiated(&byUser);
                if (byUser)
                {
                    OpenLink(uri);
                }
                return S_OK;
            })
            .Get(),
        &token);
    browser.webView->add_NewWindowRequested(
        MakeHandler<ICoreWebView2NewWindowRequestedEventHandler>(
            [this, alive](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT
            {
                LPWSTR raw = nullptr;
                args->get_Uri(&raw);
                const std::wstring uri = TakeString(raw);

                // A web page's popup window, such as "Continue with Google": WebView2 opens it as a
                // window of its own, with the page's session and window.opener, so signing in works.
                // In the default browser the page would never learn of it.
                if (!alive.expired() && m_web && IsPopupWindow(args, uri))
                {
                    LOG_DETAILED_MESSAGE(Info, L"Popup window of the web page", uri);
                    return S_OK;  // not handled: WebView2's own popup window
                }

                args->put_Handled(TRUE);
                BOOL byUser = FALSE;
                args->get_IsUserInitiated(&byUser);
                if (!alive.expired() && byUser)
                {
                    OpenLink(uri);
                }
                return S_OK;
            })
            .Get(),
        &token);

    // Keys with Ctrl or Alt, Esc and F keys: ClipWatch's commands first.
    browser.controller->add_AcceleratorKeyPressed(
        MakeHandler<ICoreWebView2AcceleratorKeyPressedEventHandler>(
            [this, alive](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT
            {
                COREWEBVIEW2_KEY_EVENT_KIND kind{};
                UINT key = 0;
                INT keyData = 0;
                if (alive.expired() || m_browser->accelerators == nullptr || FAILED(args->get_KeyEventKind(&kind)) ||
                    FAILED(args->get_VirtualKey(&key)) || FAILED(args->get_KeyEventLParam(&keyData)))
                {
                    return S_OK;
                }
                if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN)
                {
                    return S_OK;
                }
                // A browser's navigation keys; WebView2's own are off with its other keys.
                const bool alt = kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN && GetKeyState(VK_CONTROL) >= 0 &&
                                 GetKeyState(VK_SHIFT) >= 0;
                const bool plain = kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && GetKeyState(VK_CONTROL) >= 0 &&
                                   GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_MENU) >= 0;
                if ((alt && (key == VK_LEFT || key == VK_RIGHT)) || (plain && (key == VK_F5 || key == VK_BROWSER_BACK ||
                                                                               key == VK_BROWSER_FORWARD)))
                {
                    args->put_Handled(TRUE);
                    if (key == VK_LEFT || key == VK_BROWSER_BACK)
                    {
                        GoBack();
                    }
                    else if (key == VK_RIGHT || key == VK_BROWSER_FORWARD)
                    {
                        GoForward();
                    }
                    else
                    {
                        Reload();
                    }
                    return S_OK;
                }
                MSG message{};
                message.hwnd = m_hwnd;
                message.message = kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ? WM_KEYDOWN : WM_SYSKEYDOWN;
                message.wParam = key;
                message.lParam = keyData;
                if (TranslateAcceleratorW(GetAncestor(m_hwnd, GA_ROOT), m_browser->accelerators, &message))
                {
                    args->put_Handled(TRUE);
                }
                return S_OK;
            })
            .Get(),
        &token);

    // Its own history: WebView2's would lead back to earlier clipboard content.
    browser.webView->add_SourceChanged(
        MakeHandler<ICoreWebView2SourceChangedEventHandler>(
            [this, alive](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) -> HRESULT
            {
                LPWSTR raw = nullptr;
                if (alive.expired() || FAILED(sender->get_Source(&raw)))
                {
                    return S_OK;
                }
                const std::wstring uri = TakeString(raw);
                if (uri == L"about:blank" || m_source.empty())
                {
                    return S_OK;
                }
                if (m_position > 0 && m_trail[m_position - 1] == uri)
                {
                    --m_position;
                }
                else if (m_position + 1 < m_trail.size() && m_trail[m_position + 1] == uri)
                {
                    ++m_position;
                }
                else if (m_trail.empty() || m_trail[m_position] != uri)
                {
                    if (!m_trail.empty())
                    {
                        m_trail.resize(m_position + 1);
                    }
                    m_trail.push_back(uri);
                    m_position = m_trail.size() - 1;
                }
                Notify();
                return S_OK;
            })
            .Get(),
        &token);

    browser.controller->add_ZoomFactorChanged(
        MakeHandler<ICoreWebView2ZoomFactorChangedEventHandler>(
            [this, alive](ICoreWebView2Controller*, IUnknown*) -> HRESULT
            {
                if (!alive.expired())
                {
                    m_zoom = ZoomPercent();
                    Notify();
                }
                return S_OK;
            })
            .Get(),
        &token);

    // ClipWatch's own menu: its Copy keeps the window on what was copied from.
    ComPtr<ICoreWebView2_11> webView11;
    if (SUCCEEDED(browser.webView.As(&webView11)))
    {
        webView11->add_ContextMenuRequested(
            MakeHandler<ICoreWebView2ContextMenuRequestedEventHandler>(
                [this, alive](ICoreWebView2*, ICoreWebView2ContextMenuRequestedEventArgs* args) -> HRESULT
                {
                    args->put_Handled(TRUE);
                    POINT point{};
                    if (!alive.expired() && SUCCEEDED(args->get_Location(&point)))
                    {
                        ClientToScreen(m_hwnd, &point);
                        PostMessageW(m_hwnd, WM_SHOW_CONTEXT_MENU, 0, MAKELPARAM(point.x, point.y));
                    }
                    return S_OK;
                })
                .Get(),
            &token);
    }
    else if (settings)
    {
        settings->put_AreDefaultContextMenusEnabled(FALSE);
    }

    // Web pages get no camera, location, notifications or downloads, and stay silent.
    browser.webView->add_PermissionRequested(
        MakeHandler<ICoreWebView2PermissionRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT
            {
                args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                return S_OK;
            })
            .Get(),
        &token);
    ComPtr<ICoreWebView2_4> webView4;
    if (SUCCEEDED(browser.webView.As(&webView4)))
    {
        webView4->add_DownloadStarting(
            MakeHandler<ICoreWebView2DownloadStartingEventHandler>(
                [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT
                {
                    args->put_Cancel(TRUE);
                    return S_OK;
                })
                .Get(),
            &token);
    }
    ComPtr<ICoreWebView2_8> webView8;
    if (SUCCEEDED(browser.webView.As(&webView8)))
    {
        webView8->put_IsMuted(TRUE);
    }

    browser.webView->add_ProcessFailed(
        MakeHandler<ICoreWebView2ProcessFailedEventHandler>(
            [this, alive](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT
            {
                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                if (alive.expired() || FAILED(args->get_ProcessFailedKind(&kind)))
                {
                    return S_OK;
                }
                LOG_DETAILED_MESSAGE(Warning, L"WebView2 process failed", L"kind " + std::to_wstring(kind));
                if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED)
                {
                    // The controller is dead; replaced outside of its own event.
                    PostMessageW(m_hwnd, WM_RESTART, 0, 0);
                }
                else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                         kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE)
                {
                    Reload();
                }
                return S_OK;
            })
            .Get(),
        &token);

    m_state = State::Ready;
    LOG_MESSAGE(Info, L"WebView2 ready");
    Resize();
    browser.controller->put_IsVisible(TRUE);
    browser.controller->put_ZoomFactor(m_zoom / 100.0);
    ApplyColours();
    if (GetFocus() == m_hwnd)
    {
        browser.controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
    if (!m_source.empty())
    {
        Navigate();
    }
    Notify();
}

void WebPreview::Fail(const wchar_t* what, long hr)
{
    wchar_t code[16]{};
    swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(hr));
    LOG_DETAILED_MESSAGE(Warning, what, std::wstring(L"HRESULT ") + code);
    Release();
    m_state = State::Failed;
    Notify();
}

void WebPreview::Release()
{
    if (m_browser && m_browser->controller)
    {
        m_browser->controller->Close();
    }
    if (m_browser)
    {
        m_browser->settings.Reset();
        m_browser->webView.Reset();
        m_browser->controller.Reset();
        m_browser->environment.Reset();
    }
}

void WebPreview::Navigate()
{
    if (m_state != State::Ready || m_source.empty())
    {
        return;
    }
    // Scripts only for web pages: they need them, and they come from where
    // they belong. The setting applies from the next navigation on.
    if (m_browser->settings)
    {
        m_browser->settings->put_IsScriptEnabled(m_web ? TRUE : FALSE);
    }
    if (m_web)
    {
        m_browser->webView->Navigate(m_source.c_str());
        return;
    }
    // A new URL for each page, so it starts at the top; the query keeps
    // relative paths relative to the folder.
    const std::wstring uri = std::wstring(kOrigin) + L"/" + EncodePathSegment(std::wstring_view(m_documentPath).substr(1)) +
                             L"?" + std::to_wstring(m_generation);
    m_browser->webView->Navigate(uri.c_str());
}

void WebPreview::GoBack() const
{
    if (m_state == State::Ready && CanGoBack())
    {
        m_browser->webView->GoBack();
    }
}

void WebPreview::GoForward() const
{
    if (m_state == State::Ready && CanGoForward())
    {
        m_browser->webView->GoForward();
    }
}

void WebPreview::Reload()
{
    if (m_state == State::Ready && !m_source.empty())
    {
        m_browser->webView->Reload();  // keeps the scroll position
    }
}

void WebPreview::Serve(void* raw) const
{
    auto* args = static_cast<ICoreWebView2WebResourceRequestedEventArgs*>(raw);
    ComPtr<ICoreWebView2WebResourceRequest> request;
    LPWSTR uri = nullptr;
    if (FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&uri)))
    {
        return;
    }
    const std::wstring path = PathOfOwnUrl(TakeString(uri));
    ICoreWebView2Environment* environment = m_browser->environment.Get();
    if (environment == nullptr)
    {
        return;
    }

    ComPtr<ICoreWebView2WebResourceResponse> response;
    if (!m_documentPath.empty() && path == m_documentPath)
    {
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(m_document.data()),
                                        static_cast<UINT>(m_document.size())));
        environment->CreateWebResourceResponse(stream.Get(), 200, L"OK", kHeaders, &response);
    }
    else if (const std::filesystem::path file = LocalFile(path); !file.empty())
    {
        ComPtr<IStream> stream;
        if (SUCCEEDED(SHCreateStreamOnFileEx(file.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL,
                                             FALSE, nullptr, &stream)))
        {
            const std::wstring headers = L"Content-Type: " + ContentType(file) + L"\r\nCache-Control: no-store";
            environment->CreateWebResourceResponse(stream.Get(), 200, L"OK", headers.c_str(), &response);
        }
    }
    if (!response)
    {
        environment->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    }
    if (response)
    {
        args->put_Response(response.Get());
    }
}

std::filesystem::path WebPreview::LocalFile(const std::wstring& path) const
{
    if (m_folder.empty() || path.size() < 2 || path.find(L'\0') != std::wstring::npos)
    {
        return {};
    }
    std::wstring relative = path.substr(1);
    std::replace(relative.begin(), relative.end(), L'/', L'\\');
    std::error_code error;
    const std::filesystem::path folder = m_folder.lexically_normal();
    const std::filesystem::path file = (folder / relative).lexically_normal();
    // Inside the folder only: "..", drive letters and UNC paths stay out.
    const std::wstring base = folder.wstring();
    const std::wstring full = file.wstring();
    if (full.size() <= base.size() || _wcsnicmp(full.c_str(), base.c_str(), base.size()) != 0 ||
        (base.back() != L'\\' && full[base.size()] != L'\\') || !std::filesystem::is_regular_file(file, error))
    {
        return {};
    }
    return file;
}

void WebPreview::OpenLink(const std::wstring& uri) const
{
    if (const std::wstring path = PathOfOwnUrl(uri); !path.empty())
    {
        // A file next to the shown one, e.g. another Markdown file: in the
        // program for its type, but nothing that would run.
        const std::filesystem::path file = LocalFile(path);
        if (file.empty())
        {
            return;
        }
        if (AssocIsDangerous(file.c_str()))
        {
            const std::wstring parameters = L"/select,\"" + file.wstring() + L"\"";
            ShellExecuteW(m_hwnd, nullptr, L"explorer.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL);
        }
        else
        {
            ShellExecuteW(m_hwnd, nullptr, file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    if (_wcsnicmp(uri.c_str(), L"https:", 6) == 0 || _wcsnicmp(uri.c_str(), L"http:", 5) == 0 ||
        _wcsnicmp(uri.c_str(), L"mailto:", 7) == 0)
    {
        LOG_DETAILED_MESSAGE(Info, L"Link opened", uri);
        ShellExecuteW(m_hwnd, nullptr, uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void WebPreview::ShowContextMenu(POINT screen) const
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    AppendMenuW(menu, MF_STRING, IDM_COPY, L"&Copy\tCtrl+C");
    AppendMenuW(menu, MF_STRING, IDM_SELECT_ALL, L"Select &all\tCtrl+A");
    HWND root = GetAncestor(m_hwnd, GA_ROOT);
    const UINT command = static_cast<UINT>(
        TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, screen.x, screen.y, 0, m_hwnd, nullptr));
    DestroyMenu(menu);
    if (command != 0)
    {
        SendMessageW(root, WM_COMMAND, MAKEWPARAM(command, 0), 0);
    }
}

bool WebPreview::Contains(HWND hwnd) const noexcept
{
    return hwnd != nullptr && (hwnd == m_hwnd || IsChild(m_hwnd, hwnd));
}

void WebPreview::Focus() const
{
    SetFocus(m_hwnd);  // passed on to the page by WM_SETFOCUS
}

void WebPreview::CopySelection(CopyHandler handler) const
{
    if (m_state != State::Ready || !handler)
    {
        return;
    }
    // Images and links: file URLs for the folder's files, so Word finds them.
    std::wstring folderUrl;
    if (!m_folder.empty())
    {
        wchar_t url[2084]{};
        DWORD length = static_cast<DWORD>(std::size(url));
        std::wstring folder = m_folder.wstring();
        if (folder.back() != L'\\')
        {
            folder += L'\\';
        }
        if (SUCCEEDED(UrlCreateFromPathW(folder.c_str(), url, &length, 0)))
        {
            folderUrl = url;
        }
    }
    std::weak_ptr<bool> alive = m_alive;
    m_browser->webView->ExecuteScript(
        kCopyScript,
        MakeHandler<ICoreWebView2ExecuteScriptCompletedHandler>(
            [alive, handler = std::move(handler), folderUrl](HRESULT result, LPCWSTR json) -> HRESULT
            {
                if (alive.expired() || FAILED(result) || json == nullptr)
                {
                    return S_OK;
                }
                const Json::ParseResult parsed = Json::Parse(ToUtf8(json));
                const Json::Value* text = parsed.ok ? parsed.value.Find("text") : nullptr;
                const Json::Value* html = parsed.ok ? parsed.value.Find("html") : nullptr;
                if (text == nullptr || text->AsString() == nullptr)
                {
                    return S_OK;
                }
                std::wstring plain;
                for (const wchar_t c : FromUtf8(*text->AsString()))
                {
                    if (c == L'\n' && (plain.empty() || plain.back() != L'\r'))
                    {
                        plain += L'\r';
                    }
                    plain += c;
                }
                std::wstring fragment = html != nullptr && html->AsString() != nullptr ? FromUtf8(*html->AsString())
                                                                                         : std::wstring();
                const std::wstring own = std::wstring(kOrigin) + L"/";
                for (std::size_t at = folderUrl.empty() ? std::wstring::npos : fragment.find(own);
                     at != std::wstring::npos;
                     at = fragment.find(own, at + folderUrl.size()))
                {
                    fragment.replace(at, own.size(), folderUrl);
                }
                handler(std::move(plain), std::move(fragment));
                return S_OK;
            })
            .Get());
}

void WebPreview::SelectAll() const
{
    if (m_state == State::Ready)
    {
        m_browser->webView->ExecuteScript(L"getSelection().selectAllChildren(document.body)", nullptr);
    }
}

int WebPreview::ZoomPercent() const
{
    double factor = 0;
    if (m_state == State::Ready && SUCCEEDED(m_browser->controller->get_ZoomFactor(&factor)) && factor > 0)
    {
        return static_cast<int>(std::lround(factor * 100));
    }
    return m_zoom;
}

void WebPreview::SetZoom(int percent)
{
    m_zoom = std::clamp(percent, kMinZoom, kMaxZoom);
    if (m_state == State::Ready)
    {
        m_browser->controller->put_ZoomFactor(m_zoom / 100.0);
    }
    Notify();
}

void WebPreview::Resize() const
{
    if (m_state == State::Ready && m_browser->controller)
    {
        RECT bounds{};
        GetClientRect(m_hwnd, &bounds);
        m_browser->controller->put_Bounds(bounds);
    }
}

void WebPreview::Notify() const
{
    PostMessageW(GetParent(m_hwnd), WM_WEB_PREVIEW_CHANGED, reinterpret_cast<WPARAM>(m_hwnd), 0);
}
