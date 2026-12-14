#!/usr/bin/env python3
"""Generate the xlab README using real Pd objects and measured Pd-Lua GUI sizes."""

import argparse
import concurrent.futures
import json
import math
import re
import shutil
import subprocess
import tempfile
from pathlib import Path
from textwrap import wrap

ROOT = Path(__file__).resolve().parent.parent
CHAR_WIDTH = 6
LINE_HEIGHT = 20
ROW_GAP = 12
DESCRIPTION_WIDTH = 68
ARRAY_A = "$0-readme-a"
ARRAY_B = "$0-readme-b"

README_WIDTH = 780
HEADER_WIDTH = README_WIDTH - 40

# Constructor arguments checked against the actual xlab sources.
CREATION_ARGS = {
    "x.array.append": [ARRAY_A],
    "x.array.rotate": [ARRAY_A],
    "x.array.sum": [ARRAY_A, 16],
    "x.gui.granulator": [ARRAY_A, 48000],
    "x.ambisonics~": [2],
    "x.divergence.kl": [ARRAY_A, ARRAY_B],
    "x.divergence.renyi": [ARRAY_A, ARRAY_B],
    "x.record.infinite~": [ARRAY_A],
    "vb.freezer~": [ARRAY_A],
    "x.docs.header": ["x.array.sum"],
    "x.docs.inlets": ["x.array.sum"],
    "x.docs.outlets": ["x.array.sum"],
    "x.docs.methods": ["x.array.sum"],
    "x.docs.references": ["x.array.sum"],
    "x.docs.technical": ["x.array.sum"],
    "x.docs.object": ["x.array.sum"],
    "x.docs.status": ["experimental"],
}

# These signal variants are registered by the primary compiled external.
ALIASES = {
    "x.euclidean~": "x.euclidean",
    "x.divergence.kl~": "x.divergence.kl",
    "x.divergence.renyi~": "x.divergence.renyi",
}

# x.autofit registers canvas methods, not an object constructor.
LIBRARY_ONLY = {
    "x.autofit": "Library only: loaded automatically by xlab.",
}

# Used only with --no-check. The default checks the actual Pd installation.
KNOWN_MISSING_TARGETS = {
    "x.array.append": "x.array.append",
    "x.divergence.renyi": "x.divergence.renyi",
    "x.divergence.renyi~": "x.divergence.renyi",
    "x.unmask.multichannel~": "x.unmask.multichannel~",
    "vb.freezer~": "vb.freezer~",
}
HELP_ONLY = {"x.cut", "x.transposer~", "x.gain~"}

