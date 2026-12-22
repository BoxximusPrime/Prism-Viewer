# Building a beta release

Instructions for the session that builds and ships Prism test builds. Read `CLAUDE.md` first; this only covers releases.

## Rules

- **Ask before you commit, tag, push or upload,** unless the user asked for a release by version (next section): that is the go-ahead for every step there, and nothing more.
- **Never build a release from a modified tree.** Each build is named `<version>-<commit>`, and its symbols are kept under that name. Builds with changes that aren't committed are all called `<commit>-modified`, so each one overwrites the last one's symbols, and a tester's crash can't be traced back to its code.
- **Don't change viewer code to make a release pass.** Report the problem to the user. A fix belongs in a normal session, then you build again.
- **Leave `%LOCALAPPDATA%\Prism` on this PC alone, and Windows Credential Manager's `Prism.SecondLife.Login.v1` entry.** The folder holds the user's settings, asset cache, inventory cache and crash history; the Credential Manager entry holds saved logins (see the First boot check).

## "Let's release version x.y.z"

What the user means by it, every time (2026-12-21):

1. **Look at what is uncommitted** (`git status`, the diff): all of it goes in the release. The repository is public, so stop for private data, half-finished work or another session still editing.
2. **Write the patch notes** in `doc/release-notes/x.y.z.md`, from the diff since the last release: what a person using the viewer will notice, in plain words, grouped under headings, with nothing internal and nothing claimed that the code does not do. They become the release's text.
3. **Set the version** in `CMakeLists.txt` and below, and commit everything as `Version x.y.z: <what is in it>`.
4. **Build, stage and make the installer** (Steps 2 to 6). If a viewer the user started is running, ask them to close it.
5. **Run the staged copy's replay** (Smoke checks, the first one) and look at the picture.
6. **Push `main`,** then `python tools/publish_release.py x.y.z`: it tags the commit, uploads the installer and publishes it as the latest release, with its patch notes. No zip. To correct the notes of a release already out: edit the file, then `python tools/publish_release.py x.y.z --notes`.
7. **Check** that the download link serves the whole file and that GitHub's latest release is the new one.

## Version numbers

`major.minor.patch`, for example `0.1.1`, set by `project(Prism VERSION 0.3.0 ...)` in `CMakeLists.txt`. Change it only when the user asks.
- **major:** major revisions.
- **minor:** a larger batch of changes; reset patch to 0.
- **patch:** small bug fixes.
- Each release gets a new version; the commit beside it tells builds of the same version apart.

`tools/cmake/version.cmake` writes `build/release/generated/prism_version.h` at every build. The header also holds the commit and the UTC build date. The About window, the exe's file version, the login's `version` field and crash reports all read from it.

## Asking testers to reset their graphics

When defaults changed enough that saved settings hide it, raise `graphics_notice` by one in `src/graphics_notice.h` and write the message beside it. Each person is asked once, at the login screen; Yes clears every `graphics.*` preference. Leave the number alone and nobody is asked again. Only do this when the user asks. Dev > Graphics notice previews it.

## Steps

1. **Check the tree is clean.**
   - Run `git status --porcelain`; it must print nothing.
   - Untracked files count. The `-modified` mark ignores them, so a new source file that was never committed builds into the exe and still gets a clean name.
   - If anything shows, stop and ask the user to commit.
2. **Close every running viewer** (`viewer_status`, `viewer_quit`). Otherwise the link fails.
3. **Build:** `cmd /c "E:\Prism\build.bat --no-pause"`.
   - Run it from PowerShell, in the background; a full build with debug info takes about 8 minutes.
   - The build must end with `prism.vcxproj -> ...prism.exe` and print no `error`.
4. **Check the version:** `(Get-Item build\release\Release\prism.exe).VersionInfo.FileVersion` and the `PRISM_COMMIT` line in `build\release\generated\prism_version.h`. The commit must not end in `-modified`.
5. **Stage:** `cmd /c "E:\Prism\stage.bat"`.
   - It rebuilds `build\stage\Prism` from the last release build.
   - It copies `prism.exe`, `prism.map` and `prism.pdb` into `build\symbols\<version>-<commit>`.
   - **Keep that symbols folder for as long as testers might run that build.** Without it, their crash reports can't be read.
6. **Build the installer:** `cmd /c "E:\Prism\installer.bat"`.
   - It needs NSIS (`winget install NSIS.NSIS`); on this PC NSIS lives in `E:\BoxxyViewer\build-tools\nsis`, found through its registry entry.
   - It writes `build\releases\Prism-<version>-<commit>-Setup.exe` from `build\stage\Prism` (`installer\prism.nsi`).
