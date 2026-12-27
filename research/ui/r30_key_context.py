"""Export only synthetic shortcut results from two complete, matching runs."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil

if __package__:
    from .r1_summarize import EXPECTED_EXE, EXPECTED_FILES, require
    from .r1_vt_fixture import payload
else:
    from r1_summarize import EXPECTED_EXE, EXPECTED_FILES, require
    from r1_vt_fixture import payload


IDS = ("ctrl-v", "shift-insert", "ctrl-shift-v", "ctrl-insert", "shift-delete", "ctrl-shift-c")
SEEDS = ("TF-V", "TF-INSERT", "TF-SHIFT", "TF-BEFORE", "TF-BEFORE", "TF-BEFORE")
LINE = "TF-UNICODE:中文 e\u0301"
SHELL_LINE = "BETA 中文 e\u0301"


def key_template(shell):
    def source(name):
        return Path(__file__).with_name(name).read_text(encoding="utf-8")

    if shell:
        shared = source("qt_r1_text.js").split("send({kind:'probe_ready'", 1)[0]
        return shared + "const localShell = true;\n" + source("r30_key_context.js")
    shared = source("qt_r1_text.js").split("// Scenario driver", 1)[0]
    menu = source("r1_menu_wrap.js").split("send({kind:'probe_ready'", 1)[0]
    return shared + menu + source("r30_key_context.js")


def stage_drivers():
    """Reuse both original profiles without changing the frozen launcher."""
    here = Path(__file__).resolve().parent
    local = here.parents[1] / "local"
    remote, shell = local / "r2_drivers", local / "r2_shell_drivers"
    for target in (remote, shell):
        target.mkdir()
        shutil.copyfile(here / "r1_launch.py", target / "r1_launch.py")
    for name in ("r1_vt_fixture.py", "qt_r1_text.js", "r1_menu_wrap.js"):
        shutil.copyfile(here / name, remote / name)
    shutil.copyfile(here / "r30_key_context.js", remote / "r1_action_context.js")
    shutil.copyfile(here / "r1_fixture.py", shell / "r1_fixture.py")
    (shell / "qt_r1_text.js").write_text(key_template(True), encoding="utf8", newline="\n")


def shortcut_rows(messages, received_hex, shell=False):
    line = SHELL_LINE if shell else LINE
    require(not any(m.get("type") == "error" or "error" in m.get("payload", {}) for m in messages),
            "Shortcut probe reported a failure")
    observations = [m["payload"] for m in messages if m.get("type") == "send" and
                    m["payload"].get("kind") in ("clipboard_set", "shortcut", "scenario_complete")]
    require(len(observations) == 13 and observations[-1] == {"kind": "scenario_complete", "coverage": "key-context"},
            "Missing shortcut observation")
    parts = bytes.fromhex(received_hex).split(b"|")
    require(len(parts) == 7 and parts[-1] == b"", "Unframed shortcut or delayed bytes")
    rows = []
    for i, (name, seed, data) in enumerate(zip(IDS, SEEDS, parts[:-1], strict=True)):
        before, after = observations[i * 2:i * 2 + 2]
        require(before == {"kind": "clipboard_set", "system_clipboard": seed} and
                after.get("kind") == "shortcut" and after.get("id") == name, "Unexpected shortcut order or seed")
        value = after["clipboard"]
        require(value in (seed, line, line + "\n", line + "\r\n"), "Unexpected clipboard value")
        require(data in (b"", seed.encode(), b"\x16", b"\x1b[2;5~", b"\x1b[3;2~", b"\x03"),
                "Unexpected terminal bytes")
        rows.append({"id": name, "seed": seed, "clipboard": value, "received_hex": data.hex()})
    require(rows[1]["received_hex"] == SEEDS[1].encode().hex() and
            rows[2]["received_hex"] == SEEDS[2].encode().hex() and rows[-1]["clipboard"].startswith(line),
            "Copy or paste positive control missing")
    return rows


def read_run(directory, shell=False):
    def read(name):
        return json.loads((directory / name).read_text(encoding="utf-8"))

    identity, peer, evidence = read("run.json"), read("peer.json"), read("evidence.json")
    fixture = Path(__file__).with_name("r1_fixture.py" if shell else "r1_vt_fixture.py")
    template_hash = hashlib.sha256(key_template(shell).encode("utf-8")).hexdigest()
    require(identity.get("sha256") == EXPECTED_EXE and identity.get("files_sha256") == EXPECTED_FILES and
            identity.get("profile") == "synthetic-local-only" and
            identity.get("scenario") == ("text" if shell else "action-context") and
            identity.get("template_sha256") == template_hash and
            identity.get("fixture_sha256") == hashlib.sha256(fixture.read_bytes()).hexdigest() and
            identity.get("clipboard") == "hosted-disposable-vm", "Unexpected target or environment")
    require(read("cleanup.json").get("active") == 0 and "error" not in peer and
            read("profile-check.json") == {"only_synthetic_session": True, "session_count": 1},
            "Invalid profile or incomplete cleanup")
    if shell:
        require(set(peer) == {"received", "appended"} and peer["appended"] is False, "Unexpected shell input")
        received = peer["received"].encode("utf-8").hex()
        source = {"source_sha256": identity["fixture_sha256"]}
        mode = "Local Shell. msvcrt.getwch() Unicode encoded as UTF-8."
    else:
        require(peer["closed"] and peer["connected"] and
                peer["sent_sha256"] == hashlib.sha256(payload(peer["sent_columns"])).hexdigest(),
                "Wrong VT source or cleanup")
        received = peer["received_hex"]
        source = {"columns": peer["sent_columns"], "source_sha256": peer["sent_sha256"]}
        mode = "Owned Telnet."
    record = evidence["data"]["evidence"]
    result = record["normalized_result"]
    require(evidence["ok"] and evidence["data"].get("cleanup_error") is None and
            record["operation"] == "instrument_with_frida" and result["pid"] == identity["pid"] and
            result.get("cleanup_error") is None and not result.get("messages_truncated"), "Incomplete observation")
    require(result["source_sha256"] == identity["script_sha256"] ==
            hashlib.sha256((directory / "probe.js").read_bytes()).hexdigest(), "Probe identity mismatch")
    for message in result["messages"]:
        details = message.get("payload", {})
        if message.get("type") == "send" and isinstance(details, dict) and "error" in details:
            stage, index = details.get("stage"), details.get("index")
            if type(stage) is int and 0 <= stage <= 7 and type(index) is int and 0 <= index < len(IDS):
                raise ValueError(f"Shortcut probe failed at stage {stage} on {IDS[index]}")
    return {"exe_sha256": EXPECTED_EXE, "distribution_files_sha256": EXPECTED_FILES,
            "transport": mode + " Qt 5 key press and release on the focused terminal. One | fence per chord.",
            **source, "rows": shortcut_rows(result["messages"], received, shell)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs=2, type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--shell", action="store_true")
    args = parser.parse_args()
    require(not args.runs[0].samefile(args.runs[1]), "Independent profiles required")
    first, second = (read_run(path, args.shell) for path in args.runs)
    require(first == second, "Shortcut observations disagree")
    first["matching_sessions"] = 2
    args.out.write_text(json.dumps(first, indent=2, ensure_ascii=False) + "\n", encoding="utf8", newline="\n")
    print(json.dumps(first, ensure_ascii=True))
