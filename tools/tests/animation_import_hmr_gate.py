"""Verify a shared animation on desktop or a dedicated iOS test device.

The iOS test needs an explicit device ID and an unused test bundle.
Success is read from the app's mounted view, not from the copy command.
"""

import argparse
import json
import plistlib
from pathlib import Path
import subprocess
import tempfile
import time
from uuid import uuid4

from desktop_native_hmr_gate import Session, edit


# A reinstall can retain the previous app's data container.
STAMP = "teyra-motion-" + uuid4().hex + ".txt"

FILES = {
    "motion.te": '''import { animation } from "std/ui/styles";

export animation wave {
    duration: 800ms;
    iterations: infinite;
    easing: easeInOut;

    0% {
        x: 0;
    }

    50% {
        x: 5;
    }

    100% {
        x: 0;
    }
}
''',
    "library/index.te": '''export { wave } from "../motion";
''',
    "first.te": '''import { style } from "std/ui/styles";
import { wave } from "./motion";

export style first {
    action: Button {
        radius: 12;
        background: 0xff3467d9;
        animation: wave;
    }
}
''',
    "second.te": '''import { style } from "std/ui/styles";
import { wave as offset } from "./library/index";

export style second {
    action: Button {
        variants {
            danger {
                background: 0xffba3c54;
                animation: offset;
            }
        }
    }
}
''',
    "application.te": '''import { started, appView } from "./app";
import { UIApplication, UIApplicationEvent } from "std/ui/application";

export fn application(): UIApplication {
    let app = new UIApplication { title: "Teyra Motion", view: appView };
    app.on(UIApplicationEvent.Started, started);
    return app;
}
''',
    "app.te": '''import { first } from "./first";
import { second } from "./second";
import { store } from "std/reactivity";
import { Button, Column, Node, Row, Text } from "std/ui";
import { devJsxText } from "std/dev/jsx_patch";
import { style } from "std/ui/styles";
import { canonicalize, readFileRange, readFileTextBounded, writeText } from "std/fs";
import { fromUtf8 } from "std/text";
import { environment } from "std/platform";
import { join } from "std/path";
import { eprint } from "std/io";

import native fn processId(): int from "c" as "getpid";

style local {
    base: Button { radius: 8; }
}

let calls: int = 0;

fn increment() {
    calls += 1;
}

fn probe(node: &Node): int {
    match &node {
        Node.Column(column) => {
            if column.children.length == 3 {
                return match &column.children[2] { Node.Button(button) => int(button.radius), _ => -2 };
            }
            if column.children.length != 1 { return -3; }
            match &column.children[0] {
                Node.Row(row) => {
                    if row.children.length != 3 { return -4; }
                    match &row.children[0] {
                        Node.Button(button) => {
                            if calls == 0 { button.onClick(); }
                            return 100 * calls + int(button.radius);
                        },
                        _ => {},
                    }
                },
                _ => {},
            }
        },
        _ => {},
    }
    return -1;
}

const draft = store(0);
let starts: int = 0;
let previous: string = "";

export fn started() {
    starts += 1;
    const _ = draft.set(37);
}

fn sample(node: &Node): int {
    match &node {
        Node.Button(button) => {
            for (let i = 0; i < button.styleRules.length; i += 1) {
                const rule = &button.styleRules[i];
                if rule.offset == 50.0 { return int(rule.value); }
            }
        },
        _ => {},
    }
    return -1;
}

fn checkReads(path: &string): Result<null, string> {
    const file = canonicalize(path)?;
    if readFileTextBounded(file, 6)? != "motion" { return Err("bounded read failed"); }
    if fromUtf8(readFileRange(file, 1, 3)?)? != "oti" { return Err("range read failed"); }
    return Ok(null);
}

fn record(value: &string, first: bool): Result<null, string> {
    if environment("TEYRA_DEV_JSX_FILE")? == null { return Ok(null); }
    const directory = environment("TMPDIR")? ?? "/tmp";
    const path = join(directory, "teyra-motion-state.txt")?;
    if first {
        writeText(path, "motion")?;
        match checkReads(path) {
            Ok(_) => {},
            Err(message) => {
                writeText(path, "read-error|" + message)?;
                return Err(message);
            },
        }
    }
    writeText(path, value)?;
    return Ok(null);
}

export fn appView(): Node {
    const a = <Button key={701} style={first.action} value="Direct import" />;
    const b = <Button key={702} style={second.action} value="Re-export" variant="danger" />;
    const radius = match &a { Node.Button(button) => int(button.radius), _ => -1 };
    const pid = unsafe processId();
    const direct = sample(a);
    const indirect = sample(b);
    const note: Node | null = null;
    const items = [a, b];
    const tree = (
        <Column gap={8.0}>
            {items}
            {note}
            <Button key={703} onClick={increment} style={local.base} value="Probe" />
        </Column>
    );
    const diagnostic = devJsxText("@diagnostic", "");
    const misplaced = diagnostic.includes("keyframe percentage") &&
        (!diagnostic.startsWith("motion.te:") || !diagnostic.includes("\\n"));
    const status = diagnostic == "" ? "ok" : misplaced ? "bad-location" : "error";
    const state = `motion|${pid}|${starts}|${draft.get()}|${direct}|${indirect}|${radius}|${probe(tree)}|${status}`;
    if previous != state {
        const initial = previous == "";
        previous = state;
        eprint(state);
        match record(state, initial) { Ok(_) => {}, Err(message) => { eprint(message); } }
    }

    return (
        <Column gap={18.0} padding={36.0}>
            <Text size={22.0} value="Teyra Motion" />
            <Text value={state} />
            {tree}
        </Column>
    );
}
''',
    "main.te": '''import { application } from "./application";

fn main(): int => application().start();
''',
}


