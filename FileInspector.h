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
 *   for ZIP archives (also docx, xlsx, jar, ...) the tree of folders and files,
 *   all viewable shell properties and a hex dump of the first bytes.
 * - Folders: path, timestamps, attributes, the number of entries, the total
 *   size and the tree of subfolders and files (links are not followed).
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
    const wchar_t* source = L"CF_HDROP";       ///< Format the list came from, for the log.

    /// Entries without a local file, as they were on the clipboard: Visual
    /// Studio projrefs without a path (a project relative to the solution, a
    /// virtual folder), or VS Code URIs of remote or deleted files.
    std::vector<std::wstring> unresolved;

    /// @brief Returns @c true if the clipboard holds no files.
    [[nodiscard]] bool Empty() const noexcept { return paths.empty(); }
};

/**
 * @brief Returns @c true if the clipboard offers a file list that
 *        GetClipboardFiles reads; does not open the clipboard.
 */
[[nodiscard]] bool ClipboardHasFiles() noexcept;

/**
 * @brief Reads the file list from the clipboard, which must already be open.
 *
 * Explorer's @c CF_HDROP is preferred. Without it, the formats Visual
 * Studio's Solution Explorer puts there are read: CF_VSREFPROJECTITEMS and
 * CF_VSSTGPROJECTITEMS for files, CF_VSREFPROJECTS and CF_VSSTGPROJECTS for
 * whole projects. They hold a @c DROPFILES list of projrefs,
 * "{project GUID}|project file|item"; the last part that is an absolute
 * path of an existing file or folder is taken. Finally VS Code's Explorer
 * format "code/file-list" (and "text/uri-list"): UTF-8 text with one
 * file:// URI per line.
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
