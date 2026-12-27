"""Foreground input checks for the relocated EXE on a disposable GitHub Windows runner."""
import ctypes as c
from ctypes import wintypes as w
import os

from tools.qt_archive_display import _checked, _client, _focus, _win32, marker
from research.ime.inventory_hosted import require_hosted as check_runner


def require_hosted():
    try:
        check_runner(os.environ)
    except ValueError as error:
        raise RuntimeError("expected the disposable Windows project runner") from error
    if os.name != "nt":
        raise RuntimeError("foreground archive checks require this project's disposable Windows runner")


class HostedDesktop:
    """Borrow the hosted worker's desktop. It must never be closed or switched."""
    full_name = None

    def __init__(self, user, kernel):
        require_hosted()
        tid = _win32(kernel, "GetCurrentThreadId", w.DWORD)()
        self.handle = _checked(_win32(user, "GetThreadDesktop", w.HANDLE, w.DWORD)(tid))

    def close(self, result):
        result["borrowed_hosted_desktop"] = True
        return True


class _Mouse(c.Structure):
    _fields_ = [("x", w.LONG), ("y", w.LONG), ("data", w.DWORD), ("flags", w.DWORD),
                ("time", w.DWORD), ("extra", c.c_size_t)]


class _Key(c.Structure):
    _fields_ = [("vk", w.WORD), ("scan", w.WORD), ("flags", w.DWORD),
                ("time", w.DWORD), ("extra", c.c_size_t)]


class _Payload(c.Union):
    _fields_ = [("mouse", _Mouse), ("key", _Key)]


class _Input(c.Structure):
    _fields_ = [("type", w.DWORD), ("data", _Payload)]


def keyboard(vk, release=False):
    flags = (1 if vk in (0x23, 0x24, 0x5B) else 0) | (2 if release else 0)
    return _Input(1, _Payload(key=_Key(vk, 0, flags)))


def normalized(pixel, first, extent):
    if not 0 <= pixel - first < extent or extent > 65536:
        raise ValueError("point outside the hosted desktop")
    return int((pixel - first + 0.5) * 65536 / extent)


def check_cursor(response, step, column, row):
    expected = f"\x1b[{row};{column}R".encode().hex()
    if response != f"{step} cursor {column - 1} {row - 1} {expected}":
        raise RuntimeError(f"native position or CPR mismatch at step {step}")
    return {"native_xy": [column - 1, row - 1], "reply_hex": expected}


