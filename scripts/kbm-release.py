"""Package the two KBMouse GPU editions and check the bytes delivered to users."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from urllib.request import Request, urlopen
from zipfile import ZipFile, ZIP_DEFLATED


SCRIPTS = Path(__file__).resolve().parent
GPU = ("AMD", "NVIDIA")
RELEASE_LOCKS = SCRIPTS / "kbm-releases"
FORK = "MrBeanCpp/Veyra-KBMouse"
EQUIPMENT = ("runtime/", "runtime_local/", "virtualcam/", "media/", "shaders/", "GameSub/")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def file_hash(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def release_lock(version):
    require(re.fullmatch(r"(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}", version), "Expected major.minor.patch")
    path = RELEASE_LOCKS / (version + ".json")
    require(path.is_file(), f"Missing reviewed release inputs: {path}")
    lock = json.loads(path.read_bytes())
    require(set(lock["donors"]) == set(GPU) and lock["sources"], "Incomplete release pins")
    require(all(re.fullmatch(r"[\w.-]+\.zip", name) for name in lock["sources"]), "Invalid source filename")
    require(all(re.fullmatch(r"[0-9a-f]{64}", value) for group in ("sources", "donors")
                for value in lock[group].values()), "Invalid SHA-256 pin")
    return lock


def payload_directory(version, lock):
    layout = lock.get("layout", "versioned")
    require(layout in ("app", "versioned"), "Unknown portable layout")
    return "app/" if layout == "app" else f"versions/{version}/"


def check_manifest(meta, official, gpu, version, commit, lock):
    require(meta["gpuPackage"] == official["gpuPackage"] == gpu, "GPU edition mismatch")
    require(meta["version"] == official["version"] == version, "Upstream version mismatch")
    require(meta["productSourceCommit"] == meta["sourceArchiveCommit"] == commit, "KBMouse source mismatch")
    require(meta["displayVersion"] == version + "-kbm", "KBMouse display version mismatch")
    rows = {r["path"]: r["sha256"].lower() for r in meta["files"]}
    require(len({n.casefold() for n in rows}) == len(meta["files"]), "Duplicate manifest path")
    omitted = set(lock.get("removedUpstreamMapping", []))
    require(omitted <= {row["path"] for row in official["files"]}, "Stale upstream mapping exclusions")
    require(not omitted.intersection(rows), "Removed upstream key mapping is present in the fork")
    missing = set(lock.get("forkPayload", ())) - rows.keys()
    require(not missing, f"{gpu} missing KBMouse components: {sorted(missing)}")
    for row in official["files"]:
        name = row["path"]
        if name in omitted:
            continue
        if name.startswith("licenses/qt/sbom/"):
            # The 2.2.1 donor names the Qt version in SBOM paths, not in its header.
            name = re.sub(r"(?<=-)\d+\.\d+\.\d+(?=\.)", meta["qtVersion"], name)
        require(name in rows, f"{gpu} missing upstream component: {name}")
        runtime_dll = (lock.get("protectRootRuntimeDlls", False) and "/" not in name
                       and name.lower().endswith(".dll") and not name.startswith("Qt6"))
        if name.startswith(EQUIPMENT) or name.endswith("-runtime-manifest.json") or runtime_dll:
            require(rows[name] == row["sha256"].lower(), f"{gpu} changed upstream component: {name}")
    return rows


def upstream_manifest(args, gpu):
    path = args.upstream / f"Veyra-{args.version}-{gpu}-win64-portable.zip"
    require(file_hash(path) == args.lock["donors"][gpu], f"Unrecognized upstream ZIP: {path}")
    with ZipFile(path) as archive:
        name = path.stem + "/" + payload_directory(args.version, args.lock) + "package-manifest.json"
        require(name in archive.namelist(), f"Upstream package layout differs from release lock: {path}")
        return json.loads(archive.read(name))


def check_fork_resources(source_zip, commit, rows):
    with ZipFile(source_zip) as archive:
        require(archive.comment == commit.encode("ascii"), "Mismatched fork source archive")
        main = "qml/Veyra/Main.qml"
        prefixes = [n[:-len(main)] for n in archive.namelist() if n == main or n.endswith("/" + main)]
        require(len(prefixes) == 1, "Expected one fork QML tree in source archive")
        prefix = prefixes[0]
        for info in archive.infolist():
            rel = info.filename.removeprefix(prefix)
            if info.is_dir() or not info.filename.startswith(prefix) or not rel.startswith(("qml/Veyra/", "i18n/")):
                continue
            with archive.open(info) as f:
                digest = hashlib.file_digest(f, "sha256").hexdigest()
            require(rows.get(rel) == digest, f"Missing or stale fork resource: {rel}")


def build_pair(args, gpu, official, out, scratch):
    spec = importlib.util.spec_from_file_location("installer", SCRIPTS / "package-windows-installer.py")
    installer = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(installer)
    stage = args.inputs / f"stage-{gpu}"
    build = args.inputs / f"bootstrap-{gpu}"
    # This fork uses a manual update URL and its own release audit.
    _, _, payload, manifest = installer.read_stage(stage, build, local_test=True)
    check_manifest(json.loads(manifest.read_bytes()), official, gpu, args.version, args.commit, args.lock)
    name = f"Veyra-{args.version}-kbm-{gpu}-win64-portable"
    with ZipFile(out / (name + ".zip"), "x", ZIP_DEFLATED, compresslevel=3) as archive:
        prefix = name + "/" + payload_directory(args.version, args.lock)
        for rel, path in payload.items():
            archive.write(path, prefix + rel)
        archive.write(manifest, prefix + manifest.name)
        archive.write(build / installer.portable.WORKER, prefix + installer.portable.WORKER)
        archive.write(build / "veyra_portable_launcher.exe", name + "/Veyra.exe")
        archive.write(build / "portable-update-trust.json", name + "/portable-update-trust.json")
        archive.writestr(name + "/current-version.txt", args.version + "\n\n")
        archive.writestr(name + "/portable-package.txt", f"VEYRA_PORTABLE_V1\n{gpu}\n")
        for doc in ("README.md", "README_CN.md"):
            archive.write(stage / doc, name + "/" + doc)
        archive.writestr(name + "/START-HERE.txt", "运行 Veyra.exe。 Start Veyra.exe. See README_CN.md or README.md.\n")
    subprocess.run([sys.executable, "-B", SCRIPTS / "package-windows-installer.py", "--kbm",
                    "--local-test", "--artifact-root", scratch, "--stage", stage, "--build", build,
                    "--output", out, "--work-dir", scratch, "--log", scratch / (gpu + ".log"),
                    "--iscc", args.iscc], check=True)


def smoke_player(player, scratch, gpu):
    system = Path(os.environ["SystemRoot"])
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("VEYRA_", "QT_", "QML_", "QSG_"))}
    env.update(PATH=os.pathsep.join(map(str, (system / "System32", system))), QT_QPA_PLATFORM="windows",
               TEMP=str(scratch), TMP=str(scratch))
    for kind in ("ps5", "capture"):
        stem = scratch / f"{gpu}-{kind}"
        log = stem.with_suffix(".log")
        env.update(VEYRA_LOG_FILE=str(log), QML_DISK_CACHE_PATH=str(stem.with_suffix(".cache")),
                   VEYRA_TEST_QML_CACHE_ROOT=str(stem.with_suffix(".cache")))
        subprocess.run([player, "--data-dir", stem.with_suffix(".data"), "--dialog", kind,
                        "--exit-after", "4200"], env=env, cwd=player.parent, check=True, timeout=45)
        trace = log.read_text(encoding="utf-8", errors="replace")
        require("exit-after elapsed" in trace and "test data directory" in trace and
                not any(msg in trace for msg in ("QQmlApplicationEngine failed", "ReferenceError",
                                                 "is not a type", "no Qt platform plugin")),
                f"{gpu} {kind} startup failed")


def verify_pair(args, gpu, official, out, scratch):
    name = f"Veyra-{args.version}-kbm-{gpu}-win64-portable"
    version_dir = payload_directory(args.version, args.lock)
    setup = out / (name.removesuffix("-portable") + "-setup.exe")
    dest = scratch / ("installed-" + gpu)
    subprocess.run([args.innounp, "-x", "-a", "-b", "-q", "-y", "-d" + str(dest),
                    setup, r"{app}\*"], cwd=scratch, check=True, stdout=subprocess.DEVNULL)
    root = dest / "{app}"
    installed = {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}
    with ZipFile(out / (name + ".zip")) as z:
        entries = [i for i in z.infolist() if not i.is_dir()]
        prefix = name + "/"
        require(all(i.filename.startswith(prefix) for i in entries), "Unexpected ZIP root")
        names = {i.filename[len(prefix):] for i in entries}
        require(len({n.casefold() for n in names}) == len(entries), "Duplicate ZIP entry")
        manifest = version_dir + "package-manifest.json"
        meta = json.loads(z.read(prefix + manifest))
        rows = check_manifest(meta, official, gpu, args.version, args.commit, args.lock)
        if args.lock.get("forkPayload"):
            source_dir = args.sources if args.action == "build" else out
            check_fork_resources(source_dir / f"Veyra-{args.version}-kbm-source.zip", args.commit, rows)
        require(meta["exeSha256"].lower() == rows["veyra_qml_ui.exe"], "Player identity mismatch")
        shared = {version_dir + rel for rel in rows} | {
            manifest, version_dir + "veyra_update_worker.exe", "Veyra.exe",
            "portable-update-trust.json", "portable-package.txt"}
        require(names == shared | {"current-version.txt", "START-HERE.txt", "README.md", "README_CN.md"},
                "Unexpected or missing portable files")
        require(installed.keys() == shared | {"veyra-installation.txt", version_dir + "licenses/INNO-SETUP.txt"},
                "Unexpected or missing installer files")
        require(z.read(prefix + "current-version.txt").decode().strip() == args.version, "Launcher version mismatch")
        require(z.read(prefix + "portable-package.txt").decode().splitlines() == ["VEYRA_PORTABLE_V1", gpu],
                "Launcher GPU mismatch")
        require(installed["veyra-installation.txt"].read_text() == "VeyraKBMouse.Win64." + gpu,
                "Installer edition mismatch")
        for rel in names:
            with z.open(prefix + rel) as f:
                digest = hashlib.file_digest(f, "sha256").hexdigest()
            if rel in shared:
                require(file_hash(installed[rel]) == digest, f"Installer differs from ZIP: {rel}")
            if rel.startswith(version_dir) and rel[len(version_dir):] in rows:
                require(rows[rel[len(version_dir):]] == digest, f"Payload differs from manifest: {rel}")
        player = installed[version_dir + "veyra_qml_ui.exe"]
        binary = player.read_bytes()
        for marker in (b"MWStartVideoCapture", b"No stable ID; refusing ordinal mapping",
                       b"dispatch input extent/format/device mismatch"):
            require(marker in binary, f"Missing capture or FidelityFX build support: {marker!r}")
        require(b"FidelityFX SDK not compiled into this build" not in binary, "FidelityFX built as a stub")
        # Match the exact embedded VB-CABLE ZIP, starting at its first local ZIP header.
        zip_header = bytes.fromhex("504b0304140000000800a2435f5da12952638d090000612c000016000000")
        start = binary.find(zip_header + b"vbMmeCable64_win10")
        require(start >= 0 and hashlib.sha256(binary[start:start + 1324680]).hexdigest()
                == "bc44e8974191a5a2427d6c979e2dab08dbb09925f3f435dfa2f0ba3e45b6eb90",
                "Missing or changed embedded VB-CABLE package")
        # The installer creates current-version.txt during installation. Smoke-test
        # the actual portable archive, whose launcher state is shipped as a file.
        for rel in names:
            require(not re.search(r'[\x00-\x1f\\:"*?<>|]', rel)
                    and all(part not in ("", ".", "..") and not part.endswith((" ", "."))
                            and not PureWindowsPath(part).is_reserved() for part in rel.split("/")),
                    f"Unsafe portable path: {rel}")
        portable_root = scratch / gpu
        for entry in entries:
            target = portable_root / entry.filename[len(prefix):]
            target.parent.mkdir(parents=True, exist_ok=True)
            with z.open(entry) as source, target.open("xb") as output:
                shutil.copyfileobj(source, output)
        smoke_player(portable_root / "Veyra.exe", scratch, gpu)
        print(f"{gpu}: {len(rows)} manifest entries verified in ZIP and Setup; PS5/capture startup passed", flush=True)
        return meta["correspondingSource"]


def source_assets(sources, version):
    prefix = f"https://github.com/{FORK}/releases/download/v{version}-kbm/"
    assets = set()
    for key in ("application", "ffmpeg", "chiakiAndLibdovi", "staticDependencies"):
        require(sources.get(key), f"Missing corresponding source entry: {key}")
    for url in sources.values():
        if url.startswith(prefix):
            name = url[len(prefix):]
            require(re.fullmatch(r"[\w.-]+\.zip", name), f"Invalid source filename: {name}")
            assets.add(name)
    return assets


def check_uploaded(args):
    data = subprocess.check_output(["gh", "release", "view", "v" + args.version + "-kbm",
                                    "--repo", FORK, "--json", "assets"])
    online = {a["name"]: a["digest"] for a in json.loads(data)["assets"]}
    sums = args.out / "SHA256SUMS.txt"
    expected = {}
    for line in sums.read_text().splitlines():
        digest, name = line.split("  ", 1)
        require(re.fullmatch(r"[0-9a-f]{64}", digest) and re.fullmatch(r"[\w.-]+", name)
                and name not in expected, f"Invalid checksum entry: {line}")
        expected[name] = digest
    source_links = set()
    for gpu in GPU:
        stem = f"Veyra-{args.version}-kbm-{gpu}-win64"
        zipname = stem + "-portable.zip"
        with ZipFile(args.out / zipname) as archive:
            path = zipname[:-4] + "/" + payload_directory(args.version, args.lock) + "package-manifest.json"
            sources = json.loads(archive.read(path))["correspondingSource"]
        required = source_assets(sources, args.version) | {zipname, stem + "-setup.exe"}
        require(required <= expected.keys(), f"Checksum entries missing: {sorted(required - expected.keys())}")
        asset_prefix = f"https://github.com/{FORK}/releases/download/v{args.version}-kbm/"
        source_links.update(url for url in sources.values() if not url.startswith(asset_prefix))
    expected[sums.name] = file_hash(sums)
    for name, digest in expected.items():
        require(online.get(name) == "sha256:" + digest, f"Missing or different GitHub asset: {name}")
    for url in sorted(source_links):
        require(url.startswith("https://"), f"Invalid public source URL: {url}")
        with urlopen(Request(url, method="HEAD"), timeout=30) as response:
            require(response.status == 200, f"Source URL returned {response.status}: {url}")
    print(f"GitHub: {len(expected)} assets match; {len(source_links)} public source links accessible")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("build", "verify", "check-upload"))
    parser.add_argument("--version", required=True)
    parser.add_argument("--commit", help="full application source commit")
    for option in ("out", "upstream", "inputs", "sources", "iscc", "innounp", "work"):
        parser.add_argument("--" + option, required=option == "out", type=lambda p: Path(p).resolve())
    args = parser.parse_args()
    try:
        args.lock = release_lock(args.version)
    except ValueError as error:
        parser.error(str(error))
    if args.action == "check-upload":
        return check_uploaded(args)
    if not (args.upstream and args.innounp and args.work and re.fullmatch(r"[0-9a-f]{40}", args.commit or "")):
        parser.error("build and verify require --upstream, --innounp, --work and --commit")
    building = args.action == "build"
    if building and (not all((args.inputs, args.sources, args.iscc)) or args.out.exists()):
        parser.error("build requires --inputs, --sources, --iscc and a new output directory")
    args.work.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=args.work) as temp:
        scratch = Path(temp)
        out = args.out
        if building:
            out = scratch / "release"
            out.mkdir()
        required_sources = set()
        for gpu in GPU:
            official = upstream_manifest(args, gpu)
            if building:
                build_pair(args, gpu, official, out, scratch)
            required_sources.update(source_assets(verify_pair(args, gpu, official, out, scratch), args.version))
        if building:
            source_hashes = args.lock["sources"]
            required_sources.update(source_hashes)
            for name in sorted(required_sources):
                source = args.sources / name
                if name in source_hashes:
                    if not source.exists():
                        source = args.upstream / name
                    require(file_hash(source) == source_hashes[name], f"Source archive hash mismatch: {name}")
                with ZipFile(source) as z:
                    require(z.testzip() is None, f"Damaged source archive: {name}")
                    if name == f"Veyra-{args.version}-kbm-source.zip":
                        require(z.comment == args.commit.encode("ascii"), "git archive source commit mismatch")
                shutil.copyfile(source, out / name)
            lines = [f"{file_hash(p)}  {p.name}\n" for p in sorted(out.iterdir())]
            (out / "SHA256SUMS.txt").write_text("".join(lines), encoding="ascii", newline="\n")
            # Use the same volume; expose the final directory only after both editions pass.
            out.rename(args.out)


if __name__ == "__main__":
    main()
