/**
 * @file Clipboard.h
 * @brief Reading and writing the clipboard, and diagnostics for the log.
 */

#pragma once

#include "ClipboardImage.h"
#include <windows.h>
#include <string>
#include <string_view>

/**
 * @brief Retrieves the text content of the clipboard, which must be open.
 *
 * @return The @c CF_UNICODETEXT data, or an empty string if unavailable.
 */
[[nodiscard]] std::wstring GetClipboardTextContent();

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
 * @return @c true if everything requested was placed.
 */
bool SetClipboardContent(HWND hWnd, std::wstring_view text, const ClipboardImage* image);

/**
 * @brief Places Unicode text on the clipboard.
 *
 * @param hWnd Handle to the window requesting clipboard access.
 * @param text The text to place on the clipboard.
 * @return @c true on success; otherwise @c false.
 */
bool SetClipboardTextContent(HWND hWnd, std::wstring_view text);
