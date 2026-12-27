"""Observe only the owned product window and two console clients in the private home."""
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
from hashlib import sha256
from pathlib import Path
import shutil
import struct


class GridChange(RuntimeError):
    """A CUP/CPR fence crossed two different, complete Win32 viewports."""

    def __init__(self, before, after, corner):
        self.before, self.after, self.corner = before, after, corner
        super().__init__(f"grid changed from {before} to {after} around CPR {corner}")


def grid_response(response, step, tab):
    fields = response.split()
    error = f"buffer, viewport or bottom-right CPR differed in tab {tab}: {response}"

    def viewport(six):
        width, height, left, top, right, bottom = map(int, six)
        if min(width, height) < 12 or (left, top, right + 1, bottom + 1) != (0, 0, width, height):
            raise RuntimeError(error)
        return width, height

    if len(fields) not in (9, 17) or fields[0] != str(step):
        raise RuntimeError(error)
    try:
        before = viewport(fields[2:8])
        if len(fields) == 9 and fields[1] == "grid":
            after = corner = before
        elif len(fields) == 17 and fields[1] == "grid-change":
            after = viewport(fields[8:14])
            corner = int(fields[14]) + 1, int(fields[15]) + 1
            if before == after or corner not in (before, after):
                raise RuntimeError(error)
        else:
            raise RuntimeError(error)
    except ValueError as exc:
        raise RuntimeError(error) from exc
    if fields[-1] != f"\x1b[{corner[1]};{corner[0]}R".encode().hex():
        raise RuntimeError(error)
    if before != after:
        raise GridChange(before, after, corner)
    return before


def _checked(value):
    if not value:
        raise c.WinError(c.get_last_error())
    return value


def _win32(dll, name, result, *args):
    proc = getattr(dll, name)
    proc.restype, proc.argtypes = result, args
    return proc


def _rect(user, hwnd, name):
    rect = w.RECT()
    _checked(_win32(user, name, w.BOOL, w.HWND, c.POINTER(w.RECT))(hwnd, c.byref(rect)))
    return rect.right - rect.left, rect.bottom - rect.top


def _monitors(user):
    visitor = c.WINFUNCTYPE(w.BOOL, w.HANDLE, w.HDC, c.POINTER(w.RECT), w.LPARAM)
    rectangles = []

    @visitor
    def record(_monitor, _dc, bounds, _data):
        r = bounds.contents
        rectangles.append([r.left, r.top, r.right, r.bottom])
        return True

    _checked(_win32(user, "EnumDisplayMonitors", w.BOOL, w.HDC, c.c_void_p, visitor, w.LPARAM)(
        None, None, record, 0))
    return sorted(rectangles)


def require_monitor(user, window, observed_dpi, monitors, expected):
    if expected not in (96, 144) or len(monitors) != 1 or observed_dpi != expected:
        raise RuntimeError(f"expected single-monitor {expected} DPI, got {monitors} at {observed_dpi}")
    monitor = _checked(_win32(user, "MonitorFromWindow", w.HANDLE, w.HWND, w.DWORD)(window, 0))
    x, y = w.UINT(), w.UINT()
    measure = _win32(c.WinDLL("shcore"), "GetDpiForMonitor", c.c_long, w.HANDLE, c.c_int,
                     c.POINTER(w.UINT), c.POINTER(w.UINT))
    if measure(monitor, 0, c.byref(x), c.byref(y)) != 0 or (x.value, y.value) != (expected, expected):
        raise RuntimeError(f"window {observed_dpi} DPI, monitor {x.value} x {y.value}")
    return x.value, y.value


def tab_point(dpi, tab):
    # Fixed initial layout in device-independent units. Do not scale the
    # terminal hit tests below. Their coordinates come from actual pixels.
    if tab not in (1, 2):
        raise ValueError("expected tab 1 or 2")
    return round((18 if tab == 1 else 98) * dpi / 96), round(12 * dpi / 96)


def cell_box(sample, column, row, *, dpi=96, span=1):
    """Physical pixel bounds of cells in the calibrated zero-based grid."""
    if dpi not in (96, 144) or min(column, row) < 0 or span < 1:
        raise ValueError("invalid cell or unverified display scale")
    scale = dpi / 96
    x, y = sample["marker_px"]
    cw, ch = sample["cell_px"]

    def edge(origin, pitch, delta):
        # The four-cell marker starts at (5, 3) on an integral logical
        # edge. At 150%, e.g. x=83 represents 82.5 px. Round each edge
        # independently after adding the offset to that unrounded origin.
        logical = round(origin / scale)
        return int(logical * scale + pitch * delta + 0.5)

    left, top = edge(x, cw, column - 5), edge(y, ch, row - 3)
    right, bottom = edge(x, cw, column + span - 5), edge(y, ch, row - 2)
    return left, top, right - left, bottom - top


