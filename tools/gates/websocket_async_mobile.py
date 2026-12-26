"""Run the portable WebSocket client against a loopback peer.

python3 tools/gates/websocket_async_mobile.py ./bin/teyra desktop
python3 tools/gates/websocket_async_mobile.py ./bin/teyra ios <booted-simulator-id>
python3 tools/gates/websocket_async_mobile.py ./bin/teyra android <adb-serial>

Requires Python 3, OpenSSL 3, and the selected platform toolchain. The iOS
probe uses an arm64 simulator. For Android use an arm64 API 33+ test device,
ANDROID_HOME (platform 35), ANDROID_NDK_HOME, javac, d8, and adb on PATH.
No app installation or device-wide trust configuration is required.
"""
import argparse
import base64
import hashlib
import os
import platform
import secrets
import shutil
import socket
import ssl
import struct
import subprocess
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCES = ROOT / "tests/fixtures"
TEMPLATES = ROOT / "compiler/create/mobile_templates"
SCENARIOS = (
    "exchange", "tls", "ec", "rsa", "default", "hostname", "cancel",
    "reentrant", "slow", "upgrade-cancel", "tls-cancel", "deadline", "mismatch", "damaged",
)


def credentials():
    def openssl(*args):
        subprocess.run([os.getenv("OPENSSL", "openssl"), *args], check=True,
                       timeout=30, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1"]
    openssl("req", "-x509", *ec, "-noenc", "-days", "1", "-sha256",
            "-keyout", "ca-key.pem", "-out", "localhost.pem", "-subj", "/CN=Test CA",
            "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign")
    for name in ("localhost", "otherhost", "ec", "rsa"):
        client = name in ("ec", "rsa")
        key = ["-newkey", "rsa:2048"] if name == "rsa" else ec
        cn = "socket-" + name if client else name
        purpose = "clientAuth" if client else "serverAuth\nsubjectAltName=DNS:" + name
        leaf = name + (".pem" if client else "-leaf.pem")
        Path("extensions").write_text("basicConstraints=critical,CA:FALSE\n"
                                     "keyUsage=critical,digitalSignature,keyEncipherment\n"
                                     "extendedKeyUsage=" + purpose + "\n")
        openssl("req", "-new", *key, "-noenc", "-subj", "/CN=" + cn,
                "-keyout", name + "-key.pem", "-out", "request.csr")
        openssl("x509", "-req", "-in", "request.csr", "-days", "1", "-sha256",
                "-CA", "localhost.pem", "-CAkey", "ca-key.pem", "-CAcreateserial",
                "-extfile", "extensions", "-out", leaf)
    # A different key of the same type, then an invalid character in an
    # otherwise valid key. Permissive MIME decoders can ignore the latter.
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256",
            "-out", "mismatch-key.pem")
    raw = Path("ec-key.pem").read_bytes()
    cut = len(raw.splitlines(keepends=True)[0])
    Path("damaged-key.pem").write_bytes(raw[:cut] + b"!" + raw[cut:])


def frame(kind, data, final=True):
    if isinstance(data, str):
        data = data.encode()
    size = len(data)
    if size < 126:
        header = bytes([size])
    elif size <= 65535:
        header = b"\x7e" + struct.pack("!H", size)
    else:
        header = b"\x7f" + struct.pack("!Q", size)
    return bytes([kind | (128 if final else 0)]) + header + data


def exact(peer, length):
    data = bytearray()
    while len(data) < length:
        chunk = peer.recv(length - len(data))
        if not chunk:
            raise EOFError("unexpected disconnect")
        data.extend(chunk)
    return bytes(data)


def receive(peer):
    opcode, size = exact(peer, 2)
    assert opcode & 128 and size & 128, "expected final masked frame"
    size &= 127
    if size == 126:
        size = struct.unpack("!H", exact(peer, 2))[0]
    elif size == 127:
        size = struct.unpack("!Q", exact(peer, 8))[0]
    assert size <= 160357
    mask = exact(peer, 4)
    return opcode & 15, bytes(b ^ mask[i % 4] for i, b in enumerate(exact(peer, size)))


def upgrade(peer, chat=False):
    data = bytearray()
    while not data.endswith(b"\r\n\r\n"):
        assert len(data) < 65536
        data.extend(exact(peer, 1))
    first, *lines = data.decode("ascii").split("\r\n")
    assert first == "GET /ws HTTP/1.1"
    headers = {k.lower(): v.strip() for k, v in (line.split(":", 1) for line in lines if line)}
    key = headers["sec-websocket-key"]
    assert len(base64.b64decode(key)) == 16
    assert headers.get("sec-websocket-protocol") == ("chat" if chat else None)
    protocol = b"Sec-WebSocket-Protocol: chat\r\n" if chat else b""
    proof = hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()
    return (b"HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n"
            + protocol + b"Sec-WebSocket-Accept: " + base64.b64encode(proof) + b"\r\n\r\n")


