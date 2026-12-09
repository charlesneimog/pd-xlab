#!/usr/bin/env python3

import json
from pathlib import Path

SOURCE = Path("./src/docs/objects.json")
OUTPUT = Path("./build/xlab")


# ─────────────────────────────────────
def convert_type(value):
    types = {
        "signal": "signals",
        "signal/float": "float/signals",
        "float/signal": "float/signals",
    }

    return types.get(value, value)


# ─────────────────────────────────────
def convert_ports(ports):
    result = []

    for port in ports:
        result.append(
            {
                "messages": [
                    {
                        "type": convert_type(port.get("type", "anything")),
                        "description": port.get("description", ""),
                    }
                ],
                "repeat": port.get("repeat", False),
            }
        )

    return result


# ─────────────────────────────────────
def convert_arguments(arguments):
    result = []

    for arg in arguments:
        entry = {
            "type": convert_type(arg.get("type", "anything")),
            "description": arg.get("description", ""),
        }

        if "default" in arg:
            entry["default"] = str(arg["default"])

        result.append(entry)

    return result


# ─────────────────────────────────────
def convert_methods(methods, inlets):
    for name, method in methods.items():
        inlet = method.get("inlet", 1) - 1

        arguments = [arg.get("type", "anything") for arg in method.get("arguments", [])]

        signature = " ".join([name] + arguments)

        message = {"type": signature, "description": method.get("description", "")}

        if 0 <= inlet < len(inlets):
            inlets[inlet]["messages"].append(message)


# ─────────────────────────────────────
def convert_body(data):
    sections = []

    if data.get("description"):
        sections.append(data["description"])

    notes = data.get("technical_notes", [])

    if notes:
        sections.append("Technical notes:\n" + "\n".join(map(str, notes)))

    references = data.get("references", [])

    if references:
        lines = []

        for ref in references:
            if isinstance(ref, str):
                lines.append(ref)

            elif isinstance(ref, dict):
                authors = ref.get("authors", "")
                year = ref.get("year", "")
                description = ref.get("description", "")

                parts = []

                if authors:
                    parts.append(authors)

                if year:
                    parts.append(f"({year})")

                if description:
                    parts.append(description)

                lines.append(" ".join(parts))

            else:
                lines.append(str(ref))

        sections.append("References:\n" + "\n".join(lines))

    seealso = data.get("seealso", [])

    if seealso:
        sections.append("See also: " + ", ".join(map(str, seealso)))

    return "\n\n".join(sections)


# ─────────────────────────────────────
def convert_object(name, data):
    inlets = convert_ports(data.get("inlets", []))
    outlets = convert_ports(data.get("outlets", []))
    convert_methods(data.get("methods", {}), inlets)
    category = data.get("category", "uncategorized")
    category = category.replace("-", " ").title()
    return {
        "title": [name],
        "description": data.get("description", ""),
        "origin": "xlab",
        "categories": [category],
        "inlets": inlets,
        "outlets": outlets,
        "arguments": convert_arguments(data.get("arguments", [])),
        "flags": data.get("flags", []),
        "methods": [],
        "body": convert_body(data),
    }


# ─────────────────────────────────────
def main():
    OUTPUT.mkdir(parents=True, exist_ok=True)

    with SOURCE.open("r", encoding="utf-8") as file:
        objects = json.load(file)

    for name, data in objects.items():
        documentation = convert_object(name, data)
        destination = OUTPUT / f"{name}.json"

        with destination.open("w", encoding="utf-8") as file:
            json.dump(documentation, file, indent=2, ensure_ascii=False)
            file.write("\n")
        print(f"[xlab] Generated {destination}")
    print(f"[xlab] Generated {len(objects)} documentation files.")


# ─────────────────────────────────────
if __name__ == "__main__":
    main()
