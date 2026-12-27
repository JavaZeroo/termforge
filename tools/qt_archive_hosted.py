"""Foreground input checks for the relocated EXE on a disposable GitHub Windows runner."""
import ctypes as c
from ctypes import wintypes as w
import os
import time

from tools.qt_archive_display import _checked, _client, _focus, _rect, _win32, cell_box, marker, tab_point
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


def visible_points(frame, regions):
    """Pick three distinct client points per synthetic region. Keep no images."""
    width, height, pixels = frame
    if len(pixels) != 4 * width * height or not 1 <= len(regions) <= 8:
        raise ValueError("invalid pixel observation")
    points = []
    for (x, y, w, h), bgr in regions:
        if not (0 < w <= 128 and 0 < h <= 64 and 0 <= x <= width - w and 0 <= y <= height - h):
            raise ValueError("product sample outside the client")
        matching = []
        for j in range(y, y + h):
            for i in range(x, x + w):
                start = 4 * (j * width + i)
                color = pixels[start:start + 3]
                # Unspecified color selects foreground ink. PrintWindow gives
                # BGR, whereas GetPixel returns the numeric 0x00bbggrr value.
                if color == bgr or (bgr is None and color[1] > 100):
                    matching.append((i, j, int.from_bytes(color, "big")))
        if len(matching) < 3:
            return None
        points.extend((matching[0], matching[len(matching) // 2], matching[-1]))
    return points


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
        thread = _checked(self.owner(self.window, c.byref(actual)))
        if actual.value != self.pid:
            raise RuntimeError("product window changed owner")
        return thread

    def input_language(self):
        require_hosted()
        thread = self.check_owner()
        layout = _win32(self.user, "GetKeyboardLayout", w.HANDLE, w.DWORD)(thread)
        return (layout or 0) & 0xffff

    def require_us_english(self):
        """Check the product thread without changing the runner's input language."""
        language = self.input_language()
        if language != 0x0409:
            raise RuntimeError(f"hosted shortcut tests require en-US input (0x0409), got 0x{language:04x}")

    def switch_pinyin(self, display, *, enable):
        """Use only the two languages prepared on the disposable Pinyin runner."""
        require_hosted()
        expected, target = (0x409, 0x804) if enable else (0x804, 0x409)
        if self.input_language() != expected:
            raise RuntimeError("unexpected input language before Windows+Space")
        self.chord(0x5B, 0x20)
        display.until(lambda: self.input_language() == target and self.foreground() == self.window and
                      all(_focus(self.user, self.window).values()),
                      "Windows+Space did not select the prepared language on the product thread")
        # Let the system language switcher close before sending the first key.
        time.sleep(1.5)

    def verify_visible(self, display, phase, regions):
        """Compare client ink to individual owned desktop points on a disposable runner."""
        require_hosted()
        user = self.user
        point_at = _win32(user, "ClientToScreen", w.BOOL, w.HWND, c.POINTER(w.POINT))
        at = _win32(user, "WindowFromPhysicalPoint", w.HWND, w.POINT)
        root = _win32(user, "GetAncestor", w.HWND, w.HWND, w.UINT)
        get_dc = _win32(user, "GetDC", w.HDC, w.HWND)
        release = _win32(user, "ReleaseDC", c.c_int, w.HWND, w.HDC)
        get_pixel = _win32(c.WinDLL("gdi32"), "GetPixel", w.DWORD, w.HDC, c.c_int, c.c_int)

        def compare():
            self.check_owner()
            if self.foreground() != self.window or not all(_focus(user, self.window).values()):
                raise RuntimeError("foreground focus lost at " + phase)
            points = visible_points(_client(user, self.window), regions)
            if not points:
                return None
            dc = _checked(get_dc(None))
            try:
                for x, y, expected in points:
                    point = w.POINT(x, y)
                    _checked(point_at(self.window, c.byref(point)))
                    if root(at(point), 2) != self.window:
                        return None
                    if get_pixel(dc, point.x, point.y) != expected:
                        return None
            finally:
                _checked(release(None, dc))
            self.check_owner()
            return len(points) if self.foreground() == self.window else None

        matched = display.until(compare, "visible pixels did not match owned client at " + phase)
        display.result.setdefault("visible_samples", []).append({"phase": phase, "matched": matched})

    def verify_zoom(self, display, sample):
        columns, rows = sample["child_grid_and_cpr"]
        regions = [(cell_box(sample, 5, 3, dpi=display.dpi, span=4), bytes((89, 185, 145)))]
        for col, span in [(5, 1), (6, 2), (8, 1), (9, 1), (10, 1)]:
            regions.append((cell_box(sample, col, 5, dpi=display.dpi, span=span), None))
        caret = cell_box(sample, columns - 1, rows - 1, dpi=display.dpi)
        regions.append((caret, bytes((242, 248, 248))))
        self.verify_visible(display, "zoom-" + sample["phase"], regions)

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
                elif entry.type == 0 and entry.data.mouse.flags & 8:
                    self.send(1, c.byref(_Input(0, _Payload(mouse=_Mouse(0, 0, 0, 16)))), c.sizeof(_Input))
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

    def popup_menu(self):
        """Return the single visible Qt menu root on this product's GUI thread."""
        require_hosted()
        thread = self.check_owner()
        visible = _win32(self.user, "IsWindowVisible", w.BOOL, w.HWND)
        name = _win32(self.user, "GetClassNameW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
        callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
        matches = []

        @callback
        def visit(hwnd, unused):
            pid = w.DWORD()
            buffer = c.create_unicode_buffer(128)
            if (hwnd != self.window and visible(hwnd) and self.owner(hwnd, c.byref(pid)) == thread and
                    pid.value == self.pid and name(hwnd, buffer, len(buffer)) and
                    buffer.value == "Qt6103QWindowPopupSaveBits"):
                matches.append(hwnd)
            return True

        _checked(_win32(self.user, "EnumThreadWindows", w.BOOL, w.DWORD, callback, w.LPARAM)(thread, visit, 0))
        if len(matches) > 1:
            raise RuntimeError("ambiguous terminal popup")
        return matches[0] if matches else None

    def click_find(self, popup):
        """Find is the middle of five actions, with one separator on either side."""
        require_hosted()
        if not popup or self.popup_menu() != popup:
            raise RuntimeError("terminal popup changed before activation")
        width, height = _rect(self.user, popup, "GetClientRect")
        if not (0 < width < 1024 and 0 < height < 768):
            raise RuntimeError("unexpected terminal popup geometry")
        target = width // 2, height // 2
        self._pointer(popup, target, target, False)
        return width, height

    def right_click(self, point):
        self._pointer(self.window, point, point, True)

    def drag(self, start, end):
        self._pointer(self.window, start, end, False)

    def _pointer(self, window, start, end, right):
        require_hosted()
        to_screen = _win32(self.user, "ClientToScreen", w.BOOL, w.HWND, c.POINTER(w.POINT))
        at = _win32(self.user, "WindowFromPhysicalPoint", w.HWND, w.POINT)
        root = _win32(self.user, "GetAncestor", w.HWND, w.HWND, w.UINT)
        metric = _win32(self.user, "GetSystemMetrics", c.c_int, c.c_int)
        left, top, width, height = (metric(n) for n in (76, 77, 78, 79))

        def move(position):
            point = w.POINT(*position)
            _checked(to_screen(window, c.byref(point)))
            if root(at(point), 2) != window:
                raise RuntimeError("hosted pointer target is covered or outside the product")
            x, y = normalized(point.x, left, width), normalized(point.y, top, height)
            return _Input(0, _Payload(mouse=_Mouse(x, y, 0, 0xE001)))  # Absolute, virtual desk, no coalescing.

        down, up = (8, 16) if right else (2, 4)
        entries = [move(start), _Input(0, _Payload(mouse=_Mouse(0, 0, 0, down)))]
        if end != start:
            entries.append(move(end))
        self.submit([*entries, _Input(0, _Payload(mouse=_Mouse(0, 0, 0, up)))])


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


def pinyin_find_menu(display, native, position, grid, closed, opened):
    """Exercise both terminal popup entry points before the first query is typed."""
    require_hosted()
    native.switch_pinyin(display, enable=True)
    samples = []
    for mode in ("right-click", "Shift+F10"):
        if native.input_language() != 0x804 or native.popup_menu():
            raise RuntimeError("unexpected language or existing popup before " + mode)
        if mode == "right-click":
            native.right_click(position)
        else:
            native.chord(0x10, 0x79)
        popup = display.until(native.popup_menu, "terminal menu did not appear after " + mode)
        size = native.click_find(popup)
        display.until(lambda: not native.popup_menu() and grid() == opened, "popup did not open Find")
        if native.input_language() != 0x804:
            raise RuntimeError("input language changed when opening Find")
        native.chord(0x1B)
        display.until(lambda: grid() == closed, "Escape did not restore the application after menu Find")
        if native.input_language() != 0x804 or native.popup_menu():
            raise RuntimeError("unexpected language or popup after leaving Find")
        samples.append({"entry": mode, "popup_px": size, "grids": [opened, closed], "language": "0804"})
    native.switch_pinyin(display, enable=False)
    return samples


def exercise_find(display, native, sample, *, pinyin=False):
    """Use the shipped product's Find field and verify the exact paste at its receiver."""
    control, shift = 0x11, 0x10
    x, y = sample["marker_px"]
    cw, ch = sample["cell_px"]
    # The marker in the primary buffer is one row below the calibration
    # marker. Two rows below that, A and the wide Han cell precede e + acute.
    cell = cell_box(sample, 8, 6, dpi=display.dpi)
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
        return marker(*frame, 2) == (x, y + ch, cw, ch) and find_highlight(frame, cell, bgr)

    opened = columns, rows - 2
    if pinyin:
        point = round(x + 2 * cw), round(y + ch)
        display.result["pinyin_menu"] = pinyin_find_menu(display, native, point, grid, (columns, rows), opened)
    native.require_us_english()
    native.chord(control, shift, ord("F"))
    display.until(lambda: grid() == opened, "Find did not shrink the primary application grid")
    native.chord(ord("E"))
    display.until(lambda: highlighted(bytes((90, 190, 221))), "Find lost the marker or base letter highlight")
    native.verify_visible(display, "find-highlight", [(cell, bytes((90, 190, 221)))])
    native.chord(0x1B)
    display.until(lambda: grid() == (columns, rows), "Escape did not restore the application grid")
    display.until(lambda: highlighted(bytes((218, 155, 89))), "Find lost the marker or selected cell")
    native.verify_visible(display, "find-selection", [(cell, bytes((218, 155, 89)))])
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
        native.verify_zoom(display, samples[-1])
    return {"input": "SendInput", "active": samples, "hidden": hidden}


def exercise_hosted(display, pid, *, pinyin=False):
    """Copy a history selection in tab 2, then verify a bracketed paste in tab 1."""
    control, shift = 0x11, 0x10
    native = Foreground(display, pid)
    native.require_us_english()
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
    find = exercise_find(display, native, sample, pinyin=pinyin)
    native.chord(control, ord("L"))
    display.until(lambda: locate() is None, "Ctrl+L did not remove the main page marker")
    after = cursor("c", 1, 1)
    native.chord(control, shift, 0x24)  # Home
    hx, hy, hw, hh = display.until(locate, "history did not retain the cleared page")
    if (hx, hw, hh) != (x, cw, ch):
        raise RuntimeError("history marker cell layout changed")
    native.verify_visible(display, "history", [((hx, hy + 2 * hh, round(6 * hw), hh), None)])
    text_y = round(hy + 2.5 * ch)
    native.drag((round(x + 0.2 * cw), text_y), (round(x + 6 * cw), text_y))
    previous = native.sequence()
    native.chord(control, shift, ord("C"))
    display.until(lambda: native.sequence() not in (0, previous), "history copy did not change the clipboard")
    copied = native.owned_clipboard()
    native.chord(control, shift, 0x23)  # End
    display.until(lambda: locate() is None, "tab 2 did not return to the live page")
    first_tab = tab_point(display.dpi, 1)
    native.drag(first_tab, first_tab)
    display.until(lambda: locate(1), "tab 1 did not regain its painted grid")
    expect("b", "bracketed")
    native.owned_clipboard(copied)
    native.chord(control, shift, ord("V"))
    expect("v", "pasted")
    native.chord(0xBE)  # First ordinary key following the paste, US period.
    expect("k", "resumed")
    second_tab = tab_point(display.dpi, 2)
    native.drag(second_tab, second_tab)
    display.until(lambda: locate(1) is None, "tab 2 did not regain its live page")
    restored = cursor("c", 1, 1)
    display.hosted_clipboard_sequence = native.owned_clipboard(copied)
    return {"before_clear": before, "after_clear": after, "after_switch": restored, "find": find, "zoom": zoom,
            "history_marker_px": [hx, hy], "source_tab": 2, "destination_tab": 1,
            "selection_utf8_hex": "A中e\u0301|Z".encode().hex(),
            "bracketed_paste": True, "next_key": ".", "input": "SendInput"}
