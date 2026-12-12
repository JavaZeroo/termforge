"""Dependency preparation CLI contracts; no GUI or personal desktop access."""
from __future__ import annotations

from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools import prepare_qt_build


class PreparationCommandTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.cache = self.root / "cache"
        self.cache.mkdir()
        self.out = self.root / "dependencies"
        self.summary = self.root / "summary.json"
        self.arguments = ["--cache", str(self.cache), "--out", str(self.out),
                          "--summary", str(self.summary)]

    def run_command(self, *extra):
        stdout = io.StringIO()
        with redirect_stdout(stdout):
            code = prepare_qt_build.main([*self.arguments, *extra])
        result = json.loads(stdout.getvalue())
        self.assertEqual(result, json.loads(self.summary.read_text(encoding="utf-8")))
        self.assertNotIn(str(self.root), stdout.getvalue())
        return code, result

    def test_offline_missing_archive_fails_without_creating_sdk(self):
        code, result = self.run_command("--offline")
        self.assertEqual(code, 1)
        self.assertEqual(result["error"], "archive_missing")
        self.assertFalse(self.out.exists())

    def test_corrupt_cache_is_rejected_and_never_replaced(self):
        archive_name = (prepare_qt_build.ROOT / "third_party/qt/manifest.json")
        archive_name = json.loads(archive_name.read_text(encoding="utf-8"))["official_binary_archive"]["archive"]
        archive = self.cache / archive_name
        archive.write_bytes(b"corrupt cached bytes")
        with patch("urllib.request.urlopen", side_effect=AssertionError("network must not be called")):
            code, result = self.run_command()
        self.assertEqual(code, 1)
        self.assertEqual(result["error"], "archive_identity")
        self.assertEqual(archive.read_bytes(), b"corrupt cached bytes")
        self.assertFalse(self.out.exists())

    def test_runtime_license_request_identifies_the_build_client(self):
        manifest = prepare_qt_build.ROOT / "third_party/msvc_runtime/manifest.json"
        license_item = json.loads(manifest.read_text(encoding="utf-8"))["license"]
        with patch("urllib.request.urlopen", return_value=io.BytesIO(b"wrong license")) as download:
            with self.assertRaisesRegex(prepare_qt_build.PreparationError, "archive_identity"):
                prepare_qt_build.acquire(self.cache, license_item["archive"], license_item["url"],
                                         license_item["bytes"], license_item["sha256"], False)
        request = download.call_args.args[0]
        self.assertEqual(request.full_url, license_item["url"])
        self.assertIn("TermForge", request.get_header("User-agent"))
        self.assertEqual(list(self.cache.iterdir()), [])

    def test_download_with_wrong_content_is_not_cached(self):
        with patch("urllib.request.urlopen", return_value=io.BytesIO(b"wrong response")):
            code, result = self.run_command()
        self.assertEqual(code, 1)
        self.assertEqual(result["error"], "archive_identity")
        self.assertEqual(list(self.cache.iterdir()), [])
        self.assertFalse(self.out.exists())

    def test_network_failure_does_not_publish_a_partial_archive(self):
        with patch("urllib.request.urlopen", side_effect=OSError("private network detail")):
            code, result = self.run_command()
        self.assertEqual(code, 1)
        self.assertEqual(result["error"], "download_failed")
        self.assertNotIn("private", json.dumps(result))
        self.assertEqual(list(self.cache.iterdir()), [])

    def test_existing_output_is_not_overlaid_or_deleted(self):
        self.out.mkdir()
        marker = self.out / "keep.txt"
        marker.write_text("existing files", encoding="utf-8")
        code, result = self.run_command("--offline")
        self.assertEqual(code, 1)
        self.assertEqual(result["error"], "output_exists")
        self.assertEqual(marker.read_text(encoding="utf-8"), "existing files")

    def test_unwritable_summary_still_reports_path_free_failure(self):
        self.summary.mkdir()
        stdout = io.StringIO()
        with redirect_stdout(stdout):
            code = prepare_qt_build.main([*self.arguments, "--offline"])
        result = json.loads(stdout.getvalue())
        self.assertEqual(code, 1)
        self.assertEqual(result["error"], "summary_write_failed")
        self.assertEqual(result["preparation_error"], "archive_missing")
        self.assertNotIn(str(self.root), stdout.getvalue())
        self.assertEqual(list(self.summary.iterdir()), [])

    def test_source_pair_keeps_build_identity_and_rejects_modified_inputs(self):
        recipe = self.root / prepare_qt_build.CONPTY_SOURCE_MANIFEST
        patch_path = self.root / "experiments/conpty/upstream/r29-native-map.patch"
        pair = self.root / "candidate-pair"
        for directory in (recipe.parent, patch_path.parent, pair):
            directory.mkdir(parents=True)
        patch_path.write_bytes(b"fixed patch\n")
        for name, contents in (("r29-native-map.patch", patch_path.read_bytes()),
                               ("LICENSE", b"license"), ("NOTICE.md", b"notice"),
                               ("conpty.dll", b"dll"), ("OpenConsole.exe", b"host")):
            (pair / name).write_bytes(contents)
        header = patch_path.parent / "layout.hpp"
        header.write_bytes(b"reviewed layout source")
        layout_sources = {header.relative_to(self.root).as_posix(): prepare_qt_build.sha256(header)}
        source = {"source_commit": "terminal", "vcpkg_commit": "vcpkg", "layout_sources": layout_sources,
                  "configuration": "Release/x64/v145/SDK",
                  "license_source_sha256": prepare_qt_build.sha256(pair / "LICENSE"),
                  "notice_sha256": prepare_qt_build.sha256(pair / "NOTICE.md")}
        recipe.write_text(json.dumps(source), encoding="utf-8")
        identities = {name: {"sha256": prepare_qt_build.sha256(pair / name),
                             "bytes": (pair / name).stat().st_size}
                      for name in prepare_qt_build.CONPTY_PAIR}
        build = {"schema": prepare_qt_build.CONPTY_BUILD_SCHEMA,
                 "status": "built", "upstream_source": source["source_commit"],
                 "vcpkg_source": source["vcpkg_commit"], "configuration": source["configuration"],
                 "patch_sha256": prepare_qt_build.sha256(patch_path), "candidate_files": identities,
                 "layout_sources": layout_sources,
                 "tools": {"msvc": "14.52.37025"}}
        (pair / "summary.json").write_text(json.dumps(build), encoding="utf-8")

        result = prepare_qt_build.source_conpty_metadata(self.root, pair)
        self.assertEqual(result["files"], {name: entry["sha256"] for name, entry in identities.items()})
        self.assertEqual(result["source_commit"], source["source_commit"])
        self.assertEqual(result["builder_tools"], build["tools"])

        header.write_bytes(b"changed layout source")
        with self.assertRaisesRegex(prepare_qt_build.PreparationError, "^conpty_source_identity$"):
            prepare_qt_build.source_conpty_metadata(self.root, pair)
        header.write_bytes(b"reviewed layout source")

        (pair / "conpty.dll").write_bytes(b"dli")
        with self.assertRaisesRegex(prepare_qt_build.PreparationError, "^conpty_file_identity$"):
            prepare_qt_build.source_conpty_metadata(self.root, pair)
        patch_path.write_bytes(b"changed patch\n")
        with self.assertRaisesRegex(prepare_qt_build.PreparationError, "^conpty_source_identity$"):
            prepare_qt_build.source_conpty_metadata(self.root, pair)


if __name__ == "__main__":
    unittest.main()
