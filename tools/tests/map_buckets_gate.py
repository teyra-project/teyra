"""Verify hosted Map bucket initialization and developer SDK overrides."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


PROGRAM = """import { Map } from "std/maps";

fn main(): int {
    let values = Map<int, int>.makeBy(_ => u64(7), (a, b) => a == b);
    values.set(17, 23);
    return (values.get(17) ?? 0) == 23 ? 0 : 1;
}
"""


def check(cli, root):
    sdk = root / "std"
    shutil.copytree(Path(__file__).resolve().parents[2] / "std", sdk,
                    ignore=shutil.ignore_patterns(".teyra"))
    env = {key: value for key, value in os.environ.items() if not key.startswith("TEYRA_")}
    env.update(TEYRA_STD_SOURCE_DIR=str(sdk), TEYRA_SDK_CACHE="off",
               TEYRA_BUILD_WORKER="0", TEYRA_CACHE="0")
    symbol = b"std/maps:_empty@specialization:".hex()
    for name, module, function, condition in [
        ("bundled", None, None, None),
        ("map", "maps", "_empty", "capacity == 8"),
        ("reserve", "collections", "reserve", "capacity == 8"),
        ("push", "collections", "push", "self.length == 5"),
    ]:
        folder = root / name
        folder.mkdir()
        (folder / "main.te").write_text(PROGRAM)
        if module:
            path = sdk / module / "index.te"
            original = path.read_text()
            declaration = re.search(r"\bfn " + function + r"[(<]", original)
            assert declaration, function
            location = original.index("{", declaration.end()) + 1
            marker = f"custom-{name}"
            hook = f' if {condition} {{ panic("{marker}"); }} '
            path.write_text(original[:location] + hook + original[location:])
        subprocess.run([cli, "emit-ir", "main.te", "-o", "test.ll"], check=True,
                       cwd=folder, env=env, timeout=90)
        ir = (folder / "test.ll").read_text()
        bodies = re.findall(r"^define [^\n]*" + symbol + r"[^\n]*\n([\s\S]*?)^\}", ir, re.M)
        assert len(bodies) == 1, name
        body = bodies[0]
        assert ("call void @llvm.memset.p0.i64" in body) == (module is None), name
        if not module:
            assert "call void @vr_stack_check()" in body
            assert "call void @vr_fail(i32 4)" in body
            assert "call ptr @vr_arr_new(ptr null, i64 %length, i64 8," in body
        subprocess.run([cli, "build", "main.te", "--prod", "-o", "probe"],
                       check=True, cwd=folder, env=env, timeout=180)
        result = subprocess.run([folder / "probe"], cwd=folder, env=env, text=True,
                                capture_output=True, timeout=30)
        if module:
            assert result.returncode != 0 and marker in result.stderr, (name, result)
            path.write_text(original)
        else:
            assert result.returncode == 0, result


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(sys.argv[1]).resolve(strict=True), Path(folder))
    print("checked map bucket allocation and SDK overrides")
