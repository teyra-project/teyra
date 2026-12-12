"""Build real arm64 iOS code with Xcode and check the backend's machine frames."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


IMPORT = 'import { Column, Node, Text } from "std/ui";\n'


def branches(count):
    arms = "".join(
        f'    if choice == {i} {{ return <Column><Text value="row {i}" /></Column>; }}\n'
        for i in range(count)
    )
    return f"""
fn page{count}(choice: i32): Node {{
{arms}    return <Text value="default" />;
}}

export native fn sample{count}(choice: i32): i32 {{
    const row = page{count}(choice);
    return match &row {{ Node.Column(value) => i32(value.children.length), _ => i32(0) }};
}}
"""


def nested(width, depth):
    children = "\n".join(f'        <Text value="child {i}" />' for i in range(width))
    source = IMPORT
    for layer in range(depth):
        export = "export native " if layer == depth - 1 else ""
        call = f"layer{layer - 1}(choice)" if layer else "choice"
        source += f"""{export}fn layer{layer}(choice: i32): i32 {{
    const row = <Column>
{children}
    </Column>;
    const result = {call};
    return match &row {{ Node.Column(value) => result + i32(value.children.length), _ => i32(0) }};
}}
"""
    return source


def compile_case(cli, root, name, source, flags=(), fail=None):
    folder = root / name
    folder.mkdir()
    (folder / "probe.te").write_text(source)
    dest = folder / "probe.dylib"
    result = subprocess.run(
        [cli, "build", "probe.te", "--lib", *flags, "--target", "aarch64-apple-ios15.0", "-o", dest],
        cwd=folder, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=180,
    )
    if fail:
        assert result.returncode and fail in result.stdout, result.stdout
        assert "probe.te:" in result.stdout and "layer0" in result.stdout, result.stdout
        assert not dest.exists(), "unsafe library was published"
        return
    assert result.returncode == 0 and dest.is_file(), result.stdout
    reports = list(folder.rglob("program.su"))
    assert len(reports) == 1, reports
    report = reports[0]
    ir = report.with_suffix(".ll").read_text()
    # The module also includes foreign entry stubs and callback adapters.
    # Check every Teyra body from the fixture and every outlined return.
    definitions = re.findall(r"^define .*?@vf_([0-9a-f]+)([^\n]+)", ir, re.M)
    checked = 0
    for encoded, suffix in definitions:
        if b"probe.te:" in bytes.fromhex(encoded) or suffix.startswith(".return."):
            assert '"probe-stack"="__chkstk_darwin"' in suffix, suffix
            checked += 1
    assert checked >= 7 + 8 + 32, checked
    sizes = {}
    for line in report.read_text().splitlines():
        match = re.search(r":vf_([a-f0-9]+)([^\t]*)\t(\d+)\tstatic$", line)
        if match:
            function = bytes.fromhex(match[1]).decode().split("@specialization")[0].split(":")[-1]
            sizes[function + match[2]] = int(match[3])

    # A single straight-line construction has no branches to outline.
    # Optimized arm64 aggregate spills used to need over 220 KiB here.
    assert 0 < sizes["layer0"] < 96 * 1024, (name, sizes["layer0"])
    peaks = []
    for count in (1, 8, 32):
        page = f"page{count}"
        sample = f"sample{count}"
        # LLVM can inline the parent. Always include the exported caller
        # and one live helper, never infer a zero peak from a missing symbol.
        assert sample in sizes, (name, sample)
        helpers = [size for key, size in sizes.items() if key.startswith(page + ".return.")]
        if count > 1:
            assert len(helpers) >= count, (name, page, helpers)
        peaks.append(sizes[sample] + sizes.get(page, 0) + max(helpers, default=0))
    print(name, "sample + page + heaviest branch", peaks, "one wide row", sizes["layer0"])
    assert max(peaks) < 32768 and peaks[2] <= peaks[1] + 2048, peaks
    return sizes["layer0"]


if __name__ == "__main__":
    compiler = Path(sys.argv[1]).resolve()
    sdk = ["xcrun", "--sdk", "iphoneos"]
    os.environ["SDKROOT"] = subprocess.check_output(sdk + ["--show-sdk-path"], text=True).strip()
    os.environ["TEYRA_CLANG"] = subprocess.check_output(sdk + ["--find", "clang"], text=True).strip()
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        program = nested(40, 1) + "".join(branches(n) for n in (1, 8, 32))
        for profile in ("default", "dev", "prod"):
            args = () if profile == "default" else ("--" + profile,)
            row_size = compile_case(compiler, directory, profile, program, args)
            if profile == "default":
                # Account for changes in Node's layout. The estimated local
                # storage fits, but backend spills should exceed 256 KiB.
                width = 40 * 280000 // row_size
                compile_case(compiler, directory, "frame", nested(width, 1), fail="after code generation")
            compile_case(compiler, directory, "wide-" + profile, nested(300, 1), args, "local storage before LLVM")
        compile_case(compiler, directory, "chain", nested(48, 9), fail="iOS direct call path")
