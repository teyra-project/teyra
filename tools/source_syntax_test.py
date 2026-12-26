"""Check the actual CLI, resolver cache and stdio editor on source-level syntax."""
import json
import os
from pathlib import Path
from shutil import copytree
import subprocess
from tempfile import TemporaryDirectory

from syntax_plugins_test import Editor, items

ROOT = Path(__file__).resolve().parents[1]
CLI = Path(os.environ.get("TEYRA_CLI", ROOT / "bin/teyra"))
LSP = Path(os.environ.get("TEYRA_LSP", ROOT / "bin/teyra-lsp"))


def invoke(root, *args, error=None):
    result = subprocess.run([CLI, *args], cwd=root, capture_output=True, text=True, timeout=120)
    output = result.stderr + result.stdout
    if error:
        assert result.returncode == 1 and error in output, (args, error, output)
    else:
        assert result.returncode == 0, (args, output)
    return output


def mobile_hosts():
    # Checking only the app entry misses the native navigation host and its
    # shared cyclic graph of callbacks, stores and view fields.
    for target in ("aarch64-apple-ios15.0", "aarch64-apple-ios15.0-simulator"):
        invoke(ROOT, "check", "--lib", "native/ios/navigation.te", "--target", target)
    for target in ("aarch64-apple-ios15.0", "aarch64-linux-android33"):
        invoke(ROOT, "check", "--lib", "tests/updates/probes/mobile_app_host_probe.te", "--target", target)


def rejections(root):
    invalid = [
        ("const x = 3 else 1;", "requires a Result"),
        ('const x = load() else "wrong";', "incompatible type"),
        ('const x: int | string = load() else "wrong";', "incompatible type"),
        ("const x = .In;", "expected enum type"),
        ("const x: A | B = .In;", "ambiguous enum variant"),
        ("const x: X | Y = { count: 4 };", "ambiguous record literal"),
        ("const x: X = {};", "missing field 'count'"),
        ("const x: X = { ...{ count: 1 }, count: 2, count: 3 };", "duplicate initializer"),
        ("const x: X = { ...4 };", "spread"),
        ("const n = 1; const pair: [&int, &int] = (&n, &n); const [x, y] = pair;", "reference-bearing"),
        ("let n = 1; const ref = &n; const props = { onClick: () => ref + 1 }; "
         "const { onClick } = props; n += 1; const value = onClick();", "reference"),
        ("let xs = [1, 2]; for (const x of xs) { xs.push(x); }", "borrow"),
        ("let xs = [1, 2]; for (let x of xs) { xs.push(x); }", "borrow"),
        ("let xs = [1]; for (const x of xs) { x += 1; }", "assign"),
        ("let xs = [1]; for (let [i, x] of xs.entries()) { i += 1; }", "assign"),
        ("let xs = [1]; for (const x of xs) { const alias = &mut xs; alias.push(2); }", "borrow"),
        ("let xs = [1]; const alias = &xs; for (const x of alias) { xs.push(x); }", "reference"),
        ("let xs = [[1]]; for (const x of xs) { let f = () => x; }", "closure at"),
    ]
    prefix = """enum A { In, Out }
enum B { In }
struct X { count: int; }
struct Y { count: int; }
fn load(): Result<int, string> => Ok(2);
"""
    for code, message in invalid:
        (root / "bad.te").write_text(prefix + "fn main() { " + code + " }\n")
        invoke(root, "check", "bad.te", error=message)
    for projection in ("props", "{ ...props }"):
        (root / "bad.te").write_text(
            "fn example(): fn(): int { const n = 1; const ptr = &n; "
            "const props = { onClick: (): int => ptr + 1 }; "
            "const { onClick } = " + projection + "; return onClick; }\n"
            "fn main(): int => example()();\n"
        )
        invoke(root, "check", "bad.te", error="outlive")
    (root / "hidden.te").write_text("export struct Secret { private tag: int; }\n")
    (root / "bad.te").write_text('import { Secret } from "./hidden";\nfn main() { const x: Secret = { tag: 1 }; }\n')
    invoke(root, "check", "bad.te", error="private")
    for expression in ("xs", "[1, 2]"):
        (root / "bad.te").write_text("fn wrong(): &int { let xs = [1]; for (const x of " + expression +
                                     ") { return &x; } return &xs[0]; }\nfn main() {}\n")
        invoke(root, "check", "bad.te", error="local")
    for value, error in (("width: 110%", "between 0% and 100%"), ("padding: pill", "base radius"),
                         ("flex: 1px", "unitless"), ("gap: 1%", "dimension")):
        (root / "bad.te").write_text('import { style } from "std/ui/styles";\nstyle s { pane: Column { ' +
                                     value + "; } }\nfn main() {}\n")
        invoke(root, "check", "bad.te", error=error)
    (root / "bad.te").write_text("fn main() { const ok = saveFile() else false; }\n")
    invoke(root, "lint", "bad.te", error="discarded-write-error")
    (root / "bad.te").write_text("fn main() { const ok = saveFile() else return false; }\n")
    invoke(root, "lint", "bad.te")


