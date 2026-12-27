"""Run Microsoft Pinyin against the previously checked ZIP on a disposable CI desktop."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import shutil
import tempfile
import time

from tools.qt_archive_display import _checked, _client, _focus, _rect, _win32, cell_box, marker, tab_point
from tools.qt_archive_hosted import Foreground, require_hosted
from tools.qt_hosted_pinyin import LATIN, COMMIT, candidate_rectangles, check, prepared_profile
from tools.stage_qt_product import sha256_path, verify_staging


def preview_ink(frame, sample, xy, *, dpi=96):
    """Observe the six composing cells, excluding the two-DIP underline."""
    width, height, pixels = frame
    left, top, extent, ch = cell_box(sample, *xy, dpi=dpi, span=6)
    check(tuple(sample["cell_px"]) == (9 * dpi / 96, 22 * dpi / 96) and
          left >= 0 and top >= 0 and left + extent <= width and top + ch <= height and
          len(pixels) == 4 * width * height, "unexpected preedit grid")
    count = 0
    for row in range(top, top + ch - round(2 * dpi / 96)):
        start = 4 * (row * width + left) + 1
        count += sum(value > 100 for value in pixels[start:start + 4 * extent:4])
    return count

def console(display, action, xy):
    # ReadConsoleW in this tab verifies the expected UTF-16 units before a
    # fresh CPR. No other input, including a preedit prefix, may precede it.
    response = display.request(2, action)
    step, kind, columns, rows, x, y = response.split()
    check(kind == "ime" and int(step) == display.steps[2] and [int(x), int(y)] == list(xy),
          "incorrect Pinyin receiver or console position")
    return int(columns), int(rows)


def trace_state(events, commits, composition=None, xy=None):
    check([e["utf8"] for e in events if e["kind"] == "commit"] == commits,
          "unexpected Pinyin commit in the extracted product")
    if composition is not None:
        check(events and events[-1]["kind"] == ("preedit" if composition else "cancel") and
              events[-1]["utf8"] == (LATIN if composition else ""),
              "unexpected Pinyin composition in the extracted product")
    if xy is not None:
        event = events[-1]
        check([event["column"], event["row"]] == list(xy) and
              [event["caret_w"], event["caret_h"]] == [9, 22],
              "Pinyin event caret did not match the console")


def check_candidate_sequence(events):
    # Only fresh compositions must follow the new cell. The earlier panel
    # can stay put while output moves the preview and until the next commit.
    phases = ("initial", "composing", "moved", "resized", "committed", "before-cancel", "cancelled", "before-switch")
    check(tuple(e["phase"] for e in events) == phases, "incomplete candidate observations")
    for event, expected in zip(events, (0, 1, 1, 1, 0, 1, 0, 1)):
        check(len(event["text_input_rects"]) == expected, "candidate visibility differs at " + event["phase"])
    first = events[1]
    x, y = first["anchor_px"]
    left, top = first["text_input_rects"][0][:2]
    for event in (events[5], events[7]):
        x2, y2 = event["anchor_px"]
        left2, top2 = event["text_input_rects"][0][:2]
        check(x2 > x and y2 > y and (left2 - left, top2 - top) == (x2 - x, y2 - y),
              "fresh candidate did not follow the measured grid at " + event["phase"])


def exercise(display, pid):
    require_hosted()
    user, window = display.user, display.window
    native = Foreground(display, pid)
    sample = display.result["client_samples"][-1]
    check(display.dpi in (96, 144) and sample["tab"] == 2, "expected the 96 or 144 DPI second tab")
    cw, ch = sample["cell_px"]
    path = display.home / "pinyin.jsonl"
    thread = _checked(native.owner(window, None))
    layout = _win32(user, "GetKeyboardLayout", w.HANDLE, w.DWORD)
    first, moved = (10, 9), (18, 13)
    width, height = _rect(user, window, "GetWindowRect")
    move = _win32(user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)
    result = {"input": "SendInput", "events": [], "source_tab": 2, "next_tab": 1}

    def language():
        native.check_owner()
        return _checked(layout(thread)) & 0xffff

    def switch(expected, target):
        check(language() == expected, "unexpected input language before Windows+Space")
        native.chord(0x5B, 0x20)
        display.until(lambda: language() == target and native.foreground() == window and all(_focus(user, window).values()),
                      "Windows+Space did not select the prepared language on the product thread")
        # Let the system language switcher close before sending the first key.
        time.sleep(1.5)

    def trace():
        return [json.loads(line) for line in path.read_bytes().split(b"\n")[:-1]] if path.exists() else []

    def ink(xy):
        return preview_ink(_client(user, window), sample, xy, dpi=display.dpi)

    def observe(name, xy, composing):
        check(language() == 0x804 and native.foreground() == window and all(_focus(user, window).values()),
              "product Pinyin focus lost at " + name)
        display.until(lambda: bool(ink(xy)) == composing, "product preedit ink differs at " + name)
        x, y, width_px, height = cell_box(sample, *xy, dpi=display.dpi, span=6)
        anchor = w.POINT(x, y + height)
        _checked(_win32(user, "ClientToScreen", w.BOOL, w.HWND, c.POINTER(w.POINT))(window, c.byref(anchor)))
        # The native popup and the painted preview are separate surfaces.
        # Frame completion on one is not an event fence for the other.
        def panel():
            windows, surfaces = [], []
            rects = candidate_rectangles(user, target_pid=pid, input_windows=windows, surface_audit=surfaces)
            if len(rects) == int(composing):
                return {"text_input_rects": rects, "input_provider_windows": windows, "input_surfaces": surfaces}
            return None

        observed = display.until(panel, "product candidate visibility differs at " + name)
        check(native.foreground() == window and all(_focus(user, window).values()), "Pinyin focus changed at " + name)
        event = {"phase": name, "xy": xy, "ink_px": ink(xy), "anchor_px": [anchor.x, anchor.y], **observed}
        check(bool(event["ink_px"]) == composing, "unstable Pinyin ink at " + name)
        strip = x, y, width_px, height - round(2 * display.dpi / 96)
        if name in ("moved","resized"):
            require_hosted()
            native.check_owner()
            rects=observed["text_input_rects"]
            check(len(rects)==1,"no active geometry")
            frame=_client(user, window)
            root=_win32(user,"GetAncestor",w.HWND,w.HWND,w.UINT)
            hit=_win32(user,"WindowFromPhysicalPoint",w.HWND,w.POINT)
            at=_win32(user,"ClientToScreen",w.BOOL,w.HWND,c.POINTER(w.POINT))
            kind=_win32(user,"GetClassNameW",c.c_int,w.HWND,w.LPWSTR,c.c_int)
            width,height,pixels=frame
            counts=[0,0,0]
            for j in range(strip[1],strip[1]+strip[3]):
                for col in range(strip[0],strip[0]+strip[2]):
                    if pixels[(j*width+col)*4+1]<=100: continue
                    point=w.POINT(col,j)
                    _checked(at(window,c.byref(point)))
                    owner=root(hit(point),2)
                    if owner==window:
                        counts[0]+=1
                        continue
                    target=w.DWORD()
                    native.owner(owner,c.byref(target))
                    buf=c.create_unicode_buffer(128)
                    left,top,right,bottom=rects[0]
                    if target.value==pid and left<=point.x<right and top<=point.y<bottom and kind(owner,buf,len(buf)) and buf.value=="Microsoft.IME.UIManager.CandidateWindow.Host":
                        counts[1]+=1
                    else: counts[2]+=1
            print("IME root hit counts",name,counts,rects,[anchor.x,anchor.y],flush=True)
            check(sum(counts)==event["ink_px"] and counts[2]==0,"unknown hit owner")
        else:
            native.verify_visible(display, "ime-" + name, [(strip, None if composing else bytes((28, 28, 28)))])
        result["events"].append(event)
        print("product Pinyin", json.dumps(event), flush=True)

    def compose(xy, commits):
        for key in b"NIHAO":
            native.chord(key)
            time.sleep(0.09)
        def ready():
            events = trace()
            return events if events and events[-1]["kind"] == "preedit" and events[-1]["utf8"] == LATIN else None
        events = display.until(ready, "product did not receive the expected Pinyin preedit")
        trace_state(events, commits, True, xy)
        console(display, "q", xy)
        time.sleep(0.55)

    def resize(dx, dy, target, xy):
        _checked(move(window, None, 0, 0, width + round(cw * dx), height + round(ch * dy), 0x16))
        display.until(lambda: console(display, "q", xy) == target, "Pinyin child grid did not follow the window")

    start = console(display, "p", first)
    check(60 < start[0] < 80 and start[1] == 24, "Pinyin tab did not have a history scrollbar")
    switch(0x409, 0x804)
    observe("initial", first, False)
    compose(first, [])
    observe("composing", first, True)
    check(console(display, "s", moved) == start, "output unexpectedly resized the terminal")
    observe("moved", moved, True)
    check(ink(first) == 0, "preedit was left at the old position")
    narrow = start[0] - 4, start[1] - 2
    resize(-4, -2, narrow, moved)
    observe("resized", moved, True)
    native.chord(0x20)
    check(console(display, "j", moved) == narrow, "unexpected grid at Pinyin commit")
    trace_state(trace(), [COMMIT])
    observe("committed", moved, False)
    resize(0, 0, start, moved)
    compose(moved, [COMMIT])
    observe("before-cancel", moved, True)
    native.chord(0x1B)
    observe("cancelled", moved, False)
    console(display, "q", moved)
    trace_state(trace(), [COMMIT], False, moved)

    compose(moved, [COMMIT])
    observe("before-switch", moved, True)
    first_tab = tab_point(display.dpi, 1)
    native.drag(first_tab, first_tab)
    display.until(lambda: marker(*_client(user, window), 1), "first tab did not reactivate during preedit")
    console(display, "n", moved)
    trace_state(trace(), [COMMIT, LATIN])
    switch(0x804, 0x409)
    check(display.grid(1) == (80, 24), "unexpected input or grid in the reactivated first tab")
    second_tab = tab_point(display.dpi, 2)
    native.drag(second_tab, second_tab)
    display.until(lambda: marker(*_client(user, window), 1) is None, "second tab did not reactivate after Pinyin")
    check(console(display, "q", moved) == start and ink(moved) == 0, "Pinyin survived the focus change")
    native.owned_clipboard(display.hosted_clipboard_sequence)
    trace_state(trace(), [COMMIT, LATIN])
    check_candidate_sequence(result["events"])
    result.update(grids=[start, narrow, start], received_hex=[COMMIT, LATIN], cancelled=True,
                  first_tab_no_extra_input=True, language_restored=True)
    return result


def run(archive, grid, environment, expected_archive, expected_grid, expected_dpi=96):
    # Run only after the ordinary ZIP checks, including all private desktop
    # creation and release, have completed on the same VM.
    require_hosted()
    check(archive.suffix.lower() == ".zip" and sha256_path(archive) == expected_archive,
          "product ZIP differs from the original build")
    check(sha256_path(grid) == expected_grid, "grid observer differs from the original build")
    profile = prepared_profile(environment)
    from tools.smoke_qt_archive import launch
    with tempfile.TemporaryDirectory(prefix="TermForge Pinyin ") as tmp:
        product, home = Path(tmp) / "extracted product", Path(tmp) / "private home"
        home.mkdir()
        shutil.unpack_archive(archive, product)
        verified = verify_staging(product)
        hosted = launch(product, home, grid_observer=grid, hosted=True, pinyin=True, expected_dpi=expected_dpi)
        return {"schema": "termforge-qt-archive-pinyin-v1", "archive_sha256": expected_archive,
                "manifest_sha256": verified["manifest_sha256"], "ime_binary": profile["ime_binary"],
                "hosted_interaction": hosted}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--grid-observer", type=Path, required=True)
    parser.add_argument("--environment", type=Path, required=True)
    parser.add_argument("--expected-archive-sha256", required=True)
    parser.add_argument("--expected-grid-sha256", required=True)
    parser.add_argument("--expected-dpi", type=int, choices=(96, 144), default=96)
    args = parser.parse_args()
    print(json.dumps(run(args.archive.resolve(strict=True), args.grid_observer.resolve(strict=True),
                         args.environment, args.expected_archive_sha256, args.expected_grid_sha256, args.expected_dpi)))


if __name__ == "__main__":
    main()
