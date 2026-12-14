"""Run a live native app. Verify style saves change the mounted view in place."""
import argparse
from pathlib import Path
import tempfile
import time

from desktop_native_hmr_gate import Session, edit

APP = '''import { eprint } from "std/io";
import { store } from "std/reactivity";
import { Button, Node } from "std/ui";
import { UIApplication, UIApplicationEvent } from "std/ui/application";
import { sheet } from "./styles";

import native fn processId(): int from "c" as "getpid";

const draft = store("empty");
let starts: int = 0;

fn started() {
    starts += 1;
    const _ = draft.set("retained");
}

fn view(): Node {
    const node = <Button key={1} padding={9.0} style={sheet.action} value="Style HMR" variant="danger" />;
    match &node {
        Node.Button(button) => {
            const pid = unsafe processId();
            const label = draft.get();
            const radius = int(button.radius);
            const size = int(button.size);
            const pad = int(button.padding);
            let frame = 0;
            for (let i = 0; i < button.styleRules.length; i += 1) {
                const rule = &button.styleRules[i];
                if rule.offset == 50.0 { frame = int(rule.value); }
            }
            eprint(`style|${pid}|${starts}|${label}|${radius}|${size}|${pad}|${frame}`);
        },
        _ => {},
    }
    return node;
}

fn main(): int {
    let app = new UIApplication { title: "Teyra style HMR", width: 300, height: 180, view: view };
    app.on(UIApplicationEvent.Started, started);
    return app.start();
}
'''

STYLES = '''import { animation, style } from "std/ui/styles";

export style sheet {
    action: Button {
        padding: 4;
        variants {
            calm {
                radius: 6;
                label { size: 16; }
            }
            danger {
                radius: 8;
                label { size: 18; color: theme.actionText; }
                animation: wave;
            }
        }
    }
}

animation wave {
    duration: 900ms;
    iterations: infinite;
    0% { x: 0; }
    50% { x: 5; }
    100% { x: 0; }
}
'''


def fixture(compiler, root, log):
    (root / "project.json").write_text('{"name":"style-hot-gate","type":"app","entry":"main.te"}\n')
    main = root / "main.te"
    main.write_text(APP)
    styles = root / "styles.te"
    styles.write_text(STYLES)
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("watching", timeout=240)
        first = session.expect("|1|retained|8|18|9|5", timeout=60)
        pid = first.split("|")[1]
        binary = root / "dist/main"
        original = binary.stat().st_ino

        def save(old, new, state):
            start = edit(styles, old, new)
            session.expect(f"style|{pid}|1|retained|{state}", timeout=30)
            assert binary.stat().st_ino == original
            print(f"{new}: {(time.monotonic() - start) * 1000:.0f} ms", flush=True)

        save("radius: 8", "radius: 14", "14|18|9|5")
        save("size: 18", "size: 24", "14|24|9|5")
        save("x: 5", "x: 12", "14|24|9|12")
        edit(main, 'variant="danger"', 'variant="calm"')
        session.expect(f"style|{pid}|1|retained|6|16|9|0", timeout=30)
        edit(main, 'variant="calm"', 'variant="danger"')
        session.expect(f"style|{pid}|1|retained|14|24|9|12", timeout=30)
        start = len(session.history)
        edit(styles, "50%", "110%")
        session.expect("keyframe percentage", timeout=90)
        phases = "".join(session.history[start:])
        assert "kept previous version" in phases and "› check types" not in phases, phases
        save("110%", "50%", "14|24|9|12")
        save("padding: 4", "padding: 40; radius: 30", "14|24|9|12")
        styles.write_text(STYLES)
        session.expect(f"style|{pid}|1|retained|8|18|9|5", timeout=30)
        assert binary.stat().st_ino == original
        assert all("restart" not in line.lower() for line in session.history if "HMR" in line), session.history
        print("Style updates kept the same process, one app start and the retained store")
    finally:
        session.stop()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="teyra-style-hmr-") as directory:
        fixture(args.compiler.resolve(), Path(directory), args.log.resolve())