def nested_jsx(project):
    # Formatting inserts parentheses around the conditional child. The
    # development build adds live field/children closures to each level.
    entry = project / "src/main.te"
    entry.parent.mkdir(parents=True)
    (project / "project.json").write_text('{"type":"app","entry":"src/main.te"}')
    element = ('{visible && <Text align={Align.Center} bold={true} size={16.0} '
               'color={colors.text}>checked</Text>}')
    for _ in range(4):
        element = '<Column height={26.0} background={colors.background}>' + element + '</Column>'
    entry.write_text(
        'import { Align, Column, Node, Text } from "std/ui";\n'
        'struct Palette { background: u32; text: u32; }\n'
        'fn preview(visible: bool, colors: Palette): Node {\n'
        'return <Column gap={visible ? 4.0 : 6.0}>' + element + '</Column>;\n'
        '}\nfn main(): int {\n'
        'const value = preview(true, { background: 0, text: 0xffffffff });\n'
        'return 0;\n}\n'
    )
    invoke(project, "fmt", "src/main.te")
    assert "{visible && (" in " ".join(entry.read_text().split())
    invoke(project, "fmt", "--check", "src/main.te")
    invoke(project, "build", "--dev")


def aliases(project):
    entry = "src/main.te"
    manifest = project / "project.json"
    original = manifest.read_text()
    executable = project / ("probe.exe" if os.name == "nt" else "probe")

    def build(status):
        invoke(project, "build", entry, "--dev", "-o", executable)
        actual = subprocess.run([executable], cwd=project, timeout=10).returncode
        assert actual == status, (actual, status)

    build(0)
    # A previously missing direct candidate must invalidate the warm cache.
    direct = project / "src/features/device.te"
    direct.write_text("export fn device(): int => 3;\n")
    build(2)
    direct.unlink()
    build(0)
    copytree(project / "src/features/counter", project / "src/other")
    manifest.write_text(original.replace('"src/features/counter"', '"src/other"'))
    build(1)
    manifest.write_text(original)
    build(0)
    invoke(project, "check", entry, "--target", "aarch64-apple-ios15.0")
    for bad, reason in [
        ('{"@a":"../escape"}', "project-relative"),
        ('{"@a":"@b","@b":"@a"}', "project-relative"),
        ('{"@a":"x","@a":"y"}', "duplicate import alias"),
        ('{"@":"src"}', "invalid import alias"),
        ('{"std":"src"}', "invalid import alias"),
    ]:
        manifest.write_text('{"aliases":' + bad + "}")
        invoke(project, "check", entry, error=reason)
    manifest.write_text(original)
    escape = project / "src/escape.te"
    escape.write_text('import { x } from "@features/../escape";\nfn main() {}\n')
    invoke(project, "check", "src/escape.te", error="unsafe subpath")
    escape.unlink()


