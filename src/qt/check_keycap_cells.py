"""Check native cell images and copied bytes across the four keycap spellings."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


SUFFIXES = {"plain": "", "vs16": "\ufe0f", "mark": "\u20e3", "full": "\ufe0f\u20e3"}


def normalized_rows(rows):
    # The diagnostic font names are a set. Qt can enumerate independent glyph
    # runs in a different order across processes with identical native pixels.
    for row in rows:
        for cell in row["paint_layout"]:
            cell["families"].sort()
    return rows


def verify(frames, background="#1c1c1c", foreground="#f8f8f2"):
    bases = "0123456789#*"
    for name, suffix in SUFFIXES.items():
        rows = frames[name]
        if len(rows) != len(bases) or len({r["rgb_sha256"] for r in rows}) != len(bases):
            raise ValueError(f"{name}: the twelve key faces must be distinguishable")
        if any(r["background"] != background for r in rows) or not any(r["strongest_ink"] == foreground for r in rows):
            raise ValueError(f"{name}: the native face or paper uses the wrong terminal color")
        for i, base in enumerate(bases):
            row, plain = rows[i], frames["plain"][i]
            if row["row"] != i + 3 or row["selected_hex"] != (base + suffix).encode().hex():
                raise ValueError(f"{name} {base}: drag-copy changed the input")
            layout = row["paint_layout"]
            if (len(layout) != 1 or layout[0]["shaped_hex"] != base.encode().hex()
                    or layout != plain["paint_layout"] or not layout[0]["indexes"] or 0 in layout[0]["indexes"]):
                raise ValueError(f"{name} {base}: painted key did not use its unmodified base glyph")
            if row["delimiters"] != plain["delimiters"] or row["client_ink"][0] <= 0:
                raise ValueError(f"{name} {base}: key face is blank or adjacent text changed")
            same_as_plain = row["rgb_sha256"] == plain["rgb_sha256"]
            if same_as_plain != (name in ("plain", "vs16")):
                raise ValueError(f"{name} {base}: expected the plain face or a distinct enclosing keycap")
            if name == "full" and row["rgb_sha256"] != frames["mark"][i]["rgb_sha256"]:
                raise ValueError(f"{base}: the two keycap spellings differ")
            if row["interior_sha256"] != plain["interior_sha256"]:
                raise ValueError(f"{base}: enclosing the key changed its central strokes")


def run_frames(binary, reference, repeats):
    collected = {}
    for repeat in range(repeats):
        for name in SUFFIXES:
            result = subprocess.run([sys.executable, str(Path(__file__).with_name("run_smoke.py")),
                                     binary, "--native-glyph-reference", reference, name],
                                    stdout=subprocess.PIPE, timeout=35, check=True)
            sample = json.loads(result.stdout)["sample"]
            rows = normalized_rows(sample["raster"])
            if repeat and collected[name] != rows:
                raise ValueError(f"{name}: repeated native frames differ")
            collected[name] = rows
    return collected


def styled_reference(reference, sgr):
    # Only inject a color control before the first write and reset it after the
    # suffix. Text, coordinates and child replies stay the same.
    fixture = json.loads(Path(reference).read_text(encoding="utf-8"))
    for name in SUFFIXES:
        for sample in fixture[name]["samples"]:
            writes = sample["writes_hex"]
            writes[0] = sgr.hex() + writes[0]
            writes[-1] += b"\x1b[0m".hex()
    return fixture


def main(binary, reference):
    verify(run_frames(binary, reference, 2))
    with tempfile.TemporaryDirectory() as directory:
        for name, sgr, paper, ink in (("reverse", b"\x1b[7m", "#f8f8f2", "#1c1c1c"),
                                      ("bright", b"\x1b[97;40m", "#14181c", "#f7f9fa")):
            path = Path(directory, name + ".json")
            path.write_text(json.dumps(styled_reference(reference, sgr)), encoding="utf-8")
            verify(run_frames(binary, str(path), 1), paper, ink)
    print(json.dumps({"processes": 16, "forms_per_style": 48, "bases": "0123456789#*",
                      "actual_client_pixels": True, "source_drag_copy": True}))


if __name__ == "__main__":
    main(*sys.argv[1:])