def _focus(user, window):
    class ThreadInfo(c.Structure):
        _fields_ = [("size", w.DWORD), ("flags", w.DWORD), ("active", w.HWND), ("focus", w.HWND),
                    ("capture", w.HWND), ("menu", w.HWND), ("move", w.HWND), ("caret", w.HWND),
                    ("rect", w.RECT)]

    tid = _checked(_win32(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))(window, None))
    info = ThreadInfo()
    info.size = c.sizeof(info)
    _checked(_win32(user, "GetGUIThreadInfo", w.BOOL, w.DWORD, c.POINTER(ThreadInfo))(tid, c.byref(info)))
    return {"active_window": info.active == window, "native_focus_owned": info.focus == window}


def _client(user, hwnd, *, current=False):
    """Paint the archive HWND into a private top-down bitmap. Never read the desktop."""
    gdi = c.WinDLL("gdi32", use_last_error=True)
    width, height = _rect(user, hwnd, "GetClientRect")
    if not (0 < width <= 4096 and 0 < height <= 4096):
        raise RuntimeError(f"invalid client area {width}x{height}")
    with ExitStack() as stack:
        dc = _checked(_win32(gdi, "CreateCompatibleDC", w.HDC, w.HDC)(None))
        stack.callback(_win32(gdi, "DeleteDC", w.BOOL, w.HDC), dc)
        info = c.create_string_buffer(struct.pack("<IiiHH6I", 40, width, -height, 1, 32, 0, 0, 0, 0, 0, 0))
        bits = c.c_void_p()
        bitmap = _checked(_win32(gdi, "CreateDIBSection", w.HANDLE, w.HDC, c.c_void_p, w.UINT,
                                 c.POINTER(c.c_void_p), w.HANDLE, w.DWORD)(dc, info, 0, c.byref(bits), None, 0))
        stack.callback(_win32(gdi, "DeleteObject", w.BOOL, w.HANDLE), bitmap)
        select = _win32(gdi, "SelectObject", w.HANDLE, w.HDC, w.HANDLE)
        stack.callback(select, dc, _checked(select(dc, bitmap)))
        if current:
            from tools.qt_archive_hosted import require_hosted
            require_hosted()
            source = _checked(_win32(user, "GetDC", w.HDC, w.HWND)(hwnd))
            stack.callback(_win32(user, "ReleaseDC", c.c_int, w.HWND, w.HDC), hwnd, source)
            blit = _win32(gdi, "BitBlt", w.BOOL, w.HDC, c.c_int, c.c_int, c.c_int, c.c_int,
                          w.HDC, c.c_int, c.c_int, w.DWORD)
            _checked(blit(dc, 0, 0, width, height, source, 0, 0, 0x00cc0020))
        else:
            _checked(_win32(user, "PrintWindow", w.BOOL, w.HWND, w.HDC, w.UINT)(hwnd, dc, 3))
        _checked(_win32(gdi, "GdiFlush", w.BOOL)())
        return width, height, c.string_at(bits, width * height * 4)


