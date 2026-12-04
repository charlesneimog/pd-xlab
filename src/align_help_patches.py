#!/usr/bin/env python3
"""Align xlab documentation objects in top-level *-help.pd canvases."""

import argparse
import re
import shutil
import subprocess
import tempfile
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path


# Default layout, based on x.onsetsds~-help.pd (Pd canvas pixels).
HEADER_X, HEADER_Y = 0, 0
METHODS_X, METHODS_Y = 0, 263  # minimum: grow for larger examples
FOOTER_BOTTOM_GAP = 2         # above methods
DAC_GAP = 3                   # between DAC and declaration
STEP_GAP = 4                  # between step marker and DAC
STEP_Y_OFFSET = 2
DAC_SIZE = (25, 25)
STEP_SIZE = (15, 15)
STATUS_Y_OFFSET = 2            # below the header
DEMO_TOP_GAP = 7
DEMO_BOTTOM_GAP = 4
DEMO_LEFT = 2
FONT_WIDTH, FONT_HEIGHT = 6, 13

STEP_RENAME = re.compile(r"(?<![\w.-])x\.gui\.step(?![\w.~-])")

OBJ = re.compile(r"^(\s*#X\s+(?:obj|msg|text|floatatom|symbolatom|listbox|restore)\s+)(-?\d+)(\s+)(-?\d+)(\s+)(.*);$", re.S)
ATOM = re.compile(r"(?:\\.|[^\s\\;])+")
METHOD_NAMES = ("x.docs.methods", "x.docs.method")

# Run the actual PdLua initializers in a lightweight mock of Pd.
# This yields the same dimensions returned by self:set_size().
LUA_PROBE = r"""
local source, docs, patch = arg[1], arg[2], arg[3]
package.path = source:gsub("[^/]+$", "") .. "?.lua;" .. docs .. "/?.lua;" .. patch .. "/?.lua;" .. package.path
local registered, width, height
pd = { Class = {} }
function pd.Class:new()
    local c = {}
    function c:register(name)
        registered = self
        return self
    end
    return c
end
function pd._canvaspath(_) return patch end
function pd.post(...) end
function pd.error(...) error(table.concat({...}, " ")) end
assert(loadfile(source))()
assert(registered, "PdLua class was not registered")
local object = setmetatable({_object = {}}, {__index = registered})
function object:set_size(w, h) width, height = w, h end
function object:get_size() return width, height end
function object:error(message) error(message) end
function object:repaint() end
local args = {}
for i = 5, #arg do
    args[#args + 1] = tonumber(arg[i]) or arg[i]
end
assert(object:initialize(arg[4], args) ~= false, "initialization failed")
assert(type(width) == "number" and width > 0, "invalid width")
assert(type(height) == "number" and height > 0, "invalid height")
print(("XLAB_SIZE %d %d"):format(math.ceil(width), math.ceil(height)))
"""


def statements(text):
    """Split Pd statements, preserving every byte and escaped semicolon."""
    start = i = 0
    while i < len(text):
        if text[i] == "\\":
            i += 2
            continue
        if text[i] == ";":
            yield text[start : i + 1]
            start = i + 1
        i += 1
    if start < len(text):
        yield text[start:]


def atoms(text):
    return [re.sub(r"\\(.)", r"\1", a) for a in ATOM.findall(text)]


@dataclass
class PdObject:
    index: int
    match: re.Match
    name: str
    args: tuple
    kind: str = "obj"
    gop: tuple | None = None
    columns: int | None = None

    @property
    def x(self):
        return int(self.match[2])

    @property
    def y(self):
        return int(self.match[4])

    def move(self, x, y):
        m = self.match
        return f"{m[1]}{x}{m[3]}{y}{m[5]}{m[6]};"


def top_level_objects(parts):
    """All positionable root-canvas items, including subpatch boxes."""
    stack = []
    found = []

    def add(index, part, gop=None):
        m = OBJ.fullmatch(part)
        if not m:
            return
        kind = m[1].strip().split()[-1]
        words = atoms(re.split(r"(?<!\\),", m[6], maxsplit=1)[0])
        columns = re.search(r"(?<!\\),\s*f\s+(\d+)\s*$", m[6])
        if kind == "obj" and not words:
            return
        name = words[0].rsplit("/", 1)[-1] if kind == "obj" else kind
        args = words[1:] if kind == "obj" else words
        found.append(PdObject(index, m, name, tuple(args), kind, gop,
                              int(columns[1]) if columns else None))

    for index, part in enumerate(parts):
        statement = part.lstrip()
        if re.match(r"#N\s+canvas\b", statement):
            stack.append(None)
        elif re.match(r"#X\s+coords\b", statement) and len(stack) > 1:
            words = atoms(statement)
            try:
                if int(float(words[8])) > 0:
                    stack[-1] = (int(float(words[6])), int(float(words[7])))
            except (IndexError, ValueError):
                pass
        elif re.match(r"#X\s+restore\b", statement):
            if len(stack) == 2:
                add(index, part, stack[-1])
            if stack:
                stack.pop()
        elif len(stack) == 1:
            if (m := re.match(r"#X\s+f\s+(\d+)\s*;", statement)) and found:
                found[-1].columns = int(m[1])
            else:
                add(index, part)

    return found


