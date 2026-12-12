"""End-to-end tests against the built CLI and the native stdio language server."""
import hashlib
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading

ROOT = Path(__file__).resolve().parents[1]
CLI = ROOT / "bin" / "teyra"
LSP = ROOT / "bin" / "teyra-lsp"


class Editor:
    def __init__(self, server, root, env=None):
        self.root = root
        self.messages = queue.Queue()
        self.notifications = []
        self.sequence = 0
        self.process = subprocess.Popen([server, "--stdio"], cwd=root, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, env=env)
        threading.Thread(target=self.read, daemon=True).start()
        self.request("initialize", {"processId": None, "rootUri": root.as_uri(), "capabilities": {}})
        self.send("initialized", {})

    def read(self):
        stream = self.process.stdout
        while True:
            line = stream.readline()
            if not line:
                self.messages.put(None)
                return
            if line.lower().startswith(b"content-length:"):
                size = int(line.split(b":")[1])
                while stream.readline().strip():
                    pass
                self.messages.put(json.loads(stream.read(size)))

    def send(self, method, params, number=None):
        message = {"jsonrpc": "2.0", "method": method, "params": params}
        if number is not None:
            message["id"] = number
        data = json.dumps(message, ensure_ascii=False).encode("utf-8")
        self.process.stdin.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
        self.process.stdin.flush()

    def request(self, method, params):
        self.sequence += 1
        self.send(method, params, self.sequence)
        while True:
            message = self.messages.get(timeout=10)
            assert message, self.process.poll()
            if message.get("id") == self.sequence:
                assert "error" not in message, message
                return message["result"]
            self.notifications.append(message)

    def open(self, name, text):
        self.send("textDocument/didOpen", {"textDocument": {"uri": (self.root / name).as_uri(),
                  "languageId": "teyra", "text": text, "version": 1}})

    def edit(self, name, text, version):
        self.send("textDocument/didChange", {"textDocument": {"uri": (self.root / name).as_uri(),
                  "version": version}, "contentChanges": [{"text": text}]})

    def query(self, name, method, text, marker):
        prefix = text[:text.rindex(marker) + len(marker)]
        pos = {"line": prefix.count("\n"), "character": len(prefix.split("\n")[-1].encode("utf-16-le")) // 2}
        return self.request("textDocument/" + method, {
            "textDocument": {"uri": (self.root / name).as_uri()}, "position": pos})

    def close(self):
        self.request("shutdown", None)
        self.send("exit", None)
        self.process.stdin.close()
        self.process.wait(timeout=5)
        assert self.process.returncode == 0


def items(reply):
    return reply.get("items", []) if isinstance(reply, dict) else reply


STYLE = 'import { style } from "std/ui/styles";\n'
ANIM = 'import { animation, style } from "std/ui/styles";\n'
SHEET = ANIM + """export style sheet{action:Button{radius:12;padding:8;color:0xff112233;}
title:Text{bold:true;size:18;}
interactive:Button{background:theme.accent;color:theme.actionText;radius:theme.shape.radius;
&:hover{background:theme.accent.lighten(0.1);}&:pressed{scale:0.96;}
transition{background:150ms ease;scale:spring(300,24);}}
danger: Button extends interactive { background:theme.danger; &:hover{background:theme.danger.darken(0.2);} }
copy: Button extends action {radius:24;}
animated:Button{variants{danger{label{color:theme.danger;}&:pressed{animation:nudge;}}}
sizes{compact{label{size:12;}}}}}
export animation nudge{duration:150ms;easing:easeOut;0%{x:0;}50%{x:-8;}100%{x:0;}}
"""
MAIN = """import { sheet } from "./styles";
import { print } from "std/io";
fn main() {
    print(sheet.action.radius);
    print(sheet.action.color);
    print(sheet.title.bold);
    print(sheet.copy.radius);
    print(sheet.copy.padding);
}
"""
VIEW = """import { Button, Column, Text, Node } from "std/ui";
import { sheet as theme } from "./styles";
fn view(): Node {
    return (
        <Column>
            <Button key={1} value="Accept" style={theme.action} padding={6.0} />
            <Button key={3} value="Delete" style={theme.danger} />
            <Button key={2} value="Next" style={theme.interactive} />
            <Button key={4} value="Drop" style={theme.animated} variant="danger" sizeVariant="compact" />
            <Text style={theme.title} value="Done" />
        </Column>
    );
}
fn main() {}
"""
DOMAINS = """import { server } from "std/net/server";
import { model } from "std/ml/models";
import { packet } from "std/net/packets";
import { motion } from "std/ui/motion";
import { command as cli } from "std/console/commands";
import { print } from "std/io";
export cli options { verbose: Flag { short: "v"; help: "Details"; defaultValue: false; } }
export server api { port: 8080; host: "localhost"; }
export model network { hidden: Linear { input: 4; output: 16; } activation: ReLU {} }
export packet header { payload: Bytes { length: 42; } }
export motion slide { enter: Slide { duration: 0.3; x: -4.0; } }
fn main() {
    print(api.port);
    print(network.hidden.output);
    print(header.payload.length);
    print(options.verbose.short);
    print(slide.enter.x);
}
"""


def command(*args, failure=None, env=None):
    result = subprocess.run([CLI, *args], capture_output=True, text=True, timeout=60, env=env)
    both = result.stdout + result.stderr
    if failure:
        assert result.returncode and failure in both, (args, both)
    else:
        assert result.returncode == 0, (args, both)
    return result.stdout


def test_compiler(root):
    main, styles, view = [root / name for name in ("main.te", "styles.te", "view.te")]
    main.write_text(MAIN)
    styles.write_text(SHEET)
    view.write_text(VIEW)
    formatted = command("fmt", styles, "--stdout")
    assert "    action: Button {\n        radius: 12;\n" in formatted
    assert "    }\n\n    title: Text {" in formatted
    assert "&:pressed {\n            scale: 0.96;" in formatted
    assert "transition {\n            background: 150ms ease;\n            scale: spring(300, 24);" in formatted
    assert "50% {\n        x: -8;" in formatted and "variants {\n            danger {" in formatted
    styles.write_text(formatted)
    assert command("fmt", styles, "--stdout") == formatted
    command("lint", styles)
    assert command("run", main).strip().endswith("12\n4279312947\ntrue\n24\n8")
    command("check", view)
    view.write_text(VIEW.replace('variant="danger"', 'variant="denger"'))
    command("check", view, failure="unknown variant 'denger'")
    view.write_text(VIEW.replace("theme.action", "theme.title"))
    command("check", view, failure="style targets Text, expected Button")
    view.write_text(VIEW)
    extra = root / "extra.te"
    extra.write_text("fn main() { const items = [1, 2]; const flat: int[] = [items]; }")
    command("check", extra, failure="array element has an incompatible type")
    extra.write_text(DOMAINS)
    assert command("run", extra).strip().endswith("8080\n16\n42\nv\n-4")
    extra.write_text(STYLE + "export style sheet {}\nfn main() {}\n")
    command("check", extra)
    command("lint", extra, failure="empty-syntax-declaration")
    cases = [
        (ANIM + "animation clip { duration: 20ms; 0% { x: 0; } 0% { x: 1; } }", "must increase"),
        (ANIM + "animation clip { 0% { x: 0; } 100% { x: 8; } }", "positive duration"),
        (ANIM + "animation clip { duration: 10ms; 0% { x: 0; } 80% { x: 1; } }", "end at 100%"),
        (ANIM + "style s { a: Button { animation: typo; } }", "unknown animation"),
        (ANIM + "animation a { duration: 10ms; 0% { x: 0; } 100% { x: 8; } }"
                " style s { a: Text { animation: a; } }", "is not supported on Text"),
        (STYLE + "style s { a: Button { lable { color: theme.text; } } }", "unknown Button part"),
        ("export style sheet {}", "import its syntax plugin"),
        (STYLE + STYLE + "export style sheet {}", "duplicate syntax binding"),
        (STYLE + "style x { name: Missing {} }", "unknown style target"),
        ('import { model } from "std/ml/models";model x { a: Linear { input: 2; output: 8; } b: ReLU {} '
         'c: Linear { output: 6; input: 4; } }', "expected previous output dimension 8"),
        ('import { command } from "std/console/commands";command cli { a: Flag { short: "a"; } '
         'b: Option { short: "a"; } }', "duplicate short option"),
        (STYLE + "style x { item: Button { size: 2; size: 3; } }", "duplicate syntax field"),
        (STYLE + "style x { item: Button { radius: 1 + 2; } }", "expected"),
        (STYLE + "style x { item: Button { radius: false; } }", "expected size literal"),
        (STYLE + "style x { item: Button extends item {} }", "previous style group"),
        (STYLE + "style x { a: Text {} item: Button extends a {} }", "expected a Button style"),
        (STYLE + "style x { item: Button { padding: theme.accent; } }", "expected size theme token"),
        (STYLE + "style x { item: Button { color: theme.foo; } }", "expected color theme token"),
        (STYLE + "style x { item: Button { color: theme.text.alpha(1.1); } }", "color amount"),
        (STYLE + "style x { item: Button { &:pressed { scale: -1; } } }", "expected size literal"),
        (STYLE + "style x { item: Button { &:hover {} &:hover {} } }", "duplicate style block"),
        (STYLE + "style x { item: TextInput { &:loading {} } }", "unknown TextInput state"),
        (STYLE + "style x { item: Button { transition { padding: 10ms; } } }", "unsupported Button property"),
        (STYLE + "style x { item: Button { transition { opacity: 10ms slow; } } }", "unknown timing curve"),
        (STYLE + "style x { item: Button { transition { scale: spring(0, 5); } } }", "spring stiffness"),
        (STYLE + "style x { item: Button { transition { scale: 30; } } }", "ms"),
        (STYLE + "style x { item: Button { typo: 1; } }", "unknown Button field"),
        (STYLE + "style x { item: Pressable { opacity: 1.5; } }", "opacity must be between"),
        ('import { server } from "std/net/server";server x { port: 70000; }', "port must be between"),
        ('import { model } from "std/ml/models";model x { h: Linear { input: 2; } }', "missing required"),
    ]
    cases.extend([
        ('import { routes } from "std/net/routes"; routes api(spec) { save: Post { path: "/a/{id}/{id}"; } }',
         "duplicate route parameter"),
        ('import { routes } from "std/net/routes"; routes r(spec) { load: Get { path: "relative"; } }',
         "absolute HTTP route"),
        ('import { packet } from "std/net/packets"; packet p(spec) { x: Bits { width: 65; } }', "bit width"),
        ('import { packet } from "std/net/packets"; packet p(spec) { x: Align { bytes: 3; } }', "power of two"),
        ('import { packet } from "std/net/packets"; packet p(spec) { spec: U8 {} }', "duplicate descriptor"),
        ('import { model } from "std/ml/models"; model m(spec) { first: Linear { input: 2; output: 3; }'
         ' activation: ReLU {} last: Linear { input: 2; output: 8; } }', "previous output dimension 3"),
    ])
    for source, error in cases:
        extra.write_text(source + "\nfn main() {}\n")
        command("check", extra, failure=error)
        command("lint", extra, failure=error)
    extra.unlink()
    return formatted


def test_editor(root, formatted):
    editor = Editor(LSP, root)
    try:
        editor.open("main.te", MAIN)
        editor.open("styles.te", formatted)
        hover = editor.query("main.te", "hover", MAIN, "sheet.action.radi")
        assert "radius: float" in hover["contents"]["value"], hover
        target = editor.query("main.te", "definition", MAIN, "sheet.action.radi")
        assert target["uri"] == (root / "styles.te").as_uri(), target
        assert target["range"]["start"] == {"line": 4, "character": 8}, target
        override = editor.query("main.te", "definition", MAIN, "sheet.copy.radi")
        assert "radius: 24;" in formatted.splitlines()[override["range"]["start"]["line"]], override
        inherited = editor.query("main.te", "definition", MAIN, "sheet.copy.padd")
        assert "padding: 8;" in formatted.splitlines()[inherited["range"]["start"]["line"]], inherited
        link = editor.query("styles.te", "definition", formatted, "std/ui/sty")
        assert link["uri"] == "teyra-stdlib:/std/ui/styles.tsp", link
        clip = editor.query("styles.te", "definition", formatted, "animation: nud")
        assert clip and "animation nudge" in formatted.splitlines()[clip["range"]["start"]["line"]], clip
        rules = editor.request("teyra/virtualDocument", {"uri": link["uri"]})
        assert "target Button" in rules and "size radius" in rules
        for marker, expected in [("sheet.", "title"), ("sheet.action.", "radius")]:
            offered = items(editor.query("main.te", "completion", MAIN, marker))
            assert expected in [x["label"] for x in offered], (marker, offered[:5])
        result = editor.request("textDocument/formatting", {
            "textDocument": {"uri": (root / "styles.te").as_uri()},
            "options": {"insertSpaces": True, "tabSize": 4}})
        assert not result or result[0]["newText"] == formatted, result
        assert "states pressed" in rules and "animate scale" in rules
        button = STYLE + "export style sheet { card: Button { "
        probes = [
            (button + "la", "la", "label"),
            (button + "variants { danger { label { co", "{ co", "color"),
            (button + "focus { wi", "{ wi", "width"),
            (ANIM + "animation bounce { du", "{ du", "duration"),
            (ANIM + "animation bounce { 0% { sc", "{ sc", "scale"),
            (ANIM + "animation wave { duration: 50ms; 0% { x: 0; } 100% { x: 1; } }"
             " style s { b: Button { animation: wa", ": wa", "wave"),
            (button + "background: theme.ac", "theme.ac", "accent"),
            (button + "padding: theme.spacing.pa", "spacing.pa", "padding"),
            (button + "&:pre", "&:pre", "pressed"),
            (button + "background: theme.text; &:hover { bac", "{ bac", "background"),
            (button + "transition { sc", "{ sc", "scale"),
            (button + "transition { scale: sp", ": sp", "spring"),
            (button + "transition { background: 150ms ea", "ms ea", "ease"),
            (button + "&:hover { background: theme.accent.li", "accent.li", "lighten"),
            (STYLE + "export style sheet { card: Pressable { rad", "rad", "radius"),
            (STYLE + "export style sheet { card: Pre", "Pre", "Pressable"),
            ('import { sty } from "std/ui/styles";', "{ sty", "style"),
            ('import { style } from "std/ui/sty', "sty", "std/ui/styles"),
            ("export sty", "sty", "style"),
            ('import { style as css } from "std/ui/styles";\ncss styles { button: Button { pad', "pad", "padding"),
        ]
        for version, (source, marker, expected) in enumerate(probes, 2):
            editor.edit("styles.te", source, version)
            hints = items(editor.query("styles.te", "completion", source, marker))
            match = next((x for x in hints if x["label"] == expected), None)
            assert match, (marker, hints[:5])
            if source == "export sty":
                assert match["additionalTextEdits"][0]["newText"] == STYLE
        broken = STYLE + "export style sheet { button: Button { bogus: 1;\nfn after(): int => 4;\nfn next(): int => after();"
        editor.edit("styles.te", broken, len(probes) + 2)
        result = editor.query("styles.te", "definition", broken, "aft")
        assert result and result["range"]["start"]["line"] == 2, result
        editor.edit("styles.te", formatted, len(probes) + 3)
        assert editor.query("main.te", "definition", MAIN, "sheet.action.radi") == target
    finally:
        editor.close()


def test_selectors(root):
    source = ANIM + """export style palette {
        action: Button {
            variants { danger { radius: 5; } other {} }
            sizes { compact { radius: 3; } }
            defaultVariants { variant: danger; sizeVariant: compact; }
            compoundVariants { danger compact { radius: 14; } }
            media (maxWidth: 500, minHeight: 200) { radius: 8; }
        }
        highlight: Button { background: 0x80112233; }
    }
    // 0xff000000
    const ignored = "0xffffffff";
    """
    sheet = root / "palette.te"
    sheet.write_text(source)
    formatted = command("fmt", sheet, "--stdout")
    sheet.write_text(formatted)
    assert command("fmt", sheet, "--stdout") == formatted
    for before, after, reason in (
        ("variant: danger", "variant: fake", "unknown variant"),
        ("danger compact", "danger giant", "unknown sizeVariant"),
        ("minHeight: 200", "minWidth: 900", "empty viewport range"),
        ("maxWidth: 500", "maxDepth: 8", "unknown viewport dimension"),
    ):
        sheet.write_text(source.replace(before, after))
        command("check", sheet, failure=reason)
    sheet.write_text(formatted)
    page = root / "cards.te"
    view = """import { palette as s } from "./palette";
import { Button, Node } from "std/ui";
fn card(): Node {
    return <Button key={3} sizeVariant="compact" style={[s.action, s.highlight]} value="OK" variant="danger" />;
}
"""
    view += "fn main() {}\n"
    page.write_text(view)
    command("check", page)
    editor = Editor(LSP, root)
    try:
        editor.open(page.name, view)
        for marker, expected in [('variant="da', 'danger'), ('sizeVariant="co', 'compact')]:
            reply = items(editor.query(page.name, "completion", view, marker))
            assert [v["label"] for v in reply] == [expected], reply
        editor.open(sheet.name, formatted)
        document = {"textDocument": {"uri": sheet.as_uri()}}
        colors = editor.request("textDocument/documentColor", document)
        assert len(colors) == 1, colors
        assert abs(colors[0]["color"]["alpha"] - 128 / 255) < 0.00001, colors
        result = editor.request("textDocument/colorPresentation", {**document, **colors[0]})
        assert result[0]["textEdit"]["newText"] == "0x80112233", result
    finally:
        editor.close()


def test_animation_imports(root):
    motion = root / "motion.te"
    motion.write_text('import { animation } from "std/ui/styles";\n'
                      'export animation wave { duration: 600ms; 0% { color: theme.text; }'
                      ' 100% { color: theme.accent; } }\n'
                      'animation hidden { duration: 80ms; 0% { x: 0; } 100% { x: 2; } }\n'
                      'export const fake = 1;\n')
    barrel = root / "library"
    barrel.mkdir()
    (barrel / "index.te").write_text('export { wave } from "../motion";\n')
    direct = root / "direct.te"
    direct.write_text(STYLE + 'import { wave } from "./motion";\n'
                      'export style first { base: Button { label { animation: wave; } }'
                      ' child: Button extends base { padding: 9; } }\n')
    alias = root / "alias.te"
    alias.write_text(STYLE + 'import { wave as tint } from "./library/index";\n'
                     'export style second { field: TextInput { placeholder { animation: tint; } } }\n')
    app = root / "use.te"
    app.write_text("""import { first } from "./direct";
import { second } from "./alias";
import { Button, TextInput, Node } from "std/ui";
import { print } from "std/io";

fn main() {
    const button = <Button key={1} value="shared" style={first.child} />;
    match &button {
        Node.Button(value) => {
            print(value.styleRules[1].property);
            print(value.styleRules[1].animation);
            print(value.styleRules[1].duration);
        },
        _ => {},
    }
}
""")
    for path in (motion, direct, alias):
        formatted = command("fmt", path, "--stdout")
        path.write_text(formatted)
        assert command("fmt", path, "--stdout") == formatted
        command("lint", path)
    assert command("run", app).strip().endswith("color\nwave\n600")
    editor = Editor(LSP, root)
    try:
        for path, marker, local in ((direct, "animation: wa", "wave"), (alias, "animation: ti", "tint")):
            source = path.read_text()
            editor.open(path.name, source)
            target = editor.query(path.name, "definition", source, marker)
            assert target and target["uri"] == motion.as_uri(), target
            assert "animation wave" in motion.read_text().splitlines()[target["range"]["start"]["line"]]
            hover = editor.query(path.name, "hover", source, marker)
            assert "animation wave" in hover["contents"]["value"], hover
            partial = source[:source.index(marker) + len(marker)]
            editor.edit(path.name, partial, 2)
            entries = items(editor.query(path.name, "completion", partial, marker))
            assert local in [x["label"] for x in entries], entries
    finally:
        editor.close()
    broken = root / "bad.te"
    for name, error in [("fake", "unknown animation"), ("hidden", "is private")]:
        broken.write_text(STYLE + 'import { ' + name + ' as bad } from "./motion";\n'
                          'style x { item: Text { animation: bad; } }\nfn main() {}\n')
        command("check", broken, failure=error)
    broken.write_text(STYLE + 'import { wave } from "./motion";\n'
                      'style s { item: Dialog { animation: wave; } }\nfn main() {}\n')
    command("check", broken, failure="is not supported on Dialog")


def test_external(root):
    plugin = root / "prefs.tsp"
    plugin.write_text("record config\nrequired port port\nbool tls\nstring mode\nchoices mode safe fast\n")
    if sys.platform != "darwin":
        command("plugins", "prepare", plugin, failure="supported sandbox")
        return
    probe = root / "worker-probe"
    command("build", ROOT / "compiler/tests/syntax_worker_probe.te", "--dev", "-o", probe)
    checked = subprocess.check_output([probe, plugin], timeout=8)
    assert checked.startswith(b"54535001")
    code = command("plugins", "prepare", plugin).strip()
    digest = hashlib.sha256(bytes.fromhex(code)).hexdigest()
    source = f'import {{ config }} from "syntax/{digest}";\n'
    app = root / "external.te"
    good = source + 'import { print } from "std/io";\nexport config web { port: 4443; tls: true; mode: fast; }\nfn main() { print(web.mode); }\n'
    app.write_text(good)
    env = os.environ.copy()
    env.pop("TEYRA_SYNTAX_PLUGIN", None)
    command("check", app, failure="not authorized", env=env)
    env["TEYRA_SYNTAX_PLUGIN"] = code + "01"
    command("check", app, failure="hash does not match", env=env)
    env["TEYRA_SYNTAX_PLUGIN"] = code
    command("check", app, env=env)
    assert command("run", app, env=env).strip().endswith("fast")
    app.write_text(good.replace("mode: fast", 'mode: "safe"'))
    command("check", app, env=env)
    app.write_text(good.replace("mode: fast", "mode: fsta"))
    for action in ("check", "lint"):
        command(action, app, env=env, failure="unknown choice 'fsta' for mode")
    app.write_text(good)
    revoked = env.copy()
    del revoked["TEYRA_SYNTAX_PLUGIN"]
    for action in (("check", "--cache"), ("build", "--dev")):
        command(*action, app, env=env)
        command(*action, app, failure="not authorized", env=revoked)
    command("lint", app, "--max-line-length", "0", env=env)
    command("fmt", app, "--stdout", env=env)
    editor = Editor(LSP, root, env)
    try:
        partial = source + "export config web { po"
        editor.open("external.te", partial)
        result = items(editor.query("external.te", "completion", partial, "po"))
        assert any(x["label"] == "port" for x in result), result[:5]
        enum = source + "config runtime { port: 8080; mode: "
        editor.open("enum.te", enum)
        values = items(editor.query("enum.te", "completion", enum, "mode: "))
        assert {"safe", "fast"}.issubset({x["label"] for x in values}), values[:5]
    finally:
        editor.close()
    for line in ("import native secret", "while true", "unsafe foo", "run /bin/sh"):
        plugin.write_text("record config\n" + line)
        command("plugins", "prepare", plugin, failure="forbidden")
    plugin.write_text("groups g\ntarget A\ninclude A")
    command("plugins", "prepare", plugin, failure="previous target")
    command("--teyra-syntax-worker-v1", "run", "545350010001782aff", failure="operand length")


def test_custom_parts(root):
    if sys.platform != "darwin":
        return
    plugin = root / "badges.tsp"
    plugin.write_text("groups badges\nprofile selectors\ntarget Badge\ncolor tint\nsize inset\n"
                      "part label color tint\npart surface padding inset\nstates pressed\nanimate tint\n")
    code = command("plugins", "prepare", plugin).strip()
    digest = hashlib.sha256(bytes.fromhex(code)).hexdigest()
    env = {**os.environ, "TEYRA_SYNTAX_PLUGIN": code}
    app = root / "badge.te"
    app.write_text(f'import {{ badges }} from "syntax/{digest}";\n' + """import { Node, Text, ComponentStyle, StyleState } from "std/ui";
import { print } from "std/io";
struct Badge {
    style: ComponentStyle;
}
fn Badge.render(self: &move Self): Node {
    const values = self.style.resolve("", "", new StyleState { pressed: true });
    return <Text color={values.color("tint")} size={values.number("inset")} value="badge" />;
}
badges sheet {
    red: Badge {
        label { color: 0xff000000; }
        surface { padding: 16; }
        &:pressed { label { color: 0xff112233; } }
    }
}
fn main() {
    const node = <Badge style={sheet.red} />;
    match &node { Node.Text(v) => { print(v.color); print(v.size); }, _ => {} }
}
""")
    assert command("run", app, env=env).strip().endswith("4279312947\n16")
    app.write_text(app.read_text().replace("label { color:", "label { padding:"))
    command("check", app, env=env, failure="unsupported Badge property")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="teyra-syntax-") as directory:
        project = Path(directory).resolve()
        source = test_compiler(project)
        print("Compiler, JSX, formatter, lint and SDK syntax passed", flush=True)
        test_editor(project, source)
        print("LSP navigation, completion and recovery passed", flush=True)
        test_selectors(project)
        test_animation_imports(project)
        print("Animation imports, re-exports and navigation passed", flush=True)
        test_external(project)
        test_custom_parts(project)
        print("External plugin authorization and isolation checks passed")
