"""Build a release LSP with LLVM instrumentation profiles on Apple Silicon."""
import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

from syntax_plugins_test import Editor

ROOT = Path(__file__).resolve().parents[1]
MODEL = """export struct Item { value: int; label: string; }
export fn Item.make(value: int): Item => new Item { value: value, label: "text" };
export fn offset(n: int): int => n + 1;
export fn score(item: &Item): int => offset(item.value);
fn visit<T>(input: T, read: fn(&T): int): int => read(input);
export fn measured(item: Item): int => visit(item, row => row.value);
export fn values(items: &Item[]): int[] => items.map(row => row.value);
"""
ROW = """fn rowINDEX(item: &Item): Node {
    const n = score(item) + INDEX;
    const doubled = [n, n + 1, n * 2].map(x => x * 2);
    let title = item.label;
    if n > 0 { title = title + toString(doubled[0]); }
    return <Column gap={6.0}><Text value={title} /><Text value={item.label} /></Column>;
}
"""


def project(root):
    # All inputs are synthetic. Exercise SDK lookups, inferred calls, closures,
    # references, saved body contracts, JSX imports and member invalidation.
    root.mkdir()
    (root / "model.te").write_text(MODEL)
    common = ('import {Item, score} from "./model";\n'
              'import {Column, Text, Node} from "std/ui";\n'
              'import {toString} from "std/text";\n'
              'import {Map} from "std/maps";\n')
    common += "".join(ROW.replace("INDEX", str(i)) for i in range(10))
    imports = []
    for i in range(86):
        imports.append(f'import {{page{i}}} from "./view{i}";\n')
        body = f"export fn page{i}(value: int): Node " + """{
    const item = Item.make(value);
    let seen = Map<string, int>.make();
    seen.set(item.label, value);
    if (seen.get(item.label) ?? 0) > 10 { return row0(item); }
    return row1(item);
}
"""
        (root / f"view{i}.te").write_text(common + body)
    (root / "main.te").write_text("".join(imports) + "fn main(): int { const node = page0(1); return 0; }\n")


def diagnostics(editor, files, version):
    pending = {(editor.root / name).as_uri() for name in files}
    while pending:
        msg = editor.messages.get(timeout=120)
        if not msg:
            raise RuntimeError("Language server exited during profiling")
        if msg.get("method") != "textDocument/publishDiagnostics":
            continue
        params = msg["params"]
        if params.get("version", version) == version and params["uri"] in pending:
            for item in params["diagnostics"]:
                if item.get("severity", 1) == 1:
                    raise RuntimeError(item["message"])
            pending.remove(params["uri"])


def train(server, root, env, worker):
    editor = Editor(server, root, env)
    try:
        files = ["main.te", "model.te"] + [f"view{i}.te" for i in range(6)]
        for name in files:
            editor.open(name, (root / name).read_text())
        diagnostics(editor, files, 1)
        if not worker:
            source = (root / "view0.te").read_text()
            for name in ["hover", "definition", "completion"]:
                editor.query("view0.te", name, source, "scor")
            # Exercise source navigation as soon as the previous checked
            # view is stale, including an implicit collections import.
            updated = MODEL.replace("row.value", "row.value + 1")
            editor.edit("model.te", updated, 2)
            for name in ["completion", "hover", "definition"]:
                editor.query("model.te", name, updated, "row.val")
            return
        # Include closed callers without relying on a timed pause.
        editor.send("textDocument/references", {
            "textDocument": {"uri": (root / "model.te").as_uri()},
            "position": {"line": 0, "character": 15},
            "context": {"includeDeclaration": True},
        }, 100)
        while True:
            msg = editor.messages.get(timeout=120)
            if not msg or "error" in msg:
                raise RuntimeError(f"Reference lookup failed during profiling: {msg}")
            if msg.get("id") == 100:
                break
        for version, source in enumerate((
            MODEL.replace("n + 1", "n + 2"),
            MODEL.replace("row.value", "row.value + 1"),
            MODEL.replace("make(value: int)", "make(number: int)").replace("value: value", "value: number"),
            MODEL.replace("label: string;", "hidden: bool = false; label: string;"),
            MODEL + "export fn twice(n: int): int => n * 2;\n",
            MODEL,
        ), 2):
            editor.edit("model.te", source, version)
            diagnostics(editor, ["model.te"], version)
    finally:
        editor.close()


