"""Check fast hosted lowering, guarded calls and per-partition machine reports."""

from pathlib import Path
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile


SOURCE = """
import { fromCodeUnits, indexOf, slice } from "std/text";
import { beginNoAllocations, endNoAllocations } from "std/testing";

fn smallLeaf(n: int): int => n + 1;
fn normalCall(n: int): int => smallLeaf(n);
fn callback(f: fn(int): int, n: int): int => f(n);
fn recursive(n: int): int {
    if n < 1 { return 1; }
    return recursive(n - 1) + 1;
}

fn emptySlice(s: &string, start: int): int => slice(s, start, 1).length;

fn main(): int {
    if normalCall(1) != 2 || callback(smallLeaf, 2) != 3 || recursive(4) != 5 { return 1; }
    const text = "аб🙂аб";
    if text.length != 6 || indexOf(text, "аб", -5) != 0 { return 2; }
    if indexOf(text, "аб", 1) != 4 || indexOf(text, "аб", 5) != -1 { return 3; }
    if indexOf(text, "", 90) != 6 || indexOf("", "", -1) != 0 { return 4; }
    if indexOf("", "x", 0) != -1 || indexOf(text, "🙂", 0) != 2 { return 5; }
    if indexOf("aaaab", "aab", 0) != 2 || indexOf("ab", "abc", 0) != -1 { return 6; }
    if slice(text, -4, -2) != "🙂" || slice(text, -99, 90) != text { return 7; }
    if slice(text, 3, 1) != "" || slice("", 0, 0) != "" || slice(text, 6, 7) != "" { return 8; }
    const units: u16[] = [55357, 0, 56898, 0, 55357];
    const raw = fromCodeUnits(units);
    if indexOf(raw, slice(raw, 0, 1), 1) != 4 || indexOf(raw, slice(raw, 1, 3), 0) != 1 { return 9; }
    if slice(text, 2, 3) != slice(raw, 0, 1) || slice(text, 3, 4) != slice(raw, 2, 3) { return 10; }
    // Warm the string header cache before checking for a new payload.
    let size = emptySlice(text, 3);
    beginNoAllocations();
    for (let i = 0; i < 64; i += 1) {
        size += emptySlice(text, i + 1);
    }
    endNoAllocations();
    if size != 0 { return 11; }
    return 0;
}
"""


def run(cwd, *cmd, status=0):
    result = subprocess.run(cmd, cwd=cwd, text=True, timeout=240, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, env={**os.environ, "TEYRA_BUILD_PROGRESS": "plain"})
    assert result.returncode == status, (cmd, result.returncode, result.stdout[-3000:])
    return result.stdout


def runtime_ownership(_cli, root):
    if sys.platform not in ("darwin", "linux"):
        return
    source = Path(__file__).with_name("runtime_ownership.c").resolve()
    flags = ["-pthread", "-ldl", "-lm"] if sys.platform == "linux" else []
    run(root, "clang", "-std=c11", "-O2", source, *flags, "-o", "ownership")
    run(root, root / "ownership")
    print("checked literal sharing, deep copies and loader capacity", flush=True)


