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
from tools.qt_archive_display import _checked, _monitors, _rect, _win32, require_monitor
from tools.qt_archive_hosted import Foreground, require_hosted


PROVIDER = "{81D4E9C9-1D3B-41BC-9E6C-4B40BF79E35E}"
PROFILE = "{FA550B04-5AD7-411F-A5AC-CA038EC515D7}"
EMOJI = "🙂".encode().hex()
LATIN = "ni'hao".encode().hex()
COMMIT = "你好".encode().hex()
WIN32_PINYIN = "Microsoft.IME.UIManager.CandidateWindow.Host"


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


def check_composing_zoom(state, before):
    # The system input method may consume a chord itself. Observe the
    # visible target and its receiver without claiming Qt saw the chord.
    row = state["targets"][1]
    check(check_grid(row) == check_grid(before) and row["ime_anchor"] == before["ime_anchor"] and
          row["received_hex"] == EMOJI and preedit(state, 1) == LATIN and not commits(state, 1),
          "font shortcut changed the composition, grid or receiver")


def _input_provider(image, root):
    """An out-of-process surface must belong to a known Windows input provider."""
    if image.name.lower() == "textinputhost.exe" and image.is_relative_to(root / "SystemApps"):
        return "TextInputHost.exe"
    if image == root / "System32/InputMethod/CHS/ChsIME.exe":
        return "ChsIME.exe"
    if image == root / "System32/ctfmon.exe":
        return "ctfmon.exe"
    return None