def pick(objects, names, patch_name, role):
    candidates = [o for o in objects if o.kind == "obj" and o.name in names]
    if len(candidates) < 2:
        return candidates[0] if candidates else None
    matching = [o for o in candidates if o.args and o.args[0] == patch_name]
    if len(matching) == 1:
        return matching[0]
    raise ValueError(f"multiple {role} objects; cannot identify the main one")


def is_xlab_declare(obj):
    return obj.kind == "obj" and obj.name == "declare" and any(
        a == "-lib" and b == "xlab" for a, b in zip(obj.args, obj.args[1:])
    )


def make_sizer(lua, probe, docs):
    sources = {}
    for path in sorted(docs.parent.rglob("*.pd_lua")):
        name = path.name.removesuffix(".pd_lua")
        if name not in sources or path.parent == docs:
            sources[name] = path

    gui_sources = set()
    for name, path in sources.items():
        try:
            code = path.read_text(encoding="utf-8", errors="replace")
            if re.search(r"[:.]set_size\s*\(|doc\.initialize\s*\(", code):
                gui_sources.add(name)
        except OSError:
            pass

    @lru_cache(maxsize=None)
    def measure(name, args, patch_dir):
        source = sources.get(name)
        if source is None:
            raise ValueError(f"missing PdLua source for {name}")
        proc = subprocess.run(
            [lua, str(probe), str(source), str(docs), patch_dir, name, *args],
            cwd=docs, capture_output=True, text=True, timeout=10,
        )
        m = re.search(r"^XLAB_SIZE (\d+) (\d+)$", proc.stdout, re.M)
        if proc.returncode or not m:
            reason = (proc.stderr or proc.stdout).strip().splitlines()
            raise ValueError(f"cannot measure {name}: {reason[0] if reason else 'no size returned'}")
        return int(m[1]), int(m[2])

    measure.gui_sources = gui_sources
    return measure


def size_of(obj, measure, path, warnings):
    """Measure PdLua GUI objects; estimate native Pd boxes and IEM widgets."""
    if obj.gop:
        return obj.gop

    def integer(i, default):
        try:
            return max(1, int(float(obj.args[i])))
        except (IndexError, ValueError):
            return default

    n = obj.name
    if obj.kind == "obj":
        fallback = {"x.gui.dac": DAC_SIZE, "x.docs.step": STEP_SIZE}
        if n in measure.gui_sources:
            try:
                return measure(n, obj.args, str(path.parent))
            except (OSError, ValueError, subprocess.TimeoutExpired):
                warnings.append(f"estimated GUI size: {n}")
                return fallback.get(n, (160, 100))
        if n in fallback:
            warnings.append(f"estimated GUI size: {n}")
            return fallback[n]
        if n in ("bng", "tgl"):
            return (integer(0, 15),) * 2
        if n in ("hsl", "vsl", "vu"):
            return integer(0, 128), integer(1, 15)
        if n == "cnv":
            return integer(1, 100), integer(2, 60)
        if n in ("hradio", "vradio"):
            size, count = integer(0, 15), integer(3, 8)
            return (size * count, size) if n == "hradio" else (size, size * count)
        if n == "nbx":
            return integer(0, 5) * FONT_WIDTH + 8, integer(1, 14)

    if obj.kind in ("floatatom", "symbolatom", "listbox"):
        return integer(0, 5) * FONT_WIDTH + 8, 18

    words = (obj.name, *obj.args) if obj.kind == "obj" else obj.args
    chars = max(1, len(" ".join(words)))
    columns = obj.columns or chars
    lines = (chars + columns - 1) // columns
    width = min(chars, columns) * FONT_WIDTH + 4
    height = lines * FONT_HEIGHT + (0 if obj.kind == "text" else 5)
    return width, height