def marker(width, height, pixels, tab):
    # Four adjacent blank cells printed at 1-based column 6, row 4. Tab 1
    # uses SGR 41, tab 2 SGR 42. Derive the raster pitch without Qt metrics.
    bgr = bytes((74, 73, 205) if tab == 1 else (89, 185, 145))
    start = pixels.find(bgr)
    while start >= 0 and start % 4:
        start = pixels.find(bgr, start + 1)
    if start < 0:
        return None
    y, x = divmod(start // 4, width)
    right, bottom = x, y
    while right < width:
        offset = (y * width + right) * 4
        if pixels[offset:offset + 3] != bgr:
            break
        right += 1
    line = pixels[start:start + (right - x) * 4]
    while bottom < height:
        offset = (bottom * width + x) * 4
        if pixels[offset:offset + len(line)] != line:
            break
        bottom += 1
    cell = (right - x) / 4, bottom - y
    if min(cell) < 4 or max(cell) > 100 or (right - x) % 2:
        return None
    return x, y, *cell


def painted_cells(width, height, pixels, origin, grid, dpi):
    x, y, cw, ch = origin
    # The fixed fixture places A, a double-cell Han character, e + acute,
    # a bar and Z two rows below the background strip. Check the two blank
    # neighbours as well. These counts say nothing about font identity.
    def color(col, row):
        offset = 4 * (row * width + col)
        return pixels[offset:offset + 3]

    def ink(index):
        return sum(color(i, j) != b"\x1c\x1c\x1c"
                   for i in range(round(x + cw * index), round(x + cw * (index + 1)))
                   for j in range(y + 2 * ch, y + 3 * ch))

    counts = [ink(i) for i in range(-1, 7)]
    if counts[0] or counts[-1] or not all(counts[i] for i in (1, 4, 5, 6)) or not sum(counts[2:4]):
        return None
    # The final CUP is clamped to the last column of the last row. Its
    # underline should fit within that cell, away from the status label.
    columns, rows = grid
    center = round(x + cw * (columns - 5.5))
    last = y + ch * (rows - 3) - 1
    if not (0 <= center < width and 0 <= last < height):
        return None
    if color(center, last) != b"\xf2\xf8\xf8":
        return None
    run = 1
    for step in (-1, 1):
        i = center + step
        while 0 <= i < width and color(i, last) == b"\xf2\xf8\xf8":
            run += 1
            i += step
    if abs(run - cw) > (0 if dpi == 96 else 0.5):
        return None
    return {"ink_px": counts, "last_row_caret_width_px": run}


class ArchiveDisplay:
    def __init__(self, user, window, home: Path, helper: Path, click, enter, until):
        self.user, self.window, self.home = user, window, home
        self.click, self.enter, self.until = click, enter, until
        self.steps = {1: 0, 2: 0}
        self.monitors = _monitors(user)
        self.dpi = _checked(_win32(user, "GetDpiForWindow", w.UINT, w.HWND)(window))
        self.result = {"monitors": self.monitors, "dpi": self.dpi, "client_samples": [],
                       "physical_input": False, "presented_done": None, "ime": None,
                       "observer_sha256": sha256(helper.read_bytes()).hexdigest()}
        shutil.copyfile(helper, home / "tfgrid.exe")

    def _line(self, tab, index):
        path = self.home / f"grid-{tab}.txt"
        if not path.is_file():
            return None
        lines = path.read_bytes().split(b"\n")
        if index >= len(lines) - 1:
            return None
        return lines[index].decode("ascii")

    def start(self, tab):
        self.enter(f"TFGRID.EXE {tab}")
        self.wait_ready(tab)

    def wait_ready(self, tab):
        if self.until(lambda: self._line(tab, 0), f"tab {tab} did not start the console observer") != "ready":
            raise RuntimeError(f"console observer failed in tab {tab}")

    def request(self, tab, action):
        # qt_archive_grid::observe exits at its 48-command limit, including x.
        # Never attribute a request beyond that bound to a terminal timeout.
        if self.steps[tab] >= 48:
            raise RuntimeError(f"tab {tab} exhausted the 48-command observer limit before {action}")
        self.steps[tab] += 1
        step = self.steps[tab]
        name = self.home / f"request-{tab}-{step}"
        tmp = name.with_suffix(".tmp")
        tmp.write_bytes(action.encode("ascii"))
        tmp.rename(name)
        try:
            return self.until(lambda: self._line(tab, step), f"no reply in tab {tab}, step {step} ({action})")
        except RuntimeError:
            for n in range(1,9):
                log = self.home / f"steps-{n}.txt"
                print(n, log.read_text("ascii").splitlines()[-12:] if log.exists() else None, flush=True)
            raise

    def grid(self, tab):
        response = self.request(tab, "g")
        return grid_response(response, self.steps[tab], tab)

    def resize_grid(self, tab, phase, previous, expected):
        """Check the native size before issuing CUP. A pending size never satisfies the test."""
        response = self.request(tab, f"G {expected[0]} {expected[1]}")
        step = self.steps[tab]
        width, height = previous
        if previous != expected and response == f"{step} pending {width} {height} 0 0 {width-1} {height-1}":
            self.result.setdefault("pending_native_grids", []).append(
                {"tab": tab, "phase": phase, "step": step, "previous": previous, "expected": expected})
            return None
        observed = grid_response(response, step, tab)
        if observed != expected:
            raise RuntimeError(f"expected stable grid {expected} after {phase}, got {observed}")
        return observed

    def sample(self, tab, phase, expected=None, *, samples=None, grid_ready=None, previous=None):
        def region():
            width, height, pixels = _client(self.user, self.window)
            found = marker(width, height, pixels, tab)
            if found:
                return (width, height), found
            return None

        client, (x, y, cw, ch) = self.until(region, f"no painted marker in {phase}, tab {tab}")
        def synchronized():
            if previous is not None:
                return self.resize_grid(tab, phase, previous, expected)
            observed = self.grid(tab)
            if grid_ready is not None and not grid_ready(observed):
                return None
            return observed if expected is None or observed == expected else None

        size = self.until(synchronized, f"grid did not reach {expected} after {phase}")

        def text_and_cursor():
            width, height, pixels = _client(self.user, self.window)
            origin = marker(width, height, pixels, tab)
            if origin == (x, y, cw, ch) and client == (width, height):
                return painted_cells(width, height, pixels, origin, size, self.dpi)
            return None

        paint = self.until(text_and_cursor, f"wrong cell ink or bottom-right cursor after {phase} in tab {tab}")
        before = _focus(self.user, self.window)
        self.click(round(x + 1.5 * cw), y + ch // 2)
        self.enter(str(tab), newline=False)
        response = self.request(tab, "i")
        expected_input = f"\x1b[<0;7;4M\x1b[<0;7;4m{tab}".encode().hex()
        if response != f"{self.steps[tab]} input {expected_input}":
            raise RuntimeError(f"wrong input or mouse cell in {phase}: {response}")
        after = _focus(self.user, self.window)
        if not all(before.values()) or not all(after.values()):
            raise RuntimeError(f"native focus left the product window in {phase}: {before}, {after}")
        if samples is None:
            samples = self.result["client_samples"]
        samples.append({
            "phase": phase, "tab": tab, "client_px": client, "marker_px": [x, y], "cell_px": [cw, ch],
            "child_grid_and_cpr": size, "received_hex": expected_input, **paint,
            "before_click": before, "after_key": after})
        return size, (cw, ch)

    def exercise(self, *, hosted_pid=None, vim_fixture=None, pinyin=False):
        initial, (cw, ch) = self.sample(2, "second")
        if initial != self.result["client_samples"][0]["child_grid_and_cpr"]:
            raise RuntimeError("independent cmd tabs started with different grids")
        width, height = _rect(self.user, self.window, "GetWindowRect")
        move = _win32(self.user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int,
                      c.c_int, w.UINT)
        smaller = initial[0] - 8, initial[1] - 3
        _checked(move(self.window, None, 0, 0, width - round(8 * cw), height - 3 * ch, 0x16))
        self.sample(2, "smaller", smaller, previous=initial)
        self.result["hidden_first"] = self.grid(1)
        self.click(*tab_point(self.dpi, 1))
        self.sample(1, "first-reactivated", smaller, previous=self.result["hidden_first"])
        _checked(move(self.window, None, 0, 0, width, height, 0x16))
        self.sample(1, "restored", initial, previous=smaller)
        self.result["hidden_second"] = self.grid(2)
        if any(self.result[key] not in (initial, smaller) for key in ("hidden_first", "hidden_second")):
            raise RuntimeError("hidden tab reported an unrelated grid")
        self.click(*tab_point(self.dpi, 2))
        self.sample(2, "second-reactivated", initial, previous=self.result["hidden_second"])
        applications = None
        if vim_fixture:
            from tools.qt_archive_tui import Applications
            applications = Applications(self, vim_fixture, hosted_pid)
        if hosted_pid is not None:
            from tools.qt_archive_hosted import exercise_hosted
            self.result["hosted_input"] = exercise_hosted(self, hosted_pid, pinyin=pinyin)
            if pinyin:
                from tools.qt_archive_pinyin import exercise
                self.result["ime"] = exercise(self, hosted_pid)
        if _monitors(self.user) != self.monitors or self.user.GetDpiForWindow(self.window) != self.dpi:
            raise RuntimeError("monitor topology or window DPI changed during the observation")
        for tab in (1, 2):
            if self.request(tab, "x") != "done":
                raise RuntimeError(f"tab {tab} did not restore the original console modes")
        if pinyin:
            self.result["ime"]["observer_commands"] = [self.steps[tab] for tab in (1, 2)]
        if applications:
            self.click(*tab_point(self.dpi, 1))
            self.result["applications"] = applications.run()
            self.click(*tab_point(self.dpi, 2))
            if _monitors(self.user) != self.monitors or self.user.GetDpiForWindow(self.window) != self.dpi:
                raise RuntimeError("monitor topology or window DPI changed during the application checks")
        return self.result
