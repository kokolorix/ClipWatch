/**
 * @file TranslationWindow.h
 * @brief Tool window that shows a translation by Claude beside the text it translates.
 *
 * Opened from a MainWindow with Edit > Translate with Claude (Ctrl+Shift+T,
 * also in the context menu of the text) in a DockPane (DockPane.h), docked
 * on the right at first, so original and translation are side by side;
 * like the XPath filter it can be docked to any edge or float. Each
 * MainWindow has at most one.
 *
 * - At the top the target language, a combo box with common languages that
 *   takes any other as typed ("Deutsch", "English", "Swiss German", ...).
 *   The choice is kept (TranslationSettings::language) and used for every
 *   translation until it is changed; changing it translates the same text
 *   again. Then "Translate" (again, with what is selected now) or "Stop"
 *   while a translation runs, and "Claude settings" for the API key and the
 *   model (ClaudeApi::ShowSettingsDialog).
 * - Below a status line: what was translated, the progress, or the error.
 * - The rest is a read-only CodeWindow with the translation; it fills while
 *   Claude writes (streamed, see ClaudeApi.h). The main window stays usable.
 *
 * What is translated: the selection of the main window's text, or the whole
 * text if nothing is selected. Without text, a copied image: Claude reads the
 * text in it and translates that (TranslateImage); the translation does not
 * scroll with the image.
 *
 * Scrolling is synchronized both ways: Claude is asked to keep the lines,
 * so line n of the translation translates line n of the original (of the
 * selection, from the line it starts in). Scrolling either one scrolls the
 * other to the same line, also inside wrapped lines. If the line counts
 * differ after all, the lines are mapped proportionally. The selection
 * follows the same way: lines selected on one side select the matching
 * lines on the other, a caret puts the caret on the matching line. Once the
 * main window shows another text (CodeWindow::ContentVersion), the
 * translation stops following it, and the status line says so. Long lines
 * wrap as in the main window (SetWordWrap).
 *
 * Copying (Ctrl+C) copies the selected translation, or all of it, as the
 * filter does. Ctrl+W closes the translation.
 */

#pragma once

#include "FilterWindow.h"
#include "WindowState.h"
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

class CodeWindow;
struct ClaudeTranslationEvent;

/// Sent to the MainWindow when its translation closes; @c wParam is the translation's handle.
constexpr UINT WM_TRANSLATION_CLOSED = WM_APP + 61;

/// Sent to the MainWindow when the user scrolled the translation; it scrolls its text to TranslationWindow::SourceTopLine.
constexpr UINT WM_TRANSLATION_SCROLLED = WM_APP + 62;

/// Sent to the MainWindow when the user selected in the translation; it selects TranslationWindow::SourceSelection.
constexpr UINT WM_TRANSLATION_SELECTED = WM_APP + 63;

/**
 * @brief The translation window; owned by its window handle.
 */
class TranslationWindow
{
public:
    /// @brief Registers the window class; call once at startup.
    static bool Register(HINSTANCE instance);

    /**
     * @brief Creates the translation as a child of @p parent, its DockPane.
     *
     * @param parent  The pane it is shown in.
     * @param main    The MainWindow whose text is translated; gets WM_TRANSLATION_CLOSED and WM_TRANSLATION_SCROLLED.
     * @param options Word wrap, minimap and zoom of the view, as in the main window.
     * @return The window, or @c nullptr on failure.
     */
    static HWND Create(HWND parent, HWND main, const FilterViewOptions& options);

    /// @brief Where the last translation pane was; read from the settings the first time.
    [[nodiscard]] static DockState Dock();

    /// @brief Keeps @p state for the next translation pane and saves it.
    static void SaveDock(const DockState& state);

    /**
     * @brief The settings dialog (API key, model); a changed model is kept.
     * @return @c true if OK was pressed.
     */
    static bool ShowSettings(HWND owner);

    /// @brief After ShowSettings: the hint in the status line follows the key.
    void OnSettingsChanged();

    /// @brief The object behind a translation window handle, or @c nullptr.
    [[nodiscard]] static TranslationWindow* From(HWND hwnd) noexcept;

    /**
     * @brief Translates @p text into the chosen language; a translation still running is stopped.
     *
     * @param text      What to translate.
     * @param firstLine The line of the main window's text @p text starts in, for the scrolling.
     * @param version   CodeWindow::ContentVersion of the main window's text; while it is the same, the
     *                  two scroll and select together. 0: they do not (no code view).
     * @param what      Says what is translated, e.g. "the selection (12 lines)".
     */
    void Translate(const std::wstring& text, std::size_t firstLine, unsigned version, const std::wstring& what);

    /**
     * @brief Translates the text in an image into the chosen language; a translation still running is stopped.
     *
     * @param png  The image as PNG, at most a few MB (the API takes 5 MB per image).
     * @param what Says what is translated, e.g. "the image (800 x 600)".
     */
    void TranslateImage(std::shared_ptr<const std::vector<std::uint8_t>> png, const std::wstring& what);

