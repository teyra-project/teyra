"""Check local Markdown and HTML links against the Git index, including on case-insensitive hosts."""

from html import unescape
from pathlib import Path
import posixpath
import re
import subprocess
import sys
from urllib.parse import unquote, urlsplit


ROOT = Path(__file__).resolve().parents[2]
LINK = re.compile(r"""(?:\]\(\s*<?([^>\s)]+)|\b(?:src|href)=["']([^"']+)["'])""")
FENCE = re.compile(r"^\s*(`{3,}|~{3,})")


def targets(text):
    fence = ""
    for number, line in enumerate(text.splitlines(), 1):
        marker = FENCE.match(line)
        if marker:
            if not fence:
                fence = marker[1]
            elif marker[1].startswith(fence):
                fence = ""
            continue
        if fence:
            continue
        for match in LINK.finditer(re.sub(r"`[^`]*`", "", line)):
            ref = unescape(match[1] or match[2])
            url = urlsplit(ref)
            if url.scheme or url.netloc or not url.path:
                continue
            yield number, unquote(url.path)


def check():
    entries = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT).decode().split("\0")
    files = {entry for entry in entries if entry}
    folders = {parent.as_posix() for filename in files for parent in Path(filename).parents}
    known = files | folders
    links = 0
    errors = 0
    for name in sorted(files):
        if not name.lower().endswith(".md"):
            continue
        for number, href in targets((ROOT / name).read_text(encoding="utf-8")):
            links += 1
            target = posixpath.normpath(posixpath.join(posixpath.dirname(name), href))
            if target not in known:
                print(f"{name}:{number}: missing tracked link {href}", file=sys.stderr)
                errors += 1
    print(f"Local links checked: {links}, missing: {errors}")
    return int(errors > 0)


if __name__ == "__main__":
    sys.exit(check())
