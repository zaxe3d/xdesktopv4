# XDesktop beta CI packages

The **XDesktop beta** workflow (.github/workflows/xdesktop_beta.yml) builds the unsigned beta packages from one commit:

| Job | Runner | Artifact |
|---|---|---|
| Windows x64 installer | windows-latest (VS 2026, clang-cl, as upstream CI) | XDesktop-<version>-Windows-x64.exe (NSIS, build_win.bat --installer) |
| macOS arm64 + x86_64 app, then universal DMG | macos-15 | XDesktop-<version>-macOS-universal.dmg (one package for both architectures) |
| Linux x86_64 AppImage | ubuntu-22.04 | XDesktop-<version>-Linux-x86_64.AppImage (also for Pardus 23 / Debian 12) |

<version> is SoftFever_VERSION from version.inc. Every package contains the camera player built by scripts/build_ffplay_windows.sh (MSYS2 UCRT64), build_ffplay_macos.sh (universal) or build_ffplay_linux.sh. Dependencies and ffplay are cached (Actions cache, keyed on deps/** and the ffplay scripts). The slicer is configured with -DSLIC3R_WARNINGS=OFF on all three platforms, as in the local Zaxe builds: with warnings on, clang turns every warning in our code into an error (-Werror). Nothing is signed, notarised or published; the packages are kept as workflow artifacts for 14 days.

## Running it
The pushed branch picks the platforms:

| Branch | Builds |
|---|---|
| ci/beta-build, ci/windows (any other ci/ branch) | Windows installer |
| ci/linux | Linux / Pardus AppImage |
| ci/macos | macOS universal DMG |
| ci/all | all three |

**Run workflow** (build_macos / build_linux boxes) only appears once this workflow file is on the default branch. Caches belong to the branch, so the first run on a new ci/ branch builds its dependencies again.

1. Get the branch into your own clone and push it to a ci/ branch (the push starts the build):
   ~~~sh
   git fetch /Users/baki/agent-workspace/xdesktopv4 agent/upstream-v2.5.0-beta:agent/upstream-v2.5.0-beta
   git push origin agent/upstream-v2.5.0-beta:ci/beta-build   # or ci/linux, ci/macos, ci/all
   ~~~
   (git fetch refuses to update a branch that is checked out; switch to another branch first.)
2. GitHub → Actions → **XDesktop beta** → the run for ci/beta-build. If Actions is disabled on the fork, enable it first; the upstream OrcaSlicer workflows are guarded and do not run here.
3. To build again: push new commits to the same branch, or "Re-run all jobs" on the run page. The **Run workflow** button only appears once this workflow file is on the default branch (GitHub rule for workflow_dispatch).
4. When the run is green, the packages are under **Artifacts** at the bottom of the run summary. Each downloads as a zip holding the package. Linux: chmod +x the AppImage after unzipping.

## Duration
- First run (all dependencies built): about 3-5 hours; the macOS dependencies are built per architecture in parallel.
- Later runs with a warm cache: about 1-1.5 hours. Caches belong to the branch they were made on, so keep using ci/beta-build; unused caches are dropped after 7 days, and the repository has 10 GB of cache in total.

## Unsigned packages
- Windows: SmartScreen shows "Windows protected your PC" → More info → Run anyway.
- macOS: the first start is blocked. Control-click the app → Open (macOS 14 and earlier), or System Settings → Privacy & Security → Open Anyway (macOS 15). If macOS reports the app as damaged, run xattr -dr com.apple.quarantine /Applications/XDesktop.app in Terminal.
- Linux / Pardus: no signing; the AppImage needs FUSE 2 (libfuse2) or --appimage-extract-and-run.

## Config folder
A pre-release version (4.5.0-Beta) uses the **XDesktopv4Beta** config folder, so the beta never touches the settings of an installed XDesktop release (XDesktopv4). The run summary shows the version and folder; a release version prints a warning.