def editor(project):
    name = "src/main.te"
    source = (project / name).read_text()
    client = Editor(LSP, project)
    try:
        client.open(name, source)
        target = project / "src/features/counter/index.te"
        definition = client.query(name, "definition", source, "@features/coun")
        assert definition["uri"] == target.as_uri(), definition
        hover = client.query(name, "hover", source, "if incre")
        assert "increment" in str(hover), hover
        for version, (text, marker, label) in enumerate([
            ('import { extra } from "@features/co";', "@features/co", "@features/counter"),
            ('import { ext } from "@features/counter";', "{ ext", "extra"),
            (source.replace("return 0;", "return extr;"), "return extr", "extra"),
            ('import { style } from "std/ui/styles";\nstyle s { pane: Row { width: fi', "width: fi", "fill")
        ], 2):
            client.edit(name, text, version)
            suggestions = items(client.query(name, "completion", text, marker))
            selected = next((x for x in suggestions if x["label"] == label), None)
            assert selected, (text, suggestions[:5])
            if marker == "return extr":
                assert 'from "@counter"' in selected["additionalTextEdits"][0]["newText"]
        client.edit(name, source, 6)
        edits = client.request("workspace/willRenameFiles", {"files": [{
            "oldUri": target.as_uri(), "newUri": target.with_name("moved.te").as_uri()
        }]})
        changes = edits["changes"][(project / name).as_uri()]
        assert len(changes) == 4 and all(x["newText"] == "@counter/moved" for x in changes), changes
        assert (project / name).read_text() == source
    finally:
        client.close()


def editor_bindings(root):
    name = "bindings.te"
    source = """enum Side { Incoming, Outgoing }

struct User {
    id: int;
    side: Side;
}

fn card({ id: key, side = .Incoming }: User): int {
    return side == Side.Incoming ? key : 0;
}

fn main(): int {
    const user: User = { id: 2, side: .Outgoing };
    const next = { ...user, id: 1 };
    const rows = [next];
    let sum = 0;
    for (const [index, item] of rows.entries()) {
        sum += item.id + index;
    }
    const value: Side = sum == 1 ? .Incoming : .Outgoing;
    return sum + card({ id: 1, side: value });
}
"""
    (root / name).write_text(source)
    invoke(root, "check", name)
    client = Editor(LSP, root)
    try:
        client.open(name, source)
        hints = client.request("textDocument/inlayHint", {
            "textDocument": {"uri": (root / name).as_uri()},
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 20, "character": 0}},
        })
        assert {": User", ": User[]", ": int"} <= {x["label"] for x in hints}, hints
        assert not any(x["position"]["line"] == 12 for x in hints)
        for marker, expected, line in [
            ("? ke", "key: int", 7), ("return sid", "side: Side", 7),
            ("side: .Out", "Side.Outgoing", 0), ("...us", "user: User", 12),
            ("item.i", "id: int", 3), ("+= ite", "item: User", 16),
            ("+ inde", "index: int", 16),
            ("? .In", "Side.Incoming", 0), (" : .Out", "Side.Outgoing", 0),
        ]:
            hover = client.query(name, "hover", source, marker)
            assert expected in hover["contents"]["value"], (marker, hover)
            definition = client.query(name, "definition", source, marker)
            assert definition["range"]["start"]["line"] == line, (marker, definition)
        for version, (before, after, marker, expected) in enumerate([
            ("item.id", "item.", "item.", "id"),
            ("side: .Outgoing", "side: .Ou", "side: .Ou", "Outgoing"),
            ("return side", "return si", "return si", "side"),
            ("? .Incoming", "? .In", "? .In", "Incoming"),
            (" : .Outgoing", " : .Out", " : .Out", "Outgoing"),
            ("sum += item.id", "sum += ite", "+= ite", "item"),
        ], 2):
            text = source.replace(before, after)
            client.edit(name, text, version)
            suggestions = items(client.query(name, "completion", text, marker))
            assert any(x["label"] == expected for x in suggestions), (marker, suggestions[:5])
        suggestions = items(client.query(name, "completion", text, "return su"))
        assert not any(x["label"] in ("index", "item", "key", "side") for x in suggestions)
    finally:
        client.close()


