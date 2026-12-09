import sys
from pathlib import Path
from urllib.request import Request, urlopen


DDDD_URL = "https://raw.githubusercontent.com/charlesneimog/pd-dddd/refs/heads/main/dddd.lua"


def refresh_dddd(destination):
    request = Request(DDDD_URL, headers={"Cache-Control": "no-cache"})
    with urlopen(request, timeout=30) as response:
        source = response.read().replace(b"\r\n", b"\n")

    if not source:
        raise SystemExit("The upstream dddd.lua is empty")
    if destination.is_file() and destination.read_bytes() == source:
        return

    temporary = destination.with_suffix(".lua.tmp")
    temporary.write_bytes(source)
    temporary.replace(destination)


if __name__ == "__main__":
    refresh_dddd(Path(sys.argv[1]))