# Measure the first set_size() from the actual initialize() method.
# This is not a Pd session: clocks, receives, and audio are never started.
# The only files the measured GUI code can read are its documentation JSON
# and the explicitly allowed Lua modules.
LUA_PROBE = r"""
local filename, name, src, argument_text = arg[1], arg[2], arg[3], arg[4]
local docs = src .. "/docs"
local args = assert(load("return " .. argument_text, "arguments", "t", {}))()
local classes = {}
local STOP = {}
local width, height
local env = {}

for _, key in ipairs({
    "assert", "error", "ipairs", "pairs", "next", "pcall", "xpcall",
    "select", "tonumber", "tostring", "type", "rawequal", "rawget",
    "rawset", "setmetatable", "getmetatable", "math", "string", "table",
    "utf8", "coroutine", "_VERSION"
}) do
    env[key] = _G[key]
end

env._G = env
env.unpack = table.unpack
env.SIGNAL = 1
env.DATA = 0
env.os = { clock = function() return 0 end }
env.debug = {
    getinfo = function() return debug.getinfo(2, "S") end,
    getmetatable = getmetatable,
}
env.io = {
    open = function(path, mode)
        if path == docs .. "/objects.json" and (mode == nil or mode == "r" or mode == "rb") then
            return io.open(path, mode or "r")
        end
        return nil, "file access denied during GUI measurement"
    end,
}

local module_paths = {
    dkjson = docs .. "/dkjson.lua",
    xlab_doc = docs .. "/xlab_doc.lua",
    xlab_theme = src .. "/gui/xlab_theme.lua",
}
local modules = {}
env.require = function(module)
    if modules[module] then return modules[module] end
    if module == "debug" then return env.debug end
    if module == "bhack" or module == "dddd" then return {} end
    local path = module_paths[module]
    if not path then
        error("unsupported measurement dependency: " .. module)
    end
    local result = assert(loadfile(path, "t", env))()
    modules[module] = result or true
    return modules[module]
end

local function inert()
    local obj = {}
    function obj:register() return self end
    function obj:delay() end
    function obj:destruct() end
    function obj:sync() return self end
    function obj:length() return 48000 end
    function obj:get() return 0 end
    return obj
end

env.pd = {
    Class = {
        new = function()
            local class = {}
            function class:register(class_name)
                classes[class_name] = self
                return self
            end
            return class
        end,
    },
    Clock = {new = inert},
    Receive = {new = inert},
    Table = {new = inert},
    post = function() end,
    send = function() end,
}

local ok, err = pcall(function()
    assert(loadfile(filename, "t", env))()
    local class = assert(classes[name], "class not registered: " .. name)
    local instance = setmetatable({}, {__index = class})
    function instance:set_size(w, h)
        width, height = w, h
        error(STOP, 0)
    end
    function instance:error(message) error(message, 0) end
    function instance:repaint() end
    instance._canvaspath = docs .. "/"
    instance._loadpath = docs .. "/"
    assert(instance.initialize, "missing initialize")
    instance:initialize(name, args)
end)

if not ok and err == STOP and type(width) == "number" and type(height) == "number"
    and width > 0 and height > 0 and width < math.huge and height < math.huge then
    print("XLAB_SIZE", math.ceil(width), math.ceil(height))
else
    io.stderr:write("GUI measurement failed: ", tostring(err), "\n")
    os.exit(1)
end
"""


def pd_atom(value):
    # Pd file-level escaping, including dollar-local array names.
    s = str(value)
    return (s.replace("\\", "\\\\").replace(" ", "\\ ")
            .replace(";", "\\;").replace(",", "\\,").replace("$", "\\$"))


def add_text(lines, x, y, text, width):
    for line in wrap(
        " ".join(str(text).split()), width=width,
        break_long_words=True, break_on_hyphens=False,
    ):
        # Standalone punctuation atoms prevent Pd displaying a literal backslash.
        comment = " ".join(
            pd_atom(word)
            for word in line.replace(",", " , ").replace(";", " ; ").split()
        )
        lines.append(f"#X text {x} {y} {comment};")
        lines.append(f"#X f {max(width, len(comment))};")
        y += LINE_HEIGHT * (1 + line.count(";"))
    return y


def registered_lua(root):
    result = {}
    for file in sorted((root / "src").rglob("*.pd_lua")):
        source = file.read_text(encoding="utf-8", errors="replace")
        names = re.findall(r'[:.]\s*register\s*\(\s*["\']([^"\']+)["\']', source)
        for name in names:
            # Only class registration at top level; receive names do not count.
            if re.search(r'pd\.Class\s*:\s*new\s*\(\s*\)\s*:\s*register\s*\(\s*["\']'
                         + re.escape(name) + r'["\']', source):
                result[name] = (file, source)
    return result


def creation_args(name, metadata):
    return metadata.get("readme", {}).get("args", CREATION_ARGS.get(name, []))


def object_text(name, args):
    return " ".join(pd_atom(value) for value in [name, *args])


