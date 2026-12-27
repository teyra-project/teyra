"""Run the two desktop launch readers against actual command-line arguments.

Only the argument readers are reachable. The test never registers schemes,
opens a display, reads the registry or invokes a handler.
"""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]

PROBE = """
import { print } from "std/io";
import { pollLinuxLink } from "./linux_links";
import { pollWindowsLink } from "./windows_links";

fn show(link: string | null) {
    match link {
        value: string => { print(value); },
        null => { print("none"); }
    }
}

fn run(): Result<null, string> {
    show(unsafe pollLinuxLink()?);
    show(unsafe pollLinuxLink()?);
    show(unsafe pollWindowsLink()?);
    show(unsafe pollWindowsLink()?);
    return Ok(null);
}

fn main() {
    match run() { Ok(_) => {}, Err(error) => { panic(error); } }
}
"""


def check(compiler, directory):
    source = ROOT / "native/sdk"
    for file in ("linux_links.te", "windows_links.te", "internal/text.te"):
        text = (source / file).read_text(encoding="utf-8")
        text = text.replace('from "native/internal/text"', 'from "./text"')
        (directory / Path(file).name).write_text(text, encoding="utf-8")
    (directory / "main.te").write_text(PROBE, encoding="utf-8")
    program = directory / "read-links"
    subprocess.run([compiler, "build", "main.te", "-o", program], cwd=directory,
                   check=True, timeout=120)
    first = "notes://entry/123?source=mail&tag=a%3Db"
    second = "https://example.test/view"
    edge = "ab://" + "x" * 2043
    cases = [
        ([], "none"),
        ([first], first),
        ([first, second], first),
        (["--open", first], first),
        (["--option=" + first, second], second),
        (["--config", "a=b", "file name", "123://bad", "bad name://bad"], "none"),
        ([edge], edge),
        ([edge + "x", first], first),
    ]
    for args, expected in cases:
        run = subprocess.run([program, *args], cwd=directory, check=True, timeout=10,
                             capture_output=True, text=True)
        if run.stdout.splitlines() != [expected, "none", expected, "none"]:
            raise AssertionError((args, run.stdout, run.stderr))
    print(f"{len(cases)} launch cases passed on both desktop readers")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="teyra-launch-links-") as folder:
        check(Path(sys.argv[1]).resolve(), Path(folder).resolve())
