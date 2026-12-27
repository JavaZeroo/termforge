"""Drive the existing read-only Qt eight-tab observer on the disposable Windows runner."""
import argparse
from ctypes import wintypes as w
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

from experiments.conpty.run import OwnedJob
from tools.qt_archive_display import _checked, _rect, _win32
from tools.qt_archive_hosted import Foreground, require_hosted


PROVIDER = "{81D4E9C9-1D3B-41BC-9E6C-4B40BF79E35E}"
PROFILE = "{FA550B04-5AD7-411F-A5AC-CA038EC515D7}"
EMOJI = "🙂".encode().hex()
LATIN = "ni'hao".encode().hex()
COMMIT = "你好".encode().hex()


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def pinyin(snapshot):
    observer = snapshot["profile"]
    profile = observer.get("profile") or {}
    return (observer["provider_activation_attempts"] == observer["input_context_mutations"] == 0 and
            observer.get("get_active_profile_hresult") == 0 and profile.get("type") == 1 and
            profile.get("language_id") == 0x804 and profile.get("clsid", "").upper() == PROVIDER and
            profile.get("guid", "").upper() == PROFILE and int(observer["thread_hkl"], 16) & 0xffff == 0x804)


def commits(snapshot, target):
    return [e["commit"] for e in snapshot["events"] if e["kind"] == "ime" and
            e["target"] == target and e["commit"]]


def preedit(snapshot, target):
    values = [e["preedit"] for e in snapshot["events"] if e["kind"] == "ime" and e["target"] == target]
    return values[-1] if values else ""


def verify_targets(snapshot):
    targets = snapshot["targets"]
    check([row["target"] for row in targets] == list(range(8)), "missing or reordered target")
    files = [row["received_hex"] for row in targets]
    check(files == [LATIN + "03", EMOJI + COMMIT] + [""] * 6, "unexpected bytes in an independent receiver")
    check([commits(snapshot, n) for n in range(8)] == [[LATIN], [COMMIT], [LATIN], [LATIN]] + [[]] * 4,
          "missing, duplicated or misdirected Qt commit")
    for row, code in zip(targets, (0, 0, 91, 23, 0, 0, 0, 0), strict=True):
        result = row["completion"]
        check(result["job_verified"] and not result["remaining"] and result["eof"] and not result["error"] and
              result["natural"] == (code != 91) and result["code"] == code, "wrong exit or residual child process")
    return {"received_hex": files, "exit_codes": [t["completion"]["code"] for t in targets]}