def lua_size(lua, probe_file, source, name, args, src, timeout):
    # JSON string literals with UTF-8 are also valid Lua string literals.
    arguments = "{" + ",".join(json.dumps(a, ensure_ascii=False) for a in args) + "}"
    result = subprocess.run(
        [lua, str(probe_file), str(source), name, str(src), arguments],
        capture_output=True, text=True, timeout=timeout,
    )
    match = re.search(r"^XLAB_SIZE\s+(\d+)\s+(\d+)\s*$", result.stdout, re.M)
    if result.returncode or not match:
        raise ValueError((result.stderr or result.stdout).strip() or "No set_size() value")
    return int(match[1]), int(match[2])


def measure(name, metadata, args, lua_sources, lua, probe_file, src, timeout):
    settings = metadata.get("readme", {})
    item = lua_sources.get(name)
    if item and re.search(r":set_size\s*\(|:paint\s*\(|doc\.initialize\s*\(", item[1]):
        if "width" in settings and "height" in settings:
            return settings["width"], settings["height"]
        if lua is None:
            raise ValueError("Install Lua or pass --lua to measure Pd-Lua GUIs")
        width, height = lua_size(lua, probe_file, item[0], name, args, src, timeout)
    else:
        width = max(3, len(" ".join(map(str, [name, *args])))) * CHAR_WIDTH + 4
        height = 18
    return (
        max(1, math.ceil(settings.get("width", width))),
        max(1, math.ceil(settings.get("height", height))),
    )


def array_lines():
    return [
        f"#X obj 20 20 array define {pd_atom(ARRAY_A)} 48000;",
        f"#X obj 20 48 array define {pd_atom(ARRAY_B)} 48000;",
    ]


def declare_lines(root, libdir, aliases=()):
    try:
        libpath = libdir.relative_to(root).as_posix()
    except ValueError:
        libpath = libdir.as_posix()
    return [
        f"#X declare -path src/docs -path {pd_atom(libpath)};",
        "#X declare -lib xlab;",
        *(f"#X declare -lib {pd_atom(alias)};" for alias in sorted(set(aliases))),
    ]


def config_lines(x, y):
    # Create the declaration and data before any objects that use them.
    # Ordinary Pd subpatches share the parent patch's $0.
    return [
        "#N canvas 0 0 380 140 config 0;",
        "#X obj 20 20 declare -lib xlab;",
        "#N canvas 0 0 380 120 readme-data 0;",
        *array_lines(),
        "#X restore 20 55 pd readme-data;",
        f"#X restore {x} {y} pd config;",
    ]


ERROR = re.compile(
    r"couldn.t create|bad arguments|maximum object loading depth|"
    r"^error:|no array defined|table name is required|object name required|"
    r"wrong number of args|could not create|can.t load library|cannot load library|couldn.t load library",
    re.I,
)


def pd_probe(pd, root, libdir, name, args, timeout, baseline=()):
    """Create exactly one native object in a separate, audio-disabled Pd."""
    lines = [
        "#N canvas 0 0 700 620 10;",
        *declare_lines(root, libdir, [ALIASES[name]] if name in ALIASES else []),
        *config_lines(20, 20),
    ]
    if name:
        lines.append(f"#X obj 20 88 {object_text(name, args)};")
    with tempfile.NamedTemporaryFile(
        mode="w", suffix=".pd", prefix=".xlab-readme-", dir=root,
        encoding="utf-8", delete=False,
    ) as handle:
        path = Path(handle.name)
        handle.write("\n".join(lines) + "\n")
    try:
        result = subprocess.run(
            [pd, "-noprefs", "-nogui", "-stderr", "-batch", "-noaudio", "-nomidi",
             "-path", str(libdir), "-path", str(root / "src" / "docs"),
             "-open", str(path), "-send", "pd quit"],
            capture_output=True, text=True, timeout=timeout, cwd=root,
        )
    except subprocess.TimeoutExpired:
        return f"Pd timed out after {timeout}s"
    finally:
        path.unlink(missing_ok=True)

    messages = (result.stdout + "\n" + result.stderr).splitlines()
    problems = [line.strip() for line in messages
                if ERROR.search(line.strip()) and line.strip() not in baseline]
    if problems:
        return " | ".join(dict.fromkeys(problems))[:360]
    if result.returncode:
        return f"Pd exited with status {result.returncode}"
    return ""


