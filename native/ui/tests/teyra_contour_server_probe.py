"""Drive the tests/fixtures/native_ui/contour server screens in a real AppKit window.

A local stand-in for the «Контур» server serves one project, its map and
memory, and an event stream. The window shows the map, adds a memory entry,
picks up an entry added by another client through the stream and deletes one.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time

root = Path(__file__).resolve().parents[3]
compiler = Path(os.environ.get('TEYRA_UI_TEST_COMPILER', root/'bin/teyra-jsx'))
library = Path(os.environ.get('TEYRA_UI_TEST_LIBRARY', root/'native/ui/target/release/libteyra_ui_native.dylib'))
if sys.platform != 'darwin':
    raise SystemExit('This integration probe requires macOS.')
if not compiler.is_file() or not library.is_file():
    raise SystemExit('Build the compiler and native UI service first.')

PROJECT = '6f1c2a3e-0000-4000-8000-000000000001'
lock = threading.Lock()
memory = [{'id': 'm-old', 'content': 'Старая запись', 'source': 'проверка', 'pinned': False, 'revision': 1}]
streams: list[queue.Queue] = []
log: list[tuple[str, str, object]] = []


def broadcast(resource):
    with lock:
        for stream in streams:
            stream.put({'type': 'change', 'resource': resource, 'id': None})


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def reply(self, code, value):
        data = json.dumps(value, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header('Content-Type', 'application/json; charset=utf-8')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def body(self):
        length = int(self.headers.get('Content-Length', '0'))
        return json.loads(self.rfile.read(length) or b'{}')

    def do_GET(self):
        base = f'/api/projects/{PROJECT}'
        if self.path == '/api/projects':
            self.reply(200, [{'id': PROJECT, 'name': 'Тестовый проект', 'description': 'Проверка окна'}])
        elif self.path == base:
            self.reply(200, {'project': {'id': PROJECT, 'name': 'Тестовый проект'}, 'modules': [{'name': 'CRM'}],
                             'nodes': [{'id': 'n1', 'title': 'Запрос клиента', 'type': 'screen', 'status': 'draft',
                                        'priority': 'critical', 'description': 'Даты и маршрут'}],
                             'edges': [{'id': 'e1'}]})
        elif self.path == base + '/memory':
            with lock:
                self.reply(200, list(memory))
        elif self.path == base + '/events':
            self.send_response(200)
            self.send_header('Content-Type', 'text/event-stream; charset=utf-8')
            self.send_header('Transfer-Encoding', 'chunked')
            self.end_headers()
            stream = queue.Queue()
            with lock:
                streams.append(stream)
            try:
                self.chunk(': connected\n\n')
                while True:
                    try:
                        event = stream.get(timeout=1)
                        self.chunk('data: ' + json.dumps(event) + '\n\n')
                    except queue.Empty:
                        self.chunk(': keepalive\n\n')
            except OSError:
                pass
            finally:
                with lock:
                    streams.remove(stream)
        else:
            self.reply(404, {'error': 'Не найдено'})

    def chunk(self, text):
        data = text.encode()
        self.wfile.write(b'%x\r\n' % len(data) + data + b'\r\n')
        self.wfile.flush()

    def do_POST(self):
        if self.path != f'/api/projects/{PROJECT}/memory':
            return self.reply(404, {'error': 'Не найдено'})
        content = self.body().get('content', '')
        with lock:
            entry = {'id': f'm{len(log)}', 'content': content, 'source': '', 'pinned': False, 'revision': 1}
            memory.append(entry)
            log.append(('POST', content, None))
        self.reply(201, entry)
        broadcast('memory')
        if content == 'Запись из окна':
            threading.Timer(0.3, other_client).start()

    def do_DELETE(self):
        prefix = f'/api/projects/{PROJECT}/memory/'
        if not self.path.startswith(prefix):
            return self.reply(404, {'error': 'Не найдено'})
        name, revision = self.path[len(prefix):], self.body().get('revision')
        with lock:
            log.append(('DELETE', name, revision))
            memory[:] = [item for item in memory if item['id'] != name]
        self.reply(200, {'ok': True})
        broadcast('memory')


def other_client():
    with lock:
        memory.append({'id': 'm-other', 'content': 'Запись другого клиента', 'source': '', 'pinned': False, 'revision': 1})
    broadcast('memory')


server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
url = f'http://127.0.0.1:{server.server_address[1]}'
with tempfile.TemporaryDirectory(prefix='teyra-ui-contour-server-') as directory:
    folder = Path(directory)
    app = folder/'app'
    shutil.copytree(root/'tests/fixtures/native_ui/contour', app, ignore=shutil.ignore_patterns('dist', '.teyra', '*.dSYM'))
    project = folder/'project'
    project.mkdir()
    (project/'README.md').write_text('# Проект\n', encoding='utf-8')
    inject, program = folder/'inject.dylib', folder/'program'
    subprocess.run(['clang', '-fobjc-arc', '-fblocks', '-dynamiclib', '-Wall', '-Wextra', '-Werror', '-framework', 'Cocoa',
                    str(root/'native/ui/tests/appkit_inject_contour_server.m'), '-o', str(inject)], check=True, timeout=120)
    env = os.environ.copy()
    env['TEYRA_UI_LIBRARY'] = str(library)
    # The Teyra JSX driver selects the app's macro declaration by its exact path.
    env['TEYRA_JSX_MACRO'] = str(app/'jsx.te')
    subprocess.run([str(compiler), 'build', str(app/'main.te'), '-o', str(program)], check=True, capture_output=True, text=True, timeout=180, env=env)
    env['DYLD_INSERT_LIBRARIES'] = str(inject)
    started = time.monotonic()
    result = subprocess.run([str(program), str(project), url], env=env, capture_output=True, text=True, timeout=60)
    with lock:
        events = list(log)
        left = [item['content'] for item in memory]
    expected = [('POST', 'Запись из окна', None), ('DELETE', 'm-old', 1)]
    if result.returncode or events != expected or left != ['Запись из окна', 'Запись другого клиента']:
        raise SystemExit(f'unexpected result {result.returncode}: {events!r} {left!r} {result.stdout!r} {result.stderr!r}')
server.shutdown()
print('TEYRA_APPKIT_CONTOUR_SERVER_OK')
