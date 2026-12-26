#!/usr/bin/env python3
"""Check both Rive artboard ownership modes and all partial import failures."""
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

TEST = '''
import { Pointer } from "std/ffi";
import { clone } from "std/memory";
import { openRiveRuntime, riveProviderStatus } from "std/media/rive";
import { expect } from "std/testing";
import native fn _factory(): Pointer from "host" as "host_factory";
import native fn _renderer(): Pointer from "host" as "host_renderer";
import native fn _complete(): int from "host" as "host_complete";

test "shared Rive scene lifetime and partial import cleanup" {
    const factory = unsafe _factory();
    const renderer = unsafe _renderer();
    const status = riveProviderStatus();
    expect(status.available).toBeTrue();
    let data: u8[] = [82, 73, 86, 69, 7, 0, 1, 0, 1];
    for (let i = 1; i <= 3; i += 1) {
        data[8] = u8(i);
        expect(unsafe openRiveRuntime(&data, 9, factory.address())).toBeErr();
    }
    data[8] = u8(4);
    let scene = (unsafe openRiveRuntime(&data, 9, factory.address()))?;
    let alias = clone(scene);
    data[0] = u8(0);
    expect(scene.artboardCount()?).toBe(2);
    expect(scene.advance(f32(0.5))?).toBeTrue();
    expect(alias.advance(f32(-1.0))).toBeErr();
    expect(alias.draw(0)).toBeErr();
    alias.draw(renderer.address())?;
    scene.close()?;
    expect(alias.artboardCount()).toBeErr();
    expect(alias.advance(f32(0.5))).toBeErr();
    expect(alias.draw(renderer.address())).toBeErr();
    alias.close()?;
    expect(unsafe _complete()).toBe(1);
}
'''


def check(compiler, folder, borrowed):
    name = "borrowed" if borrowed else "owned"
    library = folder / f"lib{name}.dylib"
    source = Path(__file__).resolve().with_name("rive_host.c")
    flags = ["-DBORROW_ARTBOARD"] if borrowed else []
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-dynamiclib", *flags,
                    str(source), "-o", str(library)], check=True)
    path = folder / f"{name}_test.te"
    path.write_text(TEST.replace('from "host"', f'from "{library}"'))
    subprocess.run([compiler, "test", path, "--memory-check", "--jobs", "1"],
                   cwd=folder, check=True, timeout=90,
                   env=dict(os.environ, TEYRA_RIVE_LIBRARY=str(library)))


if __name__ == "__main__":
    with TemporaryDirectory(prefix="teyra-rive-") as directory:
        for mode in (False, True):
            check(Path(sys.argv[1]).resolve(), Path(directory).resolve(), mode)