def wide_resource_exits(cli, root):
    # Exercise the slot entry, tagged payload and element entry with a live
    # shared handle. Every exit must drain its queue exactly once.
    fields = "\n".join(f"    text{i}: string;" for i in range(24))
    values = ", ".join(f'text{i}: "field{i}"' for i in range(24))
    exits = "\n".join(f"    if path == {i} {{ return watcher; }}" for i in range(12))
    source = """
import { share, downgrade, isAlive } from "std/mem/shared";

struct Payload {
    owner: Shared<int>;
    FIELDS
}

enum Wrap { Empty, Data(Payload) }

fn release(path: int): Weak<int> {
    const handle = share(path + 42);
    const watcher = downgrade(handle);
    const payload = new Payload { owner: handle, VALUES };
    const tagged = Wrap.Data(payload);
    const batch = [tagged, Wrap.Empty];
    if batch.length != 2 || !isAlive(&watcher) { panic("early drop"); }
    EXITS
    return watcher;
}

fn main(): int {
    for (let i = 0; i < 13; i += 1) {
        const watcher = release(i);
        if isAlive(&watcher) { return 1; }
    }
    return 0;
}
""".replace("FIELDS", fields).replace("VALUES", values).replace("EXITS", exits)
    (root / "main.te").write_text(source, encoding="utf-8")
    run(root, cli, "run", "main.te", "--memory-check")
    ir = next(root.rglob("program.ll")).read_text()
    assert len(re.findall(r"call void @vobj_drop_[a-f0-9]+_slot\(ptr ", ir)) >= 12
    assert re.search(r"call void @vobj_drop_[a-f0-9]+_slot_in\(ptr %payload, ptr %ctx\)", ir)
    assert re.search(r"call void @vobj_drop_[a-f0-9]+_slot_in\(ptr %slot, ptr %ctx\)", ir)
    run(root, cli, "build", "main.te", "--dev", "--memory-check", "-o", "wide")
    run(root, root / "wide")
    print("checked wide resource cleanup on all exits and through nested payloads", flush=True)


def byte_transfers(cli, root):
    source = """
import { bytes, free, fromAddress, nullPointer, readBytes as unpack } from "std/ffi";
import { loadU8, offset } from "std/raw";
import { readBytes, writeBytes } from "std/fs";

fn exercise(): Result<int, string> {
    const nil = nullPointer();
    if (unsafe unpack(nil, 0))?.length != 0 { return Ok(11); }
    match unsafe unpack(nil, 1) { Err(_) => {}, Ok(_) => { return Ok(12); } }
    match unsafe unpack(nil, -1) { Err(_) => {}, Ok(_) => { return Ok(13); } }
    const lengths = [0, 1, 255, 4095, 4096, 4097, 65535, 65536, 65537];
    for (let i = 0; i < lengths.length; i += 1) {
        const size = lengths[i];
        let data: u8[] = [];
        for (let j = 0; j < size; j += 1) { data.push(u8((j * 251) % 256)); }
        const packed = bytes(data);
        const address = packed.address();
        if unsafe loadU8(unsafe offset(packed, i64(size))) != 0 { return Ok(14); }
        const copied = (unsafe unpack(packed, size))?;
        unsafe free(unsafe fromAddress(address));
        if copied.length != size { return Ok(15); }
        writeBytes("transfer.bin", copied)?;
        const restored = readBytes("transfer.bin")?;
        if restored.length != size { return Ok(16); }
        for (let j = 0; j < size; j += 1) {
            if data[j] != restored[j] || data[j] != copied[j] { return Ok(17); }
        }
    }
    return Ok(0);
}

fn main(): int => match exercise() { Ok(code) => code, Err(_) => 18 };
"""
    (root / "main.te").write_text(source, encoding="utf-8")
    run(root, cli, "run", "main.te", "--memory-check")
    assert (root / "transfer.bin").read_bytes() == bytes(i * 251 % 256 for i in range(65537))
    ir = next(root.rglob("program.ll")).read_text()
    assert "call void @vr_ffi_read_bytes(" in ir
    assert "call void @vr_ffi_pack_bytes(" in ir


def guarded_calls(cli, root):
    (root / "main.te").write_text(SOURCE, encoding="utf-8")
    run(root, cli, "run", "main.te", "--memory-check")
    ir = next(root.rglob("program.ll")).read_text()
    guards = {}
    for symbol, body in re.findall(r"^define [^\n]*?@vf_([a-f0-9]+)\([^\n]*\n(.*?)^}", ir, re.M | re.S):
        name = bytes.fromhex(symbol).decode().split("@specialization:")[0].split(":")[-1]
        if name in ("smallLeaf", "normalCall", "recursive", "callback"):
            guards[name] = "call void @vr_stack_check()" in body
    assert guards == {"smallLeaf": False, "normalCall": True, "callback": True, "recursive": True}, guards
    print("checked arithmetic, direct, recursive and indirect calls and UTF-16 ranges", flush=True)


