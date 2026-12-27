"""Exercise the archive from eight simultaneous default cmd sessions."""
from contextlib import ExitStack

from tools.qt_archive_display import _rect, tab_point


def added(before, after, kind):
    if len(after) != len(before) + 1 or not before < after:
        raise RuntimeError(f"opening a tab did not add a distinct {kind}")
    return next(iter(after - before))


def probe_idle(display, phase):
    # A CPR is read through the same console input stream as user data.
    # One leaked input unit before the reply must fail the byte comparison.
    grids = [display.grid(tab) for tab in range(3, 9)]
    if grids != [(80, 24)] * 6:
        raise RuntimeError(f"unexpected idle grids {phase}: {grids}")
    return grids


def exercise(display, shells, hosts, tab_processes, open_process, expect_exit, images, hosted_pid, pinyin):
    """Keep six independent control receivers alive through the entire two-tab interaction."""
    if display.dpi not in (96, 144) or len(display.monitors) != 1:
        raise RuntimeError("expected one 96 or 144 DPI monitor")
    scale = display.dpi / 96
    observer = display.home / "tfgrid.exe"

    def clients(count):
        live = {pid for pid, path in images().items() if path.name.lower() == observer.name and observer.samefile(path)}
        return live if len(live) == count else None

    initial = display.until(lambda: clients(2), "expected two grid clients")
    live = initial
    active = (shells, hosts)
    extra = []
    keys = []
    with ExitStack() as handles:
        for tab in range(3, 9):
            width, _ = _rect(display.user, display.window, "GetClientRect")
            display.click(width - round(12 * scale), round(12 * scale))
            previous = active
            active = display.until(lambda: tab_processes(tab), f"could not open tab {tab}")
            shell = added(previous[0], active[0], "cmd")
            host = added(previous[1], active[1], "bundled host")
            display.steps[tab] = 0
            display.start(tab)
            observed = display.until(lambda: clients(tab), f"missing input receiver in tab {tab}")
            client = added(live, observed, "grid client")
            live = observed
            extra.append((shell, host, client, open_process(shell, handles), open_process(client, handles)))

        display.click(*tab_point(display.dpi, 2))
        before = probe_idle(display, "before input")
        display.exercise(hosted_pid=hosted_pid, pinyin=pinyin)
        after = probe_idle(display, "after input")
        if tab_processes(8) != active:
            raise RuntimeError("one of the eight sessions disappeared during input")
        # The two active observers restore their modes and return to cmd.
        if display.until(lambda: clients(6), "expected six idle clients") != live - initial:
            raise RuntimeError("unexpected set of idle receivers")
        live = live - initial
        for tab, (shell, host, client, cmd_handle, client_handle) in enumerate(extra, 3):
            # SessionTabs uses the default Qt layout. The label and close control
            # below are in DIP for the third live tab. Closing it shifts the next
            # tab into the same slot. Both endpoints are checked by identity.
            display.click(round(148 * scale), round(12 * scale))
            display.enter(str(tab), newline=False)
            reply = display.request(tab, "i")
            expected = str(tab).encode("ascii").hex()
            if reply != f"{display.steps[tab]} input {expected}" or display.grid(tab) != (80, 24):
                raise RuntimeError(f"wrong first key after restoring tab {tab}")
            keys.append(expected)
            if tab == 3:
                from tools.qt_archive_glyphs import exercise as read_glyphs
                from tools.qt_archive_hosted import Foreground
                native = Foreground(display, hosted_pid) if hosted_pid is not None else None
                display.result["glyph_frames"] = read_glyphs(display, native)
            display.click(round(180 * scale), round(12 * scale))
            expect_exit(cmd_handle, 91)
            expect_exit(client_handle, 91)
            active = (active[0] - {shell}, active[1] - {host})
            live = live - {client}
            if display.until(lambda: tab_processes(len(active[0])), f"tab {tab} survived close") != active:
                raise RuntimeError(f"wrong session retired with tab {tab}")
            display.until(lambda: clients(len(live)) == live, f"wrong input receiver retired with tab {tab}")
    display.click(*tab_point(display.dpi, 2))
    display.result["eight_sessions"] = {
        "simultaneous": 8, "idle_before": before, "idle_after": after, "first_key_hex": keys,
        "control_cmd_exit": 91, "control_client_exit": 91,
        "observer_commands": [display.steps[tab] for tab in range(3, 9)],
    }
