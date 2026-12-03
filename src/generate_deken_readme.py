#!/usr/bin/env python3

"""Generate README.deken.pd from the xlab object and category metadata."""

import json
from pathlib import Path
from textwrap import wrap

from generate_help_patches import escape_pd, existing_help_patches


ROOT = Path(__file__).resolve().parent.parent
LINE_HEIGHT = 16
INTRO = (
    "An experimental collection of Pure Data externals and abstractions for "
    "computer music research, algorithmic composition, sound synthesis, "
    "real-time audio processing, and musical interaction."
)


def add_text(lines, x, y, text, width):
    for line in wrap(" ".join(text.split()), width=width, break_long_words=False,
                     break_on_hyphens=False):
        lines.append(f"#X text {x} {y} {escape_pd(line)};")
        y += LINE_HEIGHT
    return y


def render_readme(objects, categories, help_patches):
    grouped = {category: [] for category in categories}
    for name, metadata in sorted(objects.items()):
        category = metadata.get("category")
        if category not in grouped:
            raise ValueError(f"{name} has no category defined in categories.json ({category!r})")
        grouped[category].append((name, metadata))

    lines = [
        "#N canvas 0 0 780 960 10;",
        "#X declare -path src/docs -path build/xlab -lib xlab;",
    ]
    y = add_text(lines, 20, 16, "pd-xlab object reference", 100)
    y = add_text(lines, 20, y + 8, INTRO, 100)
    y = add_text(lines, 20, y + 8, "Add [declare -lib xlab] to your patch to use the library.", 100)
    y = add_text(lines, 20, y + 8, "Open a category and click the bang beside an object to open its help patch.", 100) + 12
    next_row = y

    for index, (category, metadata) in enumerate(sorted(categories.items())):
        description = metadata["description"]
        title = category.replace("-", " ").capitalize()
        subpatch = escape_pd(category)
        x = 20 + (index % 2) * 380

        lines.append(f"#N canvas 0 0 700 620 {subpatch} 0;")
        detail_y = add_text(lines, 20, 16, title, 92)
        detail_y = add_text(lines, 20, detail_y + 4, description, 92) + 12
        for name, obj in grouped[category]:
            matches = help_patches.get(name)
            if not matches:
                raise ValueError(f"Missing help patch for {name}")
            source_dir = matches[0].parent.relative_to(ROOT).as_posix()
            inputs = len(obj.get("inlets", []))
            outputs = len(obj.get("outlets", []))
            summary = escape_pd(obj.get("description", ""))
            args = f"{escape_pd(name)} {inputs} {outputs} {escape_pd(source_dir)} {summary}".rstrip()
            lines.append(f"#X obj 20 {detail_y} x.docs.object {args};")
            detail_y += 43
        lines.append(f"#X restore {x} {y} pd {subpatch};")

        bottom = add_text(lines, x, y + 22, description, 49)
        next_row = max(next_row, bottom + 12)
        if index % 2 == 1:
            y = next_row

    return "\n".join(lines) + "\n"


def main():
    docs = ROOT / "src" / "docs"
    objects = json.loads((docs / "objects.json").read_text(encoding="utf-8"))
    categories = json.loads((docs / "categories.json").read_text(encoding="utf-8"))
    readme = render_readme(objects, categories, existing_help_patches(ROOT))
    (ROOT / "README.deken.pd").write_text(readme, encoding="utf-8")


if __name__ == "__main__":
    main()