def module_type_scopes(cli, root):
    (root / "values.te").write_text("export fn identity<T>(v: T): T => v;\n")
    program = """
import { identity as id } from "./values";
struct First<T> { value: T; }
struct Second<T> { value: T; }
fn First<T>.make(v: T): Self {
    const wrapped: Self = new First<T> { value: id<T>(v) };
    return wrapped;
}
fn Second<T>.make(v: T): Self {
    const wrapped: Self = new Second<T> { value: id<T>(v) };
    return wrapped;
}
fn forward<T>(v: T): T => id<T>(v);
fn main(): int {
    const a = First<int>.make(7);
    const b = Second<string>.make("ok");
    if forward<string>(b.value) != "ok" { return 1; }
    return forward<int>(a.value) - 7;
}
"""
    path = root / "main.te"
    path.write_text(program)
    run(root, cli, "run", path, "--memory-check")
    for name in ("Self", "T"):
        path.write_text(program + f"fn unrelated(): int => id<{name}>(1);\n")
        diagnostic = run(root, cli, "check", path, status=1)
        assert name in diagnostic, diagnostic
    print("checked imported callees, generic scopes and Self isolation", flush=True)


def slice_overflow(cli, root):
    (root / "main.te").write_text('import { slice } from "std/text";\n'
                                  'fn cut(index: int): int => slice("abc", index, 3).length;\n'
                                  'fn main(): int => cut(-2147483648);\n')
    run(root, cli, "build", "main.te", "-o", "cut")
    assert "integer overflow" in run(root, root / "cut", status=70)
    print("checked negative slice overflow", flush=True)


def termination_scopes(cli, root):
    # Body-local termination facts survive nested calls and specializations,
    # but an exit from a lambda is never an exit from its caller.
    path = root / "main.te"
    path.write_text("""
fn getOrExit<T>(present: bool, value: T): T {
    if present { return value; }
    panic("absent");
}
fn caller(flag: bool): int {
    const pick = (v: int): int => {
        if v < 0 { panic("negative"); }
        return getOrExit<int>(true, v);
    };
    if !flag { panic("unexpected"); }
    return pick(42);
}
fn main(): int {
    if getOrExit<string>(true, "text") != "text" { return 1; }
    return caller(true) - 42;
}
""", encoding="utf-8")
    run(root, cli, "run", path, "--memory-check")
    path.write_text("""
fn incomplete(flag: bool): int {
    const fail = (): int => { panic("inside lambda"); };
    if flag { return fail(); }
}
fn main(): int => incomplete(false);
""", encoding="utf-8")
    assert "must return a value on every path" in run(root, cli, "check", path, status=1)
    print("checked termination in generic functions and nested bodies", flush=True)


def memory_checked_test(cli, root):
    if sys.platform not in ("darwin", "linux"):
        return
    from ios_stack_gate import nested

    # A large aggregate switches desktop tests to the split development
    # backend. Instrument the whole program first, including the exit hook.
    # Reusing aggregate temporaries lets 60 children fit below the 16 KiB
    # split threshold. Reach it with a wider tree, keeping the guard intact.
    program = nested(100, 1).replace("export native fn", "fn")
    program = 'import { expect, beginNoAllocations, endNoAllocations } from "std/testing";\n' + program
    program += """
test "wide tree" { expect(layer0(0)).toBe(i32(100)); }
test "allocation guard" {
    beginNoAllocations();
    const n = layer0(0);
    endNoAllocations();
    expect(n).toBe(i32(100));
}
"""
    (root / "wide_test.te").write_text(program, encoding="utf-8")
    log = run(root, cli, "test", "wide_test.te", "--memory-check", "--timeout", "120", status=1)
    assert "allocation in a no-allocation region" in log and "wide tree" in log, log
    units = list(root.rglob("unit_part-*.ll"))
    assert len(units) > 1 and all(file.with_suffix(".su").stat().st_size for file in units), log
    assert any("call void @vr_memory_check_shutdown()" in p.read_text() for p in root.rglob("unit_*.ll"))
    print("checked instrumentation before splitting a storage-heavy test", flush=True)


