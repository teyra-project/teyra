"""Check the counted array loop hint, its exclusions and ordered traps."""

from pathlib import Path
import subprocess
import sys
import tempfile


def program(body, call, bound="count"):
    return f"""import {{ print }} from "std/io";

fn keep(n: i64): i64 => n;

fn run(data: &i64[], count: int): i64 {{
    let total: i64 = 0;
    let index: u64 = 1;
    for (let i = 0; i < {bound}; i += 1) {{
        {body}
    }}
    return total;
}}

fn main() {{
    print(run({call}));
}}
"""


def emit(cli, root, text, expected):
    (root / "main.te").write_text(text)
    subprocess.run([cli, "emit-ir", "main.te", "-o", "test.ll"], cwd=root,
                   check=True, timeout=90)
    ir = (root / "test.ll").read_text()
    if expected:
        assert '!4 = distinct !{!4, !{!"llvm.loop.unroll.count", i32 4}}' in ir
        assert "call void @vr_fail(i32 3)" in ir
        assert "call void @vr_fail(i32 1)" in ir
    assert ir.count(", !llvm.loop !4") == int(expected), body_summary(text)


def body_summary(text):
    return text[text.index("for ("):text.index("return total;")]


def run(cli, root, *, expected=None, trap=None):
    subprocess.run([cli, "build", "main.te", "--prod", "-o", "probe"],
                   cwd=root, check=True, timeout=180)
    result = subprocess.run([root / "probe"], cwd=root, text=True, capture_output=True,
                            timeout=30)
    if trap:
        assert result.returncode == 70 and trap in result.stderr, result
    else:
        assert result.returncode == 0 and int(result.stdout) == expected, result


def check(cli, root):
    values = [-1, 2, 3, 7, 8, 11, 12, 17]
    sample = "[i64(-1), 2, 3, 7, 8, 11, 12, 17], 43"
    body = "index = (index * u64(7) + u64(5)) % u64(8); total += data[int(index)];"
    emit(cli, root, program(body, sample), True)
    total = 0
    pos = 1
    for _ in range(43):
        pos = (pos * 7 + 5) % 8
        total += values[pos]
    run(cli, root, expected=total)

    cursor = "index = (index + 3) % 8; "
    add = "total += data[int(index)];"
    calculate = cursor + "total += i64(data[int(index)] + 1);"
    emit(cli, root, program(calculate, sample, "data.length"), True)
    run(cli, root, expected=sum(values) + len(values))
    # Positions 3, 7, 15 must be visited in order. In case two the second
    # add overflows before the third read could fail its bounds check.
    trap_body = "index = index * 2 + 1; " + add
    cases = [
        ("[i64(0), 0, 0, 4, 0, 0, 0, 2], 4", "index out of bounds"),
        ("[i64(0), 0, 0, 9223372036854775807, 0, 0, 0, 1], 4", "integer overflow"),
    ]
    for args, message in cases:
        emit(cli, root, program(trap_body, args), True)
        run(cli, root, trap=message)

    for excluded in [
        "total += data[i];",
        "total += data[int(data[i])];",
        "index = u64(i); " + add,
        cursor + "total += data[i];",
        cursor + "total += keep(data[int(index)]);",
        cursor + "if i > 1 { continue; } " + add,
        cursor + add * 3,
        cursor + add + "total += keep(total);",
        cursor + add + "total += " + " + ".join(["data[i]"] * 12) + ";",
    ]:
        emit(cli, root, program(excluded, "[i64(7)], 1"), False)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(sys.argv[1]).resolve(strict=True), Path(folder))
    print("checked array loop hints, exclusions and traps")
