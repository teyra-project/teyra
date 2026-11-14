#!/usr/bin/env python3
import socket

with socket.socket() as listener:
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", 8124))
    listener.listen(1)
    listener.settimeout(8)
    print("READY 127.0.0.1:8124", flush=True)
    connection, _ = listener.accept()
    with connection:
        connection.settimeout(3)
        request = bytearray()
        while b"\r\n\r\n" not in request and len(request) < 65536:
            chunk = connection.recv(4096)
            if not chunk:
                break
            request.extend(chunk)
        first_line = bytes(request).split(b"\r\n", 1)[0]
        print(first_line.decode("ascii", errors="replace"), flush=True)
        body = b'{"ok":1}\n'
        connection.sendall(
            b"HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\nContent-Length: "
            + str(len(body)).encode("ascii")
            + b"\r\nConnection: close\r\n\r\n"
            + body
        )
