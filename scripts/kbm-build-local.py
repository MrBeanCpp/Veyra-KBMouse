"""Prepare or build the 2.2.4 KBMouse release using the local Windows SDK cache."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[1]
VERSION = "2.2.4"
DISPLAY = VERSION + "-kbm"
STEM = "Veyra-" + DISPLAY
STATIC_SOURCE = "Veyra-2.2.1-kbm-static-dependencies-source.zip"
STATIC_SHA = "0835a6f07f00c371216236cdfdaa3cc6714385ad8d5473acbaa2fd6bc15f8ff8"
DRIVER_SHA = "bc44e8974191a5a2427d6c979e2dab08dbb09925f3f435dfa2f0ba3e45b6eb90"
PLUGINS = {"iconengines", "imageformats", "networkinformation", "platforms", "styles", "tls"}
SDK_FILES = {
    "DLSS_SDK_ROOT": ("include/nvsdk_ngx.h", "lib/Windows_x86_64/x64/nvsdk_ngx_s.lib"),
    "NVOF_SDK_ROOT": ("NvOFInterface/nvOpticalFlowCommon.h",),
    "AMF_SDK_ROOT": ("include/components/FRC.h", "include/components/HQScaler.h"),
    "FIDELITYFX_ROOT": ("bin/ffx_sdk/ffx_opticalflow_x64.lib", "bin/ffx_sdk/ffx_backend_dx12_x64.lib"),
    "FIDELITYFX2_ROOT": ("framegeneration/include/dx12/ffx_api_framegeneration_dx12.h",),
    "ORT_DML_ROOT": ("ort/build/native/include/dml_provider_factory.h", "dml/include/DirectML.h"),
    "XESS_ROOT": ("inc/xess/xess_d3d12.h", "inc/xess_fg/xefg_swapchain_d3d12.h"),
    "LIBASS_ROOT": ("include/ass/ass.h", "lib/ass.lib"),
    "CUDA_DRIVER_INCLUDE_DIR": ("cuda.h",),
    "RP_CHIAKI_SOURCE_DIR": ("lib/include/chiaki/session.h",),
    "RP_CHIAKI_VERIFY_DIR": ("lib/include/chiaki/session.h",),
    "MOONLIGHT_SOURCE_DIR": ("src/Limelight.h",),
    "FFMPEG_ROOT": ("include/libavfilter/avfilter.h", "lib/avcodec.lib"),
    "LIBDOVI_ROOT": ("include/libdovi/rpu_parser.h", "lib/dolby_vision.dll.lib"),
    "NVENC_HEADERS_ROOT": ("include/ffnvcodec/nvEncodeAPI.h",),
    "MAGEWELL_SDK_DIR": ("Include/LibMWCapture/MWCapture.h",),
    "DECKLINK_SDK_DIR": ("DeckLinkAPI.idl",),
    "RDNA3_NETWORK_SOURCE_DIR": ("runtime/core/network.cpp",),
}


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


release = module("kbm_release", ROOT / "scripts/kbm-release.py")


def git(*args, cwd=ROOT):
    return subprocess.check_output(["git", *args], cwd=cwd).decode("utf-8").strip()


def require_file(path):
    if not path.is_file():
        raise ValueError(f"Required file missing: {path}")
    return path


def copy(source, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, dest)


def qt_file(qt, name):
    if name.startswith("licenses/qt/sbom/"):
        filename = re.sub(r"(?<=-)\d+\.\d+\.\d+(?=\.)", qt.parent.name, Path(name).name)
        return "licenses/qt/sbom/" + filename, qt / "sbom" / filename
    if name.startswith("Qt6") and name.endswith(".dll"):
        return name, qt / "bin" / name
    if name.startswith("qml/") and not name.startswith("qml/Veyra/"):
        return name, qt / name
    if name.split("/")[0] in PLUGINS:
        return name, qt / "plugins" / name
    return name, None


def compile_options(cache):
    reference = cache / "app-224-kbm/CMakeCache.txt"
    entries = dict(re.findall(r"(?m)^([\w.-]+):[\w]+=(.*)$", require_file(reference).read_text("utf-8")))
    # Only import dependency locations. A Demo's build type, feature switches and
    # updater configuration must never carry over into a release.
    keys = ("CMAKE_PREFIX_PATH", "CMAKE_MAKE_PROGRAM", "OPENSSL_ROOT_DIR", "PROTOC",
            "PKG_CONFIG_EXECUTABLE", "unofficial-webview2_DIR")
    options = {k: entries[k] for k in keys}
    options.update({"VEYRA_" + k: entries["VEYRA_" + k] for k in SDK_FILES})
    capture = cache / "repack-2.2.1-kbm"
    options.update(VEYRA_FIDELITYFX_ROOT=(capture / "ffx/sdk").as_posix(),
                   VEYRA_MAGEWELL_SDK_DIR=(capture / "magewell").as_posix(),
                   VEYRA_DECKLINK_SDK_DIR=(capture / "decklink").as_posix(),
                   VEYRA_VB_CABLE_PACKAGE=(capture / "VBCABLE_Driver_Pack46.zip").as_posix(),
                   CMAKE_BUILD_TYPE="Release", CMAKE_TRY_COMPILE_CONFIGURATION="Release",
                   CMAKE_POLICY_VERSION_MINIMUM="3.5", OPENSSL_USE_STATIC_LIBS="ON",
                   OPENSSL_MSVC_STATIC_RT="ON", Python3_EXECUTABLE=sys.executable,
                   Python_EXECUTABLE=sys.executable, VEYRA_DISPLAY_VERSION=DISPLAY,
                   VEYRA_UPDATE_PUBLIC_KEY="", VEYRA_UPDATE_TEST_PORT="",
                   VEYRA_MANUAL_RELEASE_URL=f"https://github.com/{release.FORK}/releases")
    # This option only builds the camera sidecars. The x86 sub-build requires
    # VS 2022. The published sidecars must instead match the donor byte-for-byte.
    options["VEYRA_BUILD_VIRTUALCAM_COMPONENTS"] = "OFF"
    for feature in ("BUILD_QML_UI", "ENABLE_XBOX", "ENABLE_REMOTEPLAY",
                    "ENABLE_MOONLIGHT", "ENABLE_DLSS_SR", "ENABLE_DLSS_FG", "ENABLE_EXPERIMENTAL_DLSSNR",
                    "ENABLE_NVOF", "ENABLE_DEINTERLACE", "ENABLE_LIBDOVI"):
        options["VEYRA_" + feature] = "ON"
    for key, files in SDK_FILES.items():
        for filename in files:
            require_file(Path(options["VEYRA_" + key]) / filename)
    for key in ("CMAKE_MAKE_PROGRAM", "PROTOC", "PKG_CONFIG_EXECUTABLE"):
        require_file(Path(options[key]))
    require_file(Path(options["unofficial-webview2_DIR"]).parents[1] / "lib/WebView2LoaderStatic.lib")
    release.require(release.file_hash(Path(options["VEYRA_VB_CABLE_PACKAGE"])) == DRIVER_SHA, "VB-CABLE mismatch")
    qt = Path(entries["Qt6_DIR"]).parents[2]
    require_file(qt / "bin/windeployqt.exe")
    return options, qt, require_file(Path(entries["CMAKE_COMMAND"]))


def check_static_source(cache, archive):
    release.require(release.file_hash(archive) == STATIC_SHA, "Static dependency source archive mismatch")
    vcpkg = cache / "deps/vcpkg"
    with ZipFile(archive) as z:
        release.require(z.read("vcpkg-commit.txt").decode().strip() == git("rev-parse", "HEAD", cwd=vcpkg),
                        "Static dependency source revision differs from the local vcpkg checkout")
        for name in z.namelist():
            if name.startswith("ports/"):
                path = vcpkg / name
            elif name.startswith("triplets/"):
                path = cache / name
            elif name == "archives/SDL3-3.4.14.tar.gz":
                path = cache / "downloads/sdl3.tar.gz"
            elif name.startswith("archives/"):
                path = vcpkg / "downloads" / Path(name).name
            else:
                continue
            with z.open(name) as f:
                expected = hashlib.file_digest(f, "sha256").hexdigest()
            release.require(release.file_hash(path) == expected, f"Static source cache differs: {path}")


def inspect_donor(args, gpu, qt, options, installer):
    official = release.upstream_manifest(args, gpu)
    rows = {r["path"]: r for r in official["files"]}
    omitted = set(args.lock["removedUpstreamMapping"])
    release.require(official["gpuPackage"] == gpu and official["version"] == VERSION, f"Wrong donor: {gpu}")
    release.require(omitted <= rows.keys() and not (installer.qml.REQUIRED - rows.keys()), f"Incomplete {gpu} donor")
    installer.portable.check_vendor_vfg_paths(gpu, VERSION, rows)
    zip_path = args.upstream / f"Veyra-{VERSION}-{gpu}-win64-portable.zip"
    with ZipFile(zip_path) as z:
        prefix = zip_path.stem + "/app/"
        files = [i for i in z.infolist() if not i.is_dir() and i.filename.startswith(prefix)]
        actual = {i.filename[len(prefix):]: i.file_size for i in files}
        release.require(len(files) == len(actual) and set(actual) == rows.keys() | {
            "package-manifest.json", "veyra_update_worker.exe"}, f"{gpu} ZIP contents disagree with manifest")
        for name, row in rows.items():
            installer.qml.validate_payload(name)
            release.require(row["size"] == actual[name], f"Size mismatch: {name}")
            _, sdk = qt_file(qt, name)
            if sdk:
                require_file(sdk)
            if re.fullmatch(r"(?:avcodec|avformat|avfilter|avutil|swscale|swresample)-\d+\.dll|dav1d\.dll", name):
                dep = Path(options["VEYRA_FFMPEG_ROOT"]) / "bin" / name
                release.require(release.file_hash(dep) == row["sha256"].lower(), f"FFmpeg SDK differs: {name}")
    print(f"{gpu}: pinned official archive, {len(rows)} files, Qt and FFmpeg inputs verified", flush=True)
    return official


def stage(args, gpu, official, snapshot, build, qt_stage, qt, job, commit, source_assets):
    dest = job / ("stage-" + gpu)
    dest.mkdir()
    portable = args.upstream / f"Veyra-{VERSION}-{gpu}-win64-portable.zip"
    omissions = set(args.lock["removedUpstreamMapping"])
    with ZipFile(portable) as z:
        for row in official["files"]:
            name = row["path"]
            if name in omissions:
                continue
            rel, sdk = qt_file(qt, name)
            target = dest / rel
            if sdk:
                copy(sdk, target)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with z.open(portable.stem + "/app/" + name) as src, target.open("xb") as out:
                    shutil.copyfileobj(src, out, 1024 * 1024)
    # windeployqt contributes new 6.11 dependencies not named in the 6.8 donor.
    for path in qt_stage.rglob("*"):
        if path.is_file():
            name = path.relative_to(qt_stage).as_posix()
            if name not in {"veyra_qml_ui.exe", "qt.conf"}:
                copy(path, dest / name)
    for directory in ("qml/Veyra", "i18n"):
        shutil.copytree(snapshot / directory, dest / directory, dirs_exist_ok=True)
    for name in ("README.md", "README_CN.md", "THIRD_PARTY_NOTICES.md", "docs/BUILD_KBM.md"):
        copy(snapshot / name, dest / name)
    # Ship newly added resources from the fork alongside the donor inventory.
    for name in git("diff", "--name-only", "--diff-filter=AM", "v"+VERSION, commit, "--", "assets").splitlines():
        copy(snapshot / name, dest / name)
    for name in args.lock["forkPayload"]:
        if name.startswith("shaders/"):
            copy(build / name, dest / name)
        require_file(dest / name)
    for name in ("veyra_qml_ui.exe", "veyra_frame_analyzer.exe"):
        copy(build / name, dest / name)
    for name in ("veyra_qml_ui.exe", "veyra_portable_launcher.exe", "veyra_update_worker.exe", "portable-update-trust.json"):
        copy(build / name, job / ("bootstrap-" + gpu) / name)
    rows = [dict(path=p.relative_to(dest).as_posix(), size=p.stat().st_size, sha256=release.file_hash(p))
            for p in sorted(dest.rglob("*")) if p.is_file()]
    metadata = dict(schema=3, version=VERSION, gpuPackage=gpu, displayVersion=DISPLAY,
                    productSourceCommit=commit, sourceArchiveCommit=commit, qtVersion=qt.parent.name,
                    exeSha256=release.file_hash(build / "veyra_qml_ui.exe"), correspondingSource=source_assets,
                    upstreamDonorSha256=args.lock["donors"][gpu], files=rows)
    release.check_manifest(metadata, official, gpu, VERSION, commit, args.lock)
    (dest / "package-manifest.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("preflight", "build"), nargs="?", default="preflight")
    parser.add_argument("--cache", type=Path, default=ROOT.parent / ".veyra-build")
    args = parser.parse_args()
    cache = args.cache.resolve()
    args.version, args.lock, args.upstream = VERSION, release.release_lock(VERSION), cache / "downloads"
    commit = git("rev-parse", "HEAD")
    dirty = git("status", "--porcelain", "--untracked-files=normal")
    if args.action == "build":
        release.require(not dirty, "Commit or finish pending changes before building:\n" + dirty)
    subprocess.run(["git", "merge-base", "--is-ancestor", "v" + VERSION, commit], cwd=ROOT, check=True)
    sidecars = git("diff", "--name-only", "v" + VERSION, commit, "--", "src/virtualcam", "third_party/obs_virtualcam")
    release.require(not sidecars, "Virtual camera sources changed; review the donor sidecars:\n" + sidecars)
    shader_sources = git("diff", "--name-only", "--diff-filter=ACMR", "v" + VERSION, commit, "--", "shaders")
    for name in shader_sources.splitlines():
        stem = Path(name).with_suffix("").as_posix()
        release.require(any(p == stem + ".dxil" or p.startswith(stem + "_") for p in args.lock["forkPayload"]),
                        f"Review compiled output names for changed shader: {name}")
    options, qt, cmake = compile_options(cache)
    sys.path.insert(0, str(cache / "deps/py-modules"))
    installer = module("installer", ROOT / "scripts/package-windows-installer.py")
    tools = module("windows_tools", require_file(cache / "local_tools.py"))
    require_file(tools.VS / "VC/Auxiliary/Build/vcvars64.bat")
    iscc = require_file(cache / "kbm-2.2.1-release/inno/ISCC.exe")
    require_file(iscc.parent / "license.txt")
    innounp = require_file(cache / "repack-2.2.1-kbm/innounp/innounp.exe")
    pins = {}
    for name, digest in args.lock["sources"].items():
        path = args.upstream / name
        if not path.is_file():
            path = cache / "kbm-2.2.1-release/downloads" / name
        release.require(release.file_hash(require_file(path)) == digest, f"Source SHA-256 mismatch: {name}")
        pins[name] = path
    static = cache / "kbm-2.2.1-release/out" / STATIC_SOURCE
    check_static_source(cache, static)
    official = {gpu: inspect_donor(args, gpu, qt, options, installer) for gpu in release.GPU}
    if args.action == "preflight":
        print(f"Preflight OK. {len(pins)} pinned upstream source archives and local release inputs verified.")
        print(f"Current HEAD {commit}; " + ("uncommitted work present." if dirty else "working tree clean."))
        return
    release_dir = cache / "releases" / (STEM + "-" + commit[:12])
    release.require(not release_dir.exists(), f"Output already exists: {release_dir}")
    release_dir.parent.mkdir(exist_ok=True)
    job = Path(tempfile.mkdtemp(prefix="r224-", dir=cache))
    print(f"Building {commit} in {job}", flush=True)
    sources = job / "sources"
    sources.mkdir()
    archive = sources / (STEM + "-source.zip")
    subprocess.run(["git", "archive", "--format=zip", "-o", archive, commit], cwd=ROOT, check=True)
    snapshot, build, qt_stage = job / "src", job / "build", job / "qt"
    with ZipFile(archive) as z:
        release.require(z.comment == commit.encode(), "Source archive commit mismatch")
        z.extractall(snapshot)
    env = tools.env_for_build()
    env.update(TEMP=str(job), TMP=str(job), PYTHONDONTWRITEBYTECODE="1")
    env["PATH"] = os.pathsep.join((str(qt / "bin"), str(Path(options["VEYRA_FFMPEG_ROOT"]) / "bin"),
                                   str(Path(options["VEYRA_LIBDOVI_ROOT"]) / "bin"), env["PATH"]))
    def run(*command, cwd=job, timeout=900):
        subprocess.run(command, cwd=cwd, env=env, check=True, timeout=timeout)
    run(cmake, "-S", snapshot, "-B", build, "-G", "Ninja", *(f"-D{k}={v}" for k, v in options.items()))
    for target in ("veyra_remoteplay_chiaki", "veyra_sources", "veyra_pipeline", "veyra_engine", "veyra_qml_bridge"):
        run(cmake, "--build", build, "--parallel", "2", "--target", target)
    run(cmake, "--build", build, "--parallel", "2", "--target", "veyra_qml_ui", "veyra_frame_analyzer",
        "veyra_portable_launcher", "veyra_update_worker", "veyra_xbox_web_gamepad_tests",
        "veyra_remoteplay_boundary_tests", "veyra_ps5_prompt_color_tests")
    for name in ("veyra_xbox_web_gamepad_tests", "veyra_remoteplay_boundary_tests", "veyra_ps5_prompt_color_tests"):
        run(build / (name + ".exe"), cwd=build, timeout=300)
    run(build / "veyra_remoteplay_boundary_tests.exe", "--virtual", cwd=build, timeout=300)
    player = qt_stage / "veyra_qml_ui.exe"
    copy(build / player.name, player)
    run(qt / "bin/windeployqt.exe", "--release", "--no-compiler-runtime", "--no-translations",
        "--no-system-d3d-compiler", "--no-system-dxc-compiler", "--no-opengl-sw", "--skip-plugin-types", "qmltooling,generic",
        "--qmldir", snapshot / "qml", player)
    prefix = f"https://github.com/{release.FORK}/releases/download/v{DISPLAY}/"
    static_name = STEM + "-static-dependencies-source.zip"
    copy(static, sources / static_name)
    links = dict(application=prefix + archive.name, staticDependencies=prefix + static_name,
                 qt=f"https://download.qt.io/archive/qt/{'.'.join(qt.parent.name.split('.')[:2])}/{qt.parent.name}/single/")
    for key, pattern in (("ffmpeg", "FFmpeg-"), ("chiakiAndLibdovi", "remoteplay-dovi"), ("rdna3Network", "rdna3-network")):
        name, = [n for n in pins if pattern in n]
        links[key] = prefix + name
        if pins[name].parent != args.upstream:
            copy(pins[name], sources / name)
    for gpu in release.GPU:
        stage(args, gpu, official[gpu], snapshot, build, qt_stage, qt, job, commit, links)
    run(sys.executable, "-B", snapshot / "scripts/kbm-release.py", "build", "--version", VERSION, "--commit", commit,
        "--upstream", args.upstream, "--out", release_dir, "--inputs", job, "--work", job, "--sources", sources,
        "--iscc", iscc, "--innounp", innounp, timeout=None)
    print("Verified local release:", release_dir)


if __name__ == "__main__":
    main()
