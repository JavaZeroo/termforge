"""Bounded #99 negative controls on an isolated GitHub-hosted Windows runner."""
import json
import os
from pathlib import Path

from experiments.build_paths import binary
from experiments.shell.clipboard_checks import require_hosted_clipboard
from experiments.shell.run import execute


def run_control(mode):
    directory = Path(os.environ["TERMFORGE_TEST_ARTIFACTS"]) / "shell" / f"retry-control-{mode}"
    os.environ["TERMFORGE_R99_RETRY_CONTROL"] = mode
    try:
        execute(binary("termforge_shell"), "ui-clipboard-system", directory, timeout=60)
    except ValueError:
        pass
    else:
        raise RuntimeError("retry while the second owner held the clipboard unexpectedly passed")

    sample = json.loads((directory / "sample.json").read_text(encoding="utf8"))
    trace = [json.loads(line) for line in (directory / "r99-debug.jsonl").read_text(encoding="utf8").splitlines()]
    events = [row["event"] for row in trace]
    required = ["error-feedback", "owner-finish", "marker-after", "retry-owner-acquired",
                "retry-call", "retry-read-failed"]
    if [event for event in events if event in required] != required:
        raise RuntimeError(f"{mode}: incomplete or reordered retry-control events")
    failure = trace[events.index("retry-read-failed")]
    if failure["stage"] != 8 or failure["paste_busy"] or not failure["helper_zero_wait"]:
        raise RuntimeError(f"{mode}: retry failure observed at the wrong boundary")
    if ((directory / "occupied.bin").read_bytes() != b"B" * 256 or
            not (directory / "occupied-error.bmp").is_file() or
            (directory / "clipboard-workflow.json").exists() or
            any(row["case_index"] != 0 for row in trace)):
        raise RuntimeError(f"{mode}: raw occupied-case evidence differs")
    if sample["timed_out"] or sample["job_after"]["active"] or not sample["desktop_gone"]:
        raise RuntimeError(f"{mode}: supervision or cleanup failure")

    stderr = sample["stderr"]
    launcher_deadline = sample["exit_code"] == 124 and "exceeded 45 seconds" in stderr
    scenario_deadline = sample["exit_code"] == 2 and "clipboard window scenario timeout" in stderr
    reported_failure = sample["exit_code"] == 2 and "occupied retry helper exited with a clipboard read failure" in stderr
    if mode == "legacy" and not (launcher_deadline or scenario_deadline):
        raise RuntimeError("legacy guard ended before its original deadline")
    if mode == "early" and not reported_failure:
        raise RuntimeError("early guard missed the explicit retry failure")
    print(json.dumps(dict(control=mode, first_retry_failure_ms=failure["elapsed_ms"],
                          last_callback_ms=trace[-1]["elapsed_ms"], traced_callbacks=trace[-1]["callbacks"],
                          exit_code=sample["exit_code"], launcher_deadline=launcher_deadline,
                          scenario_deadline=scenario_deadline, reported_failure=reported_failure,
                          job=sample["job_after"], desktop_gone=sample["desktop_gone"], captured_bytes=256)))


if __name__ == "__main__":
    require_hosted_clipboard(os.environ)
    for control in ("legacy", "early"):
        run_control(control)
