"""Relocate the reviewed product through ZIP, then exercise the unmodified entry on a private desktop."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import tempfile
import time
from contextlib import ExitStack

from experiments.conpty.run import OwnedJob
from experiments.shell.run import OwnedTestDesktop
from research.ui.launch import StartupInfo, ProcessInfo
from tools.stage_qt_product import ENTRY, MANIFEST_PATH, sha256_path, verify_staging


def win32(dll, name, result, *args):
    proc = getattr(dll, name)
    proc.restype, proc.argtypes = result, args
    return proc


def job_images(job, kernel):
    # The product, one console host and one shell fit this bounded Job list.
    class Members(c.Structure):
        _fields_ = [("assigned", w.DWORD), ("count", w.DWORD), ("pids", c.c_size_t * 32)]

    members = Members()
    job.check(job.api.QueryInformationJobObject(job.handle, 3, c.byref(members), c.sizeof(members), None))
    query_image = win32(kernel, "QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD, w.LPWSTR, c.POINTER(w.DWORD))
    paths = set()
    for pid in members.pids[:members.count]:
        handle = job.api.OpenProcess(0x1000, False, pid)
        if handle:
            try:
                name, size = c.create_unicode_buffer(32768), w.DWORD(32768)
                if query_image(handle, 0, name, c.byref(size)):
                    paths.add(Path(name.value))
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


def entry_window(user, desktop, pid):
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
            if window_text(hwnd, title, len(title)) and title.value == "TermForge — local shells":
                windows.append(hwnd)
        return True

    enum = win32(user, "EnumDesktopWindows", w.BOOL, w.HANDLE, callback_type, w.LPARAM)
    enum(desktop.handle, visit, 0)
    return windows[0] if len(windows) == 1 else None


def launch(product, home):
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
    env = c.create_unicode_buffer("\0".join(f"{k}={v}" for k, v in sorted(environment.items())) + "\0")
    entry = product / ENTRY
    host, = product.rglob("OpenConsole.exe")
    conpty, = product.rglob("conpty.dll")
    required = {conpty, product / "Qt6Core.dll", product / "Qt6Gui.dll", product / "Qt6Widgets.dll",
                product / "platforms/qwindows.dll"}
    create = win32(kernel, "CreateProcessW", w.BOOL, w.LPCWSTR, w.LPWSTR, c.c_void_p, c.c_void_p, w.BOOL,
                   w.DWORD, c.c_void_p, w.LPCWSTR, c.POINTER(StartupInfo), c.POINTER(ProcessInfo))
    wait = win32(kernel, "WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
    close = win32(kernel, "CloseHandle", w.BOOL, w.HANDLE)
    with ExitStack() as stack:
        desktop = OwnedTestDesktop()
        cleanup = {}
        def release_desktop():
            if not desktop.close(cleanup):
                raise RuntimeError(f"owned desktop was not reclaimed: {cleanup}")
        stack.callback(release_desktop)
        job = OwnedJob()
        stack.callback(job.close)
        info, startup = ProcessInfo(), StartupInfo()
        startup.cb, startup.desktop = c.sizeof(startup), desktop.full_name
        job.check(create(str(entry), c.create_unicode_buffer(f'"{entry}"'), None, None, False, 0x404,
                         env, str(home), c.byref(startup), c.byref(info)))
        stack.callback(close, info.process)
        stack.callback(close, info.thread)
        try:
            job.assign(info.pid)
        except BaseException:
            win32(kernel, "TerminateProcess", w.BOOL, w.HANDLE, w.UINT)(info.process, 99)
            wait(info.process, 3000)
            raise
        def clean_job():
            if job.accounting()["active"]:
                job.terminate()
                if job.drain()["active"]:
                    raise RuntimeError("archive smoke left owned processes active")
        stack.callback(clean_job)
        if win32(kernel, "ResumeThread", w.DWORD, w.HANDLE)(info.thread) == 0xffffffff:
            raise c.WinError(c.get_last_error())
        expected_images = {entry, host, system / "cmd.exe"}
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline and wait(info.process, 0) == 258:
            window = entry_window(user, desktop, info.pid)
            if window and not missing_files(expected_images, job_images(job, kernel)) and not missing_files(
                    required, loaded_files(kernel, info.process)):
                break
            time.sleep(0.05)
        else:
            images = job_images(job, kernel)
            modules = loaded_files(kernel, info.process)
            missing_images = sorted(p.name for p in missing_files(expected_images, images))
            missing_modules = sorted(p.name for p in missing_files(required, modules))
            console_names = {"conpty.dll", "openconsole.exe", "conhost.exe"}
            console = sorted(str(p) for p in images | modules if p.name.casefold() in console_names)
            raise RuntimeError(f"archive startup failed: window={bool(entry_window(user, desktop, info.pid))}, "
                               f"missing images {missing_images}, modules {missing_modules}, observed {console}")
        post = win32(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
        scan = win32(user, "MapVirtualKeyW", w.UINT, w.UINT, w.UINT)
        for key in b"EXIT 37\r":
            lparam = 1 | (scan(key, 0) << 16)
            job.check(post(window, 0x100, key, lparam))
            job.check(post(window, 0x101, key, lparam | 0xc0000000))
        if wait(info.process, 6000) != 0:
            raise RuntimeError("default shell did not complete the posted exit command")
        code = w.DWORD()
        job.check(win32(kernel, "GetExitCodeProcess", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))(info.process, c.byref(code)))
        end = job.drain()
        if code.value != 37 or end["active"] or end["terminated"]:
            raise RuntimeError(f"unexpected product exit {code.value} or job state {end}")
        return {"exit_code": code.value, "job_after": end, "modules": sorted(p.name for p in required),
                "desktop_cleanup": cleanup}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("staging", type=Path)
    stage = parser.parse_args().staging.resolve()
    original = verify_staging(stage)
    with tempfile.TemporaryDirectory(prefix="TermForge archive ") as tmp:
        work = Path(tmp)
        archive = Path(shutil.make_archive(str(work / "product"), "zip", stage))
        product, home = work / "extracted product", work / "private home"
        home.mkdir()
        shutil.unpack_archive(archive, product)
        verified = verify_staging(product)
        if verified["staging"] != original["staging"] or verified["manifest_sha256"] != original["manifest_sha256"]:
            raise ValueError("archive manifest differs from staged product")
        print(json.dumps({"archive_sha256": sha256_path(archive), "manifest_sha256": sha256_path(product / MANIFEST_PATH),
                          "files": verified["staging"]["files"], **launch(product, home)}))


if __name__ == "__main__":
    main()
