"""Compare per-call text search on identical ASCII input, excluding setup.

Each fresh process runs a batch per needle. Every call uses a different
starting offset. The result includes errors in absolute offsets, e.g.
forgetting to add a slice's origin, in the checksum.
"""

import argparse
import os
from pathlib import Path
import random
import re
import statistics
import subprocess
import tempfile

SEED = Path(__file__).resolve().parents[2] / "compiler/llvm/project.te"
ROUNDS = 192
REPEAT = 128
NEEDLES = ["Z", "return Z", "const startIndex", "projectSetErrorAt", "llvmTextSearch("]
END = "Z llvmTextSearch("


def corpus():
    # Keep literals portable without changing the number of code units.
    chunk = re.sub("[^A-Za-z0-9 (){}.,_+=;:-]", " ", SEED.read_text())[8192:16384]
    assert len(chunk) == 8192
    assert all(needle not in chunk * 2 for needle in NEEDLES)
    return chunk


def source(language, chunk):
    # Every missing match contributes zero, every hit its absolute position.
    prefix, step, suffix = {
        "teyra": ('''import { print } from "std/io";
import { indexOf, repeat, toString } from "std/text";
import { monotonicNanos } from "std/time";
fn main() {
    const s = repeat("CHUNK", COPIES) + "END";
    let t: u64 = 0;
    let total: i64 = 0;
''', '''
    total = 0;
    t = monotonicNanos();
    for (let i = 0; i < ROUNDS; i += 1) {
        const at = indexOf(s, "KEY", i);
        if at >= 0 { total += i64(at); }
    }
    print(toString(monotonicNanos() - t) + " " + toString(total));
''', "}\n"),
        "go": ('''package main
import ("strings"; "fmt"; "time")
func main() {
    s := strings.Repeat("CHUNK", COPIES) + "END"
    var t time.Time
    var total int
''', '''
    total = 0
    t = time.Now()
    for i := 0; i < ROUNDS; i++ {
        at := strings.Index(s[i:], "KEY")
        if at >= 0 { total += i + at }
    }
    fmt.Println(time.Since(t).Nanoseconds(), total)
''', "}\n"),
        "rust": ('''use std::time::Instant;
fn main() {
    let s = "CHUNK".repeat(COPIES) + "END";
''', '''
    let mut total = 0_usize;
    let t = Instant::now();
    for i in 0..ROUNDS {
        if let Some(at) = s[i..].find("KEY") { total += i + at; }
    }
    println!("{} {}", t.elapsed().as_nanos(), total);
''', "}\n"),
        "blood": ('''namespace speed
pub fn main() needs { std.sys.Stdio, std.sys.Clock } fails { std.sys.IoError } {
    let s: str = ""
    for j in 0..COPIES { s.push("CHUNK") }
    s.push("END")
    let start: u64 = 0
    let t: u64 = 0
    let total: u64 = 0
    let elapsed: u64 = 0
''', r'''
    total = 0
    start = 0
    t = std.sys.Clock.now()
    for i in 0..ROUNDS {
        total = total + (s.find_from("KEY", start) ?? 0)
        start = start + 1
    }
    elapsed = std.sys.Clock.now() - t
    std.sys.Stdio.write_out("$elapsed $total\n")?
''', "}\n"),
    }[language]
    body = "".join(step.replace("KEY", key) for key in NEEDLES)
    if language == "rust":
        body = body.replace('.find("Z")', ".find('Z')")
    text = prefix + body + suffix
    return (text.replace("END", END).replace("COPIES", str(REPEAT))
            .replace("ROUNDS", str(ROUNDS)).replace("CHUNK", chunk))


def build(root, name, tool, chunk, env):
    language = "teyra" if name == "baseline" else name
    folder = root / name
    folder.mkdir()
    if language == "blood":
        (folder / "package.blood").write_text(
            'Package {\n    name: "speed"\n    version: "0.1.0"\n    entry: "speed.main"\n}\n'
        )
    ext, cmd = {
        "teyra": ("te", ["build", "main.te", "--prod", "-o", "demo"]),
        "blood": ("blood", ["build", "--offline", "--release", "-o", "demo"]),
        "go": ("go", ["build", "-trimpath", "-o", "demo", "main.go"]),
        "rust": ("rs", ["-O", "--edition=2024", "main.rs", "-o", "demo"]),
    }[language]
    (folder / ("main." + ext)).write_text(source(language, chunk))
    subprocess.run([tool, *cmd], cwd=folder, env=env, check=True)
    return folder / "demo"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    names = ["baseline", "teyra", "go", "rust", "blood"]
    for name in names:
        parser.add_argument("--" + name, type=Path, required=name == "teyra")
    parser.add_argument("--trials", type=int, default=15)
    args = parser.parse_args()
    chunk = corpus()
    text = chunk * REPEAT + END
    wanted = [sum(max(0, text.find(key, i)) for i in range(ROUNDS)) for key in NEEDLES]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        env = dict(os.environ, TEYRA_CACHE="0", TEYRA_SDK_CACHE="off",
                   TEYRA_BUILD_WORKER="0", GOCACHE=str(root / "gocache"),
                   GOENV="off", GOTELEMETRY="off", GOTOOLCHAIN="local",
                   GOPATH=str(root / "gopath"), GOPROXY="off", GOSUMDB="off")
        tools = {name: getattr(args, name) for name in names if getattr(args, name)}
        demos = {name: build(root, name, tool.absolute(), chunk, env)
                 for name, tool in tools.items()}
        rng = random.Random(171)
        trials = {name: [[] for key in NEEDLES] for name in tools}
        for index in range(-2, args.trials):
            order = list(tools)
            rng.shuffle(order)
            for name in order:
                result = subprocess.check_output([demos[name]], env=env, text=True)
                timings, totals = zip(*(map(int, row.split()) for row in result.splitlines()))
                if list(totals) != wanted:
                    raise ValueError((name, totals, wanted))
                if index >= 0:
                    for saved, ns in zip(trials[name], timings):
                        saved.append(ns / 1000 / ROUNDS)
        print(f"ASCII length {len(text)}, {ROUNDS} starts, {args.trials} trials, µs/search")
        print("needle,checksum," + ",".join(tools))
        for i, key in enumerate(NEEDLES):
            values = [str(round(statistics.median(trials[name][i]), 3)) for name in tools]
            print(",".join([key, str(wanted[i]), *values]))


if __name__ == "__main__":
    main()