def checked_guards(helper, disassembler, root):
    # Repeated checks from inlined calls test the same fixed machine frame.
    # Preserve separate entries, dynamic allocas, stack changes and recursion.
    source = root / "guards.ll"
    source.write_text("""target triple = "arm64-apple-macosx14.0.0"
declare void @vr_stack_check()
declare void @consume(ptr)
declare void @save() returns_twice

define void @fixed(i1 %cond) {
entry:
  call void @vr_stack_check()
  br i1 %cond, label %work, label %exit
work:
  call void @vr_stack_check()
  call void @fixed(i1 false)
  br label %exit
exit:
  ret void
}

define void @dynamic(i64 %n) {
entry:
  call void @vr_stack_check()
  %p = alloca i8, i64 %n
  call void @vr_stack_check()
  call void @consume(ptr %p)
  ret void
}

define void @continuation() {
entry:
  call void @vr_stack_check()
  call void @save()
  call void @vr_stack_check()
  ret void
}

define void @branches(i1 %cond) {
entry:
  br i1 %cond, label %a, label %b
a:
  call void @vr_stack_check()
  ret void
b:
  call void @vr_stack_check()
  ret void
}
""")
    for mode in ("weighted", "weighted-checked"):
        prefix = str(root / mode) + "-"
        run(root, helper, mode, source, prefix, "2")
        ir = "\n".join(run(root, disassembler, prefix + str(i), "-o", "-") for i in range(2))
        counts = {fn: body.count("call void @vr_stack_check()")
                  for fn, body in re.findall(r"^define [^\n]*?@(\w+)\([^\n]*\n(.*?)^}", ir, re.S | re.M)}
        assert counts == dict(fixed=1 if mode == "weighted-checked" else 2, dynamic=2, continuation=2, branches=2), counts
        assert "call void @fixed(i1 false)" in ir
    print("checked post-inline stack guards", flush=True)


def compact_threshold(helper, llvm, root):
    # Each defined function has exactly 1024 instructions except for the
    # one-instruction adjustment in the final body. No DIFile grouping,
    # inlining or differing basic block counts can mask the width estimate.
    root.mkdir()
    probe = root / "target.c"
    target = root / "target.bc"
    probe.write_text("void __teyra_release_target(void) {}\n")
    run(root, llvm / "clang", "-x", "c", "-c", "-O0", "-g0", "-emit-llvm", probe, "-o", target)

    def layout(parts, below, wide):
        kind = "[65536 x i8]" if wide else "i8"
        ir = [f"@slot = external global {kind}\ndeclare void @touch()\n"]
        for index in range(64):
            calls = 1023 - int(index == 1) - int(index == 63 and below)
            ir.append(f"define void @body{index}() {{\n")
            ir.append("  call void @touch()\n" * calls)
            if index == 1:
                ir.append(f"  store {kind} zeroinitializer, ptr @slot\n")
            ir.append("  ret void\n}\n")
        source = root / "input.ll"
        source.write_text("".join(ir))
        prefix = root / f"part-{parts}-{int(below)}-{int(wide)}-"
        run(root, helper, "thin-checked-compact", source, prefix, str(parts), target)
        files = sorted(root.glob(prefix.name + "*.o"))
        assert len(files) == parts
        assignment = {}
        instructions = 0
        for part, path in enumerate(files):
            assert path.with_suffix(".o.thinlto.bc").stat().st_size
            text = run(root, llvm / "llvm-dis", path, "-o", "-")
            instructions += text.count("call void @touch()") + text.count("  store ") + text.count("  ret void")
            for index in re.findall(r"(?m)^define [^@\n]*@body(\d+)\(", text):
                assert int(index) not in assignment
                assignment[int(index)] = part
        assert instructions == 65536 - int(below)
        assert set(assignment) == set(range(64)) and set(assignment.values()) == set(range(parts))
        return assignment

    assert layout(2, True, False) == layout(2, True, True)
    assert layout(2, False, False) != layout(2, False, True)
    assert layout(4, False, False) == layout(4, False, True)
    print("checked compact activation per worker and explicit partition counts", flush=True)


