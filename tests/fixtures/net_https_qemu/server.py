import os, socket, ssl, threading, time

ROOT = '/mnt/tls-fixture'
LOG = '/run/https-fixture-server.log'
def log(message):
    with open(LOG, 'a', buffering=1) as out:
        out.write(message + '\n')

trusted = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
trusted.minimum_version = ssl.TLSVersion.TLSv1_2
trusted.load_cert_chain(ROOT + '/server.pem', ROOT + '/server.key')
untrusted = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
untrusted.minimum_version = ssl.TLSVersion.TLSv1_2
untrusted.load_cert_chain(ROOT + '/untrusted-server.pem', ROOT + '/untrusted-server.key')
def select_context(sock, server_name, initial):
    if server_name == 'untrusted.fixture.test':
        sock.context = untrusted
trusted.set_servername_callback(select_context)

class Server(socket.socket):
    pass

def finish_notify(conn):
    conn.setblocking(False)
    while True:
        try:
            raw = conn.unwrap()
            raw.close()
            return
        except ssl.SSLWantWriteError:
            import select
            select.select([], [conn], [], 1)
        except ssl.SSLWantReadError:
            conn.close()
            return
        except Exception as exc:
            log('CLOSE_NOTIFY_ERROR ' + repr(exc))
            conn.close()
            return

def serve(raw):
    conn = None
    try:
        conn = trusted.wrap_socket(raw, server_side=True)
        data = b''
        while b'\r\n\r\n' not in data and len(data) < 65536:
            part = conn.recv(4096)
            if not part:
                return
            data += part
        request = data.split(b'\r\n', 1)[0].decode('ascii', 'replace')
        path = request.split(' ')[1]
        if path == '/hold':
            while conn.recv(4096):
                pass
            log('CANCEL_CLOSE_NOTIFY')
            return
        body = b'tls-ok'
        response = b'HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\n' + body
        conn.sendall(response)
        if path == '/bare':
            fd = conn.detach()
            os.close(fd)
            log('BARE_EOF_SENT')
            return
        finish_notify(conn)
        log('CLEAN_NOTIFY_SENT ' + path)
    except Exception as exc:
        log('SERVER_ERROR ' + repr(exc))
        if conn is not None:
            try: conn.close()
            except Exception: pass
        else:
            try: raw.close()
            except Exception: pass

listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
listener.bind(('127.0.0.1', 8443))
listener.listen(32)
log('READY')
while True:
    client, _ = listener.accept()
    threading.Thread(target=serve, args=(client,), daemon=True).start()
