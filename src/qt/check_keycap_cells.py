"""Check native cell images and copied bytes across the four keycap spellings."""
import json
from pathlib import Path
import subprocess
import sys


SUFFIXES = {"plain": "", "vs16": "\ufe0f", "mark": "\u20e3", "full": "\ufe0f\u20e3"}


def verify(frames):
    bases = "0123456789#*"
    for name, suffix in SUFFIXES.items():
        rows = frames[name]
        if len(rows) != len(bases) or len({r["rgb_sha256"] for r in rows}) != len(bases):
            raise ValueError(f"{name}: the twelve key faces must be distinguishable")
        for i, base in enumerate(bases):
            row, plain = rows[i], frames["plain"][i]
            if row["row"] != i + 3 or row["selected_hex"] != (base + suffix).encode().hex():
                raise ValueError(f"{name} {base}: drag-copy changed the input")
            if row["delimiters"] != plain["delimiters"] or row["client_ink"][0] <= 0:
                raise ValueError(f"{name} {base}: key face is blank or adjacent text changed")
            same_as_plain = row["rgb_sha256"] == plain["rgb_sha256"]
            if same_as_plain != (name in ("plain", "vs16")):
                raise ValueError(f"{name} {base}: expected the plain face or a distinct enclosing keycap")
            if name == "full" and row["rgb_sha256"] != frames["mark"][i]["rgb_sha256"]:
                raise ValueError(f"{base}: the two keycap spellings differ")


def main(binary, reference):
    collected = {}
    for repeat in range(2):
        for name in SUFFIXES:
            result = subprocess.run([sys.executable, str(Path(__file__).with_name("run_smoke.py")),
                                     binary, "--native-glyph-reference", reference, name],
                                    stdout=subprocess.PIPE, timeout=35, check=True)
            sample = json.loads(result.stdout)["sample"]
            rows = sample["raster"]
            if repeat and collected[name] != rows:
                raise ValueError(f"{name}: repeated native frames differ")
            collected[name] = rows
    verify(collected)
    print(json.dumps({"processes": 8, "compared_forms": 48, "bases": "0123456789#*",
                      "actual_client_pixels": True, "source_drag_copy": True}))


if __name__ == "__main__":
    main(*sys.argv[1:])