def parallel_read(helper, llvm, root):
    if (os.cpu_count() or 1) < 4:
        return
    probe, target = root / "target.c", root / "target.bc"
    probe.write_text("void __teyra_release_target(void) {}\n")
    run(root, llvm / "clang", "-c", "-O0", "-g0", "-emit-llvm", probe, "-o", target)
    source = root / "parallel.ll"
    with source.open("w", encoding="ascii") as stream:
        stream.write("""; Teyra native LLVM module
source_filename = "parallel.te"
%Inner = type { [2 x i32] }
%Outer = type { %Inner, i64 }
@message = private unnamed_addr constant [5 x i8] c"!123@", align 1
@payload = private global { [1 x ptr], i32 } { [1 x ptr] [ptr @message], i32 7 }, align 8
@linked = linkonce_odr constant ptr @payload, align 8
""")
        # Cross the text reader's 64 MiB threshold without a large Python string.
        stream.write('@padding = private constant [67108864 x i8] c"')
        chunk = "x" * (1 << 20)
        for _ in range(64):
            stream.write(chunk)
        stream.write('", align 1\n')
        stream.write("""define linkonce_odr i32 @adjust(%Outer %input) noinline {
entry:
  %value = extractvalue %Outer %input, 0, 0, 0
  %record = load ptr, ptr @linked, align 8
  %data = load ptr, ptr %record, align 8
  %byte = load volatile i8, ptr %data, align 1
  %delta = zext i8 %byte to i32
  %sum = add i32 %value, %delta
  ret i32 %sum
}
""")
        for i in range(64):
            stream.write(f"define internal i32 @step{i}(i32 %x) noinline {{\nentry:\n")
            if i == 1:
                stream.write("  %wide = alloca [32768 x i8], align 8\n")
            # The large-code cutoff is 32K instructions per part. These
            # unused adds are parsed by LLVM and disappear at optimization.
            stream.write("  add i32 %x, 1\n" * 2048)
            stream.write("  %y = add i32 %x, 1\n")
            if i:
                stream.write(f"  %z = call i32 @step{i-1}(i32 %y)\n  ret i32 %z\n")
            else:
                stream.write("  ret i32 %y\n")
            stream.write("}\n")
        stream.write("""define i32 @main() !dbg !4 {
entry:
  %arg = insertvalue %Outer zeroinitializer, i32 9, 0, 0, 0, !dbg !5
  %a = call i32 @adjust(%Outer %arg), !dbg !5
  %b = call i32 @step63(i32 %a), !dbg !5
  %status = sub i32 %b, 106, !dbg !5
  ret i32 %status, !dbg !5
}
!llvm.dbg.cu = !{!0}
!llvm.module.flags = !{!2}
!0 = distinct !DICompileUnit(language: DW_LANG_C, file: !1, producer: "Teyra", isOptimized: false, runtimeVersion: 0, emissionKind: FullDebug)
!1 = !DIFile(filename: "parallel!123@.te", directory: "")
!2 = !{i32 2, !"Debug Info Version", i32 3}
!3 = !DISubroutineType(types: !{null})
!4 = distinct !DISubprogram(name: "main", scope: !1, file: !1, line: 1, type: !3, scopeLine: 1, spFlags: DISPFlagDefinition, unit: !0)
!5 = !DILocation(line: 2, column: 1, scope: !4)
""")

    def check(directory):
        prefix = directory / "part-"
        run(directory, helper, "thin-checked-compact", source, prefix, "4", target)
        owners, objects = {}, []
        for i in range(4):
            bitcode = directory / f"part-{i}.o"
            index = bitcode.with_suffix(".o.thinlto.bc")
            assert index.stat().st_size
            ir = run(directory, llvm / "llvm-dis", bitcode, "-o", "-")
            assert "@llvm.compiler.used" not in ir
            for name in re.findall(r"(?m)^define [^@\n]*@(\w+)\(", ir):
                assert name not in owners, name
                owners[name] = i
            for name in re.findall(r"(?m)^@(message|payload|linked) = (?!external )", ir):
                assert name not in owners, name
                owners[name] = i
            if owners.get("main") == i:
                assert re.search(r"define .*i32 @main\(\).* !dbg !\d+", ir)
                assert "parallel!123@.te" in ir and "!DILocation(line: 2," in ir
            if owners.get("adjust") == i:
                assert re.search(r"define linkonce_odr .*i32 @adjust\(%Outer ", ir)
            if owners.get("linked") == i:
                assert re.search(r"@linked = linkonce_odr .*constant ptr @payload", ir)
            obj = directory / f"part-{i}.native.o"
            run(directory, llvm / "clang", "-x", "ir", "-c", "-O3", "-g",
                f"-fthinlto-index={index}", bitcode, "-o", obj)
            objects.append(obj)
        steps = [owners[f"step{i}"] for i in range(64)]
        assert len(set(steps)) > 1 and "main" in owners and "adjust" in owners
        assert len({owners[name] for name in ("linked", "payload", "message")}) > 1
        run(directory, "clang", *objects, "-o", directory / "probe")
        run(directory, directory / "probe")  # 9 + ASCII '!' + 64 increments = 106
        return owners

    # Only the initial comment changes. Keep the same owners as the whole
    # module reader when both paths use the large-project cost model.
    with tempfile.TemporaryDirectory(dir=root) as directory:
        fast = check(Path(directory))
    with source.open("r+b") as stream:
        stream.write(b"; Other")
    with tempfile.TemporaryDirectory(dir=root) as directory:
        control = check(Path(directory))
    assert fast == control, (fast, control)
    # An orphan debug node must still be parsed and diagnosed.
    with source.open("r+b") as stream:
        stream.write(b"; Teyra")
        stream.seek(0, 2)
        stream.write(b"!123456 = !{!123457}\n")
    error = run(root, helper, "thin-checked-compact", source, root / "bad-", "4", target, status=1)
    assert "123457" in error, error
    print("checked parallel LLVM reading, cross-partition references and fallback", flush=True)


