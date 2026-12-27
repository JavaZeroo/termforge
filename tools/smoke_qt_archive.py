"""Relocate the product through ZIP, exercising the unmodified entry on a private desktop by default."""
import argparse
import base64
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack

from experiments.conpty.run import OwnedJob
from experiments.shell.run import OwnedTestDesktop
from research.ui.launch import StartupInfo, ProcessInfo
from tools.stage_qt_product import ENTRY, MANIFEST_PATH, sha256_path, verify_staging
from tools.qt_candidate_transfer import write_archive


def win32(dll, name, result, *args):
    proc = getattr(dll, name)
    proc.restype, proc.argtypes = result, args
    return proc


def job_images(job, kernel):
    # Keep PIDs separate even when both tabs run the same pair of binaries.
    class Members(c.Structure):
        _fields_ = [("assigned", w.DWORD), ("count", w.DWORD), ("pids", c.c_size_t * 32)]

    members = Members()
    job.check(job.api.QueryInformationJobObject(job.handle, 3, c.byref(members), c.sizeof(members), None))
    query_image = win32(kernel, "QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD, w.LPWSTR, c.POINTER(w.DWORD))
    paths = {}
    for pid in members.pids[:members.count]:
        handle = job.api.OpenProcess(0x1000, False, pid)
        if handle:
            try:
                name, size = c.create_unicode_buffer(32768), w.DWORD(32768)
                if query_image(handle, 0, name, c.byref(size)):
                    paths[pid] = Path(name.value)
            finally:
                job.api.CloseHandle(handle)
    return paths


def loaded_files(kernel, process):
    modules = (w.HMODULE * 512)()
    size = w.DWORD()
    enum = win32(kernel, "K32EnumProcessModules", w.BOOL, w.HANDLE, c.POINTER(w.HMODULE), w.DWORD, c.POINTER(w.DWORD))
    if not enum(process, modules, c.sizeof(modules), c.byref(size)):
        return set()  # Loader not available yet; readiness has a fixed deadline.
    if size.value > c.sizeof(modules):
        raise ValueError("module enumeration overflow")
    name = c.create_unicode_buffer(32768)
    filename = win32(kernel, "K32GetModuleFileNameExW", w.DWORD, w.HANDLE, w.HMODULE, w.LPWSTR, w.DWORD)
    return {Path(name.value) for module in modules[:size.value // c.sizeof(w.HMODULE)]
            if filename(process, module, name, len(name))}


def missing_files(expected, observed):
    # Windows can report the same image using long, 8.3 or extended paths.
    # Match the file and its parent directory, so an SDK copy cannot satisfy a bundle check.
    return {path for path in expected if not any(
        path.name.casefold() == sample.name.casefold() and path.samefile(sample)
        and path.parent.samefile(sample.parent) for sample in observed)}


def entry_window(user, desktop, pid, title_text="TermForge — local shells"):
    callback_type = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    windows = []
    thread_pid = win32(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
    window_text = win32(user, "GetWindowTextW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
    visible = win32(user, "IsWindowVisible", w.BOOL, w.HWND)

    @callback_type
    def visit(hwnd, unused):
        owner = w.DWORD()
        thread_pid(hwnd, c.byref(owner))
        if owner.value == pid and visible(hwnd):
            title = c.create_unicode_buffer(256)
            if window_text(hwnd, title, len(title)) and title.value == title_text:
                windows.append(hwnd)
        return True

    enum = win32(user, "EnumDesktopWindows", w.BOOL, w.HANDLE, callback_type, w.LPARAM)
    enum(desktop.handle, visit, 0)
    return windows[0] if len(windows) == 1 else None


def exercise_tabs(user, kernel, job, window, cmd, host, *, close_window, home, grid_observer, hosted_pid=None,
                  vim_fixture=None, pinyin=False, cycle_process=None, expected_dpi=None, eight_tabs=False):
    post = win32(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
    scan = win32(user, "MapVirtualKeyW", w.UINT, w.UINT, w.UINT)
    wait = win32(kernel, "WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
    get_code = win32(kernel, "GetExitCodeProcess", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))

    def enter(command, newline=True):
        for key in command.encode("ascii") + (b"\r" if newline else b""):
            if key in b"=.":
                mapped = win32(user, "VkKeyScanW", c.c_short, w.WCHAR)(chr(key))
                if not 0 <= mapped <= 255:
                    raise RuntimeError(f"test keyboard layout needs a modifier to enter {chr(key)}")
                key = mapped
            bits = 1 | (scan(key, 0) << 16)
            job.check(post(window, 0x100, key, bits))
            job.check(post(window, 0x101, key, bits | 0xc0000000))

    def click(x, y):
        point = x | y << 16
        job.check(post(window, 0x201, 1, point))
        job.check(post(window, 0x202, 0, point))

    def until(read, message):
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            value = read()
            if value:
                return value
            time.sleep(0.05)
        raise RuntimeError(message)

    def tab_processes(count):
        members = job_images(job, kernel)
        shells = {pid for pid, path in members.items() if path.name.lower() == "cmd.exe" and cmd.samefile(path)}
        hosts = {pid for pid, path in members.items() if path.name.lower() == "openconsole.exe"
                 and host.samefile(path) and host.parent.samefile(path.parent)}
        return (shells, hosts) if len(shells) == len(hosts) == count else None

    def open_process(pid, stack):
        handle = job.api.OpenProcess(0x101000, False, pid)  # SYNCHRONIZE | QUERY_LIMITED_INFORMATION
        job.check(handle)
        stack.callback(job.api.CloseHandle, handle)
        return handle

    def expect_exit(handle, expected):
        code = w.DWORD()
        if wait(handle, 6000) != 0:
            raise RuntimeError(f"child did not exit with {expected} within the observation window")
        job.check(get_code(handle, c.byref(code)))
        if code.value != expected:
            raise RuntimeError(f"expected child exit {expected}, observed {code.value}")

    with ExitStack() as handles:
        initial, initial_hosts = until(lambda: tab_processes(1), "initial cmd and bundled host were not found")
        first = open_process(next(iter(initial)), handles)
        # cmd's environment belongs to the session. The two conditional exits
        # identify the receiver without writing into the Windows user's profile.
        enter("SET TFPRIMARY=YES")
        display = None
        if grid_observer:
            from tools.qt_archive_display import ArchiveDisplay, require_monitor
            display = ArchiveDisplay(user, window, home, grid_observer, click, enter, until)
            if expected_dpi is not None:
                display.result["monitor_dpi"] = require_monitor(
                    user, window, display.dpi, display.monitors, expected_dpi)
            if cycle_process is not None:
                from tools.qt_archive_cycles import exercise
                cycles = exercise(display, kernel, job, cycle_process, initial, initial_hosts, tab_processes,
                                  open_process, expect_exit, lambda: job_images(job, kernel))
                enter("IF NOT DEFINED TFPRIMARY EXIT 92")
                enter("EXIT 37")
                expect_exit(first, 37)
                return {"first_exit": 37, **cycles}
            try:
                display.start(1)
            except RuntimeError:
                print("archive grid startup", [p.name for p in job_images(job, kernel).values()],
                      job.accounting(), [p.name for p in home.iterdir()], file=sys.stderr)
                raise
            display.sample(1, "first")

        client = w.RECT()
        bounds = win32(user, "GetClientRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
        job.check(bounds(window, c.byref(client)))
        # The default Qt layout places the + tool button in the top-right corner.
        click(client.right - 12, 12)
        shells, hosts = until(lambda: tab_processes(2), "new-tab click did not create a second cmd and host")
        if not initial < shells or not initial_hosts < hosts:
            raise RuntimeError("opening a new tab replaced the original cmd or host")
        second = open_process(next(iter(shells - initial)), handles)
        if close_window:
            if wait(first, 0) != 258 or wait(second, 0) != 258:
                raise RuntimeError("a cmd was already gone before the user close request")
            job.check(post(window, 0x0010, 0, 0))  # WM_CLOSE on the product window.
            # Each real cmd must report the session Job's explicit cancellation code.
            expect_exit(first, 91)
            expect_exit(second, 91)
            return {"shells": len(shells), "bundled_hosts": len(hosts), "second_exit": 91, "first_exit": 91}
        if display:
            display.start(2)
            if eight_tabs:
                from tools.qt_archive_peers import exercise
                exercise(display, shells, hosts, tab_processes, open_process, expect_exit,
                         lambda: job_images(job, kernel), hosted_pid, pinyin)
            else:
                display.exercise(hosted_pid=hosted_pid, vim_fixture=vim_fixture, pinyin=pinyin)
        enter("IF DEFINED TFPRIMARY EXIT 91")
        enter("EXIT 23")
        expect_exit(second, 23)
        if wait(first, 0) != 258:
            raise RuntimeError("the first cmd exited with the second")

        click(18, 12)  # Label of the original tab, clear of its close button.
        enter("IF NOT DEFINED TFPRIMARY EXIT 92")
        enter("EXIT 37")
        expect_exit(first, 37)
    return {"shells": len(shells), "bundled_hosts": len(hosts), "second_exit": 23, "first_exit": 37,
            "environment_isolated_and_retained": True, "display": display.result if display else None}


def start_on_desktop(stack, kernel, desktop, executable, args, home, env, *, hide_console=False, observation=None):
    create = win32(kernel, "CreateProcessW", w.BOOL, w.LPCWSTR, w.LPWSTR, c.c_void_p, c.c_void_p, w.BOOL,
                   w.DWORD, c.c_void_p, w.LPCWSTR, c.POINTER(StartupInfo), c.POINTER(ProcessInfo))
    wait = win32(kernel, "WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
    close = win32(kernel, "CloseHandle", w.BOOL, w.HANDLE)
    job = OwnedJob()
    stack.callback(job.close)
    info, startup = ProcessInfo(), StartupInfo()
    startup.cb, startup.desktop = c.sizeof(startup), desktop.full_name
    command = c.create_unicode_buffer(subprocess.list2cmdline([str(executable), *args]))
    flags = 0x404 | (subprocess.CREATE_NO_WINDOW if hide_console else 0)
    job.check(create(str(executable), command, None, None, False, flags, env, str(home), c.byref(startup), c.byref(info)))
    if observation is not None:
        observation["pid"] = info.pid
    stack.callback(close, info.process)
    stack.callback(close, info.thread)
    try:
        job.assign(info.pid)
    except BaseException:
        win32(kernel, "TerminateProcess", w.BOOL, w.HANDLE, w.UINT)(info.process, 99)
        wait(info.process, 3000)
        raise
    def clean_job():
        before = job.accounting()
        if observation is not None:
            observation["job_before_cleanup"] = before
        after = before
        if before["active"]:
            job.terminate()
            after = job.drain()
            if wait(info.process, 3000) != 0:
                raise RuntimeError("archive smoke process did not finish termination")
        if observation is not None:
            observation["job_after_cleanup"] = after
            code = w.DWORD()
            job.check(win32(kernel, "GetExitCodeProcess", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))(info.process, c.byref(code)))
            observation["exit_after_cleanup"] = code.value
        if after["active"]:
            raise RuntimeError("archive smoke left owned processes active")
    stack.callback(clean_job)
    if win32(kernel, "ResumeThread", w.DWORD, w.HANDLE)(info.thread) == 0xffffffff:
        raise c.WinError(c.get_last_error())
    return job, info


def powershell_observer(system, window, expected):
    """Allow an existing staged tree to be checked without a local compiler."""
    script = f"""
$ErrorActionPreference = 'Stop'
$clock = [Diagnostics.Stopwatch]::StartNew()
$attempt = 0
function Mark([string]$phase) {{
    [IO.File]::AppendAllText('uia-observer.log', "$($clock.ElapsedMilliseconds) $attempt $phase`n")
}}
Mark 'script-entered'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Mark 'assemblies-loaded'
$root = [Windows.Automation.AutomationElement]::FromHandle([IntPtr]{int(window)})
Mark 'window-element-returned'
$match = [Windows.Automation.PropertyCondition]::new(
    [Windows.Automation.AutomationElement]::NameProperty, '{expected}')
$deadline = [DateTime]::UtcNow.AddSeconds(5)
do {{
    $attempt++
    Mark 'find-start'
    $element = $root.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
    if ($element) {{
        Mark 'found'
        if (-not $element.Current.IsOffscreen) {{ Mark 'visible-exit'; exit 0 }}
        Mark 'offscreen'
    }} else {{ Mark 'no-match' }}
    Start-Sleep -Milliseconds 100
}} while ([DateTime]::UtcNow -lt $deadline)
Mark 'search-expired'
exit 2
"""
    args = ["-NoProfile", "-NonInteractive", "-EncodedCommand",
            base64.b64encode(script.encode("utf-16-le")).decode("ascii")]
    powershell = system / "WindowsPowerShell/v1.0/powershell.exe"
    return powershell, args


def verify_failure_text(kernel, desktop, home, system, window, pid, expected, observation, observer):
    # Query the actual Qt accessibility provider from the same private desktop.
    # A separate Job keeps the observation process out of the product accounting.
    if observer is None:
        program, args = powershell_observer(system, window, expected)
        observation["client"] = "powershell"
    else:
        program = observer
        args = [str(int(window)), str(pid), expected]
        observation.update(client="native", sha256=sha256_path(program))
    with ExitStack() as stack:
        def read_checkpoints():
            path = home / "uia-observer.log"
            steps = path.read_text(encoding="utf-8-sig", errors="replace").splitlines() if path.is_file() else []
            observation.update(checkpoints=len(steps), last_checkpoints=steps[-10:])
        stack.callback(read_checkpoints)
        job, info = start_on_desktop(stack, kernel, desktop, program, args, home, None, hide_console=True,
                                     observation=observation)
        wait = win32(kernel, "WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
        began = time.monotonic()
        result = wait(info.process, 15000)
        observation.update(wait_result=result, wait_ms=round((time.monotonic() - began) * 1000))
        if result == 258:
            raise RuntimeError("startup accessibility observer timed out")
        if result != 0:
            raise c.WinError(c.get_last_error())
        code = w.DWORD()
        job.check(win32(kernel, "GetExitCodeProcess", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))(info.process, c.byref(code)))
        if code.value or job.drain()["active"]:
            raise RuntimeError(f"startup accessibility observer exit {code.value} for {expected!r}")


def launch(product, home, *, close_window=False, failure=None, observer_program=None, grid_observer=None,
           qt_candidates=None, hosted=False, vim_fixture=None, pinyin=False, session_cycles=False, expected_dpi=None,
           eight_tabs=False):
    if eight_tabs and (not grid_observer or session_cycles or failure or close_window or qt_candidates or vim_fixture):
        raise ValueError("eight tabs require the intact product and a grid observer without other applications")
    if session_cycles and (not grid_observer or hosted or failure or close_window or qt_candidates or vim_fixture):
        raise ValueError("session cycles require the intact product on a private desktop and a grid observer")
    if pinyin and not hosted:
        raise ValueError("Pinyin requires the disposable hosted desktop")
    if hosted:
        from tools.qt_archive_hosted import HostedDesktop, require_hosted
        require_hosted()
        if not grid_observer or failure or close_window or qt_candidates:
            raise ValueError("hosted input requires the intact product and both grid observers")
    kernel = c.WinDLL("kernel32", use_last_error=True)
    user = c.WinDLL("user32", use_last_error=True)
    root = Path(os.environ["SystemRoot"])
    system = root / "System32"
    for subdir in ("local", "roaming", "temp"):
        (home / subdir).mkdir()
    environment = {"SystemRoot": str(root), "WINDIR": str(root), "PATH": str(system),
                   "COMSPEC": str(system / "cmd.exe"), "USERPROFILE": str(home), "HOME": str(home),
                   "LOCALAPPDATA": str(home / "local"), "APPDATA": str(home / "roaming"),
                   "TEMP": str(home / "temp"), "TMP": str(home / "temp")}
    if grid_observer:
        # QDir::homePath may resolve the account profile through the system.
        # Search only the private tools directory and System32 for the fixture.
        environment["PATH"] = str(home) + os.pathsep + str(system)
        environment["NoDefaultCurrentDirectoryInExePath"] = "1"
    if pinyin:
        # Only this hosted process, launched in a newly created private home,
        # logs Qt events from the synthetic keys. Never enable on a personal PC.
        environment["TERMFORGE_QT_IME_LOG"] = "pinyin.jsonl"
    env = c.create_unicode_buffer("\0".join(f"{k}={v}" for k, v in sorted(environment.items())) + "\0")
    entry = product / ENTRY
    host = product / "conpty-backend/OpenConsole.exe"
    conpty = product / "conpty-backend/conpty.dll"
    required = {conpty, product / "Qt6Core.dll", product / "Qt6Gui.dll", product / "Qt6Widgets.dll",
                product / "platforms/qwindows.dll"}
    # Check actual app-local imports, including the pieces imported by QtGui.
    # An installed Visual C++ runtime on the machine must not satisfy these.
    required.update(product / dll for dll in (
        "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll"))
    wait = win32(kernel, "WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
    with ExitStack() as stack:
        desktop = HostedDesktop(user, kernel) if hosted else OwnedTestDesktop()
        cleanup = {}
        product_observation = None
        if session_cycles:
            product_observation = {}
            trace = {"session_cleanup": product_observation, "desktop_cleanup": cleanup}
            stack.callback(lambda: print(json.dumps(trace), file=sys.stderr, flush=True))
        if failure:
            product_observation, observer = {}, {}
            trace = {"startup_failure": failure, "product": product_observation, "observer": observer,
                     "desktop_cleanup": cleanup}
            # Both owned Jobs and the private desktop finish their cleanup before this record is printed.
            stack.callback(lambda: print(json.dumps(trace), file=sys.stderr, flush=True))
        def release_desktop():
            if not desktop.close(cleanup):
                raise RuntimeError(f"owned desktop was not reclaimed: {cleanup}")
        stack.callback(release_desktop)
        job, info = start_on_desktop(stack, kernel, desktop, entry, [], home, env, observation=product_observation)
        if failure:
            font_failure = failure == "missing_font"
            title = "TermForge startup failed" if font_failure else "TermForge — local shells"
            expected = "The bundled Roboto Mono font could not be loaded" if font_failure else "cmd — startup failed"
            deadline = time.monotonic() + 12
            while time.monotonic() < deadline and wait(info.process, 0) == 258:
                window = entry_window(user, desktop, info.pid, title)
                if window:
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError(f"{failure}: expected visible window {title!r}")
            trace.update(window_title=title, hwnd=int(window), expected=expected)
            verify_failure_text(kernel, desktop, home, system, window, info.pid, expected, observer, observer_program)
            if job.accounting()["total"] != 1:
                raise RuntimeError(f"{failure}: product created a descendant after startup failed")
            job.check(win32(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)(window, 0x0010, 0, 0))
            if wait(info.process, 6000) != 0:
                raise RuntimeError(f"{failure}: failed product did not close")
            code = w.DWORD()
            job.check(win32(kernel, "GetExitCodeProcess", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))(info.process, c.byref(code)))
            end = job.drain()
            if code.value != int(font_failure) or end != {"total": 1, "active": 0, "terminated": 0}:
                raise RuntimeError(f"{failure}: exit {code.value}, job {end}")
            return {"visible_error": expected, "window": title, "exit_code": code.value,
                    "job_after": end, "desktop_cleanup": cleanup}
        expected_images = {entry, host, system / "cmd.exe"}
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline and wait(info.process, 0) == 258:
            window = entry_window(user, desktop, info.pid)
            if window and not missing_files(expected_images, job_images(job, kernel).values()) and not missing_files(
                    required, loaded_files(kernel, info.process)):
                break
            time.sleep(0.05)
        else:
            images = set(job_images(job, kernel).values())
            modules = loaded_files(kernel, info.process)
            missing_images = sorted(p.name for p in missing_files(expected_images, images))
            missing_modules = sorted(p.name for p in missing_files(required, modules))
            console_names = {"conpty.dll", "openconsole.exe", "conhost.exe"}
            console = sorted(str(p) for p in images | modules if p.name.casefold() in console_names)
            raise RuntimeError(f"archive startup failed: window={bool(entry_window(user, desktop, info.pid))}, "
                               f"missing images {missing_images}, modules {missing_modules}, observed {console}")
        observed_qt = {}
        if qt_candidates:
            loaded = loaded_files(kernel, info.process)
            candidates = {product / path for path in qt_candidates}
            absent = missing_files(candidates, loaded)
            if required & absent:
                raise RuntimeError("required Qt module missing at replacement observation")
            observed_qt = {"qt_loaded_at_start": sorted(p.relative_to(product).as_posix() for p in candidates - absent),
                           "qt_unobserved_at_start": sorted(p.relative_to(product).as_posix() for p in absent)}
        def exercise():
            if grid_observer:
                # GetGUIThreadInfo must run on the same desktop as the window.
                # The fresh worker exits before the owned desktop is reclaimed.
                if not hosted:
                    job.check(win32(user, "SetThreadDesktop", w.BOOL, w.HANDLE)(desktop.handle))
                job.check(win32(user, "SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)(-4))
            return exercise_tabs(user, kernel, job, window, system / "cmd.exe", host, close_window=close_window,
                                 home=home, grid_observer=grid_observer, hosted_pid=info.pid if hosted else None,
                                 vim_fixture=vim_fixture, pinyin=pinyin, eight_tabs=eight_tabs,
                                 cycle_process=info.process if session_cycles else None, expected_dpi=expected_dpi)
        if grid_observer:
            from concurrent.futures import ThreadPoolExecutor
            with ThreadPoolExecutor(max_workers=1) as worker:
                tabs = worker.submit(exercise).result()
        else:
            tabs = exercise()
        if wait(info.process, 6000) != 0:
            raise RuntimeError("product did not exit after both cmd sessions ended")
        code = w.DWORD()
        job.check(win32(kernel, "GetExitCodeProcess", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))(info.process, c.byref(code)))
        end = job.drain()
        if session_cycles and end["total"] != tabs["samples"][-1]["job"]["total"]:
            raise RuntimeError(f"unexpected new process during final cmd exit: {end}")
        if eight_tabs and end["total"] != 25:
            raise RuntimeError(f"expected the product, eight cmd processes, eight hosts and eight observers: {end}")
        expected_code = 0 if close_window else 37
        if code.value != expected_code or end["active"] or (not close_window and end["terminated"]):
            raise RuntimeError(f"unexpected product exit {code.value} or job state {end}")
        return {"exit_code": code.value, "job_after": end, "modules": sorted(p.name for p in required),
                "tabs": tabs, "desktop_cleanup": cleanup, **observed_qt}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("staging", type=Path)
    parser.add_argument("--observer", type=Path, help="Use the separately built native UI Automation test client")
    parser.add_argument("--grid-observer", type=Path, help="Check painted cell hits, CPR and real cmd child grids")
    parser.add_argument("--expected-dpi", type=int, choices=(96, 144),
                        help="Require a single actual monitor and matching top-level window DPI")
    parser.add_argument("--session-cycles", action="store_true",
                        help="Check repeated output, tab retirement and resource reclamation")
    parser.add_argument("--eight-tabs", action="store_true",
                        help="Check receiver isolation and native glyphs with eight simultaneous cmd sessions")
    parser.add_argument("--hosted-interaction", action="store_true",
                        help="Also check foreground clear, history, drag and paste on a disposable GitHub VM")
    parser.add_argument("--vim-fixture", type=Path,
                        help="Exercise the pinned Vim and More in a real cmd tab at 96 or 144 DPI")
    parser.add_argument("--save-archive", type=Path, help="Keep the verified local ZIP at a new path outside staging")
    parser.add_argument("--expected-archive-sha256", help="Require a byte-for-byte match before any test launch")
    args = parser.parse_args()
    stage = args.staging.resolve()
    observer_program = args.observer.resolve(strict=True) if args.observer else None
    grid_observer = args.grid_observer.resolve(strict=True) if args.grid_observer else None
    vim_fixture = args.vim_fixture.resolve(strict=True) if args.vim_fixture else None
    if vim_fixture and (not grid_observer or not vim_fixture.is_dir() or vim_fixture.is_relative_to(stage)):
        parser.error("application checks require --grid-observer and a separate frozen Vim fixture")
    if args.expected_dpi and not grid_observer:
        parser.error("--expected-dpi requires --grid-observer")
    if args.eight_tabs and not grid_observer:
        parser.error("--eight-tabs requires --grid-observer")
    if args.session_cycles and not grid_observer:
        parser.error("--session-cycles requires --grid-observer")
    if args.hosted_interaction:
        from tools.qt_archive_hosted import require_hosted
        require_hosted()
        if not grid_observer:
            parser.error("--hosted-interaction requires --grid-observer")
    if grid_observer and (not grid_observer.is_file() or grid_observer.is_relative_to(stage)):
        parser.error("the grid observer must be a separate test executable")
    if observer_program and (not observer_program.is_file() or observer_program.is_relative_to(stage)):
        parser.error("the observer must be a separate test executable")
    if args.save_archive and (args.save_archive.exists() or args.save_archive.resolve().is_relative_to(stage)
                              or args.save_archive.suffix.lower() != ".zip"):
        parser.error("--save-archive requires a new .zip file outside staging")
    original = verify_staging(stage)
    with tempfile.TemporaryDirectory(prefix="TermForge archive ") as tmp:
        work = Path(tmp)
        archive = work / "product.zip"
        digest = write_archive(stage, archive, args.expected_archive_sha256)
        product, home = work / "extracted product", work / "private home"
        home.mkdir()
        shutil.unpack_archive(archive, product)
        verified = verify_staging(product)
        if verified["staging"] != original["staging"] or verified["manifest_sha256"] != original["manifest_sha256"]:
            raise ValueError("archive manifest differs from staged product")
        natural = launch(product, home)
        display = None
        if grid_observer:
            display_home = work / "grid home"
            display_home.mkdir()
            display = launch(product, display_home, grid_observer=grid_observer, vim_fixture=vim_fixture,
                             expected_dpi=args.expected_dpi)
        extra = {}
        if args.eight_tabs:
            peers = work / "eight sessions"
            peers.mkdir()
            extra["eight_tab_display"] = launch(product, peers, grid_observer=grid_observer,
                                                eight_tabs=True, expected_dpi=args.expected_dpi)
        if args.session_cycles:
            cycles_home = work / "session cycles"
            cycles_home.mkdir()
            extra["session_cycles"] = launch(product, cycles_home, grid_observer=grid_observer,
                                             session_cycles=True, expected_dpi=args.expected_dpi)
        hosted = None
        if args.hosted_interaction:
            hosted_home = work / "hosted interaction"
            hosted_home.mkdir()
            hosted = launch(product, hosted_home, grid_observer=grid_observer, hosted=True, vim_fixture=vim_fixture,
                            expected_dpi=args.expected_dpi)
        cancel_home = work / "cancel home"
        cancel_home.mkdir()
        closed = launch(product, cancel_home, close_window=True)
        failures = {}
        for scenario, relative in (("missing_font", "assets/fonts/RobotoMono-Regular.ttf"),
                                   ("missing_host", "conpty-backend/OpenConsole.exe"),
                                   ("changed_dll", "conpty-backend/conpty.dll")):
            # Each damaged installation is an independent copy of the verified archive.
            case = work / scenario
            shutil.unpack_archive(archive, case)
            dependency = case / relative
            if scenario == "changed_dll":
                with dependency.open("r+b") as dll:
                    first = dll.read(1)
                    dll.seek(0)
                    dll.write(bytes([first[0] ^ 1]))
            else:
                dependency.unlink()
            case_home = work / (scenario + " home")
            case_home.mkdir()
            failures[scenario] = launch(case, case_home, failure=scenario, observer_program=observer_program)
        if args.save_archive:
            with archive.open("rb") as source, args.save_archive.open("xb") as target:
                shutil.copyfileobj(source, target)
            if sha256_path(args.save_archive) != sha256_path(archive):
                raise RuntimeError("retained archive differs from tested file")
        print(json.dumps({"archive_sha256": digest, "manifest_sha256": sha256_path(product / MANIFEST_PATH),
                          "files": verified["staging"]["files"], **natural, "user_closed_window": closed,
                          "startup_failures": failures, "display_run": display, "hosted_interaction": hosted, **extra}))


if __name__ == "__main__":
    main()
