/**
 * @file Updater.h
 * @brief Notices a newer ClipWatch build, reports it and replaces the running one on request.
 *
 * @par Version marker
 * The post-build step of a Release build writes @c ClipWatch.version.json
 * next to the executable (Tools/WriteBuildInfo.ps1) and deploys both. The
 * marker holds the version, branch, commit and dirty state of Version.h, the
 * size and SHA-256 of the executable and its link time: the TimeDateStamp of
 * the PE header. ClipWatch reads the same stamp from its own image, so a
 * larger stamp is a newer build, even when the version is the same (two
 * builds of one commit, a dirty build after a clean one).
 *
 * @par GitHub releases
 * Without another source ClipWatch asks
 * @c api.github.com/repos/kokolorix/ClipWatch/releases/latest for the newest
 * release that is neither a draft nor a pre-release (GitHubRelease.h). A
 * release is newer when the version in its tag (@c Version1.0.0.240) is
 * larger than the running one, field by field. Its assets are one ZIP per
 * platform, @c ClipWatch.Version.<version>.<platform>.zip, with the folder
 * @c <platform>/ holding ClipWatch.exe, ClipWatch.pdb and
 * ClipWatch.version.json, packed by Tools/PublishRelease.ps1 (helper project
 * release/Release.vcxproj).
 *
 * The update downloads the ZIP for the running platform, checks its size and
 * SHA-256 against what GitHub publishes, reads it with Zip (ZipArchive.h)
 * from a file in %TEMP%, checks the executable against the marker in the ZIP
 * (size, SHA-256, link time) and against the own processor, writes every
 * file as @c <name>.new next to the running one and only then swaps them in
 * via @c <name>.old. The executable decides: a PDB that cannot be replaced
 * (held open by a debugger) is only logged. Taken over from WinAlign and
 * LogViewer.
 *
 * @par Update source
 * Where to look is set per machine in Help > Check for updates (or About >
 * Updates...) and kept in
 * the Windows Credential Manager (generic credential "ClipWatch/Update
 * source", see Credentials.h), the way the API key of the translation is:
 *
 * - empty or @c github: the GitHub releases, see above;
 * - a folder, e.g. @c P:\\Sachen\\SW\\Tools\\ClipWatch or its @c x64 subfolder;
 * - a pCloud public link (share link) to such a folder, for machines that
 *   run a copy and have no pCloud Drive: read through the public API of
 *   pCloud (@c showpublink, @c getpublinkdownload), US or EU region;
 * - any other https URL of a ClipWatch.version.json; the executable is then
 *   expected next to it.
 *
 * A folder is searched for the marker first by itself, then in the
 * subfolder of the own platform (@c x64, @c ARM64, @c Win32), like the deploy
 * folders of the post-build step. Without a marker a local folder still
 * works: the version and the link time are then read from the
 * ClipWatch.exe found there. To update from the folder of the running
 * executable (before, an empty source meant that), enter that folder.
 *
 * @par Checks
 * The first check runs 20 seconds after the start, the next ones every six
 * hours for GitHub (60 requests an hour are allowed without signing in),
 * every 10 minutes for a folder and every hour for a link; Help > Check for
 * updates checks at once. Help > Check for updates automatically, the
 * settings page and the update dialog switch the periodic checks off
 * (ViewSettings::checkForUpdates). A check runs on a thread of its own. A newer
 * build is reported once in a balloon at the tray icon (a click opens the
 * dialog), in the Help menu and in the tray menu.
 *
 * @par Update and restart from a folder or a link
 * If the source is the folder of the running executable, the file there is
 * already the new one (or about to be, as pCloud syncs it): ClipWatch only
 * restarts. Otherwise the new executable is copied or downloaded to
 * @c ClipWatch.exe.new next to the running one and checked (size, SHA-256,
 * link time); the running file is renamed to @c ClipWatch.exe.old, which
 * Windows allows for a running image, and the new one takes its name.
 *
 * The restart starts the executable with @c --updated @c <pid> @c <linkTime>
 * and closes all windows. The new process waits for the old one to end
 * (HandleStartup) and deletes @c ClipWatch.exe.old.
 *
 * @par Waiting for pCloud Drive
 * If the file on disk is not yet the new build (the source is the own folder
 * on pCloud Drive: pCloud replaces a file only when no process has it loaded
 * or open), a copy in %TEMP% is started instead, with @c --launch @c "<path>"
 * and %TEMP% as its current folder. It waits for the old process to end, then
 * watches the file only through the directory listing of its folder (size,
 * write time), which opens no handle on the file. Only when these have
 * changed and stayed for two seconds does it read the link time, once per
 * change. There is no time limit: after a few seconds a dialog shows the wait
 * and offers to start the file as it is or to cancel. The started build waits
 * for the copy to end and deletes it.
 */

