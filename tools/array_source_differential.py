"""Compare callbacks borrowing their source array with Node on dense integer arrays."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--compiler', required=True)
args = parser.parse_args()
compiler = str(Path(args.compiler).resolve())
arrays = [[], [1], [1, 2, 3], [3, 3, -1, 3], [0, -4, 5, 6, -7],
          list(range(12)), [7, -2, 0, -2, 7, 4, 3]]
array_literal = '[' + ','.join('[' + ','.join(map(str, row)) + ']' for row in arrays) + ']'
teyra = '''import {print} from "std/io";
fn emit(values:&int[]){print(values.length);let i=0;while i<values.length{print(values[i]);i+=1;}}
fn main(){
const arrays:int[][]=''' + array_literal + ''';
let k=0;while k<arrays.length{const a=arrays[k];
emit(a.map((value,index,source)=>value*2+index+source.length));
emit(a.filter((value,index,source)=>source[index]%2==0));
print(a.reduce((sum,value,index,source)=>sum+value+index+source.length,0));
print(a.reduceRight((sum,value,index,source)=>{print(index+source.length);return sum+value;},0));
a.forEach((value,index,source)=>{print(index+source.length);});
print(a.some((value,index,source)=>value==3&&source[index]==3&&index>0));
print(a.every((value,index,source)=>value==source[index]&&value>=-5));
print(match a.find((value,index,source)=>source[index]<0&&index>0){item:int=>item,null=>-999999});
print(a.findIndex((value,index,source)=>source[index]<0&&index>0));
print(match a.findLast((value,index,source)=>source[index]<0&&index>0){item:int=>item,null=>-999999});
print(a.findLastIndex((value,index,source)=>source[index]<0&&index>0));
emit(a.flatMap((value,index,source)=>[value,index,source.length]));
k+=1;}
}
'''
node = '''const arrays = ''' + json.dumps(arrays) + ''';
function emit(values){console.log(values.length);for(const value of values)console.log(value);}
for(const a of arrays){
emit(a.map((value,index,source)=>value*2+index+source.length));
emit(a.filter((value,index,source)=>source[index]%2===0));
console.log(a.reduce((sum,value,index,source)=>sum+value+index+source.length,0));
console.log(a.reduceRight((sum,value,index,source)=>{console.log(index+source.length);return sum+value;},0));
a.forEach((value,index,source)=>console.log(index+source.length));
console.log(a.some((value,index,source)=>value===3&&source[index]===3&&index>0));
console.log(a.every((value,index,source)=>value===source[index]&&value>=-5));
console.log(a.find((value,index,source)=>source[index]<0&&index>0)??-999999);
console.log(a.findIndex((value,index,source)=>source[index]<0&&index>0));
console.log(a.findLast((value,index,source)=>source[index]<0&&index>0)??-999999);
console.log(a.findLastIndex((value,index,source)=>source[index]<0&&index>0));
emit(a.flatMap((value,index,source)=>[value,index,source.length]));
}
'''
with tempfile.TemporaryDirectory(prefix='teyra-array-source-') as directory:
    root = Path(directory)
    (root/'main.te').write_text(teyra)
    expected = subprocess.run(['node', '-e', node], cwd=root, check=True, capture_output=True, timeout=120).stdout.replace(b'\r\n',b'\n')
    result = subprocess.run([compiler, 'run', 'main.te', '--release'], cwd=root, capture_output=True, timeout=240)
    if result.returncode:
        raise RuntimeError(result.stderr.decode(errors='replace'))
    actual = result.stdout.replace(b'\r\n',b'\n')
    if actual != expected:
        a,b=actual.splitlines(),expected.splitlines()
        index=next((i for i,(x,y) in enumerate(zip(a,b)) if x!=y),min(len(a),len(b)))
        raise RuntimeError(f'difference at line {index+1}: {a[index:index+3]} vs {b[index:index+3]}')
    print(f'TEYRA_ARRAY_SOURCE_NODE_DIFFERENTIAL_OK {len(actual.splitlines())} output lines')
