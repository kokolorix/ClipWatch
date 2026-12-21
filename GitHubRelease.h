/**
 * @file GitHubRelease.h
 * @brief The latest GitHub release of ClipWatch: versions, tags and the asset for a platform.
 *
 * The update check (Updater.h) asks
 * @c https://api.github.com/repos/kokolorix/ClipWatch/releases/latest for the
 * newest release that is neither a draft nor a pre-release. Its tag
 * (@c Version1.0.0.240) carries the version; a release is newer when that
 * version is larger than the running one, field by field. The release has one
 * ZIP per platform (@c ClipWatch.Version.1.0.0.240.x64.zip, @c ...ARM64.zip),
 * packed by Tools/PublishRelease.ps1.
 *
 * Taken over from WinAlign and LogViewer. Only standard C++ and Json.h, no
 * Windows headers.
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace GitHubRelease
{
    /// @brief What the latest release offers one platform.
    struct Release
    {
        std::string version;        ///< From the tag, e.g. "1.0.0.240".
        std::string tag;            ///< E.g. "Version1.0.0.240".
        std::string page;           ///< html_url of the release.
        std::string published;      ///< Date part of published_at, e.g. "2026-12-19".
        std::string assetName;      ///< The ZIP for the platform; empty if the release has none.
        std::string assetUrl;       ///< browser_download_url of that ZIP.
        std::uint64_t assetSize = 0;
        std::string assetSha256;    ///< From the asset's digest, lower case hex; empty if not published.
    };

    /**
     * @brief Compares two versions field by field ("1.0.0.45" < "1.0.0.100").
     * @return Negative, 0 or positive like @c strcmp; missing fields count as 0.
     */
    [[nodiscard]] int CompareVersions(std::string_view a, std::string_view b) noexcept;

    /**
     * @brief Takes the version out of a tag or release name.
     * @param tag E.g. @c "Version1.0.0.45", @c "v1.2.3" or @c "Version 1.0.0.45".
     * @return E.g. @c "1.0.0.45"; empty if there are no digits.
     */
    [[nodiscard]] std::string VersionFromTag(std::string_view tag);

    /**
     * @brief Reads the answer of @c releases/latest.
     * @param json     The answer, UTF-8.
     * @param platform "x64", "ARM64" or "Win32": the asset ending in @c .<platform>.zip
     *                 is chosen, failing that any ZIP that names the platform.
     * @param[out] release The result.
     * @param[out] error   Why it failed.
     * @return @c false if the answer is no release with a version in its tag.
     */
    bool ParseLatestRelease(std::string_view json, std::string_view platform, Release& release, std::string& error);
}