#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

/// What identifies a build: from Version.h and the image for the running one, from the marker for the source.
struct BuildInfo
{
    std::wstring version;         ///< "major.minor.patch.count".
    std::wstring branch;          ///< Branch it was built from, or "detached".
    std::wstring commit;          ///< Abbreviated commit hash.
    bool dirty = false;           ///< Built with uncommitted changes.
    std::uint32_t linkTime = 0;   ///< TimeDateStamp of the PE header, seconds since 1970 (UTC); 0 if unknown.
    std::wstring file;            ///< File name of the executable in the source, e.g. "ClipWatch.exe".
    std::uint64_t size = 0;       ///< Size of the executable in bytes; 0 if unknown.
    std::string sha256;           ///< SHA-256 of the executable, lower case hex; empty if unknown.

    /// @brief E.g. "1.0.0.130 (master: 1a2b3c4), built 25.11.2026 01:10", in local time.
    [[nodiscard]] std::wstring Describe() const;
};

namespace Updater
{
    /// Name of the version marker next to the deployed executable.
    constexpr wchar_t kMarkerName[] = L"ClipWatch.version.json";

    /**
     * @brief Finishes an update; call first in wWinMain, before SingleInstance::Register.
     *
     * Does nothing without @c --updated on the command line. Otherwise waits
     * for the process that started this one to end and deletes
     * @c ClipWatch.exe.old.
     *
     * @param commandLine The command line without the program name (lpCmdLine).
     * @return @c false if this process started the expected build in its
     *         place and should end right away.
     */
    [[nodiscard]] bool HandleStartup(const wchar_t* commandLine);

    /// @brief Creates the hidden window and schedules the checks; call once the windows exist.
    void Start(HINSTANCE instance);

    /// @brief Stops scheduling checks; a check still running is left to end on its own.
    void Stop() noexcept;

    /// @brief The running build.
    [[nodiscard]] const BuildInfo& Running();

    /// @brief @c true if checks run by themselves (20 s after the start, then periodically).
    [[nodiscard]] bool IsAutomatic() noexcept;

    /**
     * @brief Switches the periodic checks on or off; the dialog checks either way.
     *
     * Only the running state: MainWindow::SetCheckForUpdates keeps it in the settings file.
     * Call before Start() for the state at startup.
     */
    void SetAutomatic(bool on) noexcept;

    /// @brief @c true once a check found a newer build than the running one.
    [[nodiscard]] bool IsUpdateAvailable() noexcept;

    /// @brief The newer build; meaningful if IsUpdateAvailable().
    [[nodiscard]] const BuildInfo& Available();

    /// @brief The update source of this machine, as stored; empty for the GitHub releases.
    [[nodiscard]] std::wstring StoredSource();

    /// @brief The update dialog: source, state, Check now, Update and restart. Brings an open one to the front.
    void ShowDialog(HWND parent);

    /// @brief A link time as "25.11.2026 01:10" in local time in the user's format; "unknown" for 0.
    [[nodiscard]] std::wstring FormatLinkTime(std::uint32_t linkTime);
}