def _physical_candidate(host, window_class, rect, screen, *, root_hit, visible, cloaked):
    left, top, right, bottom = screen
    x, y, end_x, end_y = rect
    # The classic CHS UI can be hosted by the focused client itself. Never
    # classify another process by this class name, or a general Qt surface.
    recognized = ((host == "TextInputHost.exe" and window_class == "Windows.UI.Core.CoreWindow") or
                  (host == "target" and window_class == WIN32_PINYIN))
    return (recognized and root_hit and visible and cloaked is False and
            left <= x < end_x <= right and top <= y < end_y <= bottom and
            end_y - y < (bottom - top) // 2)


def candidate_rectangles(user, *, target_pid, input_windows=None, surface_audit=None,
                         candidate_roots=None):
    """Keep actual physical root hits separate from visible or cloaked input surfaces."""
    require_hosted()
    check(type(target_pid) is int and target_pid > 0, "invalid foreground target")
    screen = _monitors(user)
    if len(screen) != 1:
        return []
    left, top, right, bottom = screen[0]
    if not (0 < right - left <= 2048 and 0 < bottom - top <= 1536):
        return []
    kernel = c.WinDLL("kernel32", use_last_error=True)
    hit = _win32(user, "WindowFromPhysicalPoint", w.HWND, w.POINT)
    root_window = _win32(user, "GetAncestor", w.HWND, w.HWND, w.UINT)
    name = _win32(user, "GetClassNameW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
    get_pid = _win32(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
    get_rect = _win32(user, "GetWindowRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
    visible = _win32(user, "IsWindowVisible", w.BOOL, w.HWND)
    open_process = _win32(kernel, "OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
    close = _win32(kernel, "CloseHandle", w.BOOL, w.HANDLE)
    query = _win32(kernel, "QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD,
                   w.LPWSTR, c.POINTER(w.DWORD))
    system = Path(os.environ["SystemRoot"]).resolve()

    def provider(hwnd):
        pid = w.DWORD()
        if not get_pid(hwnd, c.byref(pid)):
            return None
        if pid.value == target_pid:
            return "target"
        handle = open_process(0x1000, False, pid.value)
        if not handle:
            return None
        try:
            buffer = c.create_unicode_buffer(512)
            size = w.DWORD(len(buffer))
            if not query(handle, 0, buffer, c.byref(size)):
                return None
            path = Path(buffer.value)
            if path.name.lower() in ("textinputhost.exe", "chsime.exe", "ctfmon.exe"):
                return _input_provider(path.resolve(), system)
            return None
        finally:
            _checked(close(handle))

    # A transparent surface can be enumerated even if no sampled point hits it.
    # A child input site can also be owned by a different provider than its root.
    points = {}
    for y in range(top + 8, bottom, 16):
        for x in range(left + 12, right, 24):
            point = w.POINT(x, y)
            child = hit(point)
            hwnd = root_window(child, 2) if child else None
            if hwnd:
                points.setdefault(hwnd, (child, point))
                points.setdefault(child, (child, point))
    if surface_audit is not None:
        callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)

        @callback
        def collect(hwnd, unused):
            points.setdefault(hwnd, None)
            return True

        _checked(_win32(user, "EnumWindows", w.BOOL, callback, w.LPARAM)(collect, 0))
    attribute = _win32(c.WinDLL("dwmapi"), "DwmGetWindowAttribute", c.c_long,
                       w.HWND, w.DWORD, c.c_void_p, w.DWORD)

    results = []
    for hwnd, sample in points.items():
        host = provider(hwnd)
        if not host:
            continue
        buffer = c.create_unicode_buffer(128)
        rect = w.RECT()
        if not name(hwnd, buffer, len(buffer)) or not get_rect(hwnd, c.byref(rect)):
            continue
        if host == "target" and buffer.value != WIN32_PINYIN:
            continue
        bounds = [rect.left, rect.top, rect.right, rect.bottom]
        root = root_window(hwnd, 2) == hwnd
        point_hit = False
        if sample:
            child, point = sample
            point_hit = (hit(point) == child and (child == hwnd or root_window(child, 2) == hwnd) and
                         rect.left <= point.x < rect.right and rect.top <= point.y < rect.bottom)
        item = {"host": host, "class": buffer.value, "rect": bounds}
        is_visible = bool(visible(hwnd))
        value = w.DWORD()
        known = root and attribute(hwnd, 14, c.byref(value), c.sizeof(value)) == 0  # DWMWA_CLOAKED
        cloaked = bool(value.value) if known else None
        if surface_audit is not None:
            surface_audit.append({**item, "root": root, "point_hit": point_hit, "visible": is_visible,
                                  "cloaked": cloaked})
        if root and point_hit and input_windows is not None and host != "ctfmon.exe":
            input_windows.append(item)
        if _physical_candidate(host, buffer.value, bounds, screen[0], root_hit=root and point_hit,
                               visible=is_visible, cloaked=cloaked):
            results.append(bounds)
            if candidate_roots is not None:
                candidate_roots.append(hwnd)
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


def physical_point(position, dpi):
    # Qt's global coordinates are logical on this single screen with origin
    # (0, 0). The Win32 sender separately verifies each actual HWND hit.
    if len(position) != 2 or dpi not in (96, 144):
        raise ValueError("unknown Qt point or display scale")
    return tuple(round(coord * dpi / 96) for coord in position)


def resize_delta(before, after_output, dpi):
    # The Win32 frame uses physical pixels. The Qt grid reports a
    # nine-by-22 DIP pitch and may now reserve columns for a scrollbar.
    return (round(9 * (before[0] + 10 - after_output[0]) * dpi / 96), round(44 * dpi / 96))


class Observer:
    def __init__(self, process, directory, expected_dpi):
        self.process, self.directory, self.step = process, directory, 0
        self.user = c.WinDLL("user32", use_last_error=True)
        _checked(_win32(self.user, "SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)(-4))
        ready = self.read("ready", 15)
        self.window = int(ready["window"], 16)
        self.native = Foreground(self, process.pid)
        self.dpi = _checked(_win32(self.user, "GetDpiForWindow", w.UINT, w.HWND)(self.window))
        screens = _monitors(self.user)
        self.monitor_dpi = require_monitor(self.user, self.window, self.dpi, screens, expected_dpi)
        check(screens[0][:2] == [0, 0], "the hosted screen must start at the desktop origin")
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
        surfaces = []
        state["candidate_rects"] = candidate_rectangles(self.user, target_pid=self.process.pid,
                                                       surface_audit=surfaces)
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
                          "input_surfaces": surfaces,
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
        check(not before["candidate_rects"] and len(state["candidate_rects"]) == 1,
              "candidate did not appear for " + label)
        check(preedit(state, index) == LATIN and commits(before, index) == commits(state, index) and
              before["targets"][index]["received_hex"] == state["targets"][index]["received_hex"],
              "preedit missing or committed prematurely at " + label)
        return state

    def exercise(self):
        native = self.native

        def click(point):
            native.click_screen(physical_point(point, self.dpi))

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
        click(emoji)
        time.sleep(0.065)
        click(emoji)
        state = self.focused("A-double-click", 0)
        check(state["targets"][0]["selected_emoji"], "emoji double-click did not select the synthetic glyph")
        previous = native.sequence()
        native.chord(0x11, 0x10, ord("C"))
        state = self.focused("A-copy", 0)
        check(state["targets"][0]["copied"], "emoji copy command failed")
        self.until(lambda: native.sequence() not in (previous, 0), "emoji copy did not change the clipboard")
        copied = native.owned_clipboard()
        state = self.compose(0, "A")
        click(state["targets"][1]["tab"])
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
        before = state["targets"][1]
        for key, phase in [(0xBD, "B-compose-minus"), (0xBB, "B-compose-equal")]:
            native.chord(0x11, key)
            check_composing_zoom(self.focused(phase, 1), before)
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
        dx, dy = resize_delta(old_grid, after_output, self.dpi)
        _checked(move(self.window, None, 0, 0, width + dx, height + dy, 0x16))
        state = self.focused("B-resized", 1, delay=1)
        target = state["targets"][1]
        resized = state["candidate_rects"]
        check(check_grid(target) == [old_grid[0] + 10, old_grid[1] + 2] and
              target.get("last_output_marker") and preedit(state, 1) == LATIN and not commits(state, 1) and
              target["received_hex"] == EMOJI, "output or resize disturbed the B composition")
        native.chord(0x20)
        state = self.focused("B-commit", 1, delay=0.55)
        windows = [composing, output["candidate_rects"], resized, state["candidate_rects"]]
        check([len(group) for group in windows] == [1, 1, 1, 0],
              "unconfirmed B candidate during output, resize or commit")
        check(commits(state, 1) == [COMMIT] and state["targets"][1]["received_hex"] == EMOJI + COMMIT,
              "B did not receive exactly one selected phrase")
        click(state["targets"][0]["tab"])
        self.compose(0, "A-again")
        native.chord(0x1B)
        state = self.focused("A-cancel", 0)
        check(not preedit(state, 0) and commits(state, 0) == [LATIN] and
              state["targets"][0]["received_hex"] == LATIN, "Escape leaked into A")
        native.chord(0x11, ord("C"))
        state = self.focused("A-control", 0)
        check(state["targets"][0]["received_hex"] == LATIN + "03", "Ctrl+C was not delivered to A")
        click(state["targets"][2]["tab"])
        state = self.compose(2, "C")
        click(state["targets"][2]["close"])
        self.focused("C-closed", 3, delay=0.65)
        self.compose(3, "D")
        self.focused("D-request-exit", 3, action="error")
        state = self.focused("D-exited", 3, delay=0.7)
        check(state["targets"][3]["completion"].get("code") == 23, "D did not exit before switching")
        click(state["targets"][0]["tab"])
        self.focused("D-to-A", 0)
        self.capture("finish", action="finish")
        complete = self.read("complete", 10)
        return {**verify_targets(complete), "grids": [old_grid, after_output, target["grid"]],
                "dpi": self.dpi, "monitor_dpi": self.monitor_dpi, "text_input_rects": windows, "profile": PROFILE}


def run(binary, directory, expected_dpi=96):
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
        summary = Observer(process, directory, expected_dpi).exercise()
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
    parser.add_argument("--expected-dpi", type=int, choices=(96, 144), default=96)
    args = parser.parse_args()
    environment = prepared_profile(args.environment)
    binary = args.exe.resolve(strict=True)
    check(binary.name == "qt_native_ime_tabs_test.exe" and binary.is_relative_to(Path.cwd() / "build"),
          "unexpected native observer")
    print("Microsoft Pinyin", environment["ime_binary"], "Qt observer", hashlib.sha256(binary.read_bytes()).hexdigest(),
          flush=True)
    name = "qt-tabs" if args.expected_dpi == 96 else f"qt-tabs-{args.expected_dpi}"
    result = run(binary, args.environment.resolve().parent / name, args.expected_dpi)
    print(json.dumps({"schema": "termforge-qt-hosted-pinyin-v1", **result}))


if __name__ == "__main__":
    main()