def with_llvm_tools(cli, root):
    # A selfhost generation normally has no sibling LLVM tools. Stage the
    # helper built from this checkout without changing the seed installation.
    if sys.platform != "darwin" or platform.machine() != "arm64":
        return None
    candidates = [cli.parent / "llvm" / "llvm-config"]
    if "TEYRA_SEED" in os.environ:
        candidates.append(Path(os.environ["TEYRA_SEED"]).resolve().parent / "llvm" / "llvm-config")
    if config := shutil.which("llvm-config"):
        candidates.append(Path(config))
    for config in candidates:
        if not config.is_file():
            continue
        tools = root / "tools"
        tools.mkdir()
        (tools / "llvm").symlink_to(run(root, config, "--bindir").strip())
        for name in ("std", "ld64.lld"):
            if (cli.parent / name).exists():
                (tools / name).symlink_to(cli.parent / name)
        shutil.copy2(cli, tools / "teyra")
        run(root, "bash", Path(__file__).resolve().parents[1] / "build_llvm_release.sh",
            tools / "teyra-llvm-release", config)
        return tools / "teyra"
    return None


def dev_partitions(cli, root):
    # Exercise a medium sized program below the old 8192-function threshold.
    # Every generated function is called, so the check also covers relinking.
    root.mkdir()
    count, width = 43, 100
    imports, calls = [], []
    for i in range(count):
        imports.append(f'import {{ block{i} }} from "./m{i}";')
        calls.append(f"    n = block{i}(n);")
        parts = [f"fn add{j}(n: int): int => n + 1;" for j in range(width)]
        parts += [f"export fn block{i}(value: int): int {{", "    let n = value;"]
        parts += [f"    n = add{j}(n);" for j in range(width)]
        (root / f"m{i}.te").write_text("\n".join(parts + ["    return n;", "}", ""]))
    # Keep a value wider than one register live across a coroutine suspension.
    main = imports + ['import { sleep } from "std/tasks";', 'async fn main(): int {',
                      '    let n = 0;'] + calls
    main += ['    const wide = (u128(n) << 70) | u128(31);',
             '    await sleep(0);',
             f'    if (wide >> 70) != u128({count * width}) || (wide & u128(63)) != u128(31) {{ return 1; }}',
             f'    return n - {count * width};', '}', '']
    (root / "main.te").write_text("\n".join(main))
    args = ("build", "main.te", "--dev", "--split-ir", "8", "-o", "probe")
    log = run(root, cli, *args)
    assert "lower dev LLVM" in log and "compile dev objects" in log and "check native stack" in log, log
    assert "retrying with Clang" not in log, log
    run(root, root / "probe")
    reports = list(root.rglob("*.su"))
    assert reports and any(f.stat().st_size for f in reports), log
    assert all(line.endswith("\tstatic") for f in reports for line in f.read_text().splitlines()), log

    # An installed pair may pass a version probe and still reject a pass.
    # The checked driver path must be able to finish the same build.
    fallback = root / "driver"
    tools = fallback / "llvm"
    tools.mkdir(parents=True)
    other = fallback / "teyra"
    shutil.copy2(cli, other)
    for name in ("std", "ld64.lld"):
        if (cli.parent / name).exists():
            (fallback / name).symlink_to(cli.parent / name)
    for tool in ("clang", "opt"):
        body = "#!/bin/sh\n"
        if tool == "opt":
            body += 'if [ "$1" != "--version" ]; then exit 2; fi\n'
        (tools / tool).write_text(body + "exec " + shlex.quote(str(cli.parent / "llvm" / tool)) + ' "$@"\n')
        (tools / tool).chmod(0o755)
    log = run(root, other, *args)
    assert "retrying with Clang" in log and "check native stack" in log, log
    run(root, root / "probe")

    # Also fail after successful lowering. A cached fallback executable or
    # stale per-unit object must not hide a change of companion identity.
    marker = fallback / "selector"
    lowering = fallback / "lowering"
    passes = "-passes=default<O0>,function(sroa,simplifycfg,early-cse,instcombine<max-iterations=8>,simplifycfg,dce)"
    (tools / "opt").write_text(
        '#!/bin/sh\nfor arg in "$@"; do\n  if [ "$arg" = ' + shlex.quote(passes) + ' ]; then touch '
        + shlex.quote(str(lowering)) + '; fi\ndone\nexec ' + shlex.quote(str(cli.parent / "llvm/opt"))
        + ' "$@"\n')
    (tools / "clang").write_text(
        '#!/bin/sh\ncase " $* " in *" -global-isel -mllvm -global-isel-abort=0 "*) touch '
        + shlex.quote(str(marker)) + '; exit 2;; esac\nexec ' + shlex.quote(str(cli.parent / "llvm/clang"))
        + ' "$@"\n')
    log = run(root, other, *args)
    assert lowering.exists() and marker.exists() and "compile dev objects" in log, log
    assert "retrying with Clang" in log and "check native stack" in log, log
    run(root, root / "probe")


