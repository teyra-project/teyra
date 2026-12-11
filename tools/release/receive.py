#!/usr/bin/env python3
"""Receive the Teyra release payload through the deploy-only SSH account."""

from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from shutil import copyfileobj
import sys
import tarfile
from tempfile import TemporaryDirectory
from urllib.error import URLError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, build_opener

ROOT = Path("/teyra-language/publish")
PLATFORMS = ("macos-arm64", "macos-x64", "linux-arm64", "linux-x64", "windows-x64")
ARCHIVES = {
    name: f"teyra-{name}.{'zip' if name.startswith('windows-') else 'tar.gz'}"
    for name in PLATFORMS
}
METADATA = {"install.sh", "install.ps1", "preview.txt", "SHA256SUMS"}
FILES = set(ARCHIVES.values()) | METADATA
DOWNLOADS = "release-downloads.json"
MAX_ARCHIVE_BYTES = 512 * 1024 * 1024
MAX_METADATA_BYTES = 131072


def release_version(value):
    match = re.fullmatch(r"v([0-9]+)\.([0-9]+)\.([0-9]+)-preview\.([1-9][0-9]*)", value)
    if match is None:
        raise ValueError("invalid release version")
    return tuple(int(part) for part in match.groups())


def read_payload(destination):
    received = set()
    with tarfile.open(fileobj=sys.stdin.buffer, mode="r|gz") as archive:
        for member in archive:
            if (member.name not in FILES and member.name != DOWNLOADS) or member.name in received or not member.isreg():
                raise ValueError("unexpected release file")
            limit = MAX_ARCHIVE_BYTES if member.name in ARCHIVES.values() else MAX_METADATA_BYTES
            if not 0 < member.size <= limit:
                raise ValueError("invalid release file size")
            with archive.extractfile(member) as source, (destination / member.name).open("xb") as out:
                copyfileobj(source, out)
            received.add(member.name)
    if received == FILES:
        return
    if received != METADATA | {DOWNLOADS}:
        raise ValueError("incomplete release payload")
    download_archives(destination)


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *arguments):
        return None


def download_archive(destination, name, url):
    try:
        with build_opener(NoRedirect()).open(url, timeout=45) as source, (destination / name).open("xb") as output:
            total = 0
            while block := source.read(1024 * 1024):
                total += len(block)
                if total > MAX_ARCHIVE_BYTES:
                    raise ValueError("release archive exceeds the size limit")
                output.write(block)
    except (OSError, URLError):
        raise ValueError(f"could not download {name} from GitHub") from None


def download_archives(destination):
    manifest = destination / DOWNLOADS
    links = json.loads(manifest.read_text(encoding="ascii"))
    manifest.unlink()
    if not isinstance(links, dict) or links.keys() != set(ARCHIVES.values()):
        raise ValueError("GitHub download list does not match the release archives")
    for url in links.values():
        if not isinstance(url, str) or len(url) > 8192:
            raise ValueError("invalid GitHub archive URL")
        parsed = urlsplit(url)
        if parsed.scheme != "https" or parsed.netloc != "release-assets.githubusercontent.com":
            raise ValueError("release archives must come from GitHub's HTTPS asset service")
    with ThreadPoolExecutor(max_workers=len(links)) as workers:
        downloads = [workers.submit(download_archive, destination, name, url) for name, url in links.items()]
        for download in downloads:
            download.result()


def digest_file(path):
    digest = sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def validate(destination):
    rows = (destination / "preview.txt").read_text(encoding="ascii").splitlines()
    if len(rows) != len(PLATFORMS) + 2 or rows[0] != "teyra-preview-v1":
        raise ValueError("invalid preview channel")
    version = rows[1].removeprefix("version ")
    if rows[1] == version:
        raise ValueError("missing version in preview channel")
    release_version(version)
    sums = []
    for platform, row in zip(PLATFORMS, rows[2:]):
        name, digest, archive = row.split()
        if name != platform or archive != ARCHIVES[name] or not re.fullmatch(r"[a-f0-9]{64}", digest):
            raise ValueError("invalid archive record")
        if digest_file(destination / archive) != digest:
            raise ValueError("archive checksum mismatch")
        sums.append(f"{digest}  {archive}\n")
    if (destination / "SHA256SUMS").read_text(encoding="ascii") != "".join(sums):
        raise ValueError("checksum file does not match the preview channel")
    return version


def publish():
    import fcntl

    os.umask(0o022)
    with TemporaryDirectory(dir=ROOT, prefix=".upload-") as workspace:
        stage = Path(workspace) / "release"
        stage.mkdir(mode=0o755)
        read_payload(stage)
        version = validate(stage)
        with (ROOT / ".publish-lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            active = ROOT / "current"
            if active.is_symlink() and release_version(active.readlink().name) > release_version(version):
                raise ValueError("a newer release is already published")
            release = ROOT / "releases" / version
            if release.exists():
                if any(digest_file(stage / name) != digest_file(release / name) for name in FILES):
                    raise ValueError("the published release already has different contents")
            else:
                stage.rename(release)
            next_release = Path(workspace) / "current"
            next_release.symlink_to(f"releases/{version}")
            next_release.replace(active)
        print(f"Published Teyra Release Preview {version}")


if __name__ == "__main__":
    try:
        publish()
    except (OSError, ValueError, tarfile.TarError) as failure:
        sys.exit(f"Teyra publication failed: {failure}")