def stage_standard(source, destination):
    # Publish only catalogued modules. A checkout also contains private
    # overlays, development fixtures and tests outside the shipped SDK.
    manifest = source / ".teyra-standard-bundle.json"
    destination.mkdir()
    for item in json.loads(manifest.read_text())["modules"]:
        name = item["source"]
        if (not re.fullmatch(r"[A-Za-z0-9_./-]+[.]te", name)
                or any(part in ("", ".", "..") for part in name.split("/"))):
            raise ValueError("Invalid standard module path")
        src = source / name
        if src.resolve() != src:
            raise ValueError(f"Unexpected symbolic link in standard module {name}")
        dest = destination / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dest)
    shutil.copyfile(manifest, destination / manifest.name)


def build(seed, work):
    tools = seed.parent
    source = work / "source"
    for folder in ("compiler", "native", "runtime", "std", "extensions/jsx"):
        shutil.copytree(ROOT / folder, source / folder, symlinks=True,
                        ignore=shutil.ignore_patterns(".teyra", ".veyra", ".lsp-profile-*",
                                                      "dist", "*.dSYM", "*.o"))
    (work / "companions").symlink_to(tools, target_is_directory=True)
    env = dict(os.environ, TEYRA_BUILD_WORKER="off", TEYRA_CACHE="0", TEYRA_SDK_CACHE="off")
    env.pop("LLVM_PROFILE_FILE", None)
    env.pop("TEYRA_SDK_PRECOMPUTE", None)

    def stage(phase, out):
        print(f"Building {phase}", flush=True)
        driver = work / phase
        shutil.copyfile(ROOT / "tools/profile_compiler_clang.sh", driver)
        driver.chmod(0o755)
        subprocess.run([seed, "build", "extensions/jsx/lsp.te", "--prod", "-o", out],
                       env=dict(env, TEYRA_CLANG=str(driver)), cwd=source, check=True)

    binary = work / "teyra-lsp"
    stage("clang-gen", binary)
    env["TEYRA_STD_BUNDLE"] = str(source / "std")
    training = work / "training"
    project(training)
    # The foreground terminates its child on exit. Profile the worker
    # directly as well so LLVM can flush its counters on normal shutdown.
    worker = work / "worker"
    worker.write_text('#!/bin/sh\nexec "$TEYRA_PROFILE_SERVER" --teyra-editor-checks\n')
    worker.chmod(0o755)
    for name, host in (("worker", worker), ("foreground", binary)):
        print(f"Profiling {name}", flush=True)
        train(host, training, dict(env, TEYRA_PROFILE_SERVER=str(binary),
                                   LLVM_PROFILE_FILE=str(work / f"{name}-%p-%m.profraw")), host == worker)
        if not any(work.glob(f"{name}-*.profraw")):
            raise RuntimeError(f"Missing {name} profile")
    subprocess.run([tools / "llvm/llvm-profdata", "merge", *sorted(work.glob("*.profraw")),
                    "-o", work / "compiler.profdata"], check=True)
    release = work / "release"
    release.mkdir()
    output = release / "teyra-lsp"
    # The driver checks identical IR and includes every machine stack report.
    stage("clang-use", output)
    subprocess.run(["codesign", "--verify", "--strict", output], check=True)
    stage_standard(source / "std", release / "std")
    env.pop("TEYRA_STD_BUNDLE")
    train(output, training, env, False)
    print("SHA256", hashlib.sha256(output.read_bytes()).hexdigest())
    return release


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("seed", type=Path, help="Teyra executable beside llvm and teyra-llvm-release")
    cli.add_argument("out", type=Path, help="New output directory")
    args = cli.parse_args()
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        cli.error("This profile driver requires an Apple Silicon Mac")
    seed = args.seed.resolve(strict=True)
    for tool in [seed, *(seed.parent / name for name in ("llvm/clang", "llvm/opt", "llvm/llvm-profdata",
                                                          "teyra-llvm-release"))]:
        if not os.access(tool, os.X_OK):
            cli.error(f"Missing executable {tool}")
    if args.out.exists() or args.out.is_symlink():
        cli.error(f"Output already exists at {args.out}")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".lsp-profile-", dir=args.out.parent.resolve()) as temp:
        build(seed, Path(temp)).rename(args.out)


if __name__ == "__main__":
    main()
