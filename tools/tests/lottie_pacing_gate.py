#!/usr/bin/env python3
"""Exercise the SDK's real frame sources against deterministic 64-bit host callbacks."""

from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
HOSTS = ROOT / "tools/tests/lottie"
PACING = ROOT / "std/media/lottie/pacing"


def adapter(os_name, library):
    # Keep callback bodies, ownership and native signatures intact. Only change
    # the outer platform guard and resolve native imports in the test library.
    source = (PACING / f"{os_name}.te").read_text()
    guard = f'@cfg(os == "{os_name}")'
    assert source.count(guard) == 1
    source = source.replace(guard, '@cfg(arch == "aarch64" || arch == "x86_64")')
    if os_name == "windows":
        source = source.replace('import { monotonicNanos } from "std/time";',
            'import native fn _clock(): u64 from "clock" as "test_clock";\n'
            '    fn monotonicNanos(): u64 => unsafe _clock();')

    def redirect(match):
        return f'{match[1]} from "{library}" as "host{match[2]}";'

    source, imported = re.subn(
        r'(import native fn (\w+)\([^\n]+?) from "[^"]+" as "[^"]+";',
        redirect, source)
    assert imported == source.count("import native fn ")
    checks = (HOSTS / f"{os_name}.inc").read_text()
    return source + "\n" + checks.replace('from "host"', f'from "{library}"')


def run(compiler, folder):
    tests = []
    for name in ("windows", "android", "ios", "linux"):
        library = folder / f"host-{name}.dylib"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-dynamiclib",
                        str(HOSTS / f"{name}.c"), "-o", str(library)], check=True)
        path = folder / f"{name}_test.te"
        path.write_text(adapter(name, library))
        tests.append(path)
    subprocess.run([compiler, "test", *tests, "--memory-check", "--jobs", "1"],
                   cwd=folder, check=True, timeout=180)


if __name__ == "__main__":
    with TemporaryDirectory(prefix="teyra-frame-hosts-") as directory:
        run(Path(sys.argv[1]).resolve(), Path(directory).resolve())
