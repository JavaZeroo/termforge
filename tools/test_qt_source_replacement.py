"""Offline replacement checks with synthetic files, no applications are executed."""
import unittest
from unittest.mock import patch

from tools import qt_source_replacement as check
from tools import stage_qt_product as product
from tools.test_stage_qt_product import Fixture, make_deployed_names, pe_fixture


class ReplacementTests(unittest.TestCase):
    def setUp(self):
        fixture = Fixture(self)
        self.names = make_deployed_names(fixture.contract)
        _, self.stage, _ = fixture.stage()
        self.original = product.verify_staging(self.stage)
        self.copy = self.stage.parent / "private copy"
        self.build = self.stage.parent / "new build"
        for name in self.names:
            path = self.output(name)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(pe_fixture("dll") + b"new build " + name.encode())

    def output(self, name):
        return self.build / ("plugins" if "/" in name else "bin") / name

    def test_only_rebuilt_qt_bytes_change(self):
        report = check.replacement_copy(self.stage, self.copy, self.build, self.names)
        self.assertEqual(set(report), set(self.names))
        self.assertEqual(product.verify_staging(self.stage), self.original)
        with self.assertRaisesRegex(product.StagingError, "file_identity:"):
            product.verify_staging(self.copy)
        for path in product.relative_files(self.stage):
            expected = self.output(path) if path in self.names else self.stage / path
            self.assertEqual((self.copy / path).read_bytes(), expected.read_bytes())
        (self.copy / product.ENTRY).write_bytes(pe_fixture() + b"other program")
        with self.assertRaisesRegex(ValueError, "unexpected bytes"):
            check.verify_copy(self.stage, self.copy, report)
        self.assertEqual(product.verify_staging(self.stage), self.original)

    def test_omission_reuse_and_wrong_architecture_stop_before_copy(self):
        with self.assertRaisesRegex(ValueError, "runtime file set"):
            check.replacement_copy(self.stage, self.copy, self.build, self.names[1:])
        name = "platforms/qwindows.dll"
        self.output(name).write_bytes((self.stage / name).read_bytes())
        with self.assertRaisesRegex(ValueError, "unchanged Qt file"):
            check.replacement_copy(self.stage, self.copy, self.build, self.names)
        self.output(name).write_bytes(pe_fixture("exe"))
        with self.assertRaisesRegex(product.StagingError, "pe_architecture"):
            check.replacement_copy(self.stage, self.copy, self.build, self.names)
        self.output(name).unlink()
        with self.assertRaisesRegex(ValueError, "missing rebuilt Qt file"):
            check.replacement_copy(self.stage, self.copy, self.build, self.names)
        self.assertFalse(self.copy.exists())
        self.assertEqual(product.verify_staging(self.stage), self.original)

    def test_wrong_source_pin_never_extracts_or_executes(self):
        archive = self.build / "source.tar.xz"
        archive.write_bytes(b"test")
        with patch.object(check.tarfile, "open") as extract, patch.object(check.subprocess, "run") as run:
            with self.assertRaisesRegex(ValueError, "source archive identity"):
                check.build_qt(archive, {"bytes": 4, "sha256": "1" * 64}, self.copy, ["Core"])
            extract.assert_not_called()
            run.assert_not_called()

    def test_configure_and_build_share_the_resolved_temporary_directory(self):
        archive = self.build / "source.tar.xz"
        archive.write_bytes(b"test")
        identity = {"bytes": 4, "sha256": product.sha256_path(archive)}
        self.copy.mkdir()
        source = self.copy / check.inventory.SOURCE_PREFIX
        def extract(work, *, filter):
            self.assertEqual(work, self.copy.resolve())
            self.assertEqual(filter, "data")
            source.mkdir()
            for name in (".tag", ".cmake.conf"):
                (source / name).write_bytes(b"test")

        alias = self.build / ".." / self.copy.name
        with patch.object(check.tarfile, "open") as tar, patch.object(check.inventory, "check_source_members"), \
                patch.object(check.subprocess, "run") as run:
            tar.return_value.__enter__.return_value.extractall.side_effect = extract
            output = check.build_qt(archive, identity, alias, ["Core"])
        self.assertEqual(output, self.copy.resolve() / "build")
        self.assertEqual(run.call_args_list[0].args[0][2:5], [source.resolve(), "-B", output])
        self.assertEqual(run.call_args_list[1].args[0][2], output)
