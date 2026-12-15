#!/usr/bin/env python3

"""Create xlab help patches from registered Pd object names."""

import argparse
import ast
import json
import re
from pathlib import Path

from generate_help_meta import escape_pd, update_patch

TEMPLATE = """#N canvas 0 0 466 568 10;
#X declare -lib xlab;
#X obj 316 215 declare -lib xlab;
#N canvas 0 0 452 349 technical 0;
#X obj 2 3 x.docs.technical x.pitchshift.formant~;
#X restore 2 104 pd technical;
#X f 13;
#N canvas 0 0 462 200 references 0;
#X obj 12 13 x.docs.references x.pitchshift.formant~;
#X restore 2 122 pd references;
#X obj 5 234 x.docs.methods x.pitchshift.formant~;
#N canvas 0 0 458 115 inlets 0;
#X obj 8 4 x.docs.inlets x.pitchshift.formant~;
#X restore 2 68 pd inlets;
#X f 13;
#N canvas 0 0 454 105 outlets 0;
#X obj 4 8 x.docs.outlets x.pitchshift.formant~;
#X restore 2 86 pd outlets;
#X f 13;
#X obj 2 3 x.docs.header x.pitchshift.formant~ Spectral pitch shifting;
#X obj 352 66 x.docs.status x.pitchshift.formant~;
#X coords 0 568 1 567 620 220 0;
"""

C_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx"}
OBJECT_PREFIXES = ("x.", "dddd.", "bhack.", "vb.")
NAME_PATTERN = re.compile(r"^[^\s/\\,;$]+$")


def c_objects(text):
    macros = dict(re.findall(r'^\s*#define\s+(\w+)\s+"([^"]+)"', text, re.M))
    names = set()

    for match in re.finditer(
        r'\bclass_new\s*\(\s*gensym\s*\(\s*(?:"([^"]+)"|(\w+))',
        text,
    ):
        name = match.group(1) or macros.get(match.group(2))
        if name:
            names.add(name)

    for match in re.finditer(
        r'\bclass_addcreator\s*\([^;]*?\bgensym\s*\(\s*(?:"([^"]+)"|(\w+))',
        text,
    ):
        name = match.group(1) or macros.get(match.group(2))
        if name:
            names.add(name)

    return names


def lua_objects(text):
    return {
        match.group(1)
        for match in re.finditer(
            r"""(?:[:.]\s*register|\bpd\.class)\s*\(\s*["']([^"']+)["']""",
            text,
        )
    }


def python_objects(text):
    names = set()
    try:
        tree = ast.parse(text)
    except SyntaxError:
        return names

    for node in ast.walk(tree):
        if not isinstance(node, ast.ClassDef):
            continue
        if not any(
            (isinstance(base, ast.Attribute) and base.attr == "NewObject")
            or (isinstance(base, ast.Name) and base.id == "NewObject")
            for base in node.bases
        ):
            continue
        for stmt in node.body:
            if isinstance(stmt, ast.Assign):
                if any(isinstance(t, ast.Name) and t.id == "name" for t in stmt.targets):
                    if isinstance(stmt.value, ast.Constant) and isinstance(stmt.value.value, str):
                        names.add(stmt.value.value)

    return names


def scan_sources(src):
    found = {}
    for path in sorted(src.rglob("*")):
        if not path.is_file() or path.name.endswith("-help.pd") or path.stem == "template":
            continue

        ext = path.suffix
        if ext == ".pd":
            names = {path.stem} if path.stem.startswith(OBJECT_PREFIXES) else set()
        elif ext in C_EXTENSIONS | {".pd_lua", ".pd_py"}:
            text = path.read_text(encoding="utf-8", errors="replace")
            if ext in C_EXTENSIONS:
                names = c_objects(text)
            elif ext == ".pd_lua":
                names = lua_objects(text)
            else:
                names = python_objects(text)
        else:
            continue

        for name in sorted(names):
            if NAME_PATTERN.fullmatch(name):
                found.setdefault(name, path)

    return found


def existing_help_patches(root):
    found = {}
    for directory in (root / "src", root / "resources"):
        if not directory.is_dir():
            continue
        for path in sorted(directory.rglob("*-help.pd")):
            found.setdefault(path.name[:-len("-help.pd")], []).append(path)
    return found


def render_patch(name, description="", inlets=()):
    escaped_description = escape_pd(description)
    header = f"#X obj 2 3 x.docs.header {name}"
    if escaped_description:
        header += " " + escaped_description
    header += ";"

    # Substitute every object argument, then use the actual metadata in the header.
    patch = TEMPLATE.replace(
        "#X obj 2 3 x.docs.header x.pitchshift.formant~ Spectral pitch shifting;", "__HEADER__"
    ).replace("x.pitchshift.formant~", name)
    patch = patch.replace("__HEADER__", header)
    if escaped_description:
        patch = update_patch(patch, {"description": description, "inlets": inlets})
    return patch


def stub():
    return {
        "description": "",
        "status": "experimental",
        "arguments": [],
        "inlets": [],
        "outlets": [],
        "methods": {},
        "technical_notes": [],
        "references": [],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("repo", nargs="?", type=Path, default=Path("."),
                        help="pd-xlab repository root (default: current directory)")
    parser.add_argument("--dry-run", action="store_true", help="List changes without writing files")
    parser.add_argument("--overwrite", action="store_true",
                        help="Replace existing help patches, including manual examples")
    parser.add_argument("--scaffold-json", action="store_true",
                        help="Add missing placeholder entries to objects.json; never replace existing entries")
    args = parser.parse_args()

    root = args.repo.resolve()
    src = root / "src"
    if not src.is_dir():
        parser.error(f"Source directory not found: {src}")

    json_file = src / "docs" / "objects.json"
    metadata = {}
    if json_file.is_file():
        metadata = json.loads(json_file.read_text(encoding="utf-8"))
        if not isinstance(metadata, dict):
            parser.error(f"Expected a JSON object in {json_file}")

    objects = scan_sources(src)
    existing = existing_help_patches(root)
    counts = {"created": 0, "replaced": 0, "skipped": 0, "json_added": 0}

    for name, source in sorted(objects.items()):
        matches = existing.get(name, [])
        if matches and not args.overwrite:
            counts["skipped"] += 1
        else:
            destination = source.parent / f"{name}-help.pd"
            if matches:
                destination = destination if destination in matches else matches[0]

            entry = metadata.get(name, {})
            if not isinstance(entry, dict):
                entry = {}
            verb = "replaced" if matches else "created"

            if not args.dry_run:
                patch = render_patch(name, entry.get("description", ""), entry.get("inlets", []))
                destination.write_text(patch, encoding="utf-8")
            print(f"{'Would ' if args.dry_run else ''}{verb}: {destination.relative_to(root)}")
            counts[verb] += 1

        if args.scaffold_json and name not in metadata:
            metadata[name] = stub()
            counts["json_added"] += 1

    if args.scaffold_json and counts["json_added"] and not args.dry_run:
        json_file.parent.mkdir(parents=True, exist_ok=True)
        json_file.write_text(json.dumps(metadata, indent=4, ensure_ascii=False) + "\n",
                             encoding="utf-8")

    print(f"Objects: {len(objects)}; " + "; ".join(f"{key}: {value}" for key, value in counts.items()))


if __name__ == "__main__":
    main()
