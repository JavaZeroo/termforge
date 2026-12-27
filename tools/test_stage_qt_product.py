"""Offline contract tests for the Qt product staging tool; no build or GUI access."""
from __future__ import annotations

from contextlib import redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile

if __package__:
    from . import qt_candidate_transfer as candidate, stage_qt_product
    from .qt_candidate_transfer import transfer
    from .prepare_qt_build import tree_identity
else:
    import qt_candidate_transfer as candidate
    import stage_qt_product
    from qt_candidate_transfer import transfer
    from prepare_qt_build import tree_identity

REAL_ROOT = Path(__file__).resolve().parents[1]
CONTRACT = (REAL_ROOT / "packaging/qt-product/manifest.json").read_bytes()
PREPARE_TOOL = (REAL_ROOT / "tools/prepare_qt_build.py").read_bytes()
CRT_NAMES = ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll")
FAKE_ICU = b"windows system icu forwarder fixture\n"


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def pe_fixture(kind: str = "exe") -> bytes:
    """Small valid PE32+ AMD64 fixture; never executed as a program."""
    data = bytearray(1024)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 128)
    data[128:132] = b"PE\0\0"
    characteristics = 0x22 if kind == "exe" else 0x2022
    struct.pack_into("<HHIIIHH", data, 132, 0x8664, 1, 0, 0, 0, 240, characteristics)
    struct.pack_into("<H", data, 152, 0x20B)
    struct.pack_into("<I", data, 212, 512)
    return bytes(data)


def git(root: Path, *arguments: str) -> str:
    result = subprocess.run(
        ["git", "-C", str(root), "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
         *arguments], check=True, capture_output=True, text=True, timeout=30)
    return result.stdout.strip()


def make_deployed_names(contract: dict) -> list[str]:
    return list(contract["qt_deployed"]["libraries"]) + list(contract["qt_deployed"]["plugins"])


