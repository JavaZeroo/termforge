"""Interact with real Vim and More through a relocated product's original cmd tab."""
import ctypes as c
from ctypes import wintypes as w
from hashlib import sha256
import os
from pathlib import Path
import shutil

from tools.qt_archive_display import _checked, _client, _focus, _rect, _win32, cell_box


VIM = {
    "usr/bin/vim.exe": "2e0fda63a89171adfc46c9417d5105cc39ed778cc69a890b83a4eabc34e7646a",
    "usr/bin/msys-2.0.dll": "3096d2ba9be20e90be1399edd391bac65d84bc387f5a419b502c9b326081930f",
    "usr/bin/msys-ncursesw6.dll": "73ff8bc8b1f515e57b185e57d25d9ad29067057ff0819a8e588677c65ca61629",
    "usr/bin/msys-intl-8.dll": "23d30f4bcbc0a258cf5ecfe29e707f9b05d51c32d5b16a910f1012b889136c12",
    "usr/bin/msys-iconv-2.dll": "9cbf5613b946be7bad403ac0d7277efbd514a35faa644c6a0d6e7f6cc0b40780",
    "usr/share/terminfo/78/xterm-256color": "7f27e57e318f32605466c781de06fba0ff27f212667140cde50ff65498123f84",
}
MORE = "dea4ed8963aef4c8ce4aa1491410f614fd6d9b0e07737a9b634612adad731630"
REFERENCE = "TF_PAGE_0123456789-More(%) VIMEXITUCDNZwq"


def checked_file(path, digest):
    if path.is_symlink() or not path.is_file() or sha256(path.read_bytes()).hexdigest() != digest:
        raise RuntimeError(f"application identity mismatch for {path.name}")


def prepare(home, fixture):
    checked_file(Path(os.environ["SystemRoot"]) / "System32/more.com", MORE)
    for name, digest in VIM.items():
        checked_file(fixture / name, digest)
        target = home / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(fixture / name, target)
        checked_file(target, digest)
    # Vim autocommands only observe application state. Key events must still
    # enter Insert mode, produce the entire buffer, save the file and quit.
    (home / "observe.vim").write_text(
        "set encoding=utf-8 fileencoding=utf-8\n"
        "autocmd VimEnter * call writefile([printf('%dx%d', &columns, &lines)], 'entered', 'b')\n"
        "autocmd VimResized * call writefile([printf('%dx%d', &columns, &lines)], 'resized', 'b')\n"
        "autocmd InsertEnter * call writefile(['INSERT'], 'inserted', 'b')\n"
        "autocmd TextChangedI * call writefile([getline(1)], 'edited', 'b')\n",
        encoding="ascii", newline="\n")
    start = '@echo off\nsetlocal\ncd /d "%~dp0" || exit /b 97\ncls\n'
    (home / "tfvim.cmd").write_text(start +
        'set "PATH=%CD%\\usr\\bin;%SystemRoot%\\System32"\nset TERM=xterm-256color\n'
        'set TERMINFO=/usr/share/terminfo\nset LC_ALL=C.UTF-8\necho TF_VIM\n'
        'usr\\bin\\vim.exe -Nu NONE -n -i NONE --cmd "source observe.vim" editor.txt\n'
        'set "rc=%errorlevel%"\necho TF_EXIT_%rc%\n>vim.exit echo %rc%\n',
        encoding="ascii", newline="\r\n")
    (home / "pager.txt").write_bytes(b"".join(f"TF_PAGE_{i}\r\n".encode() for i in range(1, 101)))
    (home / "tfmore.cmd").write_text(start +
        'tfgrid.exe pager80 || exit /b 96\nstart "" /b tfgrid.exe pager60\ncls\n'
        'set MORE=\n"%SystemRoot%\\System32\\more.com" pager.txt\n>more.exit echo %errorlevel%\n',
        encoding="ascii", newline="\r\n")


def page(first, percent):
    return [(index, f"TF_PAGE_{first + index}") for index in range(23)] + [(23, f"-- More ({percent}%) --")]


