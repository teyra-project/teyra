#!/usr/bin/env python3
"""Optional independent comparison of Teyra regex captures against Node.js.

Example: python3 tools/regex_differential.py --compiler bin/teyra --seed 771
Requires Node.js with the RegExp indices (`d`) flag and the native Clang toolchain.
All generated sources and build artifacts live in a temporary directory.
"""
import argparse
import json
import random
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--compiler", type=Path, required=True)
parser.add_argument("--seed", type=int, default=389712)
args = parser.parse_args()
compiler = args.compiler.resolve()
rng = random.Random(args.seed)
atoms = ["a", "b", "c", "0", "_", ".", r"\d", r"\D", r"\w", r"\W", r"\s", r"\S", "[ab]", "[^ab]", "[a-c]", "[\\d_]", "[\\D]", "[\\s\\S]", "[]", "[^]", "^", "$", r"\b", r"\B", r"\x61", r"\u0062"]


def expression(depth):
    if depth == 0 or rng.random() < 0.38:
        return rng.choice(atoms)
    kind = rng.randrange(5)
    if kind == 0:
        return expression(depth - 1) + expression(depth - 1)
    if kind == 1:
        return "(" + expression(depth - 1) + "|" + expression(depth - 1) + ")"
    if kind == 2:
        return "(" + expression(depth - 1) + ")"
    return "(" + expression(depth - 1) + ")" + rng.choice(["*", "+", "?", "{0,2}", "{1,3}", "*?", "+?", "??", "{0,2}?"])


patterns = ["(a(b)?)+", "(?:a(b)?)+", "(a|(b))+", "((a)?b)+", "(a)?(b)?", "(a*)*", "(a*?)*", "((a)|(ab))*", "((a?)*)(b?)", "(a(b(c)?)?)*", "(a|ab)+?(b?)", "(?:((?:a)?))*", "(a){0,3}", "(a){1,3}", "(?:)"]
patterns += [expression(3) for _ in range(185)]
flags = ["ms" if i % 4 == 0 else ("m" if i % 4 == 1 else ("s" if i % 4 == 2 else "")) for i in range(len(patterns))]
texts = ["", "a", "b", "ab", "aaa", "aabb", "ababa", "zabcbx", "a\na", "\ra\n", "_a-0", "🚀a", "a🚀b", "\u2028a\u2029", "\ud800a\udfff", "abc012_\t"]
for _ in range(32):
    texts.append("".join(rng.choice(["a", "b", "c", "x", "0", "_", " ", "\n", "\r", "\u2028", "🚀", "\ud800"]) for _ in range(rng.randrange(0, 12))))


def units(text):
    raw = text.encode("utf-16-le", "surrogatepass")
    return [raw[i] | raw[i + 1] << 8 for i in range(0, len(raw), 2)]


literal = lambda value: json.dumps(value, ensure_ascii=True)
program = '''import {compileWithFlags,Regex,Match,Capture} from "std/regex";
import {fromCodeUnits} from "std/text";
import {print} from "std/io";
fn must(pattern:&string,flags:&string):Regex{match(compileWithFlags(pattern,flags)){Ok(r)=>{return r;},Err(e)=>{panic(e);}}}
fn main(){
'''
program += "let patterns:string[]=[" + ",".join(literal(x) for x in patterns) + "];\n"
program += "let flags:string[]=[" + ",".join(literal(x) for x in flags) + "];\n"
program += "let texts:string[]=[" + ",".join("fromCodeUnits([" + ",".join("u16(" + str(c) + ")" for c in units(t)) + "])" for t in texts) + "];\n"
program += '''let p=0;while p<patterns.length{let r=must(patterns[p],flags[p]);let t=0;while t<texts.length{match(r.find(texts[t])){m:Match=>{print(m.groupCount()+1);let i=0;while i<=m.groupCount(){match(m.group(i)){c:Capture=>{print(c.start);print(c.end);},null=>{print(-1);print(-1);}}i+=1;}},null=>{print(-1);}}t+=1;}p+=1;}}
'''
payload = json.dumps({"patterns": patterns, "flags": flags, "texts": texts}, ensure_ascii=True)
reference = '''const x=JSON.parse(require('fs').readFileSync(0,'utf8'));for(let i=0;i<x.patterns.length;i++){let r=new RegExp(x.patterns[i],x.flags[i]+'d');for(const t of x.texts){let m=r.exec(t);if(!m){console.log(-1);continue}console.log(m.indices.length);for(const group of m.indices){console.log(group?group[0]:-1);console.log(group?group[1]:-1)}}}'''
expected = subprocess.run(["node", "-e", reference], input=payload, text=True, capture_output=True, check=True, timeout=60).stdout.splitlines()
with tempfile.TemporaryDirectory(prefix="teyra-regex-oracle-") as tmp:
    project = Path(tmp)
    (project / "main.te").write_text(program)
    result = subprocess.run([str(compiler), "run", "main.te", "--release"], cwd=project, text=True, capture_output=True, timeout=300)
    if result.returncode:
        raise RuntimeError(f"Teyra failed: {result.stderr[-3000:]}")
    actual = result.stdout.splitlines()

if actual != expected:
    ei = ai = 0
    for case in range(len(patterns) * len(texts)):
        if ei >= len(expected) or ai >= len(actual):
            break
        en, an = int(expected[ei]), int(actual[ai])
        enlen = 1 if en < 0 else 1 + en * 2
        anlen = 1 if an < 0 else 1 + an * 2
        if expected[ei:ei + enlen] != actual[ai:ai + anlen]:
            raise AssertionError((patterns[case // len(texts)], flags[case // len(texts)], repr(texts[case % len(texts)]), expected[ei:ei + enlen], actual[ai:ai + anlen]))
        ei += enlen
        ai += anlen
    raise AssertionError(f"Different output lengths: {len(expected)} vs {len(actual)}")
print(f"REGEX_CAPTURE_DIFFERENTIAL_OK {len(patterns) * len(texts)} cases, seed={args.seed}")
