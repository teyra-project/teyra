#!/usr/bin/env python3
"""Repack the already-built, pinned WebP animation closure deterministically."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import os
import shutil
import tarfile
from pathlib import Path
from tempfile import TemporaryDirectory

SOURCE_SHA = "e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564"
ARCHIVE_SHA = "47697f517c05da4cbea93e0041e9a3731ea4738518d95dc70ffa0d88d1219a1b"
FILES = {
    "lib/libwebpdemux.2.0.17.dylib": "2d3ff930ff4e82356ac85a478e257f374c803fd3d3871d9026cf83c957cf1741",
    "lib/libwebp.7.2.0.dylib": "70a39785456f0c6b42fbb7325a7152585df8e141e471211154891813d920ef34",
    "lib/libsharpyuv.0.1.2.dylib": "89b98255f75466a57eeb309bcde0a9a556ab467efdc0fa38487a751ea7899924",
    "include/webp/demux.h": "9b0d10c0fa1ac2dc750c4d687b038e40a685bb9240cb045759f5b9546017361d",
    "include/webp/mux_types.h": "ca789c9fe2edc52f759cb3888e9171ee44b5c12f2db21458f96176d578bc897e",
    "include/webp/decode.h": "e554551d085f234e930f36b5879a77ef58bfea34c48ebfd620426e63b224025c",
    "include/webp/types.h": "992d2ffe864adb6d80cc91b7a062074d167ed96772f28d104a650148eca31794",
    "licenses/COPYING": "5aec868f669e384a22372a4e8a1a6cd7d44c64cd451f960ca69cc170d1e13acf",
    "licenses/PATENTS": "cc3273e0694ea5896145e0677699b53471b03ea43021ddc50e7923fbb9f5023c",
}
LINKS = {
    "webpdemux": "libwebpdemux.2.0.17.dylib",
    "lib/libwebpdemux.2.dylib": "libwebpdemux.2.0.17.dylib",
    "lib/libwebp.7.dylib": "libwebp.7.2.0.dylib",
    "lib/libsharpyuv.0.dylib": "libsharpyuv.0.1.2.dylib",
}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def make_archive(install: Path, source: Path, output: Path) -> None:
    source_archive = source / "libwebp-1.6.0.tar.gz"
    if sha256(source_archive) != SOURCE_SHA:
        raise SystemExit(f"unexpected upstream source archive: {source_archive}")
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        raise SystemExit(f"refusing to overwrite existing output: {output}")
    with TemporaryDirectory(prefix="veyra-webp-animation-") as temporary:
        stage = Path(temporary)
        for archive_path, expected in FILES.items():
            if archive_path.startswith("lib/"):
                origin = install / "lib" / archive_path.removeprefix("lib/")
            elif archive_path.startswith("include/"):
                origin = install / "include" / archive_path.removeprefix("include/")
            else:
                origin = source / "src/libwebp-1.6.0" / archive_path.removeprefix("licenses/")
            if sha256(origin) != expected:
                raise SystemExit(f"pinned input SHA-256 mismatch: {origin}")
            destination = stage / archive_path
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(origin, destination)
            destination.chmod(0o755 if archive_path.startswith("lib/") else 0o644)
        for archive_path, target in LINKS.items():
            (stage / archive_path).symlink_to(target)
        raw_tar = output.with_suffix(".tar")
        with tarfile.open(raw_tar, "w", format=tarfile.USTAR_FORMAT) as archive:
            for path in sorted(stage.rglob("*"), key=lambda item: item.relative_to(stage).as_posix()):
                relative = path.relative_to(stage).as_posix()
                info = archive.gettarinfo(str(path), arcname=relative)
                info.uid = info.gid = 0
                info.uname = "root"
                info.gname = "wheel"
                info.mtime = 0
                info.mode = 0o777 if path.is_symlink() else (0o755 if path.is_dir() or os.access(path, os.X_OK) else 0o644)
                if path.is_file() and not path.is_symlink():
                    with path.open("rb") as stream:
                        archive.addfile(info, stream)
                else:
                    archive.addfile(info)
        with raw_tar.open("rb") as source_stream, output.open("wb") as output_stream:
            with gzip.GzipFile(filename="", mode="wb", fileobj=output_stream, compresslevel=9, mtime=0) as compressed:
                shutil.copyfileobj(source_stream, compressed)
        raw_tar.unlink()
    actual = sha256(output)
    if ARCHIVE_SHA and actual != ARCHIVE_SHA:
        output.unlink(missing_ok=True)
        raise SystemExit(f"deterministic package SHA mismatch: {actual}")
    print(f"{actual}  {output}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--install-root", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    make_archive(args.install_root.resolve(), args.source_root.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
