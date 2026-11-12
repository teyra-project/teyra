"""Compare UTF-16 string option methods with Node on bounded integer inputs."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--compiler', required=True, help='path to the Veyra compiler')
args = parser.parse_args()
compiler = str(Path(args.compiler).resolve())
texts = [[], [97], [97, 44, 98, 44], [0xD83D, 0xDE00],
         [0xD800, 44, 0xDC00], [44, 44], [97, 97, 97, 97]]
needles = [[], [97], [44], [0xD83D], [0xDE00], [0xD83D, 0xDE00], [97, 97], [120]]
positions = [-2147483648, -9, -1, 0, 1, 2, 3, 5, 2147483647]
limits = [-2147483648, -2, -1, 0, 1, 2, 3, 8, 2147483647]
pads = [-3, 0, 1, 3, 8]

def array(values):
    return '[' + ','.join('u16(' + str(value) + ')' for value in values) + ']'

def declarations(name, values):
    lines = [f'let {name}:string[]=[];']
    lines += [f'{name}.push(fromCodeUnits({array(value)}));' for value in values]
    return '\n'.join(lines)

veyra = '''import {print} from "std/io";
import {fromCodeUnits,codeUnits} from "std/text";
fn emit(text:&string){const units=codeUnits(text);print(units.length);let i=0;while i<units.length{print(units[i]);i+=1;}}
fn main(){
''' + declarations('texts', texts) + '\n' + declarations('needles', needles) + '''
const positions:int[]=[''' + ','.join(map(str, positions)) + '''];
const limits:int[]=[''' + ','.join(map(str, limits)) + '''];
const pads:int[]=[''' + ','.join(map(str, pads)) + '''];
let i=0;while i<texts.length{let j=0;while j<needles.length{let k=0;while k<positions.length{
print(texts[i].startsWith(needles[j],positions[k]));print(texts[i].endsWith(needles[j],positions[k]));print(texts[i].includes(needles[j],positions[k]));k+=1;}
k=0;while k<limits.length{const parts=texts[i].split(needles[j],limits[k]);print(parts.length);let p=0;while p<parts.length{emit(parts[p]);p+=1;}k+=1;}j+=1;}
let q=0;while q<positions.length{emit(texts[i].substring(positions[q]));q+=1;}
q=0;while q<pads.length{emit(texts[i].padStart(pads[q]));emit(texts[i].padEnd(pads[q]));q+=1;}i+=1;}
}
'''
values = json.dumps({'texts': texts, 'needles': needles, 'positions': positions, 'limits': limits, 'pads': pads})
node = '''const data = ''' + values + ''';
const strings = xs => xs.map(v => String.fromCharCode(...v));
const texts = strings(data.texts), needles = strings(data.needles);
function emit(text) { console.log(text.length); for(let i=0;i<text.length;i++) console.log(text.charCodeAt(i)); }
for (const text of texts) {
  for (const needle of needles) {
    for (const pos of data.positions) { console.log(text.startsWith(needle,pos)); console.log(text.endsWith(needle,pos)); console.log(text.includes(needle,pos)); }
    for (const limit of data.limits) { const parts=text.split(needle,limit); console.log(parts.length); for(const part of parts) emit(part); }
  }
  for (const pos of data.positions) emit(text.substring(pos));
  for (const size of data.pads) { emit(text.padStart(size)); emit(text.padEnd(size)); }
}
'''
with tempfile.TemporaryDirectory(prefix='veyra-text-options-') as directory:
    root = Path(directory)
    (root/'main.ve').write_text(veyra)
    expected = subprocess.run(['node', '-e', node], cwd=root, check=True, capture_output=True, timeout=120).stdout.replace(b'\r\n', b'\n')
    result = subprocess.run([compiler, 'run', 'main.ve', '--release'], cwd=root, capture_output=True, timeout=240)
    if result.returncode:
        raise RuntimeError(result.stderr.decode(errors='replace'))
    actual = result.stdout.replace(b'\r\n', b'\n')
    if actual != expected:
        a, b = actual.splitlines(), expected.splitlines()
        index = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        raise RuntimeError(f'difference at output line {index + 1}: {a[index:index+3]} vs {b[index:index+3]}')
    print(f'VEYRA_TEXT_OPTIONS_NODE_DIFFERENTIAL_OK {len(actual.splitlines())} output lines')