class Observer:
    def __init__(self, process, directory):
        self.process, self.directory, self.step = process, directory, 0
        self.user = c.WinDLL("user32", use_last_error=True)
        _checked(_win32(self.user, "SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)(-4))
        ready = self.read("ready", 15)
        self.window = int(ready["window"], 16)
        self.native = Foreground(self, process.pid)
        dpi = _checked(_win32(self.user, "GetDpiForWindow", w.UINT, w.HWND)(self.window))
        check(dpi == 96, "the hosted driver uses unscaled 96 DPI coordinates")
        rows = ready["targets"]
        check(len(rows) == 8 and len({r["child"] for r in rows}) == 8 and
              all(r["launched"] and r["running"] and r["child"] and not r["received_hex"] for r in rows),
              "eight empty receivers did not become ready")

    def until(self, predicate, message, timeout=5):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            result = predicate()
            if result:
                return result
            check(self.process.poll() is None, "observer exited before " + message)
            time.sleep(0.05)
        raise RuntimeError(message)

    def read(self, stem, timeout=5):
        path = self.directory / (stem + ".json")
        # The Qt observer uses QSaveFile. An incomplete capture is never ready.
        self.until(path.is_file, "no response to " + stem, timeout)
        check(path.stat().st_size <= 1024 * 1024, "unbounded capture")
        return json.loads(path.read_bytes())

    def capture(self, label, action="capture", delay=0.3):
        time.sleep(delay)
        self.step += 1
        check(self.step <= 70, "native observation limit")
        stem = f"step-{self.step}"
        temp = self.directory / (stem + ".tmp")
        temp.write_text(action, encoding="ascii")
        temp.rename(self.directory / (stem + ".request"))
        state = self.read(stem)
        obs, target = state["profile"], state["focused"]
        source = state["targets"][0]
        clicks = [(e["kind"], e.get("plain")) for e in state["events"]
                  if e.get("target") == 0 and e["kind"] in ("press", "double", "release", "copy-key")]
        # Only sizes, fixed state and attribution are reported before validation.
        print(json.dumps({"phase": label, "focus": target, "foreground": state["foreground"],
                          "pinyin": pinyin(state), "open": obs.get("ime_open"),
                          "native": bool(obs.get("conversion_mode", 0) & 1),
                          "language": int(obs["thread_hkl"], 16) & 0xffff,
                          "source_input": clicks, "source_selected": source["selected"],
                          "source_emoji": source["selected_emoji"], "source_copied": source["copied"],
                          "top_focus": int(obs["focus_hwnd"], 16) == self.window,
                          "preedit_bytes": len(preedit(state, target)) // 2,
                          "commit_counts": [len(commits(state, n)) for n in range(8)],
                          "bytes": [len(row["received_hex"]) // 2 for row in state["targets"]]}), flush=True)
        return state

    def focused(self, label, index, *, active=True, **kwargs):
        state = self.capture(label, **kwargs)
        obs = state["profile"]
        check(state["foreground"] and state["focused"] == index and
              state["targets"][index]["visible"] and state["targets"][index]["terminal_focus"] and
              obs["focus_process_id"] == self.process.pid and int(obs["focus_hwnd"], 16) == self.window,
              "unexpected focus at " + label)
        if active:
            check(pinyin(state), "wrong input profile at " + label)
        return state

    def compose(self, index, label):
        before = self.focused(label + "-ready", index)
        for key in b"NIHAO":
            self.native.chord(key)
            time.sleep(0.09)
        state = self.focused(label + "-composing", index, delay=0.55)
        check(preedit(state, index) == LATIN and commits(before, index) == commits(state, index) and
              before["targets"][index]["received_hex"] == state["targets"][index]["received_hex"],
              "preedit missing or committed prematurely at " + label)
        return state

    def exercise(self):
        native = self.native
        state = self.focused("initial", 0, active=False)
        if not pinyin(state):
            check(int(state["profile"]["thread_hkl"], 16) & 0xffff == 0x409, "unknown initial input language")
            native.chord(0x5B, 0x20)  # Windows + Space, en-US to the prepared zh-CN profile.
            state = self.focused("selected", 0, delay=1.5)
        obs = state["profile"]
        if obs.get("conversion_query_succeeded") and not obs["conversion_mode"] & 1:
            native.chord(0x10)
            state = self.focused("native-mode", 0)
        emoji = state["targets"][0]["emoji"]
        native.click_screen(emoji)
        time.sleep(0.065)
        native.click_screen(emoji)
        state = self.focused("A-double-click", 0)
        check(state["targets"][0]["selected_emoji"], "emoji double-click did not select the synthetic glyph")
        previous = native.sequence()
        native.chord(0x11, 0x10, ord("C"))
        state = self.focused("A-copy", 0)
        check(state["targets"][0]["copied"], "emoji copy command failed")
        self.until(lambda: native.sequence() not in (previous, 0), "emoji copy did not change the clipboard")
        copied = native.owned_clipboard()
        state = self.compose(0, "A")
        native.click_screen(state["targets"][1]["tab"])
        state = self.focused("A-to-B", 1)
        check(commits(state, 0) == [LATIN] and state["targets"][0]["received_hex"] == LATIN,
              "focus change failed to commit to A alone")
        native.owned_clipboard(copied)
        native.chord(0x11, 0x10, ord("V"))
        state = self.focused("B-paste", 1, delay=0.6)
        check(state["targets"][1]["received_hex"] == EMOJI, "B did not receive only the selected emoji")
        state = self.compose(1, "B")
        old_grid = state["targets"][1]["grid"]
        self.focused("B-output", 1, action="output")
        width, height = _rect(self.user, self.window, "GetWindowRect")
        move = _win32(self.user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)
        _checked(move(self.window, None, 0, 0, width + 90, height + 44, 0x16))
        state = self.focused("B-resized", 1, delay=1)
        target = state["targets"][1]
        check(target["grid"] == [old_grid[0] + 10, old_grid[1] + 2] and not target["resize_pending"] and
              target.get("last_output_marker") and preedit(state, 1) == LATIN and not commits(state, 1) and
              target["received_hex"] == EMOJI, "output or resize disturbed the B composition")
        native.chord(0x20)
        state = self.focused("B-commit", 1, delay=0.55)
        check(commits(state, 1) == [COMMIT] and state["targets"][1]["received_hex"] == EMOJI + COMMIT,
              "B did not receive exactly one selected phrase")
        native.click_screen(state["targets"][0]["tab"])
        self.compose(0, "A-again")
        native.chord(0x1B)
        state = self.focused("A-cancel", 0)
        check(not preedit(state, 0) and commits(state, 0) == [LATIN] and
              state["targets"][0]["received_hex"] == LATIN, "Escape leaked into A")
        native.chord(0x11, ord("C"))
        state = self.focused("A-control", 0)
        check(state["targets"][0]["received_hex"] == LATIN + "03", "Ctrl+C was not delivered to A")
        native.click_screen(state["targets"][2]["tab"])
        state = self.compose(2, "C")
        native.click_screen(state["targets"][2]["close"])
        self.focused("C-closed", 3, delay=0.65)
        self.compose(3, "D")
        self.focused("D-request-exit", 3, action="error")
        state = self.focused("D-exited", 3, delay=0.7)
        check(state["targets"][3]["completion"].get("code") == 23, "D did not exit before switching")
        native.click_screen(state["targets"][0]["tab"])
        self.focused("D-to-A", 0)
        self.capture("finish", action="finish")
        complete = self.read("complete", 10)
        return {**verify_targets(complete), "grids": [old_grid, target["grid"]], "dpi": 96,
                "candidate_window_observed": None, "profile": PROFILE}


def run(binary, directory):
    require_hosted()
    check(not directory.exists(), "a new observation directory is required")
    env = dict(os.environ, TERMFORGE_QT_NATIVE_IME_LEASE="isolated-vm", QT_QPA_PLATFORM="windows")
    job = OwnedJob()
    process, assigned = None, False
    try:
        process = subprocess.Popen([str(binary), "--native-ime-tabs", str(directory)], stdin=subprocess.PIPE,
                                   stdout=subprocess.DEVNULL, env=env, creationflags=subprocess.CREATE_NO_WINDOW)
        job.assign(process.pid)
        assigned = True
        with process.stdin:
            process.stdin.write(b"GO\n")
        summary = Observer(process, directory).exercise()
        check(process.wait(timeout=10) == 0, "Qt observer failed")
        accounting = job.drain()
        check(not accounting["active"] and accounting["total"] >= 17, "incomplete Job accounting")
        return {**summary, "job_after": accounting}
    finally:
        try:
            if process:
                if process.stdin and not process.stdin.closed:
                    process.stdin.close()
                if assigned and job.accounting()["active"]:
                    job.terminate()
                    print("forced cleanup", job.drain(), flush=True)
                elif not assigned and process.poll() is None:
                    process.kill()
                process.wait(timeout=5)
        finally:
            job.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--environment", type=Path, required=True)
    args = parser.parse_args()
    require_hosted()
    environment = json.loads(args.environment.read_text(encoding="utf-8-sig"))
    check(environment["status"] == "prepared-not-verified" and environment["machine_tip_registered"] and
          environment["user_tip_listed"] and environment["input_profile"] == "0804:" + PROVIDER + PROFILE,
          "fixed hosted profile setup incomplete")
    binary = args.exe.resolve(strict=True)
    check(binary.name == "qt_native_ime_tabs_test.exe" and binary.is_relative_to(Path.cwd() / "build"),
          "unexpected native observer")
    print("Microsoft Pinyin", environment["ime_binary"], "Qt observer", hashlib.sha256(binary.read_bytes()).hexdigest(),
          flush=True)
    result = run(binary, args.environment.resolve().parent / "qt-tabs")
    print(json.dumps({"schema": "termforge-qt-hosted-pinyin-v1", **result}))


if __name__ == "__main__":
    main()
