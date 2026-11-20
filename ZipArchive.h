/**
 * @file ZipArchive.h
 * @brief Reads ZIP archives: the list of entries and the content of one entry.
 *
 * Used by the explorer (ExplorerWindow.h) to show archives as folders, to
 * search in their entries and to hand an entry to the main window as if it
 * had been copied in Explorer: it is extracted into a temporary folder
 * first (ExtractToTemp).
 *
 * Supported are the methods "stored" (0) and "deflated" (8), ZIP64 sizes
 * and offsets, and data in front of the archive (self-extracting stubs).
 * Encrypted entries and other methods (bzip2, LZMA, ...) are listed, but
 * their content cannot be read. The decompressor is a small inflate after
 * RFC 1951, so the project needs no zlib.
 *
 * Only standard C++ in the reading code; it is used on worker threads.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace Zip
{
    /// @brief One entry of the central directory.
    struct Entry
    {
        std::wstring  name;              ///< Path inside the archive, '/' separated; folders end with '/'.
        std::uint64_t size = 0;          ///< Uncompressed size.
        std::uint64_t packed = 0;        ///< Compressed size.
        std::uint64_t localHeader = 0;   ///< Offset of the local header in the file.
        std::uint32_t crc = 0;           ///< CRC-32 of the uncompressed data.
        std::uint16_t method = 0;        ///< 0 stored, 8 deflated, others not supported.
        std::uint16_t dosTime = 0;       ///< Modification time, MS-DOS format.
        std::uint16_t dosDate = 0;       ///< Modification date, MS-DOS format.
        bool          encrypted = false;

        /// @brief @c true for a folder entry (name ends with '/').
        [[nodiscard]] bool Directory() const noexcept { return !name.empty() && name.back() == L'/'; }

        /// @brief @c true if Read can decompress it.
        [[nodiscard]] bool Readable() const noexcept { return !encrypted && (method == 0 || method == 8); }
    };

    /// @brief The central directory of an archive.
    struct Directory
    {
        std::vector<Entry> entries;   ///< In the order of the archive.
        std::uint64_t      offset = 0;  ///< Added to the stored offsets: data in front of the archive.
        std::wstring       problem;   ///< Why the directory could not be read (completely); empty if fine.
    };

    /// @brief File name extensions taken for ZIP archives in the explorer (zip, jar, docx, nupkg, ...).
    [[nodiscard]] bool HasArchiveExtension(const std::filesystem::path& path);

    /**
     * @brief Reads the central directory of @p archive.
     *
     * @param archive The file.
     * @param stop    Aborts reading the entries; those read so far are kept.
     * @return The directory; @c problem says what went wrong, if anything.
     */
    [[nodiscard]] Directory ReadDirectory(const std::filesystem::path& archive, std::stop_token stop = {});

    /**
     * @brief Decompresses one entry.
     *
     * @param archive   The file the directory was read from.
     * @param directory Its directory.
     * @param entry     The entry, one of @p directory's.
     * @param maxSize   Entries larger than this are refused.
     * @param[out] data    The content.
     * @param[out] problem Why it failed.
     * @return @c true on success; a CRC mismatch is a failure.
     */
    bool Read(const std::filesystem::path& archive, const Directory& directory, const Entry& entry,
              std::uint64_t maxSize, std::vector<std::uint8_t>& data, std::wstring& problem);

    /**
     * @brief Inflates raw DEFLATE data (RFC 1951, no zlib or gzip header).
     *
     * @param input    The compressed bytes.
     * @param expected The size of the result, as the directory says; a hint for the buffer and a limit.
     * @param[out] output The decompressed bytes.
     * @return @c true if the stream was complete and valid.
     */
    bool Inflate(std::string_view input, std::uint64_t expected, std::vector<std::uint8_t>& output);

    /// @brief CRC-32 (ISO 3309, as ZIP uses it) of @p data.
    [[nodiscard]] std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) noexcept;

    /**
     * @brief The folders and files of a directory as a tree.
     *
     * Archives often leave out folder entries; the tree has them anyway.
     * Children are sorted: folders first, then by name, ignoring case.
     */
    struct Tree
    {
        struct Node
        {
            std::wstring name;            ///< Last part of the path, without '/'.
            std::wstring path;            ///< Path in the archive; folders end with '/'.
            bool folder = false;
            int  entry = -1;              ///< Index in Directory::entries; -1 for a folder without its own entry.
            std::vector<int> children;    ///< Indices into nodes.
        };
        std::vector<Node> nodes;          ///< nodes[0] is the root (empty path).

        /// @brief Index of the node for @p path ('/' separated, folders with or without '/'), or -1.
        [[nodiscard]] int Find(std::wstring_view path) const;
    };

    /// @brief Builds the tree of @p directory.
    [[nodiscard]] Tree BuildTree(const Directory& directory);

    /**
     * @brief Extracts an entry, or a folder with everything in it, into a temporary folder.
     *
     * The folder is below %TEMP%\\ClipWatch\\<process id>\\ (TempRoot), one per
     * archive, and keeps the paths of the archive, so the extracted file has
     * the entry's name. Names that would leave that folder are refused.
     *
     * @param archive The archive.
     * @param entry   Path of the entry, '/' separated; a folder ends with '/'.
     * @param maxSize Bytes extracted at most in total.
     * @param stop    Aborts.
     * @param[out] problem Why it failed.
     * @return The extracted file or folder; empty on failure.
     */
    [[nodiscard]] std::filesystem::path ExtractToTemp(const std::filesystem::path& archive, const std::wstring& entry,
                                                      std::uint64_t maxSize, std::stop_token stop,
                                                      std::wstring& problem);

    /// @brief %TEMP%\\ClipWatch\\<process id>: where ExtractToTemp puts its files.
    [[nodiscard]] std::filesystem::path TempRoot();

    /**
     * @brief Removes TempRoot, and those of processes that ended.
     *
     * ClipWatch calls it at startup, not at exit: extracted files put on the
     * clipboard must still be there when they are pasted.
     *
     * @param currentOnly Only TempRoot of this process.
     */
    void RemoveTempFiles(bool currentOnly);
}