def run(*command):
    return subprocess.check_output(command, text=True, timeout=45).strip()


def mobile_read(args, root):
    if args.target == "ios-simulator":
        container = run("xcrun", "simctl", "get_app_container", args.device, args.bundle_id, "data")
        return (Path(container) / "tmp" / STAMP).read_text
    stamp = root / "state.txt"

    def read():
        stamp.unlink(missing_ok=True)
        run("xcrun", "devicectl", "device", "copy", "from", "--device", args.device,
            "--domain-type", "appDataContainer", "--domain-identifier", args.bundle_id,
            "--source", "tmp/" + STAMP, "--destination", str(stamp),
            "--quiet", "--timeout", "8")
        return stamp.read_text()
    return read


def exercise(command, args, root, cached=False):
    app = root / "src"
    animation, style = app / "motion.te", app / "first.te"
    session = Session(command, root, args.log.with_suffix(".cached.log") if cached else args.log)
    try:
        session.expect("watching", timeout=300)
        if cached:
            assert any("cached " in line for line in session.history), session.history[-10:]
        read = None if args.target == "desktop" else mobile_read(args, root)

        def observe(expected):
            if read is None:
                return session.until(lambda line: "motion|" in line and line.strip().endswith(expected), timeout=40)
            deadline = time.monotonic() + 40
            last = ""
            while time.monotonic() < deadline:
                try:
                    last = read()
                    if last.startswith("read-error|"):
                        raise AssertionError("App container read failed: " + last.split("|", 1)[1])
                    if last.endswith(expected):
                        return last
                except (FileNotFoundError, subprocess.CalledProcessError):
                    pass
                time.sleep(0.15 if args.target == "ios-device" else 0.01)
            raise AssertionError((expected, last))

        first = observe("|1|37|5|5|12|8|ok")
        pid = first.split("|")[1]

        def save(path, old, new, values):
            start = edit(path, old, new)
            values += "|ok" if values.count("|") == 3 else "|8|ok"
            line = observe("|1|37|" + values)
            assert line == f"motion|{pid}|1|37|{values}", line
            print(f"{path.name} {values} {(time.monotonic() - start) * 1000:.0f} ms", flush=True)

        save(animation, "x: 5;", "x: 19;", "19|19|12")
        save(style, "radius: 12;", "radius: 20;", "19|19|20")
        edit(animation, "50%", "110%")
        line = session.expect("keyframe percentage", timeout=90)
        assert "motion.te" in line, line
        assert observe("|19|19|20|8|error") == f"motion|{pid}|1|37|19|19|20|8|error"
        edit(animation, "110%", "50%")
        session.expect("sent revision", timeout=30)
        assert observe("|19|19|20|8|ok") == f"motion|{pid}|1|37|19|19|20|8|ok"
        edit(animation, "x: 19;", "dim: 0x11000000;")
        line = session.expect("is not supported on Button", timeout=90)
        assert "first.te" in line or "second.te" in line, line
        assert observe("|19|19|20|8|error") == f"motion|{pid}|1|37|19|19|20|8|error"
        save(animation, "dim: 0x11000000;", "x: 28;", "28|28|20")
        save(style, "radius: 20;", "radius: 12;", "28|28|12")
        save(animation, "x: 28;", "x: 5;", "5|5|12")
        # Add an export, switch through an alias, then unlink and remove it.
        # Every read is from the live renderer and includes PID and store.
        extra = ("\nexport animation jump { duration: 340ms; 0% { x: 0; } "
                 "50% { x: 31; } 100% { x: 0; } }\n")
        animation.write_text(animation.read_text() + extra)
        session.expect("sent revision", timeout=30)
        save(style, "import { wave }", "import { jump as wave }", "31|5|12")
        save(style, "radius: 12;", "radius: 18;", "31|5|18")
        save(style, "animation: wave;", "animation: none;", "-1|5|18")
        save(style, "animation: none;", "animation: wave;", "31|5|18")
        save(style, "import { jump as wave }", "import { wave }", "5|5|18")
        animation.write_text(animation.read_text().replace(extra, ""))
        session.expect("sent revision", timeout=30)
        save(style, "    action: Button {\n        radius: 18;",
             "    extra: Text { size: 12; }\n    action: Button {\n        radius: 22;", "5|5|22")
        save(style, "radius: 22;", "radius: 12;", "5|5|12")
        style.write_text(FILES["first.te"])
        session.expect("sent revision", timeout=30)
        # Import a file created after launch, then remove and restore it.
        # Failed reads or non-data edits must leave the last good frame live.
        late = app / "late.te"
        fresh = FILES["motion.te"].replace("x: 5;", "x: 44;")
        late.write_text(fresh)
        save(style, 'from "./motion";', 'from "./late";', "44|5|12")
        save(late, "x: 44;", "x: 52;", "52|5|12")
        valid = late.read_text()
        checkpoint = len(session.history)
        late.unlink()
        assert observe("|52|5|12|8|error") == f"motion|{pid}|1|37|52|5|12|8|error"
        late.write_text(valid)
        assert observe("|52|5|12|8|ok") == f"motion|{pid}|1|37|52|5|12|8|ok"
        late.write_text(fresh + "\nfn unrelated(): int => 4;\n")
        assert observe("|52|5|12|8|error") == f"motion|{pid}|1|37|52|5|12|8|error"
        save(late, late.read_text(), fresh, "44|5|12")
        if read is None:
            assert not any("load sources" in line or "parse edited source" in line
                           for line in session.history[checkpoint:]), session.history[checkpoint:]
        save(style, 'from "./late";', 'from "./motion";', "5|5|12")
        late.unlink()

        page = app / "app.te"
        original = page.read_text()
        button = '<Button key={703} onClick={increment} style={local.base} value="Probe" />'
        before = "{items}\n            {note}\n            " + button
        wrapped = "<Row>" + button + "{note}{items}</Row>"
        save(page, before, wrapped, "5|5|12|108")
        switched = page.read_text().replace("style local {", "style local { big: Button { radius: 23; }")
        save(page, page.read_text(), switched.replace("local.base", "local.big"), "5|5|12|123")
        save(page, page.read_text(), original, "5|5|12|8")
        print(f"{args.target} PID {pid} retained its store, handler and both styles", flush=True)
        if args.target == "ios-simulator":
            # Incompatible logic must rebuild only after a successful check.
            edit(page, "draft.set(37)", 'draft.set("invalid")')
            session.expect("mobile dev · rebuilding application", timeout=60)
            session.expect("mobile dev · kept previous version", timeout=300)
            assert observe("|1|37|5|5|12|8|error") == f"motion|{pid}|1|37|5|5|12|8|error"
            edit(page, 'draft.set("invalid")', "draft.set(41)")
            session.expect("mobile dev · restarted application", timeout=300)
            read = mobile_read(args, root)
            restarted = observe("|1|41|5|5|12|8|ok").split("|")[1]
            assert restarted != pid, restarted
            edit(animation, "x: 5;", "x: 26;")
            observed = observe("|1|41|26|26|12|8|ok")
            assert observed == f"motion|{restarted}|1|41|26|26|12|8|ok", observed
            print("iOS restart and subsequent patch passed", flush=True)
    finally:
        session.stop()