class Fixture:
    """A synthetic repository, dependency preparation and build output."""

    def __init__(self, case: unittest.TestCase):
        temporary = tempfile.TemporaryDirectory(prefix="termforge staging fixture ")
        case.addCleanup(temporary.cleanup)
        base = Path(temporary.name)
        self.root = base / "repo"
        self.deps = base / "deps"
        self.build = base / "build"
        self.system = base / "system"
        self.summary = base / "preparation.json"
        self.contract = json.loads(CONTRACT.decode("utf-8"))
        (self.root / "tools").mkdir(parents=True)
        (self.root / "tools/prepare_qt_build.py").write_bytes(PREPARE_TOOL)
        for directory in ("assets/fonts", "docs", "third_party/qt/LICENSES", "third_party/conpty",
                          "third_party/msvc_runtime", "packaging/qt-product"):
            (self.root / directory).mkdir(parents=True, exist_ok=True)
        (self.root / "packaging/qt-product/manifest.json").write_bytes(CONTRACT)
        (self.root / stage_qt_product.GUIDE_SOURCE).write_bytes(
            (REAL_ROOT / stage_qt_product.GUIDE_SOURCE).read_bytes())
        (self.root / "LICENSE").write_text("MIT fixture\n", encoding="utf-8")
        (self.root / "docs/FEATURES.md").write_text(
            "# 能力\n\n[许可](../LICENSE) [本节](#能力) [上游](https://example.org/info)\n",
            encoding="utf-8")
        self._fonts()
        self._manifests()
        self._dependencies()
        self._component_evidence()
        self._build_output()
        self._commit()

    def _fonts(self):
        fonts = self.root / "assets/fonts"
        (fonts / "RobotoMono-Regular.ttf").write_bytes(b"font fixture bytes\n")
        (fonts / "OFL.txt").write_text("OFL fixture text\n", encoding="utf-8")
        (fonts / "README.md").write_text("# font fixture notes\n", encoding="utf-8")
        manifest = {
            "schema": "termforge-font-resource-v1",
            "name": "Roboto Mono", "style": "Regular (static)",
            "upstream": {"repository": "fixture", "fixed_commit": "a" * 40, "acquired": "2026-01-01"},
            "license": {"spdx": "OFL-1.1", "bundled_path": "OFL.txt"},
            "files": {},
            "deployment": {"source_directory": "assets/fonts", "staged_directory": "assets/fonts",
                           "additional_documentation": "README.md", "required": True},
        }
        for name, upstream in (("RobotoMono-Regular.ttf", "fonts/ttf/RobotoMono-Regular.ttf"),
                               ("OFL.txt", "OFL.txt")):
            data = (fonts / name).read_bytes()
            manifest["files"][name] = {"bytes": len(data), "sha256": digest(data), "upstream_path": upstream}
        (fonts / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    def _manifests(self):
        license_data = b"LGPL fixture text\n"
        (self.root / "third_party/qt/LICENSES/LGPL-3.0-only.txt").write_bytes(license_data)
        qt_manifest = {
            "version": "6.10.3", "architecture": "win64_msvc2022_64",
            "official_binary_archive": {"sha256": "a" * 64},
            "source": {
                "module": "qtbase", "commit": "d" * 40, "version_tag": "v6.10.3",
                "repository": "https://code.qt.io/qt/qtbase.git",
                "source_archive_url": "https://download.qt.io/qtbase-everywhere-src-6.10.3.tar.xz",
                "source_archive_bytes": 1234, "source_archive_sha256": "e" * 64,
            },
            "license": {"bundled_text_files": [{
                "spdx": "LGPL-3.0-only", "path": "LICENSES/LGPL-3.0-only.txt",
                "bytes": len(license_data), "sha256": digest(license_data)}]},
        }
        (self.root / "third_party/qt/manifest.json").write_text(
            json.dumps(qt_manifest, indent=2) + "\n", encoding="utf-8")
        self.qt_manifest = qt_manifest

        conpty_license = b"MIT fixture conpty\n"
        (self.root / "third_party/conpty/LICENSE").write_bytes(conpty_license)
        conpty_manifest = {
            "version": "1.25.260930003", "package_sha256": "b" * 64,
            "bundled_license_sha256": digest(conpty_license),
            "files": {"conpty.dll": "c" * 64, "OpenConsole.exe": "d" * 64},
        }
        (self.root / "third_party/conpty/manifest.json").write_text(
            json.dumps(conpty_manifest, indent=2) + "\n", encoding="utf-8")
        self.conpty_manifest = conpty_manifest

        runtime_license = b"Microsoft redistributable license fixture\n"
        runtime_files = {}
        for name in CRT_NAMES:
            runtime_files[name] = {"sha256": digest(f"crt fixture {name}".encode())}
        runtime_manifest = {
            "version": "14.51.36247.0", "architecture": "windows-x64",
            "package_sha256": "e" * 64,
            "files": runtime_files,
            "license": {"deployed_name": "LICENSE-MICROSOFT-VC-REDIST.docx",
                        "sha256": digest(runtime_license)},
            "notice_sha256": digest(b"crt notice fixture\n"),
        }
        (self.root / "third_party/msvc_runtime/manifest.json").write_text(
            json.dumps(runtime_manifest, indent=2) + "\n", encoding="utf-8")
        self.runtime_manifest = runtime_manifest

    def _dependencies(self):
        qt = self.deps / "qt"
        for name in self.contract["qt_deployed"]["libraries"]:
            path = qt / "bin" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(pe_fixture("dll") + name.encode())
        for name in self.contract["qt_deployed"]["plugins"]:
            path = qt / "plugins" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(pe_fixture("dll") + name.encode())
        conpty = self.deps / "conpty"
        conpty.mkdir(parents=True)
        (conpty / "conpty.dll").write_bytes(pe_fixture("dll") + b"conpty")
        (conpty / "OpenConsole.exe").write_bytes(pe_fixture("exe") + b"openconsole")
        self.conpty_manifest["files"] = {
            "conpty.dll": digest((conpty / "conpty.dll").read_bytes()),
            "OpenConsole.exe": digest((conpty / "OpenConsole.exe").read_bytes()),
        }
        (self.root / "third_party/conpty/manifest.json").write_text(
            json.dumps(self.conpty_manifest, indent=2) + "\n", encoding="utf-8")
        crt = self.deps / "crt"
        crt.mkdir(parents=True)
        for name in CRT_NAMES:
            (crt / name).write_bytes(pe_fixture("dll") + name.encode())
        (crt / "LICENSE-MICROSOFT-VC-REDIST.docx").write_bytes(b"Microsoft redistributable license fixture\n")
        (crt / "NOTICE.txt").write_bytes(b"crt notice fixture\n")
        runtime_files = {name: {"sha256": digest((crt / name).read_bytes())} for name in CRT_NAMES}
        self.runtime_manifest["files"] = runtime_files
        self.runtime_manifest["license"]["sha256"] = digest(
            (crt / "LICENSE-MICROSOFT-VC-REDIST.docx").read_bytes())
        self.runtime_manifest["notice_sha256"] = digest((crt / "NOTICE.txt").read_bytes())
        (self.root / "third_party/msvc_runtime/manifest.json").write_text(
            json.dumps(self.runtime_manifest, indent=2) + "\n", encoding="utf-8")

    def _component_evidence(self):
        """Fake SBOM, license texts and inventory consistent with the contract."""
        modules = {"Qt6Core.dll": "Core", "Qt6Gui.dll": "Gui",
                   "Qt6Widgets.dll": "Widgets", "Qt6Network.dll": "Network"}
        packages = []
        files = []
        relationships = []
        deployed_files = {}
        for index, name in enumerate(make_deployed_names(self.contract)):
            module = modules.get(name, "Plugin" + str(index))
            package_id = f"SPDXRef-Package-{index}"
            file_id = f"SPDXRef-File-{index}"
            packages.append({"SPDXID": package_id, "name": module, "versionInfo": "6.10.3",
                             "downloadLocation": "git://code.qt.io/qt/qtbase.git@" + "d" * 40})
            files.append({"SPDXID": file_id,
                          "fileName": ("./bin/" + name) if "/" not in name else ("./plugins/" + name)})
            relationships.append({"spdxElementId": package_id, "relatedSpdxElement": file_id,
                                  "relationshipType": "CONTAINS"})
            ids = []
            if name == "Qt6Core.dll":
                ids = ["zlib"]
                relationships.append({"spdxElementId": package_id,
                                      "relatedSpdxElement": "SPDXRef-Package-zlib",
                                      "relationshipType": "DEPENDS_ON"})
            deployed_files[name] = {"module_package": module, "component_ids": ids}
        packages.append({
            "SPDXID": "SPDXRef-Package-zlib", "name": "BundledZLIB",
            "downloadLocation": "https://zlib.example/zlib-1.3.2.tar.gz",
            "licenseConcluded": "Zlib",
            "comment": ("\nCMake target name: BundledZLIB\n    Information extracted from:\n"
                        "     /src_dir/qtbase/src/3rdparty/zlib/qt_attribution.json\n"
                        "    Entry index: 0\n    Id: zlib\n"),
        })
        sbom = {"spdxVersion": "SPDX-2.3",
                "creationInfo": {"created": "2026-01-01T00:00:00Z"},
                "packages": packages, "files": files, "relationships": relationships}
        sbom_path = self.deps / "qt/sbom/qtbase-6.10.3.spdx.json"
        sbom_path.parent.mkdir(parents=True, exist_ok=True)
        sbom_data = (json.dumps(sbom, indent=2) + "\n").encode("utf-8")
        sbom_path.write_bytes(sbom_data)

        license_data = {}
        for identifier, data in (("Zlib", b"Zlib fixture license text\n"),
                                 ("LGPL-3.0-only",
                                  (self.root / "third_party/qt/LICENSES/LGPL-3.0-only.txt").read_bytes())):
            path = self.root / "third_party/qt/LICENSES" / f"{identifier}.txt"
            path.write_bytes(data)
            license_data[identifier] = {
                "path": f"third_party/qt/LICENSES/{identifier}.txt",
                "bytes": len(data), "sha256": digest(data)}
        inventory = {
            "schema": stage_qt_product.COMPONENT_SCHEMA,
            "review_status": "materials_prepared_user_review_pending",
            "qt_version": "6.10.3",
            "source": {"sha256": "e" * 64, "bytes": 1234, "commit": "d" * 40,
                       "url": "https://download.qt.io/qtbase-everywhere-src-6.10.3.tar.xz",
                       "repository": "https://code.qt.io/qt/qtbase.git", "version_tag": "v6.10.3"},
            "sbom": {"sha256": digest(sbom_data)},
            "deployed_files": deployed_files,
            "components": {
                "zlib": {
                    "id": "zlib", "name": "Zlib fixture", "version": "1.3.2",
                    "license_expression": "Zlib", "license_ids": ["Zlib"],
                    "deployed_files": ["Qt6Core.dll"],
                    "evidence": {"level": "sbom_module_dependency", "depth": 1,
                                 "sbom_packages": ["BundledZLIB"]},
                    "attribution": {"member": "fixture/src/3rdparty/zlib/qt_attribution.json",
                                    "entry_index": 0, "bytes": 1, "sha256": "a" * 64,
                                    "qt_usage": "fixture", "qt_parts": None,
                                    "license_files": [], "copyright": "fixture"},
                    "source": {"homepage": None, "download_location": None, "purl": None},
                }
            },
            "excluded_attributions": [],
            "declared_not_deployed": [],
            "license_texts": license_data,
            "qt_module_license": {"selected_option": "LGPL-3.0-only"},
            "unresolved": [],
        }
        (self.root / "third_party/qt/components.json").write_text(
            json.dumps(inventory, indent=2) + "\n", encoding="utf-8")
        qt_manifest = self.qt_manifest
        qt_manifest["license"]["evidence"] = {"sdk_sbom_sha256": digest(sbom_data)}
        (self.root / "third_party/qt/manifest.json").write_text(
            json.dumps(qt_manifest, indent=2) + "\n", encoding="utf-8")
        self.write_preparation_summary(qt_manifest)

    def write_preparation_summary(self, qt_manifest: dict):
        summary = {
            "schema": stage_qt_product.PREPARATION_SCHEMA, "status": "passed",
            "qt_version": "6.10.3", "qt_architecture": "win64_msvc2022_64",
            "qt_archive_sha256": qt_manifest["official_binary_archive"]["sha256"],
            "input_manifests": {
                name: digest((self.root / "third_party" / name / "manifest.json").read_bytes())
                for name in ("qt", "conpty", "msvc_runtime")
            },
            "preparation_script_sha256": digest(PREPARE_TOOL),
            "sdk": tree_identity(self.deps / "qt"),
            "conpty_version": "1.25.260930003",
            "conpty_package_sha256": self.conpty_manifest["package_sha256"],
            "conpty_files": dict(self.conpty_manifest["files"]),
            "msvc_runtime": {
                "version": "14.51.36247.0", "architecture": "windows-x64",
                "package_sha256": self.runtime_manifest["package_sha256"],
                "files": {name: identity["sha256"] for name, identity in self.runtime_manifest["files"].items()},
                "license_sha256": self.runtime_manifest["license"]["sha256"],
                "notice_sha256": self.runtime_manifest["notice_sha256"],
            },
        }
        self.summary.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    def _build_output(self):
        self.bin = self.build / "qt-bin/Release"
        self.bin.mkdir(parents=True)
        self.build.joinpath("CMakeCache.txt").write_text(
            "CMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022\n"
            "CMAKE_GENERATOR_PLATFORM:INTERNAL=x64\n"
            "CMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n"
            "TERMFORGE_BUILD_QT_SHELL:BOOL=ON\n"
            "TERMFORGE_BUILD_CANDIDATE_ADAPTER:BOOL=OFF\n"
            "CMAKE_LINKER:FILEPATH=C:/Program Files/Microsoft Visual Studio/2022/Community/"
            "VC/Tools/MSVC/14.42.34433/bin/Hostx64/x64/link.exe\n", encoding="utf-8")
        (self.bin / "termforge_qt_shell.exe").write_bytes(pe_fixture("exe"))
        for name in self.contract["qt_deployed"]["libraries"]:
            (self.bin / name).write_bytes((self.deps / "qt/bin" / name).read_bytes())
        for name in self.contract["qt_deployed"]["plugins"]:
            target = self.bin / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes((self.deps / "qt/plugins" / name).read_bytes())
        (self.bin / "conpty-backend").mkdir()
        for name in ("conpty.dll", "OpenConsole.exe"):
            (self.bin / "conpty-backend" / name).write_bytes((self.deps / "conpty" / name).read_bytes())
        (self.bin / "conpty-backend/manifest.json").write_bytes(
            (self.root / "third_party/conpty/manifest.json").read_bytes())
        (self.bin / "conpty-backend/LICENSE").write_bytes(
            (self.root / "third_party/conpty/LICENSE").read_bytes())
        for name in CRT_NAMES:
            (self.bin / name).write_bytes((self.deps / "crt" / name).read_bytes())
        (self.bin / "LICENSE-MICROSOFT-VC-REDIST.docx").write_bytes(
            (self.deps / "crt/LICENSE-MICROSOFT-VC-REDIST.docx").read_bytes())
        (self.bin / "NOTICE.txt").write_bytes((self.deps / "crt/NOTICE.txt").read_bytes())
        (self.bin / "assets/fonts").mkdir(parents=True)
        for name in ("RobotoMono-Regular.ttf", "OFL.txt", "README.md"):
            (self.bin / "assets/fonts" / name).write_bytes(
                (self.root / "assets/fonts" / name).read_bytes())
        self.system.joinpath("System32").mkdir(parents=True)
        (self.bin / "icuuc.dll").write_bytes(FAKE_ICU)
        (self.system / "System32/icuuc.dll").write_bytes(FAKE_ICU)

    def _commit(self):
        git(self.root, "init", "-q")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "fixture")

    def stage(self, out=None, summary=None, allow_dirty=False):
        out = out or self.build.parent / "staging"
        summary = summary or self.build.parent / "staging-summary.json"
        result = stage_qt_product.stage(
            self.root, self.bin, self.deps, self.summary, out, summary, allow_dirty, self.system)
        return result, out, summary