class CellReader:
    """Identify the small fixed alphabet by cell masks on the product's own client surface."""
    def __init__(self, frame, sample, *, dpi=96):
        self.sample, self.dpi = sample, dpi
        self.cw, self.ch = sample["cell_px"]
        self.phases = 2 if dpi == 144 else 1
        self.masks = {}
        # A half-pixel advance can change both the cell span and glyph
        # placement. Never compare a mask against the other column phase.
        for shift in range(self.phases):
            for column, char in enumerate(REFERENCE, shift):
                mask = self.mask(frame, 9 + shift, column)
                if mask is None or self.masks.setdefault(mask, char) != char:
                    raise RuntimeError(f"ambiguous reference cell {column}")
        for phase in range(self.phases):
            if {char for (at, _), char in self.masks.items() if at == phase} != set(REFERENCE):
                raise RuntimeError("incomplete glyph calibration")

    def mask(self, frame, row, column):
        width, height, pixels = frame
        x, y, cw, ch = cell_box(self.sample, column, row, dpi=self.dpi)
        if min(x, y) < 0 or x + cw > width or y + ch > height or len(pixels) != width * height * 4:
            return None
        # Compare ink positions in the same foreground and background,
        # ignoring subpixel intensity changes.
        bits = bytearray()
        for j in range(y, y + ch):
            start = (j * width + x) * 4 + 1
            bits.extend(p > 100 for p in pixels[start:start + 4 * cw:4])
        return column % self.phases, bytes(bits)

    def line(self, frame, row, length):
        return "".join(self.masks.get(self.mask(frame, row, i), "?") for i in range(length))