def binary_exists(libdir, name):
    endings = (".pd_linux", ".pd_darwin", ".dll", ".so", ".dylib",
               ".l_amd64", ".l_arm64", ".m_amd64", ".m_arm64")
    return any(p.is_file() and any(p.name == name + ext for ext in endings)
               for p in libdir.rglob(name + ".*"))


def inspect_object(name, data, lua_sources, lua, probe_file, root, libdir,
                   pd, timeout, no_check):
    args = creation_args(name, data)
    reason = LIBRARY_ONLY.get(name, "")
    if not reason and no_check:
        if name in HELP_ONLY:
            reason = "Only a help patch was found; no current implementation."
        elif name in KNOWN_MISSING_TARGETS and not binary_exists(libdir, KNOWN_MISSING_TARGETS[name]):
            reason = "External has not been built."
    if not reason and pd:
        reason = pd_probe(pd, root, libdir, name, args, timeout)
    if reason:
        return name, args, (max(22, len(name) * CHAR_WIDTH + 4), 18), reason

    try:
        size = measure(name, data, args, lua_sources, lua, probe_file,
                       root / "src", timeout)
    except (ValueError, OSError, subprocess.TimeoutExpired) as error:
        reason = f"Cannot measure GUI: {error}"
        size = (max(22, len(name) * CHAR_WIDTH + 4), 18)
    return name, args, size, reason