def exchange(peer):
    noise = frame(1, '{"type":"post","data":{"text":"bad","urgent":2}}')
    post = '{"type":"post","data":{"text":"Привет 🌍","urgent":true}}'.encode()
    split = post.index("🌍".encode()) + 2
    peer.sendall(upgrade(peer, True) + noise + frame(1, post[:split], False))
    assert receive(peer) == (1, b"Hello")
    binary = bytes(i % 251 for i in range(160357))
    assert receive(peer) == (2, binary)
    peer.sendall(frame(9, "ping") + frame(0, post[split:]) +
                 frame(1, '{"type":"refresh","id":"20"}') +
                 frame(1, '{"type":"other"}') + frame(2, binary))
    assert receive(peer) == (10, b"ping")
    peer.sendall(frame(8, b"\x03\xe8done"))
    assert receive(peer) == (8, b"\x03\xe8done")


def tls_session(peer, case):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    if case != "tls":
        ctx.set_alpn_protocols(["http/1.1"])
    name = "otherhost" if case == "hostname" else "localhost"
    ctx.load_cert_chain(name + "-leaf.pem", name + "-key.pem")
    if case in ("ec", "rsa", "mismatch", "damaged"):
        ctx.verify_mode = ssl.CERT_REQUIRED
        ctx.load_verify_locations(cafile="localhost.pem")
    negative = case in ("hostname", "default", "mismatch", "damaged")
    try:
        stream = ctx.wrap_socket(peer, server_side=True)
    except (ssl.SSLError, ConnectionResetError):
        if negative:
            return
        raise
    with stream:
        assert stream.selected_alpn_protocol() == (None if case == "tls" else "http/1.1")
        if negative:
            try:
                assert not stream.recv(1), "unexpected upgrade following TLS failure"
            except (ssl.SSLError, ConnectionResetError):
                pass
            return
        if case in ("ec", "rsa"):
            subject = dict(item for group in stream.getpeercert()["subject"] for item in group)
            assert subject["commonName"] == "socket-" + case
        stream.sendall(upgrade(stream, case != "tls") + frame(1, "pull"))
        assert receive(stream) == (8, b"\x03\xe8local")
        stream.sendall(frame(8, b"\x03\xe8local"))
        try:
            stream.unwrap().close()
        except (ssl.SSLError, ConnectionResetError):
            pass


def session(peer, case):
    if case == "exchange":
        return exchange(peer)
    if case == "slow":
        peer.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        head = upgrade(peer)
        for i in range(0, len(head), 2):
            peer.sendall(head[i:i+2])
            time.sleep(.016)
        peer.sendall(frame(8, b"\x03\xe8"))
        assert receive(peer) == (8, b"\x03\xe8")
        return
    if case in ("cancel", "reentrant", "upgrade-cancel", "tls-cancel", "deadline"):
        if case == "tls-cancel":
            assert exact(peer, 1) == b"\x16"
        else:
            head = upgrade(peer, case == "reentrant")
            if case == "cancel":
                peer.sendall(head)
            elif case == "reentrant":
                peer.sendall(head + frame(1, "close"))
            elif case == "deadline":
                peer.sendall(head[:16])
        try:
            while peer.recv(4096):
                assert case == "tls-cancel"
        except ConnectionResetError:
            pass
        return
    tls_session(peer, case)


def build(compiler, source, output, *args, **extra):
    subprocess.run([compiler, "build", source, "--dev", "-o", output, *args],
                   env={**os.environ, **extra}, timeout=240, check=True)


def simulator(compiler, device):
    sdk = ["xcrun", "--sdk", "iphonesimulator"]
    root = subprocess.check_output([*sdk, "--show-sdk-path"], text=True).strip()
    clang = subprocess.check_output([*sdk, "--find", "clang"], text=True).strip()
    build(compiler, "websocket_async_ios.te", "probe.dylib", "--lib", "--target",
          "aarch64-apple-ios15.0-simulator", SDKROOT=root, TEYRA_CLANG=clang)
    shutil.copyfile(TEMPLATES / "ios_mobile_stream.te.in", "Stream.swift")
    Path("main.swift").write_text("""
import Foundation
let path = URL(fileURLWithPath: CommandLine.arguments[1])
guard FileManager.default.changeCurrentDirectoryPath(path.deletingLastPathComponent().path),
      let image = dlopen(path.path, RTLD_NOW | RTLD_LOCAL),
      let symbol = dlsym(image, "probe_main") else { exit(76) }
exit(unsafeBitCast(symbol, to: (@convention(c) () -> Int32).self)())
""")
    subprocess.run([*sdk, "swiftc", "-target", "arm64-apple-ios15.0-simulator", "-sdk", root,
                    "-swift-version", "5", "Stream.swift", "main.swift", "-o", "probe"], check=True)
    for file in ("probe.dylib", "probe"):
        subprocess.run(["codesign", "-fs", "-", file], check=True)
    return ["xcrun", "simctl", "spawn", device, Path.cwd() / "probe", Path.cwd() / "probe.dylib"]


