"""Exercise a separately rebuilt qtbase on a disposable copy of a verified stage.

The SDK-based product, its manifest and all test executables stay unchanged.
No rebuilt library or application binary is published by this diagnostic.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

from tools import build_qt_component_inventory as inventory
from tools import stage_qt_product as product

ROOT = Path(__file__).resolve().parents[1]
OPTIONS = ("-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=ON",
           "-DQT_BUILD_TESTS=OFF", "-DQT_BUILD_EXAMPLES=OFF", "-DQT_BUILD_TOOLS_BY_DEFAULT=OFF")


def build_qt(archive: Path, source: dict, work: Path, targets: list[str]) -> Path:
    if not targets or not all(re.fullmatch("[A-Za-z][A-Za-z0-9_]*", target) for target in targets):
        raise ValueError("invalid qtbase target list")
    if archive.stat().st_size != source["bytes"] or product.sha256_path(archive) != source["sha256"]:
        raise ValueError("qtbase source archive identity")
    # CMake's Qt autogen rules use resolved filenames. Passing an 8.3 alias
    # here would give Ninja a second name for the same generated moc.exe.
    work = work.resolve(strict=True)
    src = work / inventory.SOURCE_PREFIX
    build = work / "build"
    if src.exists() or build.exists():
        raise ValueError("qtbase build directories must be fresh")
    with tarfile.open(archive, "r:xz") as tar:
        tar.extractall(work, filter="data")
    inventory.check_source_members(source, {inventory.SOURCE_PREFIX + name: (src / name).read_bytes()
                                            for name in (".tag", ".cmake.conf")})
    subprocess.run(["cmake", "-S", src, "-B", build, *OPTIONS], check=True)
    subprocess.run(["cmake", "--build", build, "--parallel", "3", "--target", *targets], check=True)
    return build


def replacement_copy(stage: Path, directory: Path, build: Path, deployed: list[str]) -> dict:
    """Use only the compiled outputs for the exact Qt file set. No manifest rewrite."""
    original = product.verify_staging(stage)
    if directory.exists() or directory.resolve().is_relative_to(stage.resolve()):
        raise ValueError("replacement requires a fresh directory outside staging")
    raw = product.read_json(stage / product.MANIFEST_PATH)
    runtime = sorted(name for name, entry in raw["files"].items()
                     if (entry["component"], entry["role"]) == ("qt", "runtime"))
    if not deployed or runtime != sorted(deployed):
        raise ValueError("Qt runtime file set differs from deployment")
    replacements = {}
    for name in runtime:
        path = build / ("plugins" if "/" in name else "bin") / name
        if not path.is_file() or not path.resolve().is_relative_to(build.resolve()):
            raise ValueError(f"missing rebuilt Qt file: {name}")
        data = path.read_bytes()
        product.pe_identity(data, executable=False)
        digest = product.sha256_bytes(data)
        original_digest = raw["files"][name]["sha256"]
        if digest == original_digest:
            raise ValueError(f"unchanged Qt file: {name}")
        replacements[name] = {"sdk_sha256": original_digest, "rebuilt_sha256": digest, "bytes": len(data)}

    shutil.copytree(stage, directory)
    if product.verify_staging(directory) != original:
        raise ValueError("stage copy mismatch")
    for name in runtime:
        shutil.copyfile(build / ("plugins" if "/" in name else "bin") / name, directory / name)
    verify_copy(stage, directory, replacements)
    return replacements


def verify_copy(stage: Path, directory: Path, replacements: dict) -> None:
    files = product.relative_files(stage)
    if product.relative_files(directory) != files:
        raise ValueError("replacement added or removed a file")
    for name in files:
        expected = (replacements[name]["rebuilt_sha256"] if name in replacements
                    else product.sha256_path(stage / name))
        if product.sha256_path(directory / name) != expected:
            raise ValueError(f"replacement changed unexpected bytes: {name}")
    # The original package verifier must continue to reject this altered copy.
    try:
        product.verify_staging(directory)
    except product.StagingError as error:
        if str(error) not in {f"file_identity:{name}" for name in replacements}:
            raise
    else:
        raise ValueError("replacement passed original SDK identity gate")


def run(stage: Path, archive: Path, observer: Path) -> dict:
    from tools.smoke_qt_archive import launch
    original = product.verify_staging(stage)
    manifest = product.read_json(stage / product.MANIFEST_PATH)
    if (manifest["identity"]["entry_executable"] != product.ENTRY or manifest["source"]["dirty"] or
            manifest["source"]["development_override"]):
        raise ValueError("expected the clean product entry")
    bundled = product.read_json(stage / product.QT_INVENTORY_STAGED)
    if bundled != product.read_json(ROOT / inventory.INVENTORY_PATH):
        raise ValueError("staged inventory is not the reviewed source inventory")
    names = inventory.derive_deployed_files(product.read_json(ROOT / product.CONTRACT_PATH))
    targets = [bundled["deployed_files"][name]["module_package"] for name in names]
    source = bundled["source"]
    with tempfile.TemporaryDirectory(prefix="tfqt-", dir=os.environ.get("RUNNER_TEMP")) as temp:
        work = Path(temp).resolve(strict=True)
        build = build_qt(archive, source, work, targets)
        copy = work / "replacement"
        changes = replacement_copy(stage, copy, build, names)
        observations = {}
        for case, options in (("grid", {"grid_observer": observer}), ("cancel", {"close_window": True})):
            home = work / f"private-{case}"
            home.mkdir()
            observations[case] = launch(copy, home, qt_candidates=names, **options)
            verify_copy(stage, copy, changes)
        if original != product.verify_staging(stage):
            raise ValueError("original stage changed")
        return {"schema": "termforge-qt-source-replacement-v1", "source": manifest["source"],
                "original_manifest_sha256": original["manifest_sha256"], "qt_source": source,
                "compiler": os.environ.get("VCToolsVersion"), "sdk": os.environ.get("WindowsSDKVersion"),
                "cmake_options": OPTIONS, "targets": targets, "replaced": changes,
                "entry_sha256": product.sha256_path(copy / product.ENTRY), "original_preserved": True,
                "modified_copy_rejected_by_verifier": True, "observations": observations,
                "scope": "Only observed loaded modules and exercised workflows. No distribution approval."}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--staging", type=Path, required=True)
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--grid-observer", type=Path, required=True)
    parser.add_argument("--summary", type=Path, required=True)
    args = parser.parse_args()
    stage = args.staging.resolve(strict=True)
    observer = args.grid_observer.resolve(strict=True)
    if (observer.is_relative_to(stage) or not observer.is_file() or args.summary.exists() or
            args.summary.resolve().is_relative_to(stage)):
        parser.error("use an independent grid observer and new summary file outside staging")
    outcome = run(stage, args.archive.resolve(strict=True), observer)
    with args.summary.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(outcome, output, ensure_ascii=True, indent=2)
        output.write("\n")
    print(json.dumps(outcome, ensure_ascii=True))


if __name__ == "__main__":
    main()