def checked_partitions(cli, root):
    cli = with_llvm_tools(cli, root)
    if cli is None:
        print("skipped distributed ThinLTO (requires Apple Silicon and llvm-config)")
        return

    helper = cli.parent / "teyra-llvm-release"
    checked_guards(helper, cli.parent / "llvm" / "llvm-dis", root)
    compact_threshold(helper, cli.parent / "llvm", root / "compact-threshold")
    with tempfile.TemporaryDirectory(dir=root) as directory:
        parallel_read(helper, cli.parent / "llvm", Path(directory))
    dev_partitions(cli, root / "development")

    # Cross the 16 MiB IR threshold without relying on a project or the UI SDK.
    functions = []
    calls = []
    count, steps = 216, 150
    for i in range(count):
        body = "".join(f"    n += {1 + (j + i) % 3};\n" for j in range(steps))
        functions.append(f"fn part{i}(v: int): int {{\n    let n = v;\n" + body + "    return n;\n}\n")
        calls.append(f"    v = part{i}(v);\n")
    source = ("\n".join(functions) + "\nfn main(): int {\n    let v = 0;\n"
              + "".join(calls) + f"    return v - {count * steps * 2};\n}}\n")
    (root / "main.te").write_text(source, encoding="utf-8")
    log = run(root, cli, "build", "main.te", "--prod", "-o", "distributed")
    run(root, root / "distributed")
    assert "optimize and generate ThinLTO machine code" in log and "check native stack" in log, log
    parts = list(root.rglob("unit-*.native.o"))
    assert len(parts) > 1, log
    for part in parts:
        report = part.with_suffix(".su").read_text()
        assert report and all(row.endswith("\tstatic") for row in report.splitlines()), part

    instrumented = 'import { beginNoAllocations, endNoAllocations } from "std/testing";\n' + source
    instrumented = instrumented.replace("    return v - ", """    beginNoAllocations();
    let values: int[] = [];
    values.push(v);
    endNoAllocations();
    return values[0] - """)
    (root / "main.te").write_text(instrumented, encoding="utf-8")
    log = run(root, cli, "build", "main.te", "--prod", "--memory-check", "-o", "instrumented")
    assert "optimize and generate ThinLTO machine code" in log and "check native stack" in log, log
    assert "allocation in a no-allocation region" in run(root, root / "instrumented", status=70)

    # A large debug program keeps the original checked object and symbols,
    # even when aggregate pressure requires measured optimization.
    from ios_stack_gate import nested
    # The optional buffer crosses the 16 KiB retained-storage threshold
    # independently of UI layout. Keep all 36 children live across two
    # calls to stay within the 256 KiB machine frame limit at -Og.
    width = 18
    wide = nested(width, 2).replace("export native fn", "fn")
    wide += """
fn offset(buffer: int[4608] | null, fallback: int): int {
    return match &buffer { row: int[4608] => row[0], null => fallback };
}
"""
    with_tree = source.replace("    let v = 0;", f"    let v = offset(null, int(layer1(0))) - {2 * width};")
    (root / "main.te").write_text(wide + with_tree, encoding="utf-8")
    log = run(root, cli, "build", "main.te", "--memory-check", "-o", "debug-tree")
    assert "optimize and generate ThinLTO machine code" in log and "check native stack" in log, log
    assert (root / "debug-tree.dSYM").is_dir() and any(root.rglob("program.vobj")), log
    run(root, root / "debug-tree")

    # An optional helper failure must fall back to a checked compilation.
    backup = root / "fallback"
    backup.mkdir()
    for name in ("llvm", "ld64.lld", "std"):
        if (cli.parent / name).exists():
            (backup / name).symlink_to(cli.parent / name)
    seed = backup / "teyra"
    shutil.copy2(cli, seed)
    stub = backup / helper.name
    stub.write_text('#!/bin/sh\ncase "$1" in thin-checked*) touch ' + shlex.quote(str(backup / "attempted"))
                    + '; exit 2;; esac\nexec ' + shlex.quote(str(helper)) + ' "$@"\n')
    stub.chmod(0o755)
    (backup / "main.te").write_text(source, encoding="utf-8")
    log = run(backup, seed, "build", "main.te", "--prod", "-o", "recovered")
    assert (backup / "attempted").exists() and "check native stack" in log, log
    assert any(f.stat().st_size for f in backup.rglob("*.su")), log
    run(backup, backup / "recovered")
    print(f"checked {len(parts)} measured ThinLTO partitions and fallback", flush=True)


if __name__ == "__main__":
    compiler = Path(sys.argv[1]).resolve()
    for test in (guarded_calls, runtime_ownership, wide_resource_exits, byte_transfers, module_type_scopes, termination_scopes, slice_overflow,
                 memory_checked_test, checked_partitions):
        with tempfile.TemporaryDirectory() as directory:
            test(compiler, Path(directory))
