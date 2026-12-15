#!/usr/bin/env python3
"""Synchronize [pd META] in xlab help patches with src/docs/objects.json."""

import argparse
import json
import re
from pathlib import Path
from textwrap import wrap

from align_help_patches import FONT_WIDTH, atoms, statements, top_level_objects
from generate_plugdata_docs import value_details


HELP_SUFFIX = re.compile(r"-help\d*\.pd$")
META_FIELD = re.compile(r"(?:DESCRIPTION|INLET_\d+)(?=\s|$)")
METADATA_NAMES = {"x.ji.rttom": "x.ji.rtom"}
SIDEBAR = {"inlets", "outlets", "technical", "references"}
ROW_HEIGHT = 18
META_PADDING = 8
DEFAULT_COLUMNS = 60
META_COLUMNS = 92


def escape_pd(text):
    text = " ".join(str(text or "").split())
    return re.sub(r"[\\;,$]", lambda m: "\\" + m[0], text)


def fields(entry):
    yield f"DESCRIPTION {entry['description']}"
    for index, inlet in enumerate(entry.get("inlets", [])):
        label = f"INLET_{index}"
        if isinstance(inlet, str):
            yield f"{label} {inlet}"
            continue
        kind = inlet.get("type", "anything")
        description = inlet.get("description", "")
        details = value_details(inlet)
        if inlet.get("repeat"):
            kind += " (repeats)"
        if details:
            description = f"{description} ({details})".strip()
        yield f"{label} {kind} - {description}" if description else f"{label} {kind}"


def meta_canvas(comments, newline):
    lines = []
    y = 12
    for comment in comments:
        text = " ".join(comment.split())
        rows = len(wrap(text, width=META_COLUMNS, break_on_hyphens=False))
        # Pd wraps boxes with no explicit width after 60 columns.
        width = f", f {META_COLUMNS}" if len(text) > DEFAULT_COLUMNS else ""
        lines.append(f"#X text 12 {y} {escape_pd(text)}{width};")
        y += max(1, rows) * 16 + 4
    width = META_COLUMNS * FONT_WIDTH + 36
    lines.insert(0, f"#N canvas 0 0 {width} {max(100, y + 12)} META 0;")
    return newline + newline.join(lines)


def existing_meta(parts, restore_index):
    """Read the comments in the matching META canvas, including manual fields."""
    comments = []
    for index in range(restore_index - 1, -1, -1):
        words = atoms(parts[index])
        if words[:2] == ["#N", "canvas"] and words[-2:-1] == ["META"]:
            return index, list(reversed(comments))
        if words[:2] == ["#X", "f"]:
            continue
        if words[:2] != ["#X", "text"]:
            raise ValueError("expected comments inside [pd META]")
        body = re.split(r"(?<!\\),\s*f\s+\d+\s*;\s*$", parts[index], maxsplit=1)[0]
        comment = " ".join(atoms(body)[4:])
        if not META_FIELD.match(comment):
            comments.append(comment)
    raise ValueError("missing canvas for [pd META]")


def position_meta(parts, objects, meta):
    canvas_width = int(atoms(parts[0])[4])
    inlets = next((obj for obj in objects if obj.kind == "restore" and obj.args == ("pd", "inlets")), None)
    if inlets is None:
        if meta is not None:
            return meta.x, meta.y
        header = next((obj for obj in objects if obj.name == "x.docs.header"), None)
        return max(8, canvas_width - 62), header.y + 68 if header else 12

    x, y = (meta.x, meta.y) if meta is not None else (inlets.x, inlets.y)
    shift = y + ROW_HEIGHT + META_PADDING - inlets.y
    if inlets.x != x or inlets.y < y or shift <= 0:
        return x, y

    column = [obj for obj in objects if obj.kind == "restore" and obj.x == inlets.x
              and len(obj.args) == 2 and obj.args[0] == "pd" and obj.args[1] in SIDEBAR]
    last = max(column, key=lambda obj: obj.y)
    previous_bottom = last.y + ROW_HEIGHT
    right = last.x + (last.columns or len(" ".join(last.args))) * FONT_WIDTH + 4
    bottom = previous_bottom + shift
    # Make room for the extra row in patches with an example directly below it.
    nearby = [obj for obj in objects if obj.x < right and previous_bottom <= obj.y < bottom]
    if nearby:
        nearby_shift = bottom - min(obj.y for obj in nearby)
        for obj in nearby:
            new_x, new_y = obj.x, obj.y + nearby_shift
            if obj.kind == "text":
                columns = min(obj.columns or DEFAULT_COLUMNS, len(" ".join(obj.args)))
                if right + 6 + columns * FONT_WIDTH + 4 <= canvas_width:
                    # Keep example notes beside the column and above their controls.
                    new_x, new_y = right + 6, last.y + shift + 2
            parts[obj.index] = obj.move(new_x, new_y)

    for obj in column:
        parts[obj.index] = obj.move(obj.x, obj.y + shift)
    return x, y


def update_patch(original, entry):
    newline = "\r\n" if "\r\n" in original else "\n"
    parts = list(statements(original))
    objects = top_level_objects(parts)
    meta = next((obj for obj in objects if obj.kind == "restore" and obj.args == ("pd", "META")), None)
    x, y = position_meta(parts, objects, meta)
    comments = list(fields(entry))
    if meta is not None:
        start, manual = existing_meta(parts, meta.index)
        parts[start:meta.index] = [meta_canvas(comments + manual, newline)]
    else:
        # Append the new box after existing objects to preserve Pd connection indices.
        end = len(parts)
        while end and (not parts[end - 1].strip()
                       or parts[end - 1].lstrip().startswith(("#X connect ", "#X coords "))):
            end -= 1
        parts.insert(end, meta_canvas(comments, newline) + f"{newline}#X restore {x} {y} pd META;")
    return "".join(parts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("repo", nargs="?", type=Path, default=Path(__file__).resolve().parents[1],
                        help="pd-xlab repository root")
    parser.add_argument("--apply", action="store_true", help="write changes (default is a dry run)")
    args = parser.parse_args()
    root = args.repo.resolve()
    metadata = json.loads((root / "src/docs/objects.json").read_text(encoding="utf-8"))
    changed = checked = skipped = 0

    for directory in ("src", "libraries", "resources", "experiments"):
        for path in sorted((root / directory).rglob("*-help*.pd")):
            if not (suffix := HELP_SUFFIX.search(path.name)) or not path.is_file() or path.is_symlink():
                continue
            checked += 1
            name = path.name[:suffix.start()]
            entry = metadata.get(METADATA_NAMES.get(name, name), {})
            try:
                if not entry.get("description", "").strip():
                    raise ValueError(f"no description in objects.json for {name}")
                original = path.read_bytes().decode("utf-8", errors="surrogateescape")
                updated = update_patch(original, entry)
                if updated == original:
                    continue
                if args.apply:
                    path.write_bytes(updated.encode("utf-8", errors="surrogateescape"))
            except (OSError, ValueError) as error:
                print(f"Skipped {path.relative_to(root)} ({error})")
                skipped += 1
                continue
            print(f"{'Updated' if args.apply else 'Would update'} {path.relative_to(root)}")
            changed += 1

    print(f"{checked} checked, {changed} {'updated' if args.apply else 'would change'}, {skipped} skipped.")
    return bool(skipped)


if __name__ == "__main__":
    raise SystemExit(main())
