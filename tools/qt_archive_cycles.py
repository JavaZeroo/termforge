"""Bounded output and live-tab retirement on the extracted product's private desktop."""
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
import os
import sys
import time

from tools.qt_archive_display import ArchiveDisplay, GridChange, _checked, _rect, _win32

ROUNDS = 12
LINES = 2048

# Printed by the original cmd. Commands all run in-process until the grid
# client starts, so a newly created cmd cannot substitute for the first one.
FLOW = f"""@echo off
if not defined TFPRIMARY exit 92
set TFLAST=
for /l %%i in (1,1,{LINES}) do (
  set TFLAST=%%i
  echo TF_ROWS_%1_%%i
)
if not "%TFLAST%"=="{LINES}" exit 93
"%~dp0tfgrid.exe" 1
if errorlevel 1 exit 94
"""


def sample_resources(user, kernel, process):
    # End-of-round observations only. These values are not pass thresholds.
    class Counters(c.Structure):
        _fields_ = [("size", w.DWORD), ("faults", w.DWORD), ("peak", c.c_size_t),
                    ("working_set", c.c_size_t), ("pool", c.c_size_t * 4), ("pagefile", c.c_size_t),
                    ("peak_pagefile", c.c_size_t), ("private", c.c_size_t)]

    handles = w.DWORD()
    _checked(_win32(kernel, "GetProcessHandleCount", w.BOOL, w.HANDLE, c.POINTER(w.DWORD))(
        process, c.byref(handles)))
    objects = _win32(user, "GetGuiResources", w.DWORD, w.HANDLE, w.DWORD)
    memory = Counters()
    memory.size = c.sizeof(memory)
    _checked(_win32(kernel, "K32GetProcessMemoryInfo", w.BOOL, w.HANDLE, c.POINTER(Counters), w.DWORD)(
        process, c.byref(memory), memory.size))
    return {"handles": handles.value, "gdi": _checked(objects(process, 0)), "user": _checked(objects(process, 1)),
            "working_set_bytes": memory.working_set, "private_bytes": memory.private}


def settled(state, number):
    # Three persistent processes + one grid observer in the
    # original cmd + one new (cmd, OpenConsole, grid observer) per round.
    return state == {"active": 3, "total": 3 + 4 * number, "terminated": 0}


def hidden_grid(display, number):
    # The alternate page releases the two columns previously reserved by
    # the primary scrollbar. All three checkpoints require a complete CUP
    # and CPR on a stable viewport, including the one before reactivation.
    old, hidden = (78, 24), (80, 24)
    prior = None
    crossed = False

    def read():
        nonlocal prior, crossed
        try:
            size = display.grid(1)
        except GridChange as change:
            # Preserve a single observation that straddled this transition.
            # It never counts as a complete check or resets the poll budget.
            if crossed or prior == hidden or (change.before, change.after) != (old, hidden):
                raise
            crossed = True
            display.result.setdefault("hidden_grid_changes", []).append(
                {"round": number, "before": old, "after": hidden, "corner": change.corner})
            size = display.grid(1)
        if size not in (old, hidden) or (size == old and (crossed or prior == hidden)):
            raise RuntimeError(f"unexpected grid in hidden tab after the output loop {size}")
        prior = size
        return size

    first = read()
    display.sample(2, f"secondary-{number}", hidden)
    display.until(lambda: read() == hidden, "hidden tab kept the primary grid")
    return first, hidden


def exercise(display: ArchiveDisplay, kernel, job, process, initial, initial_hosts, tab_processes,
             open_process, expect_exit, images):
    if display.dpi not in (96, 144) or len(display.monitors) != 1:
        raise RuntimeError("session cycles require a single 96 or 144 DPI monitor")
    scale = display.dpi / 96
    home = display.home
    (home / "tfflow.cmd").write_bytes(FLOW.replace("\n", "\r\n").encode("ascii"))
    observer = home / "tfgrid.exe"
    deadline = time.monotonic() + 120
    results = []

    def observers():
        ids = {pid for pid, path in images().items() if path.name.lower() == observer.name
               and observer.samefile(path)}
        return ids if len(ids) == 2 else None

    for number in range(1, ROUNDS + 1):
        print(f"session cycle {number} start", file=sys.stderr, flush=True)
        if time.monotonic() >= deadline:
            raise RuntimeError("session cycle deadline")
        display.enter(f"TFFLOW.CMD {number}")
        width, _ = _rect(display.user, display.window, "GetClientRect")
        display.click(width - round(12 * scale), round(12 * scale))
        shells, hosts = display.until(lambda: tab_processes(2), "second cmd did not start")
        if not initial < shells or not initial_hosts < hosts:
            raise RuntimeError("new cmd replaced the original tab")
        with ExitStack() as handles:
            second = open_process(next(iter(shells - initial)), handles)
            display.enter("IF DEFINED TFPRIMARY EXIT 95")
            display.start(2)
            display.wait_ready(1)
            both = display.until(observers, "expected two distinct grid clients")
            clients = {pid: open_process(pid, handles) for pid in both}
            first, hidden = hidden_grid(display, number)
            # Close the second live cmd using the default tab layout.
            display.click(round(115 * scale), round(12 * scale))
            expect_exit(second, 91)
            if display.until(lambda: tab_processes(1), "second cmd or host survived") != (initial, initial_hosts):
                raise RuntimeError("original cmd or host lost while retiring the second tab")
            display.sample(1, f"primary-{number}", hidden)
            remaining = both.intersection(images())
            if len(remaining) != 1:
                raise RuntimeError("expected only the original grid client")
            primary = remaining.pop()
            expect_exit(clients[next(iter(both - {primary}))], 91)
            if display.request(1, "x") != "done":
                raise RuntimeError("first client did not restore console modes")
            expect_exit(clients[primary], 0)
        display.until(lambda: settled(job.accounting(), number), "unexpected residual processes")
        sample = {"round": number, "before_settle": first, "hidden": hidden, "job": job.accounting()}
        # Retain raw process measurements only in the local run.
        if not os.environ.get("GITHUB_ACTIONS"):
            sample["entry"] = sample_resources(display.user, kernel, process)
        results.append(sample)
        # The next two clients reuse the same names. Retire all complete
        # request and response files only after both handles signalled exit.
        saved = home / f"cycle-{number}"
        saved.mkdir()
        for tab in (1, 2):
            names = [f"grid-{tab}.txt"] + [f"request-{tab}-{i}" for i in range(1, display.steps[tab] + 1)]
            for name in names:
                (home / name).rename(saved / name)
            display.steps[tab] = 0
        print(f"session cycle {number} settled", file=sys.stderr, flush=True)
    if time.monotonic() >= deadline:
        raise RuntimeError("session cycle deadline")
    return {"rows_per_round": LINES, "secondary_cmd_exit": 91, "secondary_client_exit": 91,
            "primary_client_exit": 0, "samples": results, "display": display.result}
