#!/usr/bin/env python3
"""Round-trip SDK NUT output through ffprobe and an independent FFmpeg process."""
from fractions import Fraction
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def check(compiler, library, folder):
    shutil.copyfile(Path(__file__).with_name("ffv1_writer.inc"), folder / "writer_test.te")
    env = dict(os.environ, TEYRA_FFMPEG_ENCODER_LIBRARY=str(library))
    subprocess.run([compiler, "test", "writer_test.te", "--memory-check", "--jobs", "1"],
                   cwd=folder, timeout=150, check=True, env=env)
    info = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-of", "json", "-show_frames", "-show_streams",
        "-show_entries", "stream=codec_name,time_base,width,height:frame=pts", "out.nut"
    ], cwd=folder, timeout=30))
    stream, = info["streams"]
    assert stream["codec_name"] == "ffv1"
    assert (stream["width"], stream["height"]) == (8, 8)
    actual = [frame["pts"] * Fraction(stream["time_base"]) for frame in info["frames"]]
    assert actual == [Fraction(pts, 30) for pts in (0, 2, 5)], actual
    rgba = subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", "out.nut", "-fps_mode", "passthrough",
        "-f", "rawvideo", "-pix_fmt", "rgba", "pipe:1"
    ], cwd=folder, timeout=30)
    expected = bytes(channel for seed in (10, 100, 180) for i in range(64)
                     for channel in (seed + i, 128 - i, 255 - seed, 4 * i))
    assert rgba == expected, "decoded RGBA differs from the source"
    column = subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", "column.nut", "-fps_mode", "passthrough",
        "-f", "rawvideo", "-pix_fmt", "rgba", "pipe:1"
    ], cwd=folder, timeout=30)
    assert column == bytes((255, 0, 0, 255, 0, 255, 0, 127, 0, 0, 255, 1))
    print("FFV1/NUT: exact timestamps and 780/780 RGBA bytes")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="teyra-ffv1-") as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp).resolve())