def overlaps(a, b, gap=0):
    ax, ay, aw, ah = a
    bx, by, bw, bh = b
    return (ax < bx + bw + gap and bx < ax + aw + gap
            and ay < by + bh + gap and by < ay + ah + gap)


def make_footer(objects, declare, width, measure, path, warnings):
    """Make a right-aligned footer row; positions are relative to its bottom."""
    if declare is None:
        if any(o.kind == "obj" and o.name == "x.gui.dac" for o in objects):
            warnings.append("no visible declare -lib xlab: DAC position preserved in demo")
        return []

    dw, dh = size_of(declare, measure, path, warnings)
    declare_x = HEADER_X + width - dw
    footer = [(declare, declare_x, -dh, dw, dh)]
    right = declare_x - DAC_GAP
    dacs = sorted(
        (o for o in objects if o.kind == "obj" and o.name == "x.gui.dac"),
        key=lambda o: (o.x, o.y), reverse=True,
    )
    # Only an unnumbered or step-1 marker already beside a DAC belongs
    # to the footer. Other numbered instructions stay in the demo.
    markers = [o for o in objects if o.kind == "obj" and o.name == "x.docs.step"
               and o.args in ((), ("1",))]
    used = set()

    for dac in dacs:
        w, h = size_of(dac, measure, path, warnings)
        x = right - w
        footer.append((dac, x, -h, w, h))
        right = x - DAC_GAP

        nearby = [m for m in markers if m.index not in used
                  and 0 < dac.x - m.x <= 55 and abs(dac.y - m.y) <= 12]
        if nearby:
            marker = min(nearby, key=lambda m: abs(dac.x - m.x) + abs(dac.y - m.y))
            used.add(marker.index)
            sw, sh = size_of(marker, measure, path, warnings)
            sx = x - STEP_GAP - sw
            sy = min(-sh, -h + STEP_Y_OFFSET)
            footer.append((marker, sx, sy, sw, sh))
            right = sx - DAC_GAP

    if any(x < HEADER_X for _, x, _, _, _ in footer):
        raise ValueError("DAC and declaration footer is wider than header")
    return footer


