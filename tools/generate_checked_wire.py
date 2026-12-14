#!/usr/bin/env python3
"""Generate the binary codec for the compiler's checked SDK package."""

import argparse
from dataclasses import dataclass
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'compiler/project/sdk_wire.te'
DECLARATIONS = (
    'compiler/project/sdk_cache.te', 'compiler/project/dev_data.te', 'compiler/native/stack_usage.te',
    'compiler/reference/leaf_data.te', 'compiler/reference/graph.te', 'compiler/reference/analyze.te',
    'compiler/semantic/types.te', 'compiler/semantic/sdk_identity_body.te', 'compiler/semantic/declarations.te',
    'compiler/semantic/default_kinds.te', 'compiler/semantic/body_kind_inputs.te', 'compiler/semantic/kind_inference.te',
    'compiler/semantic/nominal_world.te', 'compiler/semantic/layout.te', 'compiler/semantic/schema.te', 'compiler/semantic/reflection.te',
    'compiler/semantic/members.te', 'compiler/semantic/contracts.te',
    'compiler/semantic/constructors.te', 'compiler/semantic/syntax_environment.te',
    'compiler/semantic/aliases.te', 'compiler/entity/metadata.te',
    'compiler/const_eval.te', 'compiler/numeric_types.te',
    'compiler/mem_ownership.te', 'compiler/source.te',
)
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*.*?\*/|[{}();,]', re.S)
DECLARATION = re.compile(r'(?m)^export (struct|enum) (\w+)\s*\{')
ROOT_TYPES = ('SdkPackageData', 'ReferenceLeafJob', 'ReferenceLeafAnswers',
              'ReferenceLeafGraph', 'ReferenceLeafReceipts', 'DevIndex', 'DevHeader')
WIDTH = {'u8': 1, 'u16': 2, 'u32': 4, 'u64': 8, 'u128': 16}


@dataclass(frozen=True)
class Definition:
    file: str
    kind: str
    fields: list[tuple[str, str | None]]


def declaration_body(source, start):
    depth = 1
    for token in TOKEN.finditer(source, start):
        if token[0] == '{':
            depth += 1
        elif token[0] == '}':
            depth -= 1
            if depth == 0:
                return source[start:token.start()]
    raise ValueError('unterminated checked-wire declaration')


def items(body, separator):
    start = 0
    depth = 0
    body = re.sub(r'//[^\n]*|/\*.*?\*/', '', body, flags=re.S)
    for token in TOKEN.finditer(body):
        if token[0] in ('(', '{'):
            depth += 1
        elif token[0] in (')', '}'):
            depth -= 1
        elif token[0] == separator and depth == 0:
            yield body[start:token.start()].strip()
            start = token.end()
    if remaining := body[start:].strip():
        yield remaining


def definitions():
    result = {}
    for path in DECLARATIONS:
        source = (ROOT / path).read_text()
        for declaration in DECLARATION.finditer(source):
            kind, name = declaration.groups()
            body = declaration_body(source, declaration.end())
            fields = []
            if kind == 'struct':
                for field in items(body, ';'):
                    field_name, _, field_type = field.split('=', 1)[0].partition(':')
                    fields.append((field_name.strip(), field_type.strip()))
            else:
                for variant in items(body, ','):
                    match = re.fullmatch(r'(\w+)(?:\((.*)\))?', variant, re.S)
                    fields.append(match.groups() if match else (variant, None))
            result[name] = Definition(path, kind, fields)
    return result


def compound(value):
    if value.endswith('[]'):
        return 'Array', value.removesuffix('[]').removeprefix('(').removesuffix(')')
    if value.endswith(' | null'):
        return 'Optional', value.removesuffix(' | null')
    return None


def suffix(value):
    if parts := compound(value):
        return parts[0] + suffix(parts[1])
    return value[0].upper() + value[1:]


def write(value_type, value):
    if value_type in WIDTH:
        return f'output.word(u128({value}), {WIDTH[value_type]})'
    primitive = {'int': 'integer', 'bool': 'flag', 'string': 'text', 'float': 'real'}.get(value_type)
    return f'output.{primitive}({value})' if primitive else f'write{suffix(value_type)}(output, {value})'


