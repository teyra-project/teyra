"""Compare each folded 64-bit remainder with a dynamic divisor and Python."""

from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile


WIDTHS = range(22, 64)


def cases(ty):
    rng = random.Random(7391)
    low = -(1 << 63) if ty == "i64" else 0
    high = low + (1 << 64) - 1
    values = [low, low + 1, 0, 1, high - 1, high]
    values += [rng.randint(low, high) for _ in range(256)]
    arms = []
    checksum = 0
    for width in WIDTHS:
        mask = (1 << width) - 1
        arms.append(f"    if k == {width} {{ return x % {mask}; }}")
        for x in values:
            residue = abs(x) % mask
            checksum ^= -residue if x < 0 else residue

    branches = "\n".join(arms)
    source = f"""
fn folded{ty}(x: {ty}, k: int): {ty} {{
{branches}
    panic("unexpected width");
}}

fn verify{ty}(): {ty} {{
    const values: {ty}[] = {values};
    let checksum = {ty}(0);
    for (let k = 22; k < 64; k += 1) {{
        const divisor = {ty}((u64(1) << k) - 1);
        for (let i = 0; i < values.length; i += 1) {{
            const x = values[i];
            const actual = folded{ty}(x, k);
            if actual != x % divisor {{ panic("remainder mismatch"); }}
            checksum = checksum ^ actual;
        }}
    }}
    return checksum;
}}
"""
    return source, checksum


def check(cli, root):
    signed, left = cases("i64")
    unsigned, right = cases("u64")
    main = """
fn countNegative(divisor: i64): int {
    let value = i64(-17);
    let ordinary = value;
    let count = 0;
    for (let i = 0; i < 13; i += 1) {
        value = (value * 31 + i64(i)) % 2147483647;
        ordinary = (ordinary * 31 + i64(i)) % divisor;
        if value != ordinary { panic("loop-carried remainder mismatch"); }
        if value < 0 { count += 1; }
    }
    return count;
}

fn main() {
    print(verifyi64());
    print(verifyu64());
    print(countNegative(2147483647));
}
"""
    path = root / "main.te"
    path.write_text('import { print } from "std/io";\n' + signed + unsigned + main)
    subprocess.run([cli, "emit-ir", path, "-o", "test.ll"], cwd=root, check=True, timeout=90)
    ir = (root / "test.ll").read_text()
    for width in WIDTHS:
        mask = (1 << width) - 1
        expected = 2 if width > 32 else 4
        assert len(re.findall(rf" = and i64 %\w+, {mask}\b", ir)) >= expected, width
    selected = re.search(r"(%\w+) = select i1 %\w+, i32 1, i32 0", ir)
    assert selected and re.search(
        rf"@llvm.sadd.with.overflow.i32\(i32 %\w+, i32 {selected[1]}\)", ir)
    subprocess.run([cli, "build", path, "--prod", "--memory-check", "-o", "probe"],
                   cwd=root, check=True, timeout=180)
    output = subprocess.check_output([root / "probe"], cwd=root, text=True, timeout=30)
    assert list(map(int, output.split())) == [left, right, 13], output
    print(f"Checked all {len(WIDTHS)} widths with signed and unsigned inputs")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        check(Path(sys.argv[1]).resolve(strict=True), Path(directory))
