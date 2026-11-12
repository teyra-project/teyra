#!/usr/bin/env python3
"""Compare UTF-16 replacement templates with JavaScript on supported regexes."""
import argparse
import json
import shutil
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--compiler", type=Path, required=True)
parser.add_argument("--regex-source", type=Path)
args = parser.parse_args()
compiler = args.compiler.resolve()

patterns = [
    "(?:)", "(a)", "(a)?(b)", "(a(b)?)+", "(a|ab)+?", "(.)",
    "([ab]*)", "(a*)(b*)", "a", "^", "$", "[ab]+",
    "(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)",
    "(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)"
    "(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)",
]
texts = [
    "", "a", "b", "ab", "aba", "aab", "xby", "a\nb", "zabcdefghijz",
    "a" * 32, "🚀a", "\ud800a\udfff", "a\u2028b", "\0a\0",
]
tick = chr(96)
templates = [
    "", "plain", "$", "$$", "$&", "$1", "$01", "$00", "$02", "$10",
    "$11", "$21", "$32", "$33", "$99", "$100", "$$1", "$$$1", "$<name>",
    "$" + tick, "$'", "[$1][$2][$&][$$][$" + tick + "][$']",
    "\ud800$1\udfff", "$1\0", "🚀$&",
]


def units(value):
    data = value.encode("utf-16-le", "surrogatepass")
    return [data[i] | data[i + 1] << 8 for i in range(0, len(data), 2)]


literal = lambda value: json.dumps(value, ensure_ascii=True)
unit_literal = lambda value: "fromCodeUnits([" + ",".join(
    "u16(" + str(c) + ")" for c in units(value)
) + "])"
module = "./regex" if args.regex_source else "std/regex"
program = f'''import {{compile,Regex}} from "{module}";
import {{fromCodeUnits,codeUnitAt}} from "std/text";
import {{print}} from "std/io";
fn must(pattern:&string):Regex{{match(compile(pattern)){{Ok(r)=>{{return r;}},Err(e)=>{{panic(e);}}}}}}
fn emit(value:&string){{
    print(value.length);let i=0;
    while i<value.length{{match(codeUnitAt(value,i)){{Ok(unit)=>{{print(unit);}},Err(e)=>{{panic(e);}}}}i+=1;}}
}}
fn main(){{
'''
program += "let patterns:string[]=[" + ",".join(literal(p) for p in patterns) + "];\n"
program += "let templates:string[]=[" + ",".join(unit_literal(t) for t in templates) + "];\n"
program += "let texts:string[]=[" + ",".join(unit_literal(t) for t in texts) + "];\n"
program += '''let p=0;while p<patterns.length{let r=must(patterns[p]);let t=0;
while t<texts.length{let k=0;while k<templates.length{
emit(r.replaceTemplate(texts[t],templates[k]));
emit(r.replaceAllTemplate(texts[t],templates[k]));
k+=1;}t+=1;}p+=1;}}
'''
payload = json.dumps({"patterns": patterns, "texts": texts, "templates": templates}, ensure_ascii=True)
reference = r'''
const input=JSON.parse(require('fs').readFileSync(0,'utf8'));
function emit(s){console.log(s.length);for(let i=0;i<s.length;i++)console.log(s.charCodeAt(i));}
for(const p of input.patterns)for(const t of input.texts)for(const replacement of input.templates){
  emit(t.replace(new RegExp(p),replacement));
  emit(t.replace(new RegExp(p,'g'),replacement));
}
'''
node = subprocess.run(
    ["node", "-e", reference], input=payload, text=True, capture_output=True, check=True, timeout=60
)
expected = node.stdout.splitlines()
with tempfile.TemporaryDirectory(prefix="veyra-regex-template-oracle-") as tmp:
    root = Path(tmp)
    if args.regex_source:
        shutil.copy2(args.regex_source.resolve(), root / "regex.ve")
    (root / "main.ve").write_text(program)
    result = subprocess.run(
        [str(compiler), "run", "main.ve", "--release"],
        cwd=root, text=True, capture_output=True, timeout=300,
    )
    if result.returncode:
        raise RuntimeError(f"Veyra failed: {result.stderr[-4000:]}")
    actual = result.stdout.splitlines()

if actual != expected:
    ei = ai = 0
    cases = ((p, t, r, mode) for p in patterns for t in texts for r in templates for mode in ("first", "all"))
    for case in cases:
        if ei >= len(expected) or ai >= len(actual):
            break
        en, an = int(expected[ei]), int(actual[ai])
        expected_value, actual_value = expected[ei:ei + en + 1], actual[ai:ai + an + 1]
        if expected_value != actual_value:
            raise AssertionError((case, expected_value, actual_value))
        ei += en + 1
        ai += an + 1
    raise AssertionError(f"Different output lengths: {len(expected)} vs {len(actual)}")
print(f"REGEX_TEMPLATE_DIFFERENTIAL_OK {len(patterns) * len(texts) * len(templates) * 2} results")