class Applications:
    def __init__(self, display, fixture, hosted_pid):
        self.display, self.home = display, display.home
        self.user, self.window = display.user, display.window
        self.until = display.until
        last = display.result["client_samples"][-1]
        if (display.dpi not in (96, 144) or tuple(last["child_grid_and_cpr"]) != (80, 24) or
                tuple(last["cell_px"]) != (9 * display.dpi / 96, 22 * display.dpi / 96)):
            raise RuntimeError("packaged TUI controls require the calibrated 96 or 144 DPI 80x24 grid")
        self.width, self.height = _rect(self.user, self.window, "GetWindowRect")
        self.reader = CellReader(self.frame(), last, dpi=display.dpi)
        self.native = None
        if hosted_pid is not None:
            from tools.qt_archive_hosted import Foreground
            self.native = Foreground(display, hosted_pid)
        prepare(self.home, fixture)

    def frame(self):
        return _client(self.user, self.window)

    def resize(self, columns, rows, *, original_columns=80):
        move = _win32(self.user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int,
                      c.c_int, w.UINT)
        _checked(move(self.window, None, 0, 0, self.width + round(self.reader.cw * (columns - original_columns)),
                      self.height + round(self.reader.ch * (rows - 24)), 0x16))

    def pager_history_columns(self):
        # Scrolling a page creates history. Its scrollbar occupies part of
        # the original client width. Measure the remaining grid in the same
        # console before requesting exactly 60 columns.
        path = self.home / "pager-60-observed.txt"

        def changed():
            try:
                lines = path.read_bytes().split(b"\n")[:-1]
            except (FileNotFoundError, PermissionError):
                return None
            if not lines:
                return None
            columns, rows = map(int, lines[-1].split()[0].split(b"x"))
            if 60 < columns < 80 and rows == 24:
                return columns
            return None
        return self.until(changed, "no history scrollbar observed in the shared More console")

    def type(self, text):
        if not all(_focus(self.user, self.window).values()):
            raise RuntimeError("lost product focus during the application checks")
        if self.native:
            scan = _win32(self.user, "VkKeyScanW", c.c_short, w.WCHAR)
            for char in text:
                code = ord(char) if char in "\x1b\r" else scan(char)
                if not 0 <= code < 512:
                    raise RuntimeError("unsupported hosted keyboard layout")
                self.native.chord(*([0x10] if code & 256 else []), code & 255)
        else:
            # Owned HWND only. These message-level checks are never described
            # as foreground keystrokes or presented frames.
            post = _win32(self.user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
            for char in text:
                _checked(post(self.window, 0x102, ord(char), 1))

    def expect_file(self, name, data):
        def ready():
            try:
                return (self.home / name).read_bytes() == data
            except (FileNotFoundError, PermissionError):
                return False
        try:
            self.until(ready, f"application checkpoint failed at {name} ({len(data)} expected bytes)")
        except RuntimeError:
            for log in self.home.glob("pager-*-observed.txt"):
                print(log.name, log.read_bytes()[:256], flush=True)
            raise

    def expect_page(self, rows, phase):
        mismatch = []

        def complete():
            frame = self.frame()
            for row, text in rows:
                observed = self.reader.line(frame, row, len(text))
                if observed != text:
                    mismatch[:] = [row, observed]
                    return False
            return True
        try:
            self.until(complete, f"product client cells differed at {phase}")
        except RuntimeError:
            print("first mismatched calibrated row", mismatch, flush=True)
            raise

    def run(self):
        if self.native:
            self.type("tfvim.cmd\r")
        else:
            self.display.enter("TFVIM.CMD")
        self.expect_file("entered", b"80x24")
        self.type("i")
        self.expect_file("inserted", b"INSERT")
        prefix = "TF_CANDIDATE_"
        self.type(prefix)
        self.expect_file("edited", prefix.encode())
        self.expect_page([(0, prefix)], "Vim before resize")
        self.resize(60, 12)
        self.expect_file("resized", b"60x12")
        self.expect_page([(0, prefix)], "Vim after resize")
        self.type("TUI")
        edited = prefix + "TUI"
        self.expect_file("edited", edited.encode())
        self.expect_page([(0, edited)], "Vim first input after resize")
        if self.native:
            # The earlier cross-tab receiver has checked this exact clipboard.
            self.native.owned_clipboard(self.display.hosted_clipboard_sequence)
            self.native.chord(0x11, 0x10, ord("V"))
            edited += "A中e\u0301|Z"
            self.expect_file("edited", edited.encode())
        self.type("\x1b:wq\r")
        self.expect_file("vim.exit", b"0\r\n")
        self.expect_file("editor.txt", edited.encode() + b"\n")
        self.expect_page([(0, "TF_VIM"), (1, "TF_EXIT_0")], "Vim return to main page")
        self.resize(80, 24)
        if self.native:
            self.type("tfmore.cmd\r")
        else:
            self.display.enter("TFMORE.CMD")
        self.expect_file("pager-80.txt", b"80x24")
        self.expect_page(page(1, 22), "More first page")
        self.type(" ")
        self.expect_page(page(24, 45), "More second page")
        history_columns = self.pager_history_columns()
        self.resize(60, 24, original_columns=history_columns)
        self.expect_file("pager-60.txt", b"60x24")
        self.expect_page(page(24, 45), "More after narrowing")
        self.type("\r")
        self.expect_page(page(25, 46), "More next line")
        self.type("q")
        self.expect_file("more.exit", b"0\r\n")
        self.type("set /a 731+19\r")

        def has_result():
            frame = self.frame()
            return any(self.reader.line(frame, row, 4) == "750 " for row in range(24))
        self.until(has_result, "original cmd did not display the calculation result")
        self.resize(80, 24)
        return {"input": "SendInput" if self.native else "WM_CHAR", "vim_grid": [[80, 24], [60, 12]],
                "vim_file_hex": (edited.encode() + b"\n").hex(), "vim_sha256": VIM["usr/bin/vim.exe"],
                "msys_sha256": VIM["usr/bin/msys-2.0.dll"], "more_sha256": MORE,
                "pager_grid": [[80, 24], [history_columns, 24], [60, 24]],
                "pager_first_lines": [1, 24, 24, 25], "pager_percent": [22, 45, 45, 46],
                "pager_client_rows_checked": 96, "restored_cmd_result": 750}
