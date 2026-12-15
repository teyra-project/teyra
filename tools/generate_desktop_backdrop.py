"""Rebuild SDL's private fragment shader from one Vulkan GLSL source.

Run after editing native/ui/desktop/backdrop.frag. Requires glslc, spirv-val
and spirv-cross on the maintainer's machine. Applications need none of them.
"""
import base64
from pathlib import Path
import subprocess
import tempfile
import textwrap


def encoded(path):
    code = base64.b64encode(path.read_bytes()).decode("ascii")
    return " +\n        ".join('"' + s + '"' for s in textwrap.wrap(code, 96))


source = Path(__file__).resolve().parents[1] / "native/ui/desktop/backdrop.frag"
with tempfile.TemporaryDirectory() as tmp:
    spirv = Path(tmp) / "backdrop.spv"
    metal = Path(tmp) / "backdrop.msl"
    hlsl = Path(tmp) / "backdrop.hlsl"
    subprocess.run(["glslc", "-O", str(source), "-o", str(spirv)], check=True)
    subprocess.run(["spirv-val", str(spirv)], check=True)
    for output, flags in [(metal, ["--msl", "--msl-version", "20100"]), (hlsl, ["--hlsl", "--shader-model", "51"])]:
        subprocess.run(["spirv-cross", str(spirv), *flags, "--output", str(output)], check=True)
    if b"fragment main0_out main0(" not in metal.read_bytes() or b" main(" not in hlsl.read_bytes():
        raise ValueError("unexpected shader entry point")
    source.with_name("backdrop_shader.te").write_text(f"""// Generated from backdrop.frag by tools/generate_desktop_backdrop.py.
import {{ decodeBase64 }} from "std/encoding";

export fn spirv(): Result<u8[], string> => decodeBase64(
        {encoded(spirv)}
);

@cfg(os == "macos") {{
    export fn metal(): Result<u8[], string> => decodeBase64(
        {encoded(metal)}
    );
}}

@cfg(os == "windows") {{
    export fn hlsl(): Result<u8[], string> => decodeBase64(
        {encoded(hlsl)}
    );
}}
""", encoding="ascii")
