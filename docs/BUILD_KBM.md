# Building Veyra KBMouse 2.2.1-kbm

This Windows x64 fork builds from the same application source baseline as [Veyra 2.2.1](https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.1). Use the upstream [build instructions](BUILD_2.2.1.md) for source pins, FFmpeg patches and vendor SDK locations.

## Release configuration

The fork uses MSVC, Ninja, Qt 6.11.1 and Inno Setup 7.1.1. Configure a Release build with these options in addition to the upstream dependency paths.

```text
VEYRA_DISPLAY_VERSION=2.2.1-kbm
VEYRA_BUILD_QML_UI=ON
VEYRA_ENABLE_REMOTEPLAY=ON
VEYRA_ENABLE_MOONLIGHT=ON
VEYRA_ENABLE_XBOX=ON
VEYRA_BUILD_VIRTUALCAM_COMPONENTS=ON
VEYRA_UPDATE_PUBLIC_KEY=
VEYRA_UPDATE_TEST_PORT=
VEYRA_MANUAL_RELEASE_URL=https://github.com/MrBeanCpp/Veyra-KBMouse/releases
```

Xbox video and audio need libdatachannel with WebSocket and SRTP support. With vcpkg, install `libdatachannel[ws,srtp]` and `nlohmann-json` with a static x64 triplet and the static MSVC runtime. For optional RIFE support, set `VEYRA_ORT_DML_ROOT` to the header directory described in [RIFE DirectML](RIFE_DIRECTML.md).

Build `veyra_qml_ui`, `veyra_portable_launcher` and `veyra_update_worker`. Deploy the QML files and shaders next to the player. Run `windeployqt` from the same Qt installation as the one used to build. See the package manifest for the shipped runtime inventory and corresponding source locations.

## Packaging a public release

Run `scripts/kbm-release.py build` for a public AMD and NVIDIA release. The Windows CI artifact is a development build and omits proprietary GPU runtimes. For 2.2.1, prepare these inputs on Windows:

- `--upstream` contains the two original upstream portable ZIPs. Their SHA-256 values are pinned in the script. For a new upstream version, review its published checksums, component inventory, source archives and embedded build features before adding its pins.
- `--inputs` contains `stage-AMD`, `stage-NVIDIA`, `bootstrap-AMD` and `bootstrap-NVIDIA`. Stage the KBMouse build, Qt deployment and its package manifest for each GPU. Include the matching upstream runtime, shaders, media, and both virtual camera architectures. Each bootstrap directory contains the matching player, launcher, update worker and production update trust configuration. See [the upstream build guide](BUILD_2.2.1.md) for the GPU and capture SDKs.
- `--sources` contains the corresponding source ZIPs named by the staged manifests, including the KBMouse `git archive` from the exact application commit and the static dependencies used in that build. Unmodified pinned dependency archives can also be supplied in `--upstream`.
- Use Python 3.11+ with Pillow, Inno Setup and the InnoUnp extractor. Choose a **new** output directory and a short scratch path on the same volume. Verification starts the root launcher from a fresh portable extraction with private preferences for each smoke test. It only extracts Setup with InnoUnp.

From the repository root, with the paths and the full application commit set in PowerShell:

```powershell
python -B scripts/kbm-release.py build --version 2.2.1 --commit $commit --inputs $inputsDir --upstream $officialDir --sources $sourceDir --out $releaseDir --work $scratchDir --iscc $isccExe --innounp $innoUnpExe
```

The command checks both editions against upstream, compares the ZIP and extracted Setup contents, and opens the PS5 and capture settings. It places the four packages, source archives and `SHA256SUMS.txt` in the output directory after both editions pass. Hardware playback should also be tested on the corresponding GPU. To repeat the package checks on existing files, use `verify` with the same version, commit, upstream, output, work and InnoUnp arguments.

Upload all files from the output directory to a GitHub draft. With GitHub CLI authenticated, run the following before publishing. It checks the draft's asset digests against the local checksum file, including the checksum file itself and the source attachments referenced by the two packages.

```powershell
python -B scripts/kbm-release.py check-upload --version 2.2.1 --out $releaseDir
```

The in-app update button opens this fork's release page for manual downloads. The Windows installers are unsigned.
