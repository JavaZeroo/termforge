import unittest
from pathlib import Path

from research.ui.r1_launch import run
from research.ui.r30_key_context import IDS, LINE, SHELL_LINE, SEEDS, key_template, shortcut_rows


class KeyContextTest(unittest.TestCase):
    def setUp(self):
        self.messages = []
        for i, name in enumerate(IDS):
            self.send(kind="clipboard_set", system_clipboard=SEEDS[i])
            self.send(kind="shortcut", id=name, clipboard=SEEDS[i] if i < 3 else LINE + "\r\n")
        self.send(kind="scenario_complete", coverage="key-context")
        self.wire = b"\x16|TF-INSERT|TF-SHIFT||||".hex()

    def send(self, **data):
        self.messages.append({"type": "send", "payload": data})

    def test_early_hosted_guard(self):
        with self.assertRaisesRegex(ValueError, "hosted"):
            run(Path("missing"), Path("missing"), Path("missing"), 10, scenario="action-context")

    def test_only_witnessed_rows(self):
        rows = shortcut_rows(self.messages, self.wire)
        self.assertEqual([row["id"] for row in rows], list(IDS))
        self.assertEqual(rows[0]["received_hex"], "16")
        self.assertEqual(rows[-1]["clipboard"], LINE + "\r\n")
        for wire in [self.wire + "01", self.wire[:-2], "ff" + self.wire, b"||||||".hex()]:
            with self.subTest(wire=wire), self.assertRaises(ValueError):
                shortcut_rows(self.messages, wire)
        self.messages[7]["payload"]["clipboard"] = "unexpected"
        with self.assertRaises(ValueError):
            shortcut_rows(self.messages, self.wire)

    def test_incomplete_or_reordered(self):
        for messages in [self.messages[:-1], self.messages + self.messages,
                         self.messages[2:4] + self.messages[:2] + self.messages[4:],
                         self.messages + [{"type": "error"}]]:
            with self.assertRaises(ValueError):
                shortcut_rows(messages, self.wire)

    def test_shell_and_telnet_are_independent(self):
        self.assertNotEqual(key_template(True), key_template(False))
        self.assertIn("const localShell = true", key_template(True))
        self.assertNotIn("const localShell = true", key_template(False))
        with self.assertRaises(ValueError):
            shortcut_rows(self.messages, self.wire, shell=True)
        for index in (7, 9, 11):
            self.messages[index]["payload"]["clipboard"] = SHELL_LINE + "\r\n"
        self.assertEqual(shortcut_rows(self.messages, self.wire, shell=True)[4]["clipboard"], SHELL_LINE + "\r\n")
        with self.assertRaises(ValueError):
            shortcut_rows(self.messages, self.wire)
