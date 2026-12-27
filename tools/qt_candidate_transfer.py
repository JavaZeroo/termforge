"""Reassemble a verified Windows test build without uploading Qt or the CRT."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import tempfile
import time
import zipfile

if __package__:
    from . import stage_qt_product as product
    from . import prepare_qt_build as prepare
    from .build_qt_component_inventory import derive_deployed_files, InventoryError
else:
    import stage_qt_product as product
    import prepare_qt_build as prepare
    from build_qt_component_inventory import derive_deployed_files, InventoryError


def write_archive(stage: Path, archive: Path, expected: str | None = None) -> str:
    """Package a verified tree independent of restore order, host timestamps and zlib."""
    manifest = product.read_json(stage / product.MANIFEST_PATH)
    timestamp = time.gmtime(manifest["source"]["commit_timestamp"])[:6]
    # A stored ZIP is larger, but its exact digest can also be reproduced by
    # an independent runner with a different compression library.
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_STORED) as bundle:
        for name in product.relative_files(stage):
            member = zipfile.ZipInfo(name, timestamp)
            member.create_system = 3
            member.external_attr = 0o100644 << 16
            bundle.writestr(member, (stage / name).read_bytes())
    digest = product.sha256_path(archive)
    if expected is not None and digest != expected:
        raise ValueError("archive SHA-256 differs from the original build")
    return digest


def carried_file(name: str) -> bool:
    # Explicit list for CI. A future runtime dependency must never end up in
    # the uploaded subset just because it was added to the staging manifest.
    return name in {
        product.ENTRY, "LICENSE", product.FEATURES_PATH, product.GUIDE_PATH,
        product.NOTICES_PATH, product.QT_NOTICES_PATH,
        "conpty-backend/conpty.dll", "conpty-backend/OpenConsole.exe",
        "conpty-backend/LICENSE", "conpty-backend/NOTICE.md", "conpty-backend/manifest.json",
        "assets/fonts/OFL.txt", "assets/fonts/RobotoMono-Regular.ttf", "assets/fonts/README.md",
        "licenses/qt/components.json",
    } or bool(re.fullmatch(r"licenses/qt/[a-zA-Z0-9.+_-]+\.txt", name))


def transfer(source: Path, output: Path, commit: str, *, runtime: Path | None = None,
             manifest_sha256: str | None = None) -> dict:
    """Create the small subset, or restore it from an independent local runtime."""
    if output.exists():
        raise product.StagingError("output_exists")
    available = set(product.relative_files(source))
    raw = (source / product.MANIFEST_PATH).read_bytes()
    digest = product.sha256_bytes(raw)
    if runtime is None:
        if digest != product.verify_staging(source)["manifest_sha256"]:
            raise product.StagingError("manifest_changed")
    elif digest != manifest_sha256:
        raise product.StagingError("transfer_manifest_identity")
    manifest = json.loads(raw)
    identity = manifest["source"]
    if (manifest["schema"] not in product.DOCUMENTED_SCHEMAS or not re.fullmatch("[0-9a-f]{40}", commit) or
            identity["commit"] != commit or identity["dirty"] or identity["development_override"] or
            manifest["identity"]["entry_executable"] != product.ENTRY):
        raise product.StagingError("transfer_source_identity")
    files = manifest["files"]
    selected = {name for name in files if carried_file(name)}
    deferred = set(files) - selected
    if not {product.ENTRY, "LICENSE", "conpty-backend/conpty.dll", "conpty-backend/OpenConsole.exe",
            "conpty-backend/LICENSE", "conpty-backend/manifest.json"} <= selected:
        raise product.StagingError("transfer_entry_set")
    for name in deferred:
        spec = files[name]
        if not (spec["component"] == "msvc_runtime" or
                (spec["component"], spec["role"]) == ("qt", "runtime")):
            raise product.StagingError(f"transfer_unclassified:{name}")
    if runtime is not None:
        if available != selected | {product.MANIFEST_PATH}:
            raise product.StagingError("transfer_file_set")
        # Enumerate before reading. Only real, non-reparse files at these
        # exact relative paths may fill missing members of the original tree.
        if not deferred <= set(product.relative_files(runtime)):
            raise product.StagingError("transfer_runtime_missing")

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix="qt-transfer-") as tmp:
        stage = Path(tmp) / "files"
        stage.mkdir()
        (stage / product.MANIFEST_PATH).write_bytes(raw)
        for name in sorted(selected if runtime is None else files):
            origin = source if name in selected else runtime
            data = (origin / name).read_bytes()
            if len(data) != files[name]["bytes"] or product.sha256_bytes(data) != files[name]["sha256"]:
                raise product.StagingError(f"transfer_file_identity:{name}")
            destination = stage / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        if runtime is not None:
            result = product.verify_staging(stage)
        else:
            result = {"operation": "subset", "manifest_sha256": digest,
                      "carried": len(selected), "local": len(deferred)}
        stage.rename(output)
    return result


def restore_from_archives(source: Path, output: Path, commit: str, manifest_sha256: str,
                          cache: Path, offline: bool) -> dict:
    """Restore the exact runtime from the pinned archives without installing an SDK."""
    if output.exists():
        raise product.StagingError("output_exists")
    if product.sha256_path(source / product.MANIFEST_PATH) != manifest_sha256:
        raise product.StagingError("transfer_manifest_identity")
    archive = product.read_json(prepare.ROOT / "third_party/qt/manifest.json")["official_binary_archive"]
    names = derive_deployed_files(product.read_json(prepare.ROOT / product.CONTRACT_PATH))
    if not names or any(not re.fullmatch(r"(?:[a-zA-Z0-9_-]+/)?[a-zA-Z0-9_-]+\.dll", name) for name in names):
        raise product.StagingError("transfer_runtime_names")
    # Select archive members only from the checked-out deployment contract.
    # CMake is only the archive reader. The Qt SDK and CRT installer are not run.
    members = {name: ("plugins/" if "/" in name else "bin/") + name for name in names}
    package = prepare.acquire(cache.resolve(), archive["archive"], archive["url"],
                              archive["bytes"], archive["sha256"], offline)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix="qt-restore-") as tmp:
        work = Path(tmp)
        qt = work / "qt"
        qt.mkdir()
        prepare.run_tool(["cmake", "-E", "tar", "xf", str(package), *members.values()], cwd=qt)
        if set(product.relative_files(qt)) != set(members.values()):
            raise product.StagingError("transfer_runtime_members")
        staging = work / "runtime"
        staging.mkdir()
        prepare.prepare_runtime(cache.resolve(), staging, offline)
        runtime = staging / "crt"
        for name, member in members.items():
            path = runtime / name
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("xb") as out:
                out.write((qt / member).read_bytes())
        return transfer(source, output, commit, runtime=runtime, manifest_sha256=manifest_sha256)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("subset", "restore"))
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--runtime", type=Path, help="Flat deployed runtime, with Qt plugins and CRT license")
    parser.add_argument("--archives", type=Path, help="Cache of pinned Qt and CRT archives in place of --runtime")
    parser.add_argument("--offline", action="store_true", help="Require all original archives in --archives")
    parser.add_argument("--manifest-sha256", help="Use the original CI staging summary, independently of the subset")
    args = parser.parse_args()
    restore = args.action == "restore"
    if sum(v is not None for v in (args.runtime, args.archives)) != int(restore) or (
            args.manifest_sha256 is not None) != restore or (args.offline and not args.archives):
        parser.error("restore requires --manifest-sha256 and either --runtime or --archives [--offline]")
    try:
        if args.archives:
            result = restore_from_archives(args.source, args.out, args.commit, args.manifest_sha256,
                                           args.archives, args.offline)
        else:
            result = transfer(args.source, args.out, args.commit, runtime=args.runtime,
                              manifest_sha256=args.manifest_sha256)
    except (OSError, KeyError, ValueError, TypeError, product.StagingError, prepare.PreparationError,
            InventoryError) as error:
        parser.error(str(error))
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
