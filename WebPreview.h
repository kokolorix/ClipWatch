/**
 * @file WebPreview.h
 * @brief Shows Markdown and HTML as a web page, with WebView2.
 *
 * The page is what a browser shows: text that wraps and can be selected and
 * copied, images, tables, links, HTML blocks. Markdown becomes HTML
 * (Markdown.h) styled like on GitHub, in the light or dark theme; HTML is
 * shown as it is. Scripts do not run, so HTML from the clipboard can do no
 * more than a picture.
 *
 * The document is served from memory under a made-up host. Relative paths in
 * it, such as a README's logo, are read from the folder of the file shown;
 * clipboard text has no folder, so only web images and data URLs show there.
 * Clicked links open in the default browser, links to local files in the
 * program for their type.
 *
 * A web address can be shown too (ShowWebPage): then the page is loaded
 * from the web, with scripts, but muted and without downloads or
 * permissions. MainWindow does that only when the user asked for it.
 *
 * WebView2 is the Edge runtime that Windows 10 and 11 bring along; the
 * loader is linked statically, so ClipWatch stays a single file. The
 * runtime starts when the first page is shown, asynchronously; until then
 * the window shows the background colour. If the runtime is missing, the
 * view reports @c State::Failed and MainWindow shows the source instead.
 *
 * The view is a child of the MainWindow and posts it WM_WEB_PREVIEW_CHANGED
 * when its state or zoom changes. Keys the page does not use itself, such as
 * Ctrl+C or Ctrl+Shift+F, go through the accelerator table of the main
 * window, like everywhere else in ClipWatch.
 */

#pragma once

#include <windows.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/// @brief Posted to the parent when the state or the zoom of the view changed; wParam is the view's window.
constexpr UINT WM_WEB_PREVIEW_CHANGED = WM_APP + 24;

/**
 * @brief The web view; owned by its window handle.
 */
class WebPreview
{
public:
    enum class State
    {
        Idle,      ///< Nothing shown yet; the runtime is not started.
        Starting,  ///< The runtime starts.
        Ready,
        Failed     ///< No WebView2 runtime, or it could not start.
    };

    /// @brief Receives the copied selection: plain text with CRLF line ends and an HTML fragment.
    using CopyHandler = std::function<void(std::wstring text, std::wstring html)>;

    /**
     * @brief Creates the view, hidden. The runtime starts with the first page.
     *
     * @return The window, or @c nullptr if it could not be created.
     */
    static HWND Create(HWND parent, int id, HINSTANCE instance);

    /// @brief The view behind a window made by Create; @c nullptr for others.
    [[nodiscard]] static WebPreview* From(HWND hwnd) noexcept;

    /**
     * @brief Shows Markdown; does nothing if it is the page shown already.
     *
     * @param file The file the text comes from, whose folder relative paths
     *             are read from; empty for clipboard text.
     */
    void ShowMarkdown(std::wstring_view markdown, const std::filesystem::path& file);

    /// @brief Shows an HTML document or fragment as it is, without scripts; see ShowMarkdown.
    void ShowHtml(std::wstring_view html, const std::filesystem::path& file);

    /**
     * @brief Loads a web page, with scripts, like a browser; silent, without
     *        downloads or permissions. Does nothing if it is the page shown already.
     *
     * Links on the page are followed in the view; new windows open in the
     * default browser.
     */
    void ShowWebPage(std::wstring_view url);

    /// @brief Empties the view and forgets its page.
    void Clear();

    /// @brief Follows the current theme: the Markdown style and the colour scheme of HTML pages.
    void ApplyTheme();

    [[nodiscard]] State GetState() const noexcept { return m_state; }

    /// @brief @c false once the runtime failed; the source is shown instead then.
    [[nodiscard]] bool Available() const noexcept { return m_state != State::Failed; }

    [[nodiscard]] HWND Handle() const noexcept { return m_hwnd; }

    /// @brief @c true for the view and the browser windows inside it.
    [[nodiscard]] bool Contains(HWND hwnd) const noexcept;

    void Focus() const;

    /**
     * @brief Copies the selection, asynchronously.
     *
     * @p handler is called on this thread once the page answered, and not
     * at all if nothing is selected.
     */
    void CopySelection(CopyHandler handler) const;

    void SelectAll() const;

    /// @brief Zoom in percent (100 is normal size).
    [[nodiscard]] int ZoomPercent() const;

    /// @brief Sets the zoom, clamped to kMinZoom ... kMaxZoom.
    void SetZoom(int percent);

    /**
     * @brief Back and forward within what was reached from the content
     *        shown: links followed, anchors jumped to. A new clipboard
     *        content starts a new history, so Back never leads to old content.
     */
    /// @brief The address of the web page shown now, after the links followed; empty for none.
    [[nodiscard]] std::wstring CurrentAddress() const
    {
        return m_web && m_position < m_trail.size() ? m_trail[m_position] : std::wstring();
    }

    [[nodiscard]] bool CanGoBack() const noexcept { return m_position > 0; }
    [[nodiscard]] bool CanGoForward() const noexcept { return m_position + 1 < m_trail.size(); }
    void GoBack() const;
    void GoForward() const;

    /// @brief Loads the page anew; a web page from the web, Markdown and HTML with their images.
    void Reload();

    static constexpr int kMinZoom = 25;
    static constexpr int kMaxZoom = 500;

    ~WebPreview();
    WebPreview(const WebPreview&) = delete;
    WebPreview& operator=(const WebPreview&) = delete;

private:
    struct Browser;  ///< The WebView2 objects, kept out of this header.

    explicit WebPreview(HWND hwnd);

    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    void Show(std::wstring_view source, bool markdown, const std::filesystem::path& file);

    /// @brief Writes m_document for the source and the current theme.
    void Render();

    void Start();
    void OnController(void* controller);  ///< ICoreWebView2Controller*, kept out of this header.
    void Fail(const wchar_t* what, long hr);
    void Release();
    void Navigate();
    void ApplyColours() const;
    void Resize() const;
    void Notify() const;
    void ShowContextMenu(POINT screen) const;
    void OpenLink(const std::wstring& uri) const;

    /// @brief The file behind a URL of the made-up host; empty if it is none or outside the folder.
    [[nodiscard]] std::filesystem::path LocalFile(const std::wstring& path) const;

    /// @brief Answers a request for the page or a file next to it.
    void Serve(void* args) const;  ///< ICoreWebView2WebResourceRequestedEventArgs*

    HWND                     m_hwnd = nullptr;
    State                    m_state = State::Idle;
    std::unique_ptr<Browser> m_browser;
    std::shared_ptr<bool>    m_alive;            ///< Expires with the view; callbacks check it.
    std::wstring             m_source;           ///< Markdown or HTML shown.
    bool                     m_markdown = false; ///< m_source is Markdown.
    bool                     m_web = false;      ///< m_source is the address of a web page.
    std::filesystem::path    m_folder;           ///< Folder relative paths are read from; empty for none.
    std::string              m_document;         ///< The page served, UTF-8.
    std::wstring             m_documentPath;     ///< Its path below the made-up host, e.g. "/README.md".
    unsigned                 m_generation = 0;   ///< Counts pages, so a new page is a new URL.
    int                      m_zoom = 100;       ///< Zoom to apply once the runtime is ready.
    int                      m_restarts = 0;     ///< Browser processes that ended unexpectedly.
    std::vector<std::wstring> m_trail;           ///< Addresses visited since the content was shown.
    std::size_t              m_position = 0;     ///< The one shown, in m_trail.
};
