/**
 * @file FileInspector.h
 * @brief Describes files copied to the clipboard, e.g. in Explorer.
 *
 * Explorer puts copied or cut files on the clipboard as @c CF_HDROP, a list
 * of paths. For each of them the inspector produces content blocks:
 *
 * - Image files (anything an installed WIC codec decodes): the picture,
 *   plus dimensions, pixel format, codec and resolution.
 * - Text files (detected by content, not by extension): the text, plus
 *   encoding and line endings. Long files are shown in part.
 * - Everything else: path, shell type, timestamps, attributes, the format
 *   recognized from the file signature (with details for executables,
 *   ELF, ZIP based formats, WAV and MP4/HEIF containers), version resources,
 *   all viewable shell properties and a hex dump of the first bytes.
 * - Folders: path, timestamps, attributes and the number of entries.
 */

#pragma once

#include "ContentView.h"
#include <windows.h>
#include <filesystem>
#include <stop_token>
#include <vector>

/**
 * @brief Files currently on the clipboard.
 */
struct ClipboardFiles
{
    std::vector<std::filesystem::path> paths;  ///< Files and folders, in clipboard order.
    bool cut = false;                          ///< @c true if they were cut rather than copied.

    /// @brief Returns @c true if the clipboard holds no files.
    [[nodiscard]] bool Empty() const noexcept { return paths.empty(); }
};

/**
 * @brief Reads the @c CF_HDROP file list from the clipboard, which must
 *        already be open.
 *
 * Quick enough for the UI thread: only the paths are read, the files are not
 * touched.
 *
 * @return The files, empty if the clipboard holds none.
 */
[[nodiscard]] ClipboardFiles GetClipboardFiles();

/**
 * @brief Inspects files and turns the findings into content blocks.
 *
 * Reads the files, so it belongs on a worker thread; COM must be initialized
 * there (apartment threaded, for the shell property handlers). The first
 * twenty files are described in detail, any further ones only by path.
 *
 * @param files      Files to inspect.
 * @param background Colour transparent image areas are blended with.
 * @param stop       Aborts the inspection between files and in long loops;
 *                   the partial result is returned.
 * @return The blocks to display.
 */
[[nodiscard]] std::vector<ContentBlock> InspectFiles(const ClipboardFiles& files, COLORREF background,
                                                     std::stop_token stop);
