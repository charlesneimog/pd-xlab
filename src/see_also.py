from pathlib import Path
import re
import sys

OFFSET = 18


def update_patch(path):
    original = path.read_text(encoding="utf-8")
    lines = original.splitlines(keepends=True)

    methods = None
    seealso = None
    insert_at = len(lines)
    depth = 0

    for i, line in enumerate(lines):
        if line.startswith("#N canvas "):
            depth += 1
            continue

        if line.startswith("#X restore "):
            depth -= 1
            continue

        if depth != 1:
            continue

        if line.startswith(("#X connect ", "#X coords ")):
            insert_at = min(insert_at, i)

        match = re.match(
            r"^#X obj (-?\d+) (-?\d+) x\.docs\.methods ([^\s;]+)",
            line
        )

        if match:
            methods = (int(match[1]), int(match[2]), match[3])

        if re.match(
            r"^#X obj -?\d+ -?\d+ x\.docs\.seealso(?:\s|;)",
            line
        ):
            seealso = i

    if methods is None:
        return

    x, y, name = methods

    new_line = (
        f"#X obj {x} {y - OFFSET} "
        f"x.docs.seealso {name};\n"
    )

    if seealso is not None:
        lines[seealso] = new_line
    else:
        lines.insert(insert_at, new_line)

    updated = "".join(lines)

    if updated != original:
        path.write_text(updated, encoding="utf-8")
        print(f"Updated: {path}")


directory = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(".")

for path in directory.rglob("*-help.pd"):
    update_patch(path)
