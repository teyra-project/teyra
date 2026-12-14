"""Exercise Android arm64 machine frames using the NDK driver in TEYRA_CLANG."""
from pathlib import Path
import sys
import tempfile

from ios_stack_gate import branches, compile_case, nested


def main(compiler):
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        sample = nested(40, 1) + "".join(branches(n) for n in (1, 8, 32))
        compile_case(compiler, directory, "android-release", sample, ("--release",), android=True)
        # Compact aggregate lowering must still reject an unsafe call chain.
        compile_case(
            compiler, directory, "android-chain", nested(60, 12), ("--release",),
            fail="android direct call path", android=True,
        )


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