def read(value_type):
    if value_type in WIDTH:
        return f'{value_type}(input.word({WIDTH[value_type]})?)'
    primitive = {'int': 'integer', 'bool': 'flag', 'string': 'text', 'float': 'real'}.get(value_type)
    return f'input.{primitive}()?' if primitive else f'read{suffix(value_type)}(input)?'


def generate():
    known = definitions()
    custom = {}
    compounds = {}

    def visit(value):
        if value in WIDTH or value in ('int', 'bool', 'string', 'float'):
            return
        if parts := compound(value):
            if value not in compounds:
                compounds[value] = parts
                visit(parts[1])
            return
        if value not in custom:
            data = known[value]
            custom[value] = data
            for _, field_type in data.fields:
                if field_type is not None:
                    visit(field_type)

    for root in ROOT_TYPES:
        visit(root)
    imports = {}
    for name, data in custom.items():
        relative = Path(data.file).relative_to('compiler')
        module = f'./{relative.stem}' if relative.parent == Path('project') else f'../{relative.with_suffix("")}'
        imports.setdefault(module, []).append(name)
    lines = ['// Generated by tools/generate_checked_wire.py.',
             'import { WireReader, WireWriter } from "../checked/wire";']
    for path, names in sorted(imports.items()):
        lines.append(f'import {{ {", ".join(sorted(names))} }} from "{path}";')
    for name, data in custom.items():
        export = 'export ' if name in ROOT_TYPES else ''
        lines.extend(['', f'{export}fn write{name}(output: &mut WireWriter, value: &{name}) {{'])
        if data.kind == 'struct':
            lines.extend(f'    {write(typ, f"value.{field}")};' for field, typ in data.fields)
        else:
            lines.append('    match &value {')
            for tag, (field, typ) in enumerate(data.fields):
                pattern = f'{name}.{field}' + ('(item)' if typ else '')
                payload = f' {write(typ, "item")};' if typ else ''
                lines.append(f'        {pattern} => {{ output.word(u128({tag}), 1);{payload} }},')
            lines.append('    }')
        lines.extend(['}', '', f'{export}fn read{name}(input: &mut WireReader): Result<{name}, string> {{'])
        if data.kind == 'struct':
            lines.append(f'    return Ok(new {name} {{')
            for field, typ in data.fields:
                lines.append(f'        {field}: {read(typ)},')
            lines.append('    });')
        else:
            lines.append('    match int(input.word(1)?) {')
            for tag, (field, typ) in enumerate(data.fields):
                variant = f'{name}.{field}(' + (read(typ) if typ else '') + ')'
                lines.append(f'        {tag} => {{ return Ok({variant}); }},')
            lines.extend([f'        _ => {{ return Err("invalid checked compiler {name} tag"); }},', '    }'])
        lines.append('}')
    for value, (kind, item) in compounds.items():
        name = suffix(value)
        lines.extend(['', f'fn write{name}(output: &mut WireWriter, value: &({value})) {{'])
        if kind == 'Optional':
            lines.append(f'    match &value {{ item: {item} => {{ output.flag(true); {write(item, "item")}; }}, null => {{ output.flag(false); }} }}')
        else:
            lines.extend(['    output.integer(value.length);',
                          f'    for (let i = 0; i < value.length; i += 1) {{ {write(item, "value[i]")}; }}'])
        lines.extend(['}', '', f'fn read{name}(input: &mut WireReader): Result<{value}, string> {{'])
        if kind == 'Optional':
            lines.extend(['    if !input.flag()? { return Ok(null); }', f'    return Ok({read(item)});'])
        else:
            lines.extend(['    const count = input.count()?;', f'    let result: {value} = [];',
                          '    result.reserve(count);', f'    for (let i = 0; i < count; i += 1) {{ result.push({read(item)}); }}',
                          '    return Ok(result);'])
        lines.append('}')
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    output = generate()
    if args.check:
        if OUTPUT.read_text() != output:
            parser.error(f'{OUTPUT.relative_to(ROOT)} needs regeneration')
    else:
        OUTPUT.write_text(output)


if __name__ == '__main__':
    main()