7. **Smoke check the staged copy and the installer** (below).
8. **Zip** (for testers who would rather not install):
   ```powershell
   Compress-Archive -Path build\stage\Prism -DestinationPath build\releases\Prism-<version>-<commit>.zip
   ```
   Create `build\releases` first. Unpacking the zip gives a `Prism` folder.
9. **Write the notes**, and add the build to the release log at the end of this file.
   - The notes cover what changed since the last released build (`git log --oneline <last commit>..HEAD`), written for testers rather than in commit-message language.
   - The log entry is one row: version, commit, date, and a line on what's in it.

## Smoke checks

Run every check on the **staged copy**, never on `build\release`. The staged copy is packaged: a `shaders` folder sits beside `prism.exe`, so the viewer finds files only beside itself and writes logs to `%LOCALAPPDATA%\Prism\logs`.

- **Runs away from the source tree.**
  - Copy `build\stage\Prism` somewhere outside `E:\Prism` (for example `C:\Temp\PrismCheck`).
  - Run `prism.exe --world-replay E:\Prism\fixtures\m3.events --frames 240 --capture C:\Temp\PrismCheck\check.bmp`.
  - It must exit 0 and write a picture that shows the scene.
  - To prove it reads nothing from the repository, rename `E:\Prism\ui` and `E:\Prism\data` for the run, and rename them back afterwards.
- **Starts interactively.** Start the copy with no arguments and wait for the login screen.
  - Open Help > About: the version and commit must match step 4, and Install must show the copy's folder, not "Development build".
  - Close it.
  - Don't take screenshots of the login screen: it shows the user's real accounts.
- **Crash reporting.**
  - Run `prism.exe --crash-test` from the copy. It should write `crash-*.txt` and `crash-*.dmp` to `%LOCALAPPDATA%\Prism\logs\crashes`.
  - Then `python tools\crash_report.py <that .txt>` must name `main` as frame `#00`.
  - Start the copy again: the next launch shows "Prism closed unexpectedly" once. Delete both test crash files afterwards.
- **Installer** (on another Windows account or PC: installing here takes this user's SLURL links from any other viewer).
  - Run the `-Setup.exe`. No administrator prompt; it installs to `%LOCALAPPDATA%\Programs\Prism` with a Start menu shortcut, and lists Prism in Installed apps.
  - With Prism closed, open `secondlife://Ahern/128/128/30` from the browser's address bar: Prism starts with Ahern selected as the login's start location.
  - With Prism running and logged in, open the same link: the running viewer comes to the front with the place window; no second viewer starts.
  - Run the installer again over it while Prism runs: it asks to close Prism first.
  - Uninstall from Installed apps: the folder, shortcuts and `secondlife` link go; settings stay unless the tester says otherwise.
- **Contents.**
  - The staged folder must not contain `prism.pdb`, `prism.map`, or anything under `include` or `lib`. Expect about 143 MB.
  - `licenses\` must hold the third-party licenses, including `NVIDIA-DLSS-SDK-LICENSE.txt`.
- **First boot** (when the user asks, or before the first beta). Nothing here may be lost, so ask the user first.
  - Best: a different Windows account or another PC.
  - On this PC: rename `%LOCALAPPDATA%\Prism` to `Prism.keep`, run the staged copy, and check that defaults load and the Dev menu is hidden. Then delete the new `Prism` folder and rename `Prism.keep` back.
  - Saved logins stay in Credential Manager either way, so only another account or PC shows the empty login screen a tester sees.
  - Skip it if any viewer is running.

## Reading a tester's crash

Testers send `crash-<UTC time>.txt` and `.dmp` from Help > About > Open logs > `crashes`, with `prism.previous.log` from the logs folder (the crashed run's output; `prism.log` is the run after it).

- **`python tools/crash_report.py <crash-....txt>`** names the stack from `build\symbols\<version>-<commit>\prism.map`.
- **For the full state of every thread,** open the `.dmp` in Visual Studio with that symbols folder on the symbol path, and debug with Native Only.
- **A report whose build has no symbols folder** can't be named. Say so rather than guess.

## Not done yet

- **No code signing:** Windows SmartScreen warns on first run, and testers click More info > Run anyway. Tell testers this in the notes.
- **No auto-update.** The login screen and Help > Check for updates only link to the release page. They compare the running version with the tag of GitHub's latest release, so a tag must be `v<major.minor.patch>`, and a release marked as a prerelease or draft is not announced.
- **No first-run check for the graphics driver or the VC runtime.** The runtime ships beside the exe.

## Release log

| Version | Commit | Date | Notes |
|---|---|---|---|