def align(path, original, measure):
    parts = list(statements(original))
    objects = top_level_objects(parts)
    name = path.name.removesuffix("-help.pd")
    header = pick(objects, ("x.docs.header",), name, "header")
    if not header:
        return original, []

    methods = pick(objects, METHOD_NAMES, name, "methods")
    statuses = [o for o in objects if o.kind == "obj" and o.name == "x.docs.status"]
    declares = [o for o in objects if is_xlab_declare(o)]
    if len(declares) > 1:
        raise ValueError("multiple visible declare -lib xlab objects")
    declare = declares[0] if declares else None

    width, height = measure(header.name, header.args, str(path.parent))
    header_bottom = HEADER_Y + height
    status = statuses[0] if len(statuses) == 1 else None
    if len(statuses) > 1:
        # Status normally receives the same documented-object name as header.
        matching = [o for o in statuses if o.args and header.args
                    and o.args[0] == header.args[0]]
        if len(matching) == 1:
            status = matching[0]
        else:
            raise ValueError("multiple status badges; cannot identify the header badge")

    moves = [(header, HEADER_X, HEADER_Y)]
    badge = None
    if status:
        sw, sh = measure(status.name, status.args, str(path.parent))
        if sw > width:
            raise ValueError("status badge is wider than header")
        sx = HEADER_X + width - sw
        sy = header_bottom + STATUS_Y_OFFSET
        badge = (sx, sy, sw, sh)
        moves.append((status, sx, sy))

    warnings = []
    footer = make_footer(objects, declare, width, measure, path, warnings)
    reserved = {o.index for o in (header, methods, declare, status) if o is not None}
    reserved.update(o.index for o, _, _, _, _ in footer)
    body = [o for o in objects if o.index not in reserved]
    sizes = {o.index: size_of(o, measure, path, warnings) for o in body}
    boxes = []
    body_bottom = header_bottom
    if body:
        # Translate the whole demo together. This also normalizes negative
        # coordinates without changing any cable or object index.
        dx = max(0, DEMO_LEFT - min(o.x for o in body))
        dy = header_bottom + DEMO_TOP_GAP - min(o.y for o in body)

        def body_boxes(offset):
            return [(o.x + dx, o.y + offset, *sizes[o.index]) for o in body]

        boxes = body_boxes(dy)
        if badge:
            # Preserve same-row demos where possible; only shift down if the
            # right-aligned status actually crosses a demo rectangle.
            while any(overlaps(box, badge, 2) for box in boxes):
                dy += max(badge[1] + badge[3] + 2 - box[1]
                          for box in boxes if overlaps(box, badge, 2))
                boxes = body_boxes(dy)
        moves.extend((o, o.x + dx, o.y + dy) for o in body)
        body_bottom = max(y + h for x, y, w, h in boxes)

    if badge:
        body_bottom = max(body_bottom, badge[1] + badge[3])

    methods_y = max(METHODS_Y, body_bottom + DEMO_BOTTOM_GAP)
    if footer:
        # Keep an already correctly aligned manually spaced footer.
        if methods and header.y == HEADER_Y:
            old_bottom = methods.y - FOOTER_BOTTOM_GAP
            if all(o.x == x and o.y == old_bottom + y for o, x, y, _, _ in footer):
                methods_y = max(methods_y, methods.y)

        footer_height = max(-y for _, _, y, _, _ in footer)
        footer_bottom = methods_y - FOOTER_BOTTOM_GAP

        def footer_boxes(bottom):
            return [(x, bottom + y, w, h) for _, x, y, w, h in footer]

        occupied = boxes + ([badge] if badge else [])
        if (footer_bottom - footer_height < header_bottom or
                any(overlaps(a, b, 2) for a in footer_boxes(footer_bottom)
                    for b in occupied)):
            footer_bottom = body_bottom + DEMO_BOTTOM_GAP + footer_height
            methods_y = max(methods_y, footer_bottom + FOOTER_BOTTOM_GAP)
            footer_bottom = methods_y - FOOTER_BOTTOM_GAP

        moves.extend((o, x, footer_bottom + y) for o, x, y, _, _ in footer)
    if methods:
        moves.append((methods, METHODS_X, methods_y))
    if any(x + w > HEADER_X + width for x, y, w, h in boxes):
        warnings.append("demo wider than header; horizontal layout preserved")

    for obj, x, y in moves:
        if (x, y) != (obj.x, obj.y):
            parts[obj.index] = obj.move(x, y)

    return "".join(parts), list(dict.fromkeys(warnings))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("src", nargs="?", type=Path,
                        help="src directory (auto-detected if omitted)")
    parser.add_argument("--apply", action="store_true",
                        help="write changes (default is a dry run)")
    parser.add_argument("--lua", help="Lua interpreter executable")
    options = parser.parse_args()
    src = options.src
    if src is None:
        src = next((p for p in (Path.cwd() / "src", Path.cwd(),
                                  Path(__file__).resolve().parent)
                    if (p / "docs").is_dir()), Path("src"))
    src = src.resolve()
    docs = src / "docs"
    if not docs.is_dir():
        parser.error(f"could not find {docs}")

    lua = options.lua or next(
        (p for n in ("lua5.5", "lua5.4", "lua", "lua5.3", "texlua")
         if (p := shutil.which(n))), None
    )
    if not lua:
        parser.error("Lua interpreter not found; install Lua or use --lua /path/to/lua")

    changed = skipped = 0
    with tempfile.TemporaryDirectory() as tmp:
        probe = Path(tmp) / "measure.lua"
        probe.write_text(LUA_PROBE, encoding="utf-8")
        measure = make_sizer(lua, probe, docs)

        for path in sorted(src.rglob("*-help.pd")):
            if not path.is_file() or path.is_symlink():
                continue
            try:
                original = path.read_bytes().decode("utf-8", errors="surrogateescape")
            except OSError as error:
                print(f"SKIP {path.relative_to(src)}: {error}")
                skipped += 1
                continue

            # Apply the rename independently, even if layout cannot be
            # measured. This includes occurrences inside nested subpatches.
            renamed = STEP_RENAME.sub("x.docs.step", original)
            try:
                updated, warnings = align(path, renamed, measure)
            except (ValueError, OSError, subprocess.TimeoutExpired) as error:
                print(f"SKIP LAYOUT {path.relative_to(src)}: {error}")
                skipped += 1
                updated, warnings = renamed, []

            for warning in warnings:
                print(f"WARN {path.relative_to(src)}: {warning}")
            if original == updated:
                continue
            if options.apply:
                path.write_bytes(updated.encode("utf-8", errors="surrogateescape"))
            print(f"{'UPDATED' if options.apply else 'WOULD UPDATE'} {path.relative_to(src)}")
            changed += 1

    print(f"\n{changed} {'updated' if options.apply else 'would change'}, {skipped} skipped.")
    if not options.apply:
        print("Dry run only. Add --apply to write changes.")
    return 1 if skipped else 0


if __name__ == "__main__":
    raise SystemExit(main())