def render_readme(objects, categories, inspected, root, libdir, lua_names, header_size):
    grouped = {category: [] for category in categories}
    for name, metadata in sorted(objects.items()):
        category = metadata.get("category")
        if category not in grouped:
            raise ValueError(f"{name}: invalid category {category!r}")
        grouped[category].append((name, metadata))

    aliases = [ALIASES[name] for name, (_, _, reason) in inspected.items()
               if name in ALIASES and not reason]

    header_width, header_height = header_size
    lines = [
        f"#N canvas 0 0 {max(README_WIDTH, header_width + 40)} 960 10;",
        *declare_lines(root, libdir, aliases),
    ]

    # Keep the config first in creation order, even though it is visually
    # below the README header.
    y = 16 + header_height
    lines.extend(config_lines(20, y + 8))
    lines.append(f"#X obj 20 16 x.docs.readme {HEADER_WIDTH};")
    y += 44
    next_row = y

    for index, (category, metadata) in enumerate(sorted(categories.items())):
        entries = grouped[category]
        description = metadata["description"]
        title = metadata.get("title", category.replace("-", " ").capitalize())
        subpatch = pd_atom(category)
        x = 20 + (index % 2) * 380

        widest = max((inspected[name][1][0] for name, _ in entries), default=0)
        description_x = max(220, 20 + widest + 24)
        canvas_width = max(700, description_x + DESCRIPTION_WIDTH * CHAR_WIDTH + 30)
        body = []
        detail_y = add_text(body, 20, 16, title, 100)
        detail_y = add_text(body, 20, detail_y + 4, description, 100) + 16

        for name, obj in entries:
            args, (width, height), reason = inspected[name]
            if reason:
                bottom_left = add_text(body, 20, detail_y, name, max(3, len(name)))
                description_text = obj.get("description", "")
                if name in LIBRARY_ONLY:
                    description_text += " " + LIBRARY_ONLY[name]
                else:
                    description_text += " [Unavailable in this build.]"
            else:
                text = object_text(name, args)
                body.append(f"#X obj 20 {detail_y} {text};")
                if len(text) > 60 and name not in lua_names:
                    body.append(f"#X f {len(text)};")
                bottom_left = detail_y + height
                description_text = obj.get("description", "")
            bottom_right = add_text(body, description_x, detail_y,
                                    description_text, DESCRIPTION_WIDTH)
            detail_y = max(bottom_left, bottom_right, detail_y + height) + ROW_GAP

        lines.append(f"#N canvas 0 0 {canvas_width} {min(900, max(300, detail_y + 20))} {subpatch} 0;")
        lines.extend(body)
        lines.append(f"#X restore {x} {y} pd {subpatch};")
        bottom = add_text(lines, x, y + 24, description, 49)
        next_row = max(next_row, bottom + 16)
        if index % 2 == 1:
            y = next_row
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--lib-dir", type=Path, help="Built xlab directory; default ROOT/build/xlab")
    parser.add_argument("--pd", help="Pd executable; default: pd on PATH")
    parser.add_argument("--lua", help="Lua interpreter; default: Lua 5.5/5.4/5.3, lua or texlua")
    parser.add_argument("--no-check", action="store_true",
                        help="Skip actual Pd constructor checks (less reliable)")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--timeout", type=int, default=20)
    args = parser.parse_args()
    root = args.root.resolve()
    libdir = (args.lib_dir or root / "build" / "xlab").resolve()
    src = root / "src"
    docs = src / "docs"
    objects = json.loads((docs / "objects.json").read_text(encoding="utf-8"))
    categories = json.loads((docs / "categories.json").read_text(encoding="utf-8"))
    lua_sources = registered_lua(root)
    header_source = lua_sources.get("x.docs.readme")
    if not header_source:
        parser.error("Place x.docs.readme.pd_lua in src/docs before generating the README.")

    lua = args.lua or next((p for n in ("lua5.5", "lua", "lua5.4", "lua5.3", "texlua")
                           if (p := shutil.which(n))), None)
    if not lua:
        parser.error("Lua interpreter required to measure Pd-Lua GUIs. Pass --lua /path/to/lua.")
    pd = None if args.no_check else (args.pd or shutil.which("pd"))
    if not pd and not args.no_check:
        parser.error("Pd executable not found. Pass --pd /path/to/pd or explicitly use --no-check.")

    if pd:
        baseline = pd_probe(pd, root, libdir, None, [], args.timeout)
        if baseline:
            parser.error(f"Cannot load the base xlab patch: {baseline}")
    else:
        print("WARNING: Native constructors are not being verified.")

    inspected = {}
    with tempfile.TemporaryDirectory(prefix="xlab-lua-size-") as directory:
        probe_file = Path(directory) / "measure.lua"
        probe_file.write_text(LUA_PROBE, encoding="utf-8")
        try:
            header_size = lua_size(lua, probe_file, header_source[0],
                                   "x.docs.readme", [HEADER_WIDTH], src, args.timeout)
        except (ValueError, OSError, subprocess.TimeoutExpired) as error:
            parser.error(f"Cannot measure x.docs.readme: {error}")
        if pd:
            reason = pd_probe(pd, root, libdir, "x.docs.readme",
                              [HEADER_WIDTH], args.timeout)
            if reason:
                parser.error(f"Cannot create x.docs.readme: {reason}")
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
            futures = [
                pool.submit(inspect_object, name, obj, lua_sources, lua, probe_file,
                            root, libdir, pd, args.timeout, args.no_check)
                for name, obj in objects.items()
            ]
            for future in concurrent.futures.as_completed(futures):
                name, atoms, size, reason = future.result()
                inspected[name] = (atoms, size, reason)
                if reason:
                    print(f"SKIP {name}: {reason}")
                elif name in lua_sources and re.search(r":set_size\s*\(|:paint\s*\(|doc\.initialize\s*\(", lua_sources[name][1]):
                    print(f"GUI {name}: {size[0]} x {size[1]}")

    result = render_readme(objects, categories, inspected, root, libdir, set(lua_sources), header_size)
    destination = root / "README.deken.pd"
    destination.write_text(result, encoding="utf-8")
    skipped = sum(bool(reason) for _, _, reason in inspected.values())
    print(f"Generated {destination}: {len(inspected) - skipped} native objects, {skipped} comments.")


if __name__ == "__main__":
    main()