def fixture(args, temp):
    root = temp / "motioncheck"
    command = [str(args.compiler), "run", "--dev"]
    if args.target == "desktop":
        (root / "src").mkdir(parents=True)
        (root / "project.json").write_text('{"name":"motioncheck","type":"app","entry":"src/main.te"}\n')
    else:
        subprocess.run([args.compiler, "create", root.name, "--type", "ui", "--platforms", "ios"],
                       cwd=temp, check=True)
        # The fixture exercises rendering only. A first-launch notification
        # prompt would prevent the application from reaching its first frame.
        info = root / "ios" / "TeyraMobile" / "Info.plist"
        options = plistlib.loads(info.read_bytes())
        options.update(TeyraAlertPushPermission="manual", TeyraVoipPush="disabled")
        info.write_bytes(plistlib.dumps(options, sort_keys=False))
        command += ["--target", args.target, "--device", args.device]
        if args.target == "ios-device":
            if options.get("CFBundleIdentifier") != "$(PRODUCT_BUNDLE_IDENTIFIER)":
                raise RuntimeError("Generated iOS project ignores --bundle-id, refusing to install")
            apps = json.loads(run("xcrun", "devicectl", "device", "info", "apps", "--device", args.device,
                                  "--bundle-id", args.bundle_id, "--quiet", "--json-output", "-"))
            if apps["result"]["apps"]:
                raise RuntimeError("Use an unused test bundle ID")
            command += ["--team", args.team, "--personal-team", "--bundle-id", args.bundle_id]
        else:
            args.bundle_id = "dev.teyra.app.motioncheck"
    for name, contents in FILES.items():
        path = root / "src" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(contents.replace("teyra-motion-state.txt", STAMP))
    exercise(command, args, root)
    if args.target == "desktop":
        exercise(command, args, root, cached=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--target", choices=["desktop", "ios-device", "ios-simulator"], default="desktop")
    parser.add_argument("--device")
    parser.add_argument("--team")
    parser.add_argument("--bundle-id")
    opts = parser.parse_args()
    if opts.target != "desktop" and not opts.device:
        parser.error("Pass the identifier of a dedicated test device with --device")
    if opts.target == "ios-device" and not (opts.team and opts.bundle_id):
        parser.error("Pass --team and a dedicated --bundle-id for signing")
    opts.compiler = opts.compiler.resolve()
    opts.log = opts.log.resolve()
    with tempfile.TemporaryDirectory(prefix="teyra-animation-import-") as directory:
        fixture(opts, Path(directory).resolve())
