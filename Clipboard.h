/**
 * @file Clipboard.h
 * @brief Reading and writing the clipboard, and diagnostics for the log.
 */

#pragma once

#include "ClipboardImage.h"
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Retrieves the text content of the clipboard, which must be open.
 *
 * @return The @c CF_UNICODETEXT data, or an empty string if unavailable.
 */
[[nodiscard]] std::wstring GetClipboardTextContent();

/**
 * @brief The "Rich Text Format" data of the clipboard, which must be open.
 *
 * Word, WordPad, Outlook and also Visual Studio (for copied code) put it
 * there next to the plain text.
 *
 * @return The RTF without the terminating zeros, or empty if unavailable.
 */
[[nodiscard]] std::vector<std::uint8_t> GetClipboardRtf();

/**
 * @brief Text an application put on the clipboard only in a format of its own.
 */
struct ClipboardCustomText
{
    std::wstring text;    ///< The decoded text; empty if none was found.
    std::wstring format;  ///< Name and id of the format, e.g. "MyApp_Config (50519)".
};

/**
 * @brief Reads text from a registered clipboard format, which must be open.
 *
 * Some applications (configuration tools, Delphi programs ...) copy JSON,
 * XML or the like only in a format they registered themselves, without
 * @c CF_UNICODETEXT. Only looked at when the clipboard holds no standard
 * format besides @c CF_LOCALE, so text, images and files of ordinary
 * applications are never shadowed. The first registered format whose data
 * decodes as text (UTF-16 or UTF-8 with or without BOM, otherwise the ANSI
 * code page) without control characters wins.
 *
 * @return The text and its format, or empty if no such format is there.
 */
[[nodiscard]] ClipboardCustomText GetClipboardCustomText();

/**
 * @brief Names of all formats on the clipboard, which must be open.
 *
 * Only for the log: when an application's content is not shown, this tells
 * what it actually put there. Does not render delayed formats.
 *
 * @return Comma separated list, e.g. "PNG (49xxx), CF_BITMAP (2)".
 */
[[nodiscard]] std::wstring ListClipboardFormats();

/**
 * @brief Names the process that currently keeps the clipboard open.
 *
 * @return E.g. "ShareX.exe (PID 1234)", or a note that nobody holds it.
 */
[[nodiscard]] std::wstring DescribeClipboardBlocker();

/**
 * @brief Replaces the clipboard content with text, an image or both.
 *
 * Text goes on as @c CF_UNICODETEXT, the image as a 24 bpp @c CF_DIB;
 * Windows synthesizes the other text and bitmap formats. Opening the
 * clipboard is retried briefly, since another application may hold it.
 *
 * @param hWnd  Window that becomes the clipboard owner.
 * @param text  Text to place; ignored when empty.
 * @param image Image to place; may be @c nullptr or empty.
 * @param html  The same as an HTML fragment, placed as "HTML Format" for
 *              Word, Outlook and the like; ignored when empty.
 * @return @c true if everything requested was placed.
 */
bool SetClipboardContent(HWND hWnd, std::wstring_view text, const ClipboardImage* image,
                         std::wstring_view html = {});

/**
 * @brief Places Unicode text on the clipboard.
 *
 * @param hWnd Handle to the window requesting clipboard access.
 * @param text The text to place on the clipboard.
 * @return @c true on success; otherwise @c false.
 */
bool SetClipboardTextContent(HWND hWnd, std::wstring_view text);

/**
 * @brief Clipboard content in the form it can be written to a file.
 *
 * A copy, so the clipboard does not have to stay open while the user picks
 * a file name.
 */
struct ClipboardFileContent
{
    std::wstring           text;    ///< @c CF_UNICODETEXT; empty if none.
    std::vector<std::byte> png;     ///< The "PNG" / "image/png" data as the source stored it.
    std::vector<std::byte> bitmap;  ///< @c CF_DIB as a complete .bmp file.
    std::vector<std::uint8_t> rtf;  ///< "Rich Text Format", see GetClipboardRtf.

    /// @brief Returns @c true if nothing can be saved.
    [[nodiscard]] bool Empty() const noexcept
    {
        return text.empty() && png.empty() && bitmap.empty() && rtf.empty();
    }
};

/**
 * @brief Copies the savable content of the clipboard, which must be open.
 *
 * @return Text, PNG and bitmap data, each empty if unavailable.
 */
[[nodiscard]] ClipboardFileContent GetClipboardFileContent();

/**
 * @brief Puts files on the clipboard the way Explorer's Copy does.
 *
 * The formats come from the shell's own data object for the items
 * (@c CF_HDROP, "Shell IDList Array", "FileNameW", ...), plus
 * "Preferred DropEffect" = @c DROPEFFECT_COPY, so pasting in Explorer
 * copies rather than moves. If the shell cannot provide a data object, a
 * plain @c CF_HDROP is placed instead. COM must be initialized.
 *
 * @param hWnd  Window that becomes the clipboard owner.
 * @param paths Absolute paths of existing files or folders.
 * @return @c true if the files were placed.
 */
bool SetClipboardFiles(HWND hWnd, std::span<const std::filesystem::path> paths);
