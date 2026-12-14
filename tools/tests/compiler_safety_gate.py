"""End-to-end checks of Teyra diagnostics, native stack limits and slot lifetimes."""

from pathlib import Path
import subprocess
import sys
import tempfile

from ios_stack_gate import nested, paths


RESULT = 'fn save(): Result<int, string> => Err("not saved");\n'
ASYNC = 'async fn save(): int => 1;\n'


def program(body, prefix=""):
    return prefix + "fn main(): int { " + body + " }\n"


def invoke(command, directory, status=0, diagnostic=None):
    result = subprocess.run(command, cwd=directory, timeout=180, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    assert result.returncode == status, (command, result.returncode, result.stdout)
    if diagnostic:
        assert diagnostic in result.stdout, (command, diagnostic, result.stdout)
    return result.stdout


def source(root, name, text):
    folder = root / name
    folder.mkdir()
    (folder / "main.te").write_text(text)
    return folder


def diagnostics(cli, root):
    invalid = {
        "divide": ("division by zero", program("return 10 / 0;")),
        "compound": ("division by zero", program("let v = 7; const z = 2 - 2; v /= z; return v;")),
        "compound_shift": ("shift count out of range", program("let v = 7; v >>= 32; return v;")),
        "global": ("integer overflow", program("return 0;", "const unused: i8 = 127 + 1;\n")),
        "negative": ("index must be nonnegative", program("const xs = [1, 2]; return xs[-1];")),
        "remainder": ("division by zero", program("const z = 4 - 4; return 42 % z;")),
        "overflow": ("integer overflow", program("return 2147483647 + 1;")),
        "narrow": ("integer overflow", program("const n: u8 = (250 + 5) + 1; return int(n);")),
        "subtract": ("integer overflow", program("return -2147483648 - 1;")),
        "multiply": ("integer overflow", program("return 65536 * 65536;")),
        "shift": ("shift count out of range", program("return 1 << 32;")),
        "bounds": ("outside its length", program("const xs = [1, 2]; return xs[3];")),
        "index_expr": ("outside its length", program("const xs = [1, 2]; const i = 1; return xs[i + 1];")),
        "ignored": ("unused Result", program("save(); return 0;", RESULT)),
        "deferred": ("unused Result", program("defer save(); return 0;", RESULT)),
        "deferred_block": ("unused Result", program("defer { save(); } return 0;", RESULT)),
        "future": ("unused Future", program("save(); return 0;", ASYNC)),
        "await_result": ("unused Result", "async " + RESULT + "async fn main(): int { await save(); return 0; }"),
    }
    for name, (message, text) in invalid.items():
        folder = source(root, name, text)
        invoke([cli, "check", "main.te"], folder, 1, message)
        assert not (folder / "dist").exists()
        if name in ("bounds", "future", "ignored"):
            invoke([cli, "build", "main.te", "--dev", "-o", "unsafe"], folder, 1, message)
            assert not (folder / "unsafe").exists()
    for name, text in {
        "explicit": program("const _ = save(); const _ = save(); return 0;", RESULT),
        "deferred_discard": program("defer { const _ = save(); } return 0;", RESULT),
        "discard_future": program("const _ = save(); return 0;", ASYNC),
        "awaited": ASYNC + "async fn main(): int { return (await save()) - 1; }",
        "handled": program("return match save() { Ok(n) => n, Err(_) => 0 };", RESULT),
        "float": "fn ratio(): float => 10.0 / 0.0; fn main(): int => 0;",
        "mutated": program("let xs = [1]; xs.push(2); return xs[1] - 2;"),
    }.items():
        folder = source(root, name, text)
        invoke([cli, "check", "main.te"], folder)
    print("static diagnostics and permitted alternatives passed", flush=True)


def runtime(cli, root):
    for name, (message, text) in {
        "recursion": ("thread stack limit reached",
                      program("return f(1000000);", "fn f(n: int): int { if n == 0 { return 0; } return f(n - 1) + 1; }\n")),
        "dynamic": ("division by zero", program("return div(0);", "fn div(x: int): int => 10 / x;\n")),
        "dynamic_overflow": ("integer overflow", program("return inc(2147483647);", "fn inc(x: int): int => x + 1;\n")),
        "dynamic_index": ("index out of bounds", program("return at(2);", "fn at(i: int): int { const xs = [1, 2]; return xs[i]; }\n")),
    }.items():
        folder = source(root, name, text)
        invoke([cli, "build", "main.te", "-o", "probe"], folder)
        invoke([str(folder / "probe")], folder, 70, message)
    print("runtime bounds, arithmetic and recursion passed", flush=True)


def worker_stack(cli, root):
    if sys.platform not in ("darwin", "linux"):
        return
    # Run the library on a real, smaller worker stack. A main-thread-only
    # bound would let the worker run off the stack before diagnosing it.
    folder = source(root, "worker", (
        "export native fn descend(n: i32): i32 { "
        "if n == 0 { return 0; } return descend(n - 1) + 1; }\n"
    ))
    library = "worker.dylib" if sys.platform == "darwin" else "worker.so"
    invoke([cli, "build", "main.te", "--lib", "-o", library], folder)
    probe = """import ctypes
import sys
import threading
threading.stack_size(512 * 1024)
lib = ctypes.CDLL(sys.argv[1])
lib.descend.argtypes = [ctypes.c_int32]
lib.descend.restype = ctypes.c_int32
depth = int(sys.argv[2])
results = []
thread = threading.Thread(target=lambda: results.append(lib.descend(depth)))
thread.start()
thread.join()
assert results == [depth]
"""
    command = [sys.executable, "-c", probe, str(folder / library)]
    invoke([*command, "16"], folder)
    invoke([*command, "1000000"], folder, 70, "thread stack limit reached")
    print("512 KiB worker stack guard passed", flush=True)


def stack(cli, root):
    for name, text in paths():
        folder = source(root, "host-" + name, text)
        invoke([cli, "build", "main.te", "--lib", "-o", "probe.dylib"], folder, 1, "call path")
        assert not (folder / "probe.dylib").exists()
    # More than 64 KiB of contiguous scratch storage, reused in a loop.
    text = nested(150, 1).replace("export native ", "")
    text += program("for (let i = 0; i < 3; i += 1) { if layer0(0) != 150 { return 1; } } return 0;")
    folder = source(root, "heap", text)
    invoke([cli, "build", "main.te", "--memory-check", "-o", "probe"], folder)
    ir = next(folder.rglob("program.ll")).read_text()
    assert "call ptr @vr_temp_alloc(" in ir
    assert "call void @vr_temp_free(" in ir
    invoke([str(folder / "probe")], folder)
    # A suspended coroutine must retain its entry allocations until destroy.
    async_text = nested(150, 1).replace("export native fn layer0", "async fn layer0")
    async_text += "async fn main(): int { const n = await layer0(0); return int(n) - 150; }\n"
    child = source(root, "async-heap", async_text)
    invoke([cli, "run", "main.te", "--memory-check"], child)
    ir = next(child.rglob("program.ll")).read_text()
    assert "call ptr @vr_temp_alloc(" in ir and "call void @vr_temp_free(" in ir
    print("native stack graph and heap-backed scratch passed", flush=True)


if __name__ == "__main__":
    compiler = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory() as temp:
        for test in (diagnostics, runtime, worker_stack, stack):
            test(compiler, Path(temp))
