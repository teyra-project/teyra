#!/usr/bin/env python3
"""Regenerate the named-reference table in std/html/entities.te.

The table comes from Python's standard-library HTML entity data
(``html.entities.html5``), which is the HTML Standard list of named character
references. Only names with a terminating semicolon are emitted. The module
itself has no Python or vendor dependency; this tool only keeps the checked-in
table reproducible.

Usage:
    python3 tools/generate_html_entities.py [--project DIR] [--check]
"""
from __future__ import annotations

import argparse
import html.entities
import json
import pathlib
import sys

MARKER = "// Generated from html.entities.html5"


def render_table() -> str:
    pairs = sorted(
        (name[:-1], value)
        for name, value in html.entities.html5.items()
        if name.endswith(";")
    )
    names = [name for name, _ in pairs]
    if len(names) != len(set(names)):
        raise SystemExit("duplicate HTML entity names")
    lines = [
        MARKER + ": names with a terminating semicolon,",
        "// sorted by UTF-16 code unit order. Values are HTML Standard replacement text.",
        "const _ENTITY_NAMES: string[] = [",
    ]
    lines.extend("    " + json.dumps(name, ensure_ascii=False) + "," for name in names)
    lines.append("];")
    lines.append("const _ENTITY_VALUES: string[] = [")
    lines.extend(
        "    " + json.dumps(value, ensure_ascii=False) + ","
        for _, value in pairs
    )
    lines.append("];")
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--project", default=".")
    parser.add_argument("--check", action="store_true")
    options = parser.parse_args()
    path = pathlib.Path(options.project) / "std" / "html" / "entities.te"
    text = path.read_text(encoding="utf-8")
    marker_at = text.find(MARKER)
    if marker_at < 0:
        print(f"{path}: missing table marker", file=sys.stderr)
        return 1
    expected = text[:marker_at] + render_table()
    if options.check:
        if text != expected:
            print(f"{path}: named-reference table is stale", file=sys.stderr)
            return 1
        print(f"{path}: named-reference table is current")
        return 0
    path.write_text(expected, encoding="utf-8")
    count = sum(1 for name in html.entities.html5 if name.endswith(";"))
    print(f"{path}: wrote {count} named references")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
