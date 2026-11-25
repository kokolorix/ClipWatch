/**
 * @file ClaudeApi.h
 * @brief Translation with the Claude Messages API: the API key and the streamed request.
 *
 * The API key comes from the Anthropic Console (console.anthropic.com) and
 * is billed by use, separately from a claude.ai subscription. It is kept in
 * the Windows Credential Manager as a generic credential of the user
 * ("ClipWatch/Anthropic API key", see Control Panel > Credential Manager >
 * Windows Credentials), never in the settings file. Without a stored key,
 * the environment variable @c ANTHROPIC_API_KEY is used if it is set.
 *
 * A translation runs on a thread of its own: WinHTTP posts
 * @c POST https://api.anthropic.com/v1/messages with @c "stream": true and
 * the text arrives piece by piece (server-sent events). Each piece, the end
 * and any error are posted to the window that asked, as
 * WM_CLAUDE_TRANSLATION with a ClaudeTranslationEvent. Stopping the token
 * closes the request, which ends a read that is waiting.
 *
 * Instead of a text, a PNG image can be sent: Claude reads the text in it
 * and translates that, line by line as it appears in the image.
 */

#pragma once

#include <windows.h>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

/// Posted to the window of a translation; @c wParam is its generation, @c lParam a ClaudeTranslationEvent the receiver deletes.
constexpr UINT WM_CLAUDE_TRANSLATION = WM_APP + 60;

/// What a WM_CLAUDE_TRANSLATION reports.
struct ClaudeTranslationEvent
{
    enum class Kind
    {
        Text,   ///< The next piece of the translation, in @c text.
        Done,   ///< Finished; @c text is empty, or says why the text is incomplete (length limit).
        Error,  ///< Failed; @c text says why. Nothing follows.
        Source, ///< The language Claude found the text to be in, in English, e.g. "Ukrainian"; comes before the text.
    };
    Kind kind = Kind::Text;
    std::wstring text;
};

/// What to translate how.
struct ClaudeTranslationRequest
{
    std::wstring text;      ///< The source text; empty if @c image is set.
    std::shared_ptr<const std::vector<std::uint8_t>> image;  ///< Or a PNG whose text is translated.
    std::wstring language;  ///< Target language as the user wrote it, e.g. "Deutsch", "English", "Japanese".
    std::wstring model;     ///< Model id, e.g. "claude-opus-5-5".
};

namespace ClaudeApi
{
    /// @brief The stored API key, else @c ANTHROPIC_API_KEY, else empty.
    [[nodiscard]] std::wstring ApiKey();

    /// @brief @c true if a key is stored in the Credential Manager (not only in the environment).
    [[nodiscard]] bool HasStoredApiKey();

    /// @brief Stores @p key in the Credential Manager; an empty key deletes it. @return @c true on success.
    bool StoreApiKey(const std::wstring& key);

    /**
     * @brief Starts a translation on a thread of its own.
     *
     * @param target     Gets the WM_CLAUDE_TRANSLATION messages.
     * @param generation Passed back in @c wParam, to tell an old request's messages from the current one's.
     * @param request    Text, language, model.
     * @param stop       Ends the request; nothing is posted after it was stopped.
     */
    void StartTranslation(HWND target, unsigned generation, ClaudeTranslationRequest request, std::stop_token stop);

    /**
     * @brief The settings dialog: API key and model.
     *
     * @param parent Owner of the dialog.
     * @param model  In: the model shown; out: the model chosen.
     * @return @c true if OK was pressed and the key could be stored.
     */
    bool ShowSettingsDialog(HWND parent, std::wstring& model);
}