class Foreground:
    def __init__(self, display, pid):
        require_hosted()
        self.user, self.window, self.pid = display.user, display.window, pid
        self.foreground = _win32(self.user, "GetForegroundWindow", w.HWND)
        self.owner = _win32(self.user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
        self.send = _win32(self.user, "SendInput", w.UINT, w.UINT, c.POINTER(_Input), c.c_int)
        self.sequence = _win32(self.user, "GetClipboardSequenceNumber", w.DWORD)
        self.check_owner()
        _win32(self.user, "SetForegroundWindow", w.BOOL, w.HWND)(self.window)
        display.until(lambda: self.foreground() == self.window and all(_focus(self.user, self.window).values()),
                      "relocated product did not acquire foreground focus")

    def check_owner(self):
        actual = w.DWORD()
        _checked(self.owner(self.window, c.byref(actual)))
        if actual.value != self.pid:
            raise RuntimeError("product window changed owner")

    def owned_clipboard(self, expected=None):
        """Keep a runner's unrelated clipboard out of the synthetic input stream."""
        sequence = self.sequence()
        owner = _win32(self.user, "GetClipboardOwner", w.HWND)()
        actual = w.DWORD()
        if (not sequence or (expected is not None and sequence != expected) or not owner or
                not self.owner(owner, c.byref(actual)) or actual.value != self.pid or self.sequence() != sequence):
            raise RuntimeError("the product no longer owns the expected clipboard")
        return sequence

    def submit(self, entries):
        require_hosted()
        self.check_owner()
        if self.foreground() != self.window or not all(_focus(self.user, self.window).values()):
            raise RuntimeError("refusing to send input outside the product window")
        count = len(entries)
        sent = self.send(count, (_Input * count)(*entries), c.sizeof(_Input))
        if sent != count:
            # Release only keys/buttons whose press could have reached the desktop.
            for entry in reversed(entries[:sent]):
                if entry.type == 1 and not entry.data.key.flags & 2:
                    self.send(1, c.byref(keyboard(entry.data.key.vk, True)), c.sizeof(_Input))
                elif entry.type == 0 and entry.data.mouse.flags & 2:
                    self.send(1, c.byref(_Input(0, _Payload(mouse=_Mouse(0, 0, 0, 4)))), c.sizeof(_Input))
            raise RuntimeError(f"partial Windows input {sent}/{count}")

    def chord(self, *keys):
        self.submit([keyboard(k) for k in keys] + [keyboard(k, True) for k in reversed(keys)])

    def click_screen(self, position):
        point = w.POINT(*position)
        _checked(_win32(self.user, "ScreenToClient", w.BOOL, w.HWND, c.POINTER(w.POINT))(
            self.window, c.byref(point)))
        self.drag((point.x, point.y), (point.x, point.y))

    def drag(self, start, end):
        to_screen = _win32(self.user, "ClientToScreen", w.BOOL, w.HWND, c.POINTER(w.POINT))
        at = _win32(self.user, "WindowFromPoint", w.HWND, w.POINT)
        root = _win32(self.user, "GetAncestor", w.HWND, w.HWND, w.UINT)
        metric = _win32(self.user, "GetSystemMetrics", c.c_int, c.c_int)
        left, top, width, height = (metric(n) for n in (76, 77, 78, 79))

        def move(position):
            point = w.POINT(*position)
            _checked(to_screen(self.window, c.byref(point)))
            if root(at(point), 2) != self.window:
                raise RuntimeError("hosted pointer target is covered or outside the product")
            x, y = normalized(point.x, left, width), normalized(point.y, top, height)
            return _Input(0, _Payload(mouse=_Mouse(x, y, 0, 0xE001)))  # Absolute, virtual desk, no coalescing.

        entries = [move(start), _Input(0, _Payload(mouse=_Mouse(0, 0, 0, 2)))]
        if end != start:
            entries.append(move(end))
        self.submit([*entries, _Input(0, _Payload(mouse=_Mouse(0, 0, 0, 4)))])


def find_highlight(frame, cell, bgr):
    """Accept the target cell only. Both neighbours must keep their background."""
    width, height, pixels = frame
    x, y, cw, ch = cell
    if min(cw, ch) < 4 or x < cw or y < 0 or x + 2 * cw > width or y + ch > height:
        return False
    if len(pixels) != width * height * 4:
        return False

    def matches(left):
        return sum(pixels[i:i + 3] == bgr for row in range(y, y + ch)
                   for i in range((row * width + left) * 4, (row * width + left + cw) * 4, 4))

    return matches(x) > 0 and not matches(x - cw) and not matches(x + cw)


def exercise_find(display, native, sample):
    """Use the shipped product's Find field and verify the exact paste at its receiver."""
    control, shift = 0x11, 0x10
    x, y = sample["marker_px"]
    cw, ch = sample["cell_px"]
    # The marker in the primary buffer is one row below the calibration
    # marker. Two rows below that, A and the wide Han cell precede e + acute.
    scale = display.dpi / 96
    edge = lambda z: int(z + 0.5)
    ax, ay = round(x / scale) * scale, round(y / scale) * scale
    cell = edge(ax + 3 * cw), edge(ay + 3 * ch), edge(ax + 4 * cw) - edge(ax + 3 * cw), round(ch)
    print('bounds predicted',cell,flush=True)
    seen=set()
    columns, rows = sample["child_grid_and_cpr"]

    def grid(action="d"):
        fields = display.request(2, action).split()
        if (len(fields) != 6 or fields[:2] != [str(display.steps[2]), "find"] or fields[4:] != ["11", "6"]):
            raise RuntimeError("Find changed the child cursor, input or CPR")
        observed = int(fields[2]), int(fields[3])
        if observed not in ((columns, rows), opened):
            raise RuntimeError(f"unexpected Find grid {observed}, expected {(columns, rows)} or {opened}")
        return observed

    def highlighted(bgr):
        frame = _client(display.user, display.window)
        fw,fh,p = frame
        cols,rows = set(),set()
        for j in range(cell[1]-5,cell[1]+ch+6):
            for i in range(cell[0]-20,cell[0]+35):
                idx=(j*fw+i)*4
                if p[idx:idx+3]==bgr: cols.add(i);rows.add(j)
        if cols:
            rect=(min(cols),min(rows),max(cols)+1,max(rows)+1)
            if (bgr,rect) not in seen:
                print("highlight",bgr.hex(),rect,"marker",marker(*frame, 2),flush=True)
                seen.add((bgr,rect))
        return marker(*frame, 2) == (x, y + ch, cw, ch) and find_highlight(frame, cell, bgr)

    opened = columns, rows - 2
    native.chord(control, shift, ord("F"))
    display.until(lambda: grid() == opened, "Find did not shrink the primary application grid")
    native.chord(ord("E"))
    display.until(lambda: highlighted(bytes((90, 190, 221))), "Find lost the marker or base letter highlight")
    native.chord(0x1B)
    display.until(lambda: grid() == (columns, rows), "Escape did not restore the application grid")
    display.until(lambda: highlighted(bytes((218, 155, 89))), "Find lost the marker or selected cell")
    previous = native.sequence()
    native.chord(control, shift, ord("C"))

    def new_sequence():
        current = native.sequence()
        return current if current != previous else None

    owned = display.until(new_sequence, "Find copy did not change the clipboard")
    native.owned_clipboard(owned)
    native.chord(control, shift, ord("V"))
    if grid("f") != (columns, rows):
        raise RuntimeError("Find paste changed the application grid")
    return {"grids": [opened, (columns, rows)], "native_xy": [11, 6], "cell_px": cell,
            "highlight_and_selection": True, "pasted_utf8_hex": "65"}


def exercise_zoom(display, native, base):
    """The window stays fixed. Measure pixel pitch independently of the child's grid."""
    initial = base["child_grid_and_cpr"]
    original = base["cell_px"]
    samples, hidden = [], []

    def reached(size, reference, sign):
        if not sign:
            return tuple(size) == tuple(reference)
        return all((n - r) * sign > 0 for n, r in zip(size, reference, strict=True))

    for phase, vk, direction in (("out", 0xBD, -1), ("restore-out", 0xBB, 0),
                                 ("in", 0xBB, 1), ("restore-in", 0xBD, 0)):
        def changed():
            pixels = marker(*_client(display.user, display.window), 2)
            return pixels and reached(pixels[2:], original, direction)

        native.chord(0x11, vk)  # US Ctrl+- / Ctrl+=
        display.until(changed, f"terminal pitch did not follow zoom {phase}")
        size, cell = display.sample(2, phase, samples=samples,
                                    grid_ready=lambda size: reached(size, initial, -direction))
        hidden.append(display.grid(1))
        if (not reached(size, initial, -direction) or not reached(cell, original, direction) or
                samples[-1]["client_px"] != base["client_px"] or hidden[-1] != initial):
            raise RuntimeError(f"zoom {phase} changed the window, missed the grid or affected the hidden tab")
        if not direction and samples[-1]["marker_px"] != base["marker_px"]:
            raise RuntimeError(f"zoom {phase} did not restore the original marker")
    return {"input": "SendInput", "active": samples, "hidden": hidden}


def exercise_hosted(display, pid):
    """Copy a history selection in tab 2, then verify a bracketed paste in tab 1."""
    control, shift = 0x11, 0x10
    native = Foreground(display, pid)
    sample = display.result["client_samples"][-1]
    if sample["tab"] != 2:
        raise RuntimeError("expected the second tab after reactivation")

    def locate(tab=2):
        return marker(*_client(display.user, display.window), tab)

    def cursor(action, column, row):
        return check_cursor(display.request(2, action), display.steps[2], column, row)

    def expect(action, reply):
        if display.request(1, action) != f"{display.steps[1]} {reply}":
            raise RuntimeError(f"tab 1 did not report {reply}")

    zoom = exercise_zoom(display, native, sample)
    before = cursor("m", 12, 7)
    x, y = sample["marker_px"]
    cw, ch = sample["cell_px"]
    display.until(lambda: locate() == (x, y + ch, cw, ch), "tab 2 did not paint its main page")
    find = exercise_find(display, native, sample)
    native.chord(control, ord("L"))
    display.until(lambda: locate() is None, "Ctrl+L did not remove the main page marker")
    after = cursor("c", 1, 1)
    native.chord(control, shift, 0x24)  # Home
    hx, hy, hw, hh = display.until(locate, "history did not retain the cleared page")
    if (hx, hw, hh) != (x, cw, ch):
        raise RuntimeError("history marker cell layout changed")
    text_y = round(hy + 2.5 * ch)
    native.drag((round(x + 0.2 * cw), text_y), (round(x + 6 * cw), text_y))
    previous = native.sequence()
    native.chord(control, shift, ord("C"))
    display.until(lambda: native.sequence() not in (0, previous), "history copy did not change the clipboard")
    copied = native.owned_clipboard()
    native.chord(control, shift, 0x23)  # End
    display.until(lambda: locate() is None, "tab 2 did not return to the live page")
    native.drag((27, 18), (27, 18))
    display.until(lambda: locate(1), "tab 1 did not regain its painted grid")
    expect("b", "bracketed")
    native.owned_clipboard(copied)
    native.chord(control, shift, ord("V"))
    expect("v", "pasted")
    native.chord(0xBE)  # First ordinary key following the paste, US period.
    expect("k", "resumed")
    native.drag((147, 18), (147, 18))
    display.until(lambda: locate(1) is None, "tab 2 did not regain its live page")
    restored = cursor("c", 1, 1)
    display.hosted_clipboard_sequence = native.owned_clipboard(copied)
    return {"before_clear": before, "after_clear": after, "after_switch": restored, "find": find, "zoom": zoom,
            "history_marker_px": [hx, hy], "source_tab": 2, "destination_tab": 1,
            "selection_utf8_hex": "A中e\u0301|Z".encode().hex(),
            "bracketed_paste": True, "next_key": ".", "input": "SendInput"}