    /// @brief The CodeWindow::ContentVersion of the main window's text translated last; 0 if none.
    [[nodiscard]] unsigned SourceVersion() const noexcept { return m_sourceVersion; }

    /// @brief The main window's text has @p version now (0: none shown): they go together only while it is the source.
    void SetMainVersion(unsigned version);

    /**
     * @brief The selection of the main window's text spans @p first to @p last: the matching lines are selected here.
     * @param caretOnly Only a caret there: the caret goes to the start of the matching line.
     */
    void FollowSourceSelection(std::size_t first, std::size_t last, bool caretOnly);

    /**
     * @brief The lines of the main window's text that match the selection here.
     * @return @c false if there is nothing to select there (not together, or outside the translated lines).
     */
    [[nodiscard]] bool SourceSelection(std::size_t& first, std::size_t& last, bool& caretOnly) const;

    /// @brief The main window's text scrolled to @p topLine (CodeWindow::TopLine): the translation follows.
    void FollowSource(double topLine);

    /// @brief Where the main window's text should be for the translation's position; negative if it should not follow.
    [[nodiscard]] double SourceTopLine() const;

    /**
     * @brief Wraps long lines or not, as the main window's text does (View > Word wrap, Alt+Z).
     *
     * The position is taken from the source again, since wrapping moves the lines.
     */
    void SetWordWrap(bool wrap);

    /// @brief Carries out a menu command or shortcut meant for the translation; @c false if it is the main window's.
    bool HandleCommand(int id);

    void ApplyTheme();

    /// @brief Puts the keyboard focus into the translation.
    void Focus() const;

private:
    TranslationWindow(HWND hwnd, HWND main) noexcept : m_hwnd(hwnd), m_main(main) {}

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK LanguageEditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                             UINT_PTR id, DWORD_PTR data);

    bool OnCreate(const FilterViewOptions& options);
    void OnDestroy();
    void OnCommand(int id, int code, HWND control);
    void CreateControls();
    void Layout();
    void UpdateTitle();
    void UpdateButtons();
    void SetStatus(std::wstring text, bool error);

    /// @brief Starts the request for m_text in the chosen language.
    void Start();
    void Stop();
    void OnEvent(unsigned generation, const ClaudeTranslationEvent& event);

    /// @brief Shows m_translation and puts it where the source is.
    void Refresh();

    /// @brief The language in the combo box; if it differs from the kept one, keeps it and translates again.
    void TakeLanguage();
    [[nodiscard]] std::wstring LanguageText() const;
    void CopySelection();

    /// @brief @c true if there is a text or an image to translate (again).
    [[nodiscard]] bool HasSource() const noexcept { return !m_text.empty() || m_image != nullptr; }

    /// @brief @c true if the two scroll together: the source is known and still shown.
    [[nodiscard]] bool Synchronized() const noexcept;

    /// @brief The translation's line for a line of the source text, and back.
    [[nodiscard]] double TranslationLine(double sourceLine) const;
    [[nodiscard]] double SourceLine(double translationLine) const;

    HWND        m_hwnd = nullptr;
    HWND        m_main = nullptr;
    HWND        m_label = nullptr;
    HWND        m_language = nullptr;   ///< Combo box with edit field.
    HWND        m_translate = nullptr;  ///< "Translate", "Stop" while running.
    HWND        m_settings = nullptr;   ///< "Claude settings".
    HWND        m_status = nullptr;
    HWND        m_codeWindow = nullptr;
    CodeWindow* m_code = nullptr;
    HFONT       m_font = nullptr;

    std::wstring m_text;            ///< What was translated last.
    std::shared_ptr<const std::vector<std::uint8_t>> m_image;  ///< Or the PNG whose text was translated.
    std::wstring m_what;            ///< Its description for the status line.
    unsigned     m_sourceVersion = 0;  ///< ContentVersion of the main window's text it was taken from; 0: not together.
    bool         m_sourceShown = false;  ///< The main window still shows that text.
    std::wstring m_doneStatus;      ///< The status line of the finished translation, shown again when the text is back.
    std::pair<sptr_t, sptr_t> m_setSelection{ -1, -1 };  ///< Selection as FollowSourceSelection set it; its notice is not the user's.
    std::size_t  m_firstLine = 0;   ///< Line of the main window's text m_text starts in.
    std::size_t  m_textLines = 1;   ///< Lines of m_text.
    std::wstring m_translation;     ///< As far as it came.
    std::wstring m_targetLanguage;  ///< The language of m_translation.
    std::wstring m_sourceLanguage;  ///< The language Claude found the text to be in; empty until it said.
    bool         m_running = false;
    bool         m_dirty = false;   ///< m_translation has text the view does not show yet.
    bool         m_statusError = false;
    unsigned     m_generation = 0;
    std::stop_source m_stop;
    ULONGLONG    m_started = 0;     ///< GetTickCount64 at the start.

    double       m_sourceTop = 0;   ///< The source's TopLine, as last reported.
    double       m_setTop = -1;     ///< TopLine of the view as set by FollowSource; its scroll notice is not the user's.
};