class StagingTests(unittest.TestCase):
    def setUp(self):
        self.fixture = Fixture(self)

    def assert_failure(self, code, *, allow_dirty=False):
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            self.fixture.stage(allow_dirty=allow_dirty)
        self.assertIn(code, str(raised.exception))
        self.assertFalse((self.fixture.build.parent / "staging").exists())

    def test_stage_produces_a_frozen_path_free_manifest(self):
        result, out, summary = self.fixture.stage()
        self.assertEqual(result["status"], "passed")
        self.assertTrue(out.is_dir())
        manifest = json.loads((out / "product-manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["schema"], stage_qt_product.SCHEMA)
        self.assertEqual(manifest["status"], "engineering_candidate")
        self.assertEqual(manifest["identity"]["entry_executable"], "termforge_qt_shell.exe")
        self.assertFalse(manifest["identity"]["r2_acceptance"])
        self.assertFalse(manifest["source"]["dirty"])
        self.assertEqual(manifest["source"]["commit"], git(self.fixture.root, "rev-parse", "HEAD"))
        self.assertEqual(manifest["dependencies"]["qt"]["version"], "6.10.3")
        self.assertIn("licenses/qt/LGPL-3.0-only.txt", manifest["files"])
        self.assertIn("licenses/qt/Zlib.txt", manifest["files"])
        self.assertIn("licenses/qt/components.json", manifest["files"])
        self.assertIn("QT-THIRD-PARTY-NOTICES.txt", manifest["files"])
        self.assertIn("THIRD-PARTY-NOTICES.txt", manifest["files"])
        self.assertIn("conpty-backend/LICENSE", manifest["files"])
        self.assertEqual(manifest["dependencies"]["qt"]["component_inventory"]["third_party_components"], 1)
        self.assertEqual(manifest["licenses"]["qt"]["status"],
                         "materials_prepared_user_review_pending")
        self.assertEqual(manifest["test_fixtures"]["included"], [])
        self.assertEqual(manifest["os_provided"][0]["name"], "icuuc.dll")
        self.assertTrue(manifest["os_provided"][0]["present_in_build"])
        self.assertEqual(manifest["os_provided"][0]["observed_sha256"], digest(FAKE_ICU))
        self.assertEqual(manifest["redistribution_clearance"]["status"], "pending_user_review")
        self.assertNotIn("icuuc.dll", manifest["files"])
        for name, identity in manifest["files"].items():
            data = (out / name).read_bytes()
            self.assertEqual(len(data), identity["bytes"], name)
            self.assertEqual(digest(data), identity["sha256"], name)
        notices = (out / "THIRD-PARTY-NOTICES.txt").read_text(encoding="utf-8")
        self.assertIn("pending user review", notices)
        self.assertIn("D3Dcompiler_47.dll", notices)
        self.assertIn("traced from the pinned SDK SBOM", notices)
        qt_notices = (out / "QT-THIRD-PARTY-NOTICES.txt").read_text(encoding="utf-8")
        self.assertIn("Zlib fixture", qt_notices)
        self.assertIn("licenses/qt/Zlib.txt", qt_notices)
        staged = {path.relative_to(out).as_posix() for path in out.rglob("*") if path.is_file()}
        self.assertEqual(staged, set(manifest["files"]) | {"product-manifest.json"})
        self.assertNotIn(str(self.fixture.root), json.dumps(manifest))
        self.assertNotIn(str(self.fixture.root), json.dumps(result))
        self.assertEqual(stage_qt_product.verify_staging(out)["status"], "passed")

        repeated_result, repeated_out, _ = self.fixture.stage(
            out=self.fixture.build.parent / "staging-again",
            summary=self.fixture.build.parent / "staging-summary-again.json")
        self.assertEqual(repeated_result["manifest_sha256"], result["manifest_sha256"])
        self.assertEqual(repeated_result["staging"], result["staging"])
        self.assertEqual((repeated_out / "product-manifest.json").read_bytes(),
                         (out / "product-manifest.json").read_bytes())
        self.assertTrue(summary.is_file())

    def test_offline_capabilities_follow_the_source_commit_and_package_manifest(self):
        commit = git(self.fixture.root, "rev-parse", "HEAD")
        (self.fixture.root / "docs/FEATURES.md").write_text("uncommitted claims", encoding="utf-8")
        _, out, _ = self.fixture.stage(allow_dirty=True)
        path = out / "FEATURES.md"
        guide = path.read_text(encoding="utf-8")
        self.assertIn("Windows x64 工程候选", guide)
        self.assertIn(f"{stage_qt_product.PROJECT_BLOB}{commit}/docs/FEATURES.md", guide)
        self.assertIn(f"[许可]({stage_qt_product.PROJECT_BLOB}{commit}/LICENSE)", guide)
        self.assertIn("[本节](#能力) [上游](https://example.org/info)", guide)
        self.assertNotIn("uncommitted claims", guide)
        archive = out.parent / "candidate.zip"
        extracted = out.parent / "relocated"
        with zipfile.ZipFile(archive, "w") as bundle:
            for member in out.rglob("*"):
                if member.is_file():
                    bundle.write(member, member.relative_to(out))
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(extracted)
        self.assertEqual(stage_qt_product.verify_staging(extracted)["status"], "passed")
        self.assertEqual((extracted / "FEATURES.md").read_bytes(), path.read_bytes())
        manifest_path = extracted / "product-manifest.json"
        manifest = json.loads(manifest_path.read_bytes())
        manifest["source"]["commit"] = "0" * 40
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaisesRegex(stage_qt_product.StagingError, "capabilities_source_mismatch"):
            stage_qt_product.verify_staging(extracted)
        path.write_bytes(path.read_bytes() + b"x")
        with self.assertRaisesRegex(stage_qt_product.StagingError, "file_identity:FEATURES.md"):
            stage_qt_product.verify_staging(out)
        path.unlink()
        with self.assertRaisesRegex(stage_qt_product.StagingError, "missing_product_file:FEATURES.md"):
            stage_qt_product.verify_staging(out)
        manifest_path = out / "product-manifest.json"
        manifest = json.loads(manifest_path.read_bytes())
        del manifest["files"]["FEATURES.md"]
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaisesRegex(stage_qt_product.StagingError, "manifest_capabilities"):
            stage_qt_product.verify_staging(out)

    def test_unresolved_capabilities_link_prevents_staging(self):
        path = self.fixture.root / "docs/FEATURES.md"
        path.write_text("[missing](absent.md)", encoding="utf-8")
        git(self.fixture.root, "commit", "-qam", "broken reference fixture")
        self.assert_failure("capabilities_link:absent.md")

    def test_offline_guide_follows_the_source_commit_and_detects_substitution(self):
        commit = git(self.fixture.root, "rev-parse", "HEAD")
        source = self.fixture.root / stage_qt_product.GUIDE_SOURCE
        source.write_text("uncommitted instructions", encoding="utf-8")
        _, out, _ = self.fixture.stage(allow_dirty=True)
        name = stage_qt_product.GUIDE_PATH
        path = out / name
        guide = path.read_bytes()
        self.assertIn(commit.encode(), guide.partition(b"\n\n")[0])
        self.assertNotIn(b"uncommitted instructions", guide)
        self.assertIn(b"termforge_qt_shell.exe", guide)
        self.assertIn(b"](FEATURES.md)", guide)
        manifest_path = out / stage_qt_product.MANIFEST_PATH
        manifest = json.loads(manifest_path.read_bytes())
        other = guide.replace(commit.encode(), b"0" * 40)
        path.write_bytes(other)
        with self.assertRaisesRegex(stage_qt_product.StagingError, "file_identity:README"):
            stage_qt_product.verify_staging(out)
        manifest["files"][name]["sha256"] = digest(other)
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaisesRegex(stage_qt_product.StagingError, "guide_source_mismatch"):
            stage_qt_product.verify_staging(out)
        path.unlink()
        with self.assertRaisesRegex(stage_qt_product.StagingError, "missing_product_file:README"):
            stage_qt_product.verify_staging(out)
        del manifest["files"][name]
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaisesRegex(stage_qt_product.StagingError, "manifest_guide"):
            stage_qt_product.verify_staging(out)
        del manifest["user_guide"]
        manifest["schema"] = "termforge-qt-product-manifest-v2"
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        self.assertEqual(stage_qt_product.verify_staging(out)["status"], "passed")

    def test_guide_must_name_the_actual_entry_and_link_to_the_bundled_differences(self):
        (self.fixture.root / stage_qt_product.GUIDE_SOURCE).write_text(
            "legacy.exe [online](https://example.org)", encoding="utf-8")
        git(self.fixture.root, "commit", "-qam", "stale guide fixture")
        self.assert_failure("guide_entry")

    def test_candidate_transfer_requires_the_exact_commit_runtime_and_original_manifest(self):
        result, out, _ = self.fixture.stage()
        subset = out.parent / "subset"
        restored = out.parent / "restored"
        commit = result["source"]["commit"]
        transfer(out, subset, commit)
        self.assertTrue((subset / "termforge_qt_shell.exe").is_file())
        self.assertTrue((subset / "conpty-backend/OpenConsole.exe").is_file())
        self.assertEqual((subset / stage_qt_product.GUIDE_PATH).read_bytes(),
                         (out / stage_qt_product.GUIDE_PATH).read_bytes())
        self.assertEqual([p.name for p in subset.rglob("*.dll")], ["conpty.dll"])
        self.assertFalse((subset / "LICENSE-MICROSOFT-VC-REDIST.docx").exists())
        kwargs = dict(runtime=self.fixture.bin, manifest_sha256=result["manifest_sha256"])
        with self.assertRaisesRegex(stage_qt_product.StagingError, "transfer_source_identity"):
            transfer(subset, restored, "0" * 40, **kwargs)
        with self.assertRaisesRegex(stage_qt_product.StagingError, "transfer_manifest_identity"):
            transfer(subset, restored, commit, runtime=self.fixture.bin, manifest_sha256="0" * 64)
        extra = subset / "Qt6Core.dll"
        extra.write_bytes((out / extra.name).read_bytes())
        with self.assertRaisesRegex(stage_qt_product.StagingError, "transfer_file_set"):
            transfer(subset, restored, commit, **kwargs)
        extra.unlink()
        dll = self.fixture.bin / "Qt6Core.dll"
        original = dll.read_bytes()
        dll.write_bytes(original + b"changed")
        with self.assertRaisesRegex(stage_qt_product.StagingError, "transfer_file_identity"):
            transfer(subset, restored, commit, **kwargs)
        dll.unlink()
        with self.assertRaisesRegex(stage_qt_product.StagingError, "transfer_runtime_missing"):
            transfer(subset, restored, commit, **kwargs)
        self.assertFalse(restored.exists())
        dll.write_bytes(original)
        verified = transfer(subset, restored, commit, **kwargs)
        self.assertEqual(verified["staging"], result["staging"])
        self.assertEqual(verified["manifest_sha256"], result["manifest_sha256"])
        with self.assertRaisesRegex(stage_qt_product.StagingError, "output_exists"):
            transfer(subset, restored, commit, **kwargs)

    def test_restore_runtime_from_pinned_archives_without_installing_an_sdk(self):
        result, out, _ = self.fixture.stage()
        subset, restored = out.parent / "subset", out.parent / "restored"
        commit, digest = result["source"]["commit"], result["manifest_sha256"]
        transfer(out, subset, commit)
        manifest = self.fixture.root / "third_party/qt/manifest.json"
        qt = json.loads(manifest.read_bytes())
        qt["official_binary_archive"].update(archive="fixture.7z", url="https://invalid.test/qt", bytes=10)
        manifest.write_text(json.dumps(qt), encoding="utf-8")
        cache = out.parent / "cache"
        corruption = None

        def extract(arguments, *, cwd):
            self.assertEqual(arguments[:5], ["cmake", "-E", "tar", "xf", str(cache / "fixture.7z")])
            files = self.fixture.contract["qt_deployed"]
            members = ({"bin/" + name for name in files["libraries"]} |
                       {"plugins/" + name for name in files["plugins"]})
            self.assertCountEqual(arguments[5:], members)
            for member in members:
                (cwd / member).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(self.fixture.deps / "qt" / member, cwd / member)
            if corruption == "extra":
                (cwd / "installer.exe").write_bytes(b"extra")
            elif corruption == "changed":
                (cwd / "bin/Qt6Core.dll").write_bytes(b"tampered")

        def crt(cache_dir, staging, offline):
            self.assertEqual(cache_dir, cache.resolve())
            self.assertTrue(offline)
            shutil.copytree(self.fixture.deps / "crt", staging / "crt")

        def restore(identity=digest):
            return candidate.restore_from_archives(subset, restored, commit, identity, cache, True)

        with (patch.object(candidate.prepare, "ROOT", self.fixture.root),
              patch.object(candidate.prepare, "acquire", return_value=cache / "fixture.7z") as acquire,
              patch.object(candidate.prepare, "run_tool", side_effect=extract),
              patch.object(candidate.prepare, "prepare_runtime", side_effect=crt)):
            with self.assertRaisesRegex(stage_qt_product.StagingError, "transfer_manifest_identity"):
                restore("0" * 64)
            acquire.assert_not_called()
            for corruption, error in (("extra", "transfer_runtime_members"), ("changed", "transfer_file_identity")):
                with self.subTest(corruption=corruption):
                    with self.assertRaisesRegex(stage_qt_product.StagingError, error):
                        restore()
                    self.assertFalse(restored.exists())
            corruption = None
            actual = restore()
            acquire.assert_called_with(cache.resolve(), "fixture.7z", "https://invalid.test/qt", 10, "a" * 64, True)
        self.assertEqual(actual["staging"], result["staging"])
        self.assertEqual(actual["manifest_sha256"], digest)

    def test_archive_is_identical_after_restore_and_rejects_a_different_digest(self):
        result, out, _ = self.fixture.stage()
        subset, restored = out.parent / "subset", out.parent / "restored"
        commit = result["source"]["commit"]
        transfer(out, subset, commit)
        transfer(subset, restored, commit, runtime=self.fixture.bin, manifest_sha256=result["manifest_sha256"])
        for name in stage_qt_product.relative_files(restored):
            os.utime(restored / name, (946684800, 946684800))
        original = out.parent / "build.zip"
        digest = candidate.write_archive(out, original)
        self.assertEqual(candidate.write_archive(restored, out.parent / "restored.zip", digest), digest)
        with zipfile.ZipFile(original) as package:
            self.assertEqual(package.namelist(), stage_qt_product.relative_files(out))
            self.assertTrue(all(entry.compress_type == zipfile.ZIP_STORED for entry in package.infolist()))
        (restored / "Qt6Core.dll").write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "archive SHA-256"):
            candidate.write_archive(restored, out.parent / "altered.zip", digest)
        with self.assertRaises(FileExistsError):
            candidate.write_archive(restored, original)
        self.assertEqual(stage_qt_product.sha256_path(original), digest)

    def test_verify_detects_content_change(self):
        _, out, _ = self.fixture.stage()
        target = out / "Qt6Core.dll"
        target.write_bytes(target.read_bytes() + b"tampered")
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            stage_qt_product.verify_staging(out)
        self.assertIn("file_identity:Qt6Core.dll", str(raised.exception))

    def test_verify_detects_missing_and_extra_files(self):
        _, out, _ = self.fixture.stage()
        (out / "LICENSE").unlink()
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            stage_qt_product.verify_staging(out)
        self.assertIn("missing_product_file:LICENSE", str(raised.exception))
        _, second, _ = self.fixture.stage(
            out=self.fixture.build.parent / "second",
            summary=self.fixture.build.parent / "second.json")
        (second / "unexpected.dll").write_bytes(b"unexpected")
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            stage_qt_product.verify_staging(second)
        self.assertIn("unexpected_product_file:unexpected.dll", str(raised.exception))

    def test_missing_entry_and_test_fixture_are_rejected(self):
        (self.fixture.bin / "termforge_qt_shell.exe").unlink()
        self.assert_failure("missing_product_file:termforge_qt_shell.exe")

    def test_component_inventory_and_license_evidence_fail_closed(self):
        with self.subTest("wrong source commit in bundled inventory"):
            fixture = Fixture(self)
            path = fixture.root / "third_party/qt/components.json"
            data = json.loads(path.read_bytes())
            data["source"]["commit"] = "c" * 40
            path.write_text(json.dumps(data), encoding="utf-8")
            with self.assertRaisesRegex(stage_qt_product.StagingError, "component_inventory_source_identity"):
                fixture.stage()
        with self.subTest("missing canonical license text"):
            fixture = Fixture(self)
            (fixture.root / "third_party/qt/LICENSES/Zlib.txt").unlink()
            with self.assertRaises(stage_qt_product.StagingError) as raised:
                fixture.stage()
            self.assertIn("component_license_identity:Zlib", str(raised.exception))
        with self.subTest("tampered canonical license text"):
            fixture = Fixture(self)
            target = fixture.root / "third_party/qt/LICENSES/Zlib.txt"
            target.write_bytes(target.read_bytes() + b"tampered")
            with self.assertRaises(stage_qt_product.StagingError) as raised:
                fixture.stage(allow_dirty=True)
            self.assertIn("component_license_identity:Zlib", str(raised.exception))
        with self.subTest("inventory disagrees with the SBOM"):
            fixture = Fixture(self)
            inventory_path = fixture.root / "third_party/qt/components.json"
            inventory = json.loads(inventory_path.read_text(encoding="utf-8"))
            inventory["deployed_files"]["Qt6Core.dll"]["component_ids"] = []
            inventory_path.write_text(json.dumps(inventory, indent=2) + "\n", encoding="utf-8")
            with self.assertRaises(stage_qt_product.StagingError) as raised:
                fixture.stage()
            self.assertIn("component_inventory_sbom_mismatch", str(raised.exception))
        with self.subTest("contract points at a missing inventory"):
            fixture = Fixture(self)
            (fixture.root / "third_party/qt/components.json").unlink()
            with self.assertRaises(stage_qt_product.StagingError) as raised:
                fixture.stage()
            self.assertIn("component_inventory_contract", str(raised.exception))

    def test_extra_test_executable_is_rejected_by_name(self):
        (self.fixture.bin / "qt_cpp_shell_smoke.exe").write_bytes(pe_fixture("exe"))
        self.assert_failure("test_fixture_in_product:qt_cpp_shell_smoke.exe")

    def test_other_unlisted_file_is_rejected(self):
        (self.fixture.bin / "notes.txt").write_text("not a product file\n", encoding="utf-8")
        self.assert_failure("unexpected_product_file:notes.txt")

    def test_derived_runtime_manifest_is_ignored_and_never_staged(self):
        (self.fixture.bin / "runtime-manifest.json").write_text(
            '{"schema": "termforge-windows-runtime-v1"}\n', encoding="utf-8")
        result, out, _ = self.fixture.stage()
        self.assertEqual(result["status"], "passed")
        self.assertFalse((out / "runtime-manifest.json").exists())
        self.assertNotIn("runtime-manifest.json", json.loads(
            (out / "product-manifest.json").read_text(encoding="utf-8"))["files"])

    def test_tampered_build_components_are_rejected(self):
        for relative, code in (("Qt6Core.dll", "qt_identity"),
                               ("msvcp140.dll", "msvc_runtime_identity"),
                               ("conpty-backend/conpty.dll", "conpty_identity"),
                               ("assets/fonts/RobotoMono-Regular.ttf", "font_identity")):
            with self.subTest(relative=relative):
                fixture = Fixture(self)
                target = fixture.bin / relative
                target.write_bytes(target.read_bytes() + b"tampered")
                with self.assertRaises(stage_qt_product.StagingError) as raised:
                    fixture.stage()
                self.assertIn(code, str(raised.exception))
                self.assertFalse((fixture.build.parent / "staging").exists())

    def test_system_component_must_match_the_os_copy(self):
        (self.fixture.bin / "icuuc.dll").write_bytes(b"another icu source")
        self.assert_failure("os_component_identity:icuuc.dll")

    def test_dependency_summary_identity_is_enforced(self):
        summary = json.loads(self.fixture.summary.read_text(encoding="utf-8"))
        summary["sdk"]["tree_sha256"] = "f" * 64
        self.fixture.summary.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        self.assert_failure("dependency_tree_identity")

    def test_dependency_manifest_binding_is_enforced(self):
        summary = json.loads(self.fixture.summary.read_text(encoding="utf-8"))
        summary["input_manifests"]["qt"] = "0" * 64
        self.fixture.summary.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        self.assert_failure("dependency_manifest_mismatch")

    def test_dirty_source_requires_the_explicit_development_override(self):
        (self.fixture.root / "untracked.txt").write_text("dirty\n", encoding="utf-8")
        self.assert_failure("source_dirty")
        result, out, _ = self.fixture.stage(allow_dirty=True)
        self.assertEqual(result["status"], "passed")
        manifest = json.loads((out / "product-manifest.json").read_text(encoding="utf-8"))
        self.assertTrue(manifest["source"]["dirty"])
        self.assertTrue(manifest["source"]["development_override"])

    def test_existing_output_is_never_overlaid(self):
        out = self.fixture.build.parent / "staging"
        out.mkdir()
        marker = out / "keep.txt"
        marker.write_text("keep\n", encoding="utf-8")
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            self.fixture.stage()
        self.assertIn("output_exists", str(raised.exception))
        self.assertEqual(marker.read_text(encoding="utf-8"), "keep\n")

    def test_build_configuration_is_frozen(self):
        cache = self.fixture.build / "CMakeCache.txt"
        text = cache.read_text(encoding="utf-8").replace(
            "TERMFORGE_BUILD_CANDIDATE_ADAPTER:BOOL=OFF",
            "TERMFORGE_BUILD_CANDIDATE_ADAPTER:BOOL=ON")
        cache.write_text(text, encoding="utf-8")
        self.assert_failure("build_configuration")

    def test_pinned_font_and_license_text_tampering_fails(self):
        (self.fixture.root / "assets/fonts/RobotoMono-Regular.ttf").write_bytes(b"tampered font\n")
        self.assert_failure("font_identity", allow_dirty=True)
        second = Fixture(self)
        (second.root / "third_party/qt/LICENSES/LGPL-3.0-only.txt").write_bytes(b"tampered license\n")
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            second.stage(allow_dirty=True)
        self.assertIn("component_license_identity:LGPL-3.0-only", str(raised.exception))

    def test_pe_identity_rejects_wrong_architectures(self):
        with self.assertRaises(stage_qt_product.StagingError):
            stage_qt_product.pe_identity(pe_fixture("dll"), executable=True)
        wrong = bytearray(pe_fixture("exe"))
        struct.pack_into("<H", wrong, 132, 0x14C)
        with self.assertRaises(stage_qt_product.StagingError) as raised:
            stage_qt_product.pe_identity(bytes(wrong), executable=True)
        self.assertIn("pe_architecture", str(raised.exception))

    def test_cli_reports_a_path_free_failure(self):
        (self.fixture.bin / "termforge_qt_shell.exe").unlink()
        out = self.fixture.build.parent / "cli-staging"
        summary = self.fixture.build.parent / "cli-summary.json"
        stdout = io.StringIO()
        with redirect_stdout(stdout):
            code = stage_qt_product.main([
                "stage", "--bin-dir", str(self.fixture.bin),
                "--dependencies", str(self.fixture.deps),
                "--dependency-summary", str(self.fixture.summary),
                "--out", str(out), "--summary", str(summary),
                "--source-root", str(self.fixture.root)])
        result = json.loads(stdout.getvalue())
        self.assertEqual(code, 1)
        self.assertEqual(result["status"], "failed")
        self.assertIn("missing_product_file", result["error"])
        self.assertNotIn(str(self.fixture.root), stdout.getvalue())
        self.assertEqual(json.loads(summary.read_text(encoding="utf-8"))["status"], "failed")
        self.assertFalse(out.exists())

    def test_cli_verify_reports_a_path_free_failure(self):
        _, out, _ = self.fixture.stage()
        (out / "LICENSE").unlink()
        stdout = io.StringIO()
        with redirect_stdout(stdout):
            code = stage_qt_product.main(["verify", "--staging", str(out)])
        result = json.loads(stdout.getvalue())
        self.assertEqual(code, 1)
        self.assertEqual(result["operation"], "verify")
        self.assertIn("missing_product_file:LICENSE", result["error"])
        self.assertNotIn(str(self.fixture.root), stdout.getvalue())


if __name__ == "__main__":
    unittest.main()

