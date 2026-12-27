"""Compare ink and delimiters in a calibrated default-window console with the Qt glyph fixtures."""
from hashlib import sha256

from tools.qt_archive_display import _client, cell_box, marker

SPANS = (1, 1, 1, 2, 2, 2, 2, 2, 5, 1, 1, 1)
STYLES = (("U", "default", "1c1c1c", "f8f8f2"),
          ("R", "reverse", "f8f8f2", "1c1c1c"),
          ("W", "bright", "14181c", "f7f9fa"))


def tile(frame, region):
    width, height, pixels = frame
    x, y, w, h = region
    if len(pixels) != 4 * width * height or not (0 < w <= width - x and 0 < h <= height - y and min(x, y) >= 0):
        raise ValueError("glyph cell outside the archived client")
    # Match native_glyph_comparison.hpp's tile order, discarding the DIB alpha.
    rgb = bytearray()
    for row in range(y, y + h):
        start = 4 * (row * width + x)
        data = pixels[start:start + 4 * w]
        line = bytearray(3 * w)
        line[0::3], line[1::3], line[2::3] = data[2::4], data[1::4], data[0::4]
        rgb.extend(line)
    return bytes(rgb)


def fingerprint(frame, sample, dpi, paper):
    groups, centers = [], []
    for group in range(5):
        col = 5 + 14 * group
        rows, middle = [], []
        for index, span in enumerate(SPANS):
            if group:
                span = 1
            row = index + 5

            def cell(column):
                return tile(frame, cell_box(sample, column, row, dpi=dpi))

            face = b"".join(cell(n) for n in range(col, col + span))
            outside = (cell(col - 1), cell(col + span), cell(col + span + 1))
            bg = paper if group else bytes.fromhex("1c1c1c")
            if face[:3] != bg or any(s == bg * (len(s) // 3) for s in outside):
                raise RuntimeError(f"incomplete glyph or delimiter at {col}, {row}")
            if (face == bg * (len(face) // 3)) != (not group and index in (1, 10)):
                raise RuntimeError(f"missing or extra glyph ink at {col}, {row}")
            strokes = bytearray()
            for column in range(col, col + span):
                x, y, w, h = cell_box(sample, column, row, dpi=dpi)
                dx, dy = (w + 4) // 5, h // 4 + 1
                strokes.extend(tile(frame, (x + dx, y + dy, w - 2 * dx, h - 2 * dy)))
            middle.append(sha256(strokes).digest())
            rows.append(tuple(sha256(tile_rgb).digest() for tile_rgb in (face, *outside)))
        groups.append(rows)
        centers.append(middle)

    _, plain, vs16, mark, full = groups
    if any(c != centers[1] for c in centers[2:]):
        raise RuntimeError("keycap enclosure changed the central strokes")
    if plain != vs16 or mark != full:
        raise RuntimeError("VS16 changed keycap or delimiter pixels")
    for forms in (plain, full):
        if len({line[0] for line in forms}) != 12:
            raise RuntimeError("indistinguishable keycap bases")
    if any(a[0] == b[0] or a[1:] != b[1:] for a, b in zip(plain, full)):
        raise RuntimeError("missing enclosure or damaged keycap neighbor")
    def digest(parts):
        return sha256(b"".join(parts)).hexdigest()

    return {"tiles": [digest(d for row in group for d in row) for group in groups],
            "interior": [digest(group) for group in centers],
            "words": [digest(row) for row in groups[0]],
            "neighbors": [digest(d for row in group for d in row[1:]) for group in groups]}


def exercise(display, native):
    sample = display.result["client_samples"][0]
    dpi = display.dpi
    expected = (*sample["marker_px"], *sample["cell_px"])
    result = {}
    for command, style, paper, ink in STYLES:
        if display.request(3, command) != f"{display.steps[3]} glyph {command} 60":
            raise RuntimeError("glyph cursor replies did not match")

        def complete():
            frame = _client(display.user, display.window)
            if marker(*frame, 2) != expected:
                return None
            # Only synchronize on the last group's new style and final Z.
            last = tile(frame, cell_box(sample, 63, 16, dpi=dpi))
            if last[:3] == bytes.fromhex(paper) and bytes.fromhex(ink) in last:
                return frame
            return None

        frame = display.until(complete, f"missing {style} glyph frame")
        result[style] = fingerprint(frame, sample, dpi, bytes.fromhex(paper))
        if native:
            regions = [(cell_box(sample, col, row, dpi=dpi), bytes.fromhex(ink)[::-1])
                       for col, row in ((19, 5), (33, 8), (47, 11), (61, 16))]
            native.verify_visible(display, "glyph-" + style, regions)
            native.check_owner()
            current = _client(display.user, display.window, current=True)
            native.check_owner()
            real = fingerprint(current, sample, dpi, bytes.fromhex(paper))
            if real != result[style]:
                print("client-device-context", dpi, style, real, flush=True)
            else:
                print("matching-client-dc", dpi, style, flush=True)
    if len({values["tiles"][0] for values in result.values()}) != 1:
        raise RuntimeError("unrelated CJK and emoji pixels changed between styles")
    return result