@contextmanager
def android(compiler, device, port):
    jar = Path(os.environ["ANDROID_HOME"]) / "platforms/android-35/android.jar"
    ndk = Path(os.environ["ANDROID_NDK_HOME"]) / "toolchains/llvm/prebuilt"
    clang = ndk / (platform.system().lower() + "-x86_64") / "bin/aarch64-linux-android33-clang"
    build(compiler, "websocket_async_android.te", "libprobe.so", "--lib", "--target",
          "aarch64-linux-android33", TEYRA_CLANG=str(clang))
    shutil.copyfile(TEMPLATES / "android_mobile_stream.te.in", "TeyraMobileStream.java")
    Path("SocketProbe.java").write_text("""
package dev.teyra.runtime;
public final class SocketProbe {
    public ClassLoader getClassLoader() { return getClass().getClassLoader(); }
    private native int tick();
    public static void main(String[] args) throws Exception {
        System.load(args[0]);
        SocketProbe client = new SocketProbe();
        long deadline = System.nanoTime() + 55000000000L;
        while (System.nanoTime() < deadline) {
            int result = client.tick();
            if (result != -1) System.exit(result);
            Thread.sleep(1);
        }
        System.exit(75);
    }
}
""")
    subprocess.run(["javac", "--release", "17", "-cp", jar, "-d", ".",
                    "TeyraMobileStream.java", "SocketProbe.java"], check=True)
    subprocess.run(["d8", "--min-api", "33", "--lib", jar, "--output", "probe.jar",
                    *Path("dev").rglob("*.class")], check=True)

    adb = ["adb", "-s", device]
    remote = "/data/local/tmp/teyra-websocket-" + secrets.token_hex(8)
    files = ("probe.jar", "libprobe.so", "localhost.pem", "ec.pem", "ec-key.pem",
             "rsa.pem", "rsa-key.pem", "mismatch-key.pem", "damaged-key.pem")

    def call(*args):
        subprocess.run([*adb, *args], check=True, timeout=30)

    call("shell", "mkdir", "-m", "700", remote)
    try:
        call("push", *files, remote + "/")
        call("shell", "chmod", "444", remote + "/probe.jar")
        address = "tcp:" + str(port)
        call("reverse", "--no-rebind", address, address)
        try:
            yield [*adb, "shell", f"cd {remote} && CLASSPATH={remote}/probe.jar "
                   f"app_process /system/bin dev.teyra.runtime.SocketProbe {remote}/libprobe.so"]
        finally:
            call("reverse", "--remove", address)
    finally:
        call("shell", "rm", "-f", *(f"{remote}/{name}" for name in files))
        call("shell", "rmdir", remote)


def run(server, command):
    server.listen()
    server.settimeout(.25)
    deadline = time.monotonic() + 65
    with subprocess.Popen(command) as process:
        try:
            for case in SCENARIOS:
                while time.monotonic() < deadline:
                    try:
                        connection, _ = server.accept()
                        break
                    except socket.timeout:
                        if process.poll() is not None:
                            # Some backends reject mismatched keys before dialing.
                            if case in ("mismatch", "damaged") and process.returncode == 0:
                                return
                            raise RuntimeError(f"client exited before {case}")
                else:
                    raise TimeoutError(case)
                with connection:
                    print("testing", case, flush=True)
                    connection.settimeout(8)
                    session(connection, case)
            if process.wait(timeout=8):
                raise RuntimeError("portable client failed")
        finally:
            if process.poll() is None:
                process.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("target", choices=("desktop", "ios", "android"))
    parser.add_argument("device", nargs="?")
    args = parser.parse_args()
    if args.target != "desktop" and not args.device:
        parser.error("provide the simulator UDID or Android serial explicitly")
    if not __debug__:
        parser.error("this gate requires Python assertions")
    compiler = args.compiler.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="teyra-ws-") as scratch, socket.socket() as server:
        start = Path.cwd()
        os.chdir(scratch)
        try:
            server.bind(("127.0.0.1", 0))
            port = server.getsockname()[1]
            credentials()
            for file in SOURCES.glob("websocket_async_*.te"):
                Path(file.name).write_text(file.read_text().replace(":39152/ws", f":{port}/ws"))
            if args.target == "ios":
                run(server, simulator(compiler, args.device))
            elif args.target == "android":
                with android(compiler, args.device, port) as command:
                    run(server, command)
            else:
                build(compiler, "websocket_async_portable.te", "probe")
                run(server, ["./probe"])
        finally:
            os.chdir(start)
    print("portable WebSocket test passed on", args.target)


if __name__ == "__main__":
    main()
