#!/usr/bin/env python3
"""Choose the separate JSX driver for integration-test projects that use it.

The production compiler still resolves imports and macro identities itself.
This test-only selector follows explicit source imports so the same driver is
chosen when the JSX package is imported through another module.
"""

import os
from pathlib import Path
import sys


def tokens(text):
    """Read the small subset of tokens needed for imports and macro calls.

    Strings and nested comments are skipped as units; their contents are not
    treated as declarations. The compiler remains responsible for diagnostics.
    """
    out = []
    i = 0
    while i < len(text):
        char = text[i]
        if char.isspace():
            i += 1
        elif text.startswith('//', i):
            end = text.find('\n', i + 2)
            i = len(text) if end < 0 else end + 1
        elif text.startswith('/*', i):
            i += 2
            depth = 1
            while i < len(text) and depth:
                if text.startswith('/*', i):
                    depth += 1
                    i += 2
                elif text.startswith('*/', i):
                    depth -= 1
                    i += 2
                else:
                    i += 1
        elif char in ('"', "'"):
            quote = char
            i += 1
            parts = []
            valid = True
            while i < len(text) and text[i] != quote:
                char = text[i]
                i += 1
                if char in '\r\n':
                    valid = False
                    break
                if char != '\\':
                    parts.append(char)
                    continue
                if i >= len(text):
                    valid = False
                    break
                escape = text[i]
                i += 1
                simple = {'n': '\n', 'r': '\r', 't': '\t', 'b': '\b',
                          'f': '\f', 'v': '\v', '0': '\0', '\\': '\\',
                          "'": "'", '"': '"'}
                if escape in simple:
                    parts.append(simple[escape])
                elif escape in ('u', 'x'):
                    count = 4 if escape == 'u' else 2
                    if escape == 'u' and i < len(text) and text[i] == '{':
                        end = text.find('}', i + 1)
                        digits = text[i + 1:end] if end >= 0 else ''
                        i = end + 1 if end >= 0 else len(text)
                    else:
                        digits = text[i:i + count]
                        i += count
                    try:
                        parts.append(chr(int(digits, 16)))
                    except (ValueError, OverflowError):
                        valid = False
                        break
                else:
                    valid = False
                    break
            if i >= len(text) or text[i] != quote:
                valid = False
            else:
                i += 1
            value = ''.join(parts)
            if valid:
                try:
                    value = value.encode('utf-16', 'surrogatepass').decode('utf-16')
                except UnicodeError:
                    valid = False
            out.append(('string', value if valid else None))
        elif char.isalpha() or char in '_$':
            start = i
            i += 1
            while i < len(text) and (text[i].isalnum() or text[i] in '_$'):
                i += 1
            out.append(('name', text[start:i]))
        else:
            out.append(('symbol', char))
            i += 1
    return out


def declarations(items):
    """Collect import/re-export paths, local jsx macros and markup calls."""
    imports = []
    exports = []
    local_jsx = False
    calls = set()
    all_calls = set()
    words = [value for _, value in items]
    for i, (kind, value) in enumerate(items):
        if value == 'macro':
            j = i + 1
            if j < len(items) and words[j] == 'tokens':
                j += 1
            if j < len(items) and words[j] == 'jsx':
                local_jsx = True
        if (kind == 'name' and i + 2 < len(items) and
                words[i + 1] == '!' and words[i + 2] in ('(', '{')):
            namespace = words[i - 2] if i >= 2 and words[i - 1] == '.' else None
            all_calls.add((namespace, value))
            if i + 3 < len(items) and words[i + 3] == '<':
                calls.add((namespace, value))
        if value not in ('import', 'export') or i + 1 >= len(items):
            continue
        j = i + 1
        names = []
        namespace = None
        if value == 'import' and words[j] == '*':
            if j + 2 >= len(items) or words[j + 1] != 'as' or items[j + 2][0] != 'name':
                continue
            namespace = words[j + 2]
            j += 3
        elif words[j] == '{':
            j += 1
            while j < len(items) and words[j] != '}':
                if items[j][0] != 'name':
                    break
                original = words[j]
                alias = original
                j += 1
                if j < len(items) and words[j] == 'as':
                    if j + 1 >= len(items) or items[j + 1][0] != 'name':
                        break
                    alias = words[j + 1]
                    j += 2
                names.append((original, alias))
                if j < len(items) and words[j] == ',':
                    j += 1
                elif j < len(items) and words[j] != '}':
                    break
            if j >= len(items) or words[j] != '}':
                continue
            j += 1
        else:
            continue
        path = None
        if j < len(items) and words[j] == 'from':
            if j + 1 >= len(items) or items[j + 1][0] != 'string':
                continue
            path = words[j + 1]
        elif value == 'import':
            continue
        (imports if value == 'import' else exports).append((path, names, namespace))
    return {'imports': imports, 'exports': exports, 'local_jsx': local_jsx,
            'calls': calls, 'all_calls': all_calls}


