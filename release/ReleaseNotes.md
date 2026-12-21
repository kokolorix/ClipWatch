## New: Updates from GitHub

ClipWatch now notices a newer release on GitHub by itself and installs it on request.

- 20 seconds after the start and then every six hours, ClipWatch asks GitHub for the latest release. A newer one is announced once with a balloon at the tray icon; a click on it opens the update dialog. The Help menu and the tray menu then show **Update to {version}...**.
- **Update and restart** in the update dialog downloads the ZIP for your platform (x64 or ARM64), checks it against the SHA-256 GitHub publishes, replaces `ClipWatch.exe`, `ClipWatch.pdb` and `ClipWatch.version.json` and starts the new version.
- **Release page** opens the release in the browser, for the notes or a download by hand, e.g. when ClipWatch runs from a folder it may not write to.
- The automatic check can be turned off in the update dialog, under **Help → Check for updates automatically** or in the settings (*About → Check for updates automatically*); it is kept as `checkForUpdates` in the settings file.
- A folder, a pCloud share link or the URL of a `ClipWatch.version.json` still work as the update source; an empty source now means GitHub. To keep updating from the folder ClipWatch runs from, enter that folder as the source.

## For developers

- New helper project **Release** in the solution: builds x64 and ARM64 in Release, packs both into ZIPs, creates the tag and the GitHub release with `release\ReleaseNotes.md` as its text.
