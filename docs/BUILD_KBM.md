# Building Veyra KBMouse

Use the upstream instructions for the exact tagged release. This branch integrates [Veyra 2.2.4](https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.4). For older 2.2.1 builds see the [2.2.1 instructions](BUILD_2.2.1.md).

## Release configuration

The fork uses MSVC, Ninja, Qt 6.11.1 and Inno Setup 7.1.1. Configure a Release build with these options in addition to the upstream dependency paths.

```text
VEYRA_DISPLAY_VERSION=<upstream-version>-kbm
VEYRA_BUILD_QML_UI=ON
VEYRA_ENABLE_REMOTEPLAY=ON
VEYRA_ENABLE_MOONLIGHT=ON
VEYRA_ENABLE_XBOX=ON
VEYRA_BUILD_VIRTUALCAM_COMPONENTS=ON
VEYRA_UPDATE_PUBLIC_KEY=
VEYRA_UPDATE_TEST_PORT=
VEYRA_MANUAL_RELEASE_URL=https://github.com/MrBeanCpp/Veyra-KBMouse/releases
```

Xbox V2 requires the WebView2 SDK at build time and the Microsoft Edge WebView2 Runtime on the target PC. Xbox V1 video and audio need libdatachannel with WebSocket and SRTP support. With vcpkg, install `libdatachannel[ws,srtp]` and `nlohmann-json` with a static x64 triplet and the static MSVC runtime. For optional RIFE support, set `VEYRA_ORT_DML_ROOT` to the header directory described in [RIFE DirectML](RIFE_DIRECTML.md).

Build `veyra_qml_ui`, `veyra_portable_launcher` and `veyra_update_worker`. Deploy the QML files and shaders next to the player. Run `windeployqt` from the same Qt installation as the one used to build. See the package manifest for the shipped runtime inventory and corresponding source locations.

## Packaging a public release

### Local 2.2.4-kbm build

From the 2.2.4 integration worktree, reuse the existing Windows SDK cache in the adjacent
`.veyra-build` directory. The first command checks inputs while feature development continues.
Run the second after committing the feature selected for release.

```powershell
.\scripts\kbm-build-local.ps1 preflight
.\scripts\kbm-build-local.ps1 build
```

The build takes a Git archive of the clean HEAD at invocation and compiles that snapshot in
a separate directory. The developer CMake cache supplies SDK locations only. The release has
its own compiler options, Qt deployment and manual-update URL. Each edition starts from its
own pinned upstream portable ZIP. The fork supplies the player, analyzer, launcher, worker,
QML, translations and additional shaders. The QML and translation files in both finished
packages must match the application source archive byte for byte. Both virtual camera DLLs and their matching setup
helper come from the same official archive. Their hashes are checked, and the driver stops if
the fork changes the virtual camera sources. No installer runs during verification.

Output is under `.veyra-build/releases/Veyra-2.2.4-kbm-<commit>`. The two portable ZIPs
and two offline installers must pass the checks below before the output directory appears.
This command only produces local files. GitHub draft creation and upload are separate steps.

### Packaging from prepared inputs

Run `scripts/kbm-release.py build` for a public AMD and NVIDIA release. The Windows CI artifact is a development build and omits proprietary GPU runtimes. Prepare these inputs on Windows:

- `--upstream` contains the two original upstream portable ZIPs. For a new version, add `scripts/kbm-releases/<upstream-version>.json` with both portable ZIP digests from the official release and the matching dependency ZIP digests from its corresponding sources release. Review changes to the component inventory and embedded build features. List only the exact upstream keyboard mapping files intentionally removed by the fork under `removedUpstreamMapping`. Verification rejects their reappearance, missing upstream components, stale exclusions and changes to vendor runtimes. An unknown version requires a reviewed lock file.
- `--inputs` contains `stage-AMD`, `stage-NVIDIA`, `bootstrap-AMD` and `bootstrap-NVIDIA`. Stage the KBMouse build, Qt deployment and its package manifest for each GPU. Include the matching upstream runtime, shaders, media, and both virtual camera architectures. Each bootstrap directory contains the matching player, launcher, update worker and production update trust configuration. See [the upstream build guide](BUILD_2.2.1.md) for the GPU and capture SDKs.
- `--sources` contains the corresponding source ZIPs named by the staged manifests, including the KBMouse `git archive` from the exact application commit and the static dependencies used in that build. Unmodified pinned dependency archives can also be supplied in `--upstream`.
- Use Python 3.11+ with Pillow, Inno Setup and the InnoUnp extractor. Choose a **new** output directory and a short scratch path on the same volume. Verification starts the root launcher from a fresh portable extraction with private preferences for each smoke test. It only extracts Setup with InnoUnp.

For 2.2.4 the launcher loads the player from `app/`. Earlier releases use `versions/<version>/`. The release lock selects the layout used to verify the donor ZIP, build the portable package, and compare it with the extracted installer.

From the repository root, with the paths and the full application commit set in PowerShell:

```powershell
$version = "2.2.4"
python -B scripts/kbm-release.py build --version $version --commit $commit --inputs $inputsDir --upstream $officialDir --sources $sourceDir --out $releaseDir --work $scratchDir --iscc $isccExe --innounp $innoUnpExe
```

The command checks both editions against upstream, compares the ZIP and extracted Setup contents, and opens the PS5 and capture settings. It places the four packages, source archives and `SHA256SUMS.txt` in the output directory after both editions pass. Hardware playback should also be tested on the corresponding GPU. To repeat the package checks on existing files, use `verify` with the same version, commit, upstream, output, work and InnoUnp arguments.

Upload all files from the output directory to a GitHub draft. With GitHub CLI authenticated, run the following before publishing. It checks the draft's asset digests against the local checksum file, including the checksum file itself and the source attachments referenced by the two packages.

```powershell
python -B scripts/kbm-release.py check-upload --version $version --out $releaseDir
```

The in-app update button opens this fork's release page for manual downloads. The Windows installers are unsigned.