def editor_model_properties(root):
    root.mkdir()
    (root / "model.te").write_text("""import { store } from "std/reactivity";

export struct Account {
    name: string;
    active: bool;
}

export fn Account.initial(): Self => { name: "", active: false };
export const profile = store(Account.initial());
""")
    source = """import { store } from "std/reactivity";
import { profile, Account } from "./model";

const local = store(Account.initial());

fn main(): int {
    const snapshot = profile.value;
    return local.value.active && profile.value.active && snapshot.active ? 1 : 0;
}
"""
    name = "main.te"
    (root / name).write_text(source)
    invoke(root, "check", name)
    client = Editor(LSP, root)
    try:
        client.open(name, source)
        for version, model in enumerate(["local", "profile", "snapshot"], 2):
            before = f"{model}.value" if model != "snapshot" else model
            edit = source.replace(before + ".active", before + ".")
            client.edit(name, edit, version)
            reply = items(client.query(name, "completion", edit, before + "."))
            assert {"active", "name"} <= {item["label"] for item in reply}, (before, reply)
            if model != "snapshot":
                hover = client.query(name, "hover", edit, model + ".val")
                assert "value: Account" in hover["contents"]["value"], hover
            other = "profile" if model == "local" else "local"
            definition = client.query(name, "definition", edit, other + ".value.act")
            assert definition["uri"] == (root / "model.te").as_uri(), definition
            assert definition["range"]["start"]["line"] == 4, definition
    finally:
        client.close()

    # The screen imports only values. A plain edit after the last dot is
    # deliberately incomplete, so the checker cannot supply the answer.
    (root / "state.te").write_text("""import { Account } from "./model";
import { store as create } from "std/reactivity";
import { TextEditor } from "std/ui/input";

export const account = create(Account.initial());
export const email = create(TextEditor.make(""));
export const enabled = create(false);
export const nickname = create("");
""")
    name = "screen.te"
    source = """import { account, email, enabled, nickname } from "./state";
fn main() { const draft = account.value; draft."""
    (root / name).write_text(source)
    client = Editor(LSP, root)
    try:
        client.open(name, source)
        for version, (expr, field) in enumerate([
            ("draft", "active"), ("account.value", "name"),
            ("email.value", "text"), ("nickname.value", "length"),
        ], 2):
            edit = source.replace("draft.", expr + ".")
            client.edit(name, edit, version)
            reply = items(client.query(name, "completion", edit, expr + "."))
            assert field in {item["label"] for item in reply}, (expr, reply[:5])
        text = source.replace("draft.", "enabled.value")
        client.edit(name, text, 6)
        hover = client.query(name, "hover", text, "enabled.val")
        assert "value: bool" in hover["contents"]["value"], hover
    finally:
        client.close()


if __name__ == "__main__":
    with TemporaryDirectory(prefix="teyra-source-") as tmp:
        root = Path(tmp).resolve()
        project = root / "app"
        copytree(ROOT / "tests/fixtures/import-aliases", project)
        rejections(root)
        print("Syntax diagnostics and lints passed")
        nested_jsx(root / "jsx")
        print("Formatted conditional JSX with nested live fields passed")
        aliases(project)
        print("Module identity, precedence, aliases and warm cache passed")
        editor(project)
        editor_bindings(root)
        editor_model_properties(root / "models")
        print("Hover, definition, completion and import moves passed")
        mobile_hosts()
        print("Native navigation types and public update SDK passed")