def source_path(root, current, name):
    if not isinstance(name, str):
        return None
    if name.startswith('@/'):
        path = root / name[2:]
    elif name.startswith(('./', '../')):
        path = current.parent / name
    else:
        return None
    if not path.suffix:
        path = Path(str(path) + '.ve')
    if path.suffix != '.ve':
        return None
    try:
        return path.resolve()
    except (OSError, RuntimeError, ValueError):
        return None


def choose_extension(entry):
    """Return (uses JSX, optional local macro module) for this test project."""
    root = entry.parent
    pending = [entry]
    sources = {}
    explicit = False
    while pending and len(sources) < 1024:
        path = pending.pop()
        if path in sources:
            continue
        try:
            info = declarations(tokens(path.read_text(encoding='utf-8')))
        except (OSError, UnicodeError):
            continue
        sources[path] = info
        for name, _, _ in info['imports'] + info['exports']:
            if name == 'veyra/jsx':
                explicit = True
            target = source_path(root, path, name)
            if target is not None and target not in sources:
                pending.append(target)

    def exported_local(path, name):
        pending = [(path, name)]
        visited = set()
        while pending:
            path, name = pending.pop()
            key = (path, name)
            if key in visited or path not in sources:
                continue
            visited.add(key)
            info = sources[path]
            if name == 'jsx' and info['local_jsx']:
                return path
            for module, names, _ in info['exports']:
                for original, alias in names:
                    if alias != name:
                        continue
                    target = source_path(root, path, module)
                    if target is not None:
                        pending.append((target, original))
                    elif module is None:
                        if original == 'jsx' and info['local_jsx']:
                            return path
                        for imported, bindings, _ in info['imports']:
                            for remote, local in bindings:
                                target = source_path(root, path, imported)
                                if local == original and target is not None:
                                    pending.append((target, remote))
        return None

    for path, info in sources.items():
        for namespace, name in info['calls']:
            if namespace is None and name == 'jsx' and info['local_jsx']:
                return True, path
            for imported, bindings, imported_namespace in info['imports']:
                target = source_path(root, path, imported)
                if target is None:
                    continue
                if namespace is not None and namespace == imported_namespace:
                    found = exported_local(target, name)
                    if found is not None:
                        return True, found
                elif namespace is None:
                    for original, alias in bindings:
                        if alias == name:
                            found = exported_local(target, original)
                            if found is not None:
                                return True, found
    # A token macro can forward a markup capture to a locally declared jsx
    # macro, so the markup and the eventual jsx call need not be adjacent.
    # Do not use this fallback when the package is already imported: that can
    # coexist with an unrelated ordinary macro named jsx.
    if not explicit and any(info['calls'] for info in sources.values()):
        for path, info in sources.items():
            if info['local_jsx'] and (None, 'jsx') in info['all_calls']:
                return True, path
    return explicit, None


def main():
    core = os.environ['VEYRA_SELF_HOST_CORE']
    jsx = os.environ['VEYRA_SELF_HOST_JSX']
    argv = sys.argv[1:]
    source = None
    for argument in argv:
        if argument == '--':
            break
        if argument.endswith('.ve') and not argument.startswith('-'):
            candidate = Path(argument)
            if candidate.is_file():
                source = candidate.resolve()
                break
    executable = core
    if source is not None:
        use_jsx, local_module = choose_extension(source)
        if use_jsx:
            executable = jsx
            if local_module is not None:
                os.environ['VEYRA_JSX_MACRO'] = str(local_module)
    os.execv(executable, [executable, *argv])


if __name__ == '__main__':
    main()
