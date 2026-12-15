"""Verify the pool with two local origins. Run with a compiled client.te path."""
from collections import defaultdict
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import itertools
import socket
import ssl
from pathlib import Path
import subprocess
import sys
import threading
import time

requests = defaultdict(list)
serials = itertools.count(1)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def setup(self):
        super().setup()
        self.connection.settimeout(5)
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.number = next(serials)

    def log_message(self, *args):
        pass

    def do_GET(self):
        path = self.path
        requests[path].append(self.number)
        if path == "/retry" and len(requests[path]) == 1 or path == "/never-replay":
            self.close_connection = True
            return
        if path in ("/late", "/slow"):
            time.sleep(0.35)
            self.close_connection = True
            return
        if path == "/parallel":
            time.sleep(0.08)

        if path in ("/auth", "/cookie", "/custom-tls", "/next-custom"):
            assert self.headers.get("Connection", "").lower() == "close"
        if path == "/legacy":
            self.wfile.write(b"HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nOK")
            return
        if path == "/short-utf8":
            data = "т🚀".encode("utf-8")
            self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n")
            for byte in data:
                self.wfile.write(bytes([byte]))
                time.sleep(0.003)
            return
        if path == "/trailer-close":
            wire = b"Transfer-Encoding: chunked\r\n\r\n2\r\nOK\r\n0\r\nConnection: close\r\n\r\n"
        elif path == "/chunked":
            wire = b"Transfer-Encoding: chunked\r\n\r\n1\r\nO\r\n1\r\nK\r\n0\r\nX-Trace: done\r\n\r\n"
        elif path == "/head":
            wire = b"Content-Length: 256\r\n\r\n"
        elif path == "/close":
            wire = b"Connection: keep-alive, Close\r\nContent-Length: 2\r\n\r\nOK"
        elif path == "/invalid":
            wire = b"Content-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"
        elif path == "/extra":
            wire = b"Content-Length: 2\r\n\r\nOKunexpected"
        elif path == "/large":
            wire = b"Content-Length: 3\r\n\r\nBAD"
        else:
            wire = b"Content-Length: 2\r\n\r\nOK"
        self.wfile.write(b"HTTP/1.1 200 OK\r\n" + wire)

    do_HEAD = do_GET

    def do_POST(self):
        assert self.rfile.read(int(self.headers["Content-Length"])) == b"{}"
        self.do_GET()


def single(path):
    assert len(requests[path]) == 1, dict(requests)
    return requests[path][0]


def main():
    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as a, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as b:
        for server in (a, b):
            threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            subprocess.run([sys.argv[1], str(a.server_port), str(b.server_port)], timeout=20, check=True)
        finally:
            a.shutdown()
            b.shutdown()
    assert single("/one") == single("/chunked") == single("/three") == single("/head") == single("/close")
    assert single("/other") != single("/one")
    assert single("/fresh") != single("/close")
    assert single("/fresh") == single("/extra") != single("/after-extra")
    assert requests["/retry"] == [single("/stale"), single("/never-replay")]
    assert single("/never-replay") != single("/after-post")
    for first, second in [
        ("/large", "/after-limit"), ("/invalid", "/after-invalid"), ("/slow", "/after-cancel"),
        ("/late", "/after-timeout"), ("/parallel", "/concurrent"),
    ]:
        assert single(first) != single(second), dict(requests)
    assert single("/last") not in [single("/parallel"), single("/concurrent"), single("/other")]
    assert single("/auth") != single("/cookie") != single("/after-auth")
    assert single("/after-invalid") == single("/after-auth") == single("/legacy")
    assert single("/legacy") != single("/after-legacy")
    assert single("/short-utf8") == single("/after-legacy") == single("/trailer-close")
    assert single("/new-origin") != single("/trailer-close")
    if "--tls" in sys.argv[2:]:
        assets = Path(__file__).resolve().parent.parent / "tls"
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(assets / "localhost.pem", assets / "localhost-key.pem")
        context.set_alpn_protocols(["http/1.1"])
        with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
            server.socket = context.wrap_socket(server.socket, server_side=True)
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                subprocess.run([sys.argv[1], str(server.server_port), str(assets / "localhost.pem"),
                                str(assets / "otherhost.pem")], timeout=20, check=True)
            finally:
                server.shutdown()
        assert single("/custom-tls") != single("/next-custom")
        assert "/untrusted" not in requests
    print("HTTP pool passed", len(requests), "paths")


if __name__ == "__main__":
    main()
