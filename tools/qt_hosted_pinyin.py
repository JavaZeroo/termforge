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
from tools.qt_archive_display import _checked, _monitors, _rect, _win32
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


def check_grid(row):
    width, height = row["viewport"]
    check(row["cell"] == [9, 22], "unexpected hosted cell dimensions")
    expected = [(width - 16 - row["scrollbar"]) // 9, (height - 24) // 22 - 1]
    check(not row["resize_pending"] and row["grid"] == expected, "grid and visible terminal geometry differ")
    return expected


def candidate_rectangles(user, *, input_windows=None):
    """Sample only physically hit input windows. Never read titles or window contents."""
    require_hosted()
    kernel = c.WinDLL("kernel32", use_last_error=True)
    hit = _win32(user, "WindowFromPhysicalPoint", w.HWND, w.POINT)
    root_window = _win32(user, "GetAncestor", w.HWND, w.HWND, w.UINT)
    name = _win32(user, "GetClassNameW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
    query = _win32(kernel, "QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD,
                   w.LPWSTR, c.POINTER(w.DWORD))
    screen = _monitors(user)
    if len(screen) != 1:
        return []
    left, top, right, bottom = screen[0]
    if not (0 < right - left <= 2048 and 0 < bottom - top <= 1536):
        return []
    system = (Path(os.environ["SystemRoot"]) / "SystemApps").resolve()
    pinyin_path = (Path(os.environ["SystemRoot"]) / "System32/InputMethod/CHS/ChsIME.exe").resolve()
    seen, results = set(), []
    for y in range(top + 8, bottom, 16):
        for x in range(left + 12, right, 24):
            point = w.POINT(x, y)
            # Newer hosts can put an input site below the CoreWindow.
            child = hit(point)
            hwnd = root_window(child, 2) if child else None
            if not hwnd or hwnd in seen:
                continue
            seen.add(hwnd)
            buffer = c.create_unicode_buffer(512)
            if not name(hwnd, buffer, len(buffer)):
                continue
            window_class = buffer.value
            pid = w.DWORD()
            if not _win32(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))(hwnd, c.byref(pid)):
                continue
            handle = _win32(kernel, "OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)(0x1000, False, pid.value)
            if not handle:
                continue
            try:
                size = w.DWORD(len(buffer))
                if not query(handle, 0, buffer, c.byref(size)):
                    continue
                path = Path(buffer.value)
                text_host = path.name.lower() == "textinputhost.exe" and path.resolve().is_relative_to(system)
                if not text_host and not (path.name.lower() == "chsime.exe" and path.resolve() == pinyin_path):
                    continue
            finally:
                _checked(_win32(kernel, "CloseHandle", w.BOOL, w.HANDLE)(handle))
            rect = w.RECT()
            if (hit(point) == child and _win32(user, "GetWindowRect", w.BOOL, w.HWND, c.POINTER(w.RECT))(
                    hwnd, c.byref(rect)) and rect.left <= x < rect.right and rect.top <= y < rect.bottom):
                bounds = [rect.left, rect.top, rect.right, rect.bottom]
                # Keep other input-provider windows separate from the specific
                # CoreWindow criterion used by the Windows 11 measurements.
                if input_windows is not None:
                    input_windows.append({"host": path.name, "class": window_class, "rect": bounds})
                if (text_host and window_class == "Windows.UI.Core.CoreWindow" and
                        left <= rect.left and rect.right <= right and top <= rect.top and rect.bottom <= bottom and
                        rect.bottom - rect.top < (bottom - top) // 2):
                    results.append(bounds)
    return sorted(results)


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
        current = state["targets"][target] if target >= 0 else {}
        state["candidate_rects"] = candidate_rectangles(self.user)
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
                          "ime_anchor": current.get("ime_anchor"), "text_input_rects": state["candidate_rects"],
                          "grid": current.get("grid"), "pending": current.get("resize_pending"),
                          "marker": current.get("last_output_marker", False),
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
        old_grid = check_grid(state["targets"][1])
        composing = state["candidate_rects"]
        self.focused("B-output", 1, action="output")

        def settled():
            sample = self.focused("B-output-progress", 1, delay=0.23)
            row = sample["targets"][1]
            check(not commits(sample, 1) and preedit(sample, 1) == LATIN and row["received_hex"] == EMOJI,
                  "output interrupted composition")
            return sample if row.get("last_output_marker") and not row["resize_pending"] else None

        # The 120 lines each wait at least 10 ms. The history scrollbar can
        # also shrink the grid before the requested native window resize.
        output = self.until(settled, "B did not display the final output marker")
        after_output = check_grid(output["targets"][1])
        check(output["targets"][1]["scrollbar"] > 0 and after_output[1] == old_grid[1] and
              0 < old_grid[0] - after_output[0] <= 3, "B did not reserve the history scrollbar")
        width, height = _rect(self.user, self.window, "GetWindowRect")
        move = _win32(self.user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)
        _checked(move(self.window, None, 0, 0, width + 9 * (old_grid[0] + 10 - after_output[0]), height + 44, 0x16))
        state = self.focused("B-resized", 1, delay=1)
        target = state["targets"][1]
        resized = state["candidate_rects"]
        check(check_grid(target) == [old_grid[0] + 10, old_grid[1] + 2] and
              target.get("last_output_marker") and preedit(state, 1) == LATIN and not commits(state, 1) and
              target["received_hex"] == EMOJI, "output or resize disturbed the B composition")
        native.chord(0x20)
        state = self.focused("B-commit", 1, delay=0.55)
        windows = [composing, output["candidate_rects"], resized, state["candidate_rects"]]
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
        return {**verify_targets(complete), "grids": [old_grid, after_output, target["grid"]], "dpi": 96,
                "text_input_rects": windows, "profile": PROFILE}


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


def prepared_profile(path):
    require_hosted()
    environment = json.loads(path.read_text(encoding="utf-8-sig"))
    check(environment["status"] == "prepared-not-verified" and environment["machine_tip_registered"] and
          environment["user_tip_listed"] and environment["input_profile"] == "0804:" + PROVIDER + PROFILE,
          "fixed hosted profile setup incomplete")
    return environment


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--environment", type=Path, required=True)
    args = parser.parse_args()
    environment = prepared_profile(args.environment)
    binary = args.exe.resolve(strict=True)
    check(binary.name == "qt_native_ime_tabs_test.exe" and binary.is_relative_to(Path.cwd() / "build"),
          "unexpected native observer")
    print("Microsoft Pinyin", environment["ime_binary"], "Qt observer", hashlib.sha256(binary.read_bytes()).hexdigest(),
          flush=True)
    result = run(binary, args.environment.resolve().parent / "qt-tabs")
    print(json.dumps({"schema": "termforge-qt-hosted-pinyin-v1", **result}))


if __name__ == "__main__":
    main()
