"""Stream a PSRAM asset pack over HTTP (standard library only)."""
import argparse
import http.client
import json
from pathlib import Path
import struct
import sys
import time
from urllib.parse import urlencode
import zlib

from upload_http import UPLOAD_CHUNK_SIZE, cli_progress, connect_upload

CAPACITY = 8 * 1024 * 1024 - 4096 - 327680


def inspect_pack(path):
    size = path.stat().st_size
    if not 32 <= size <= CAPACITY:
        raise ValueError(f"pack must be 32..{CAPACITY} bytes for Wi-Fi firmware")
    with path.open('rb') as stream:
        header = stream.read(32)
        if header[:8] != b'SPASSET1' or struct.unpack_from('<I', header, 12)[0] != size:
            raise ValueError('invalid pack header/size')
        expected = struct.unpack_from('<I', header, 28)[0]
        crc = zlib.crc32(header[:28] + b'\0' * 4)
        while chunk := stream.read(65536):
            crc = zlib.crc32(chunk, crc)
    if crc != expected:
        raise ValueError('pack CRC mismatch')
    return size, expected


def request(address, method, path, body=None, timeout=120):
    connection = http.client.HTTPConnection(address, timeout=timeout)
    try:
        connection.request(method, path, body=body, headers={'Content-Length': str(len(body or b''))})
        response = connection.getresponse()
        result = json.loads(response.read(65536))
        if response.status not in (200, 202):
            raise RuntimeError(f'HTTP {response.status}: {result}')
        return result
    finally:
        connection.close()


def push(address, path, timeout=120, *, progress=None):
    size, crc = inspect_pack(path)
    connection = http.client.HTTPConnection(address, timeout=timeout)
    began = time.monotonic()
    try:
        connect_upload(connection)
        connection.putrequest('POST', '/pack')
        connection.putheader('Content-Type', 'application/octet-stream')
        connection.putheader('Content-Length', str(size))
        connection.endheaders()
        sent = 0
        with path.open('rb') as stream:
            while chunk := stream.read(UPLOAD_CHUNK_SIZE):
                connection.send(chunk)
                sent += len(chunk)
                if progress:
                    progress(sent, size)
        response = connection.getresponse()
        result = json.loads(response.read(65536))
        if response.status != 200 or result.get('ok') is not True:
            raise RuntimeError(f'HTTP {response.status}: {result}')
        if result.get('bytes') != size or result.get('crc32') != f'{crc:08x}' or result.get('entries', 0) < 1:
            raise RuntimeError('board reply does not match sent pack')
        elapsed = max(time.monotonic() - began, 0.000001)
        return result, size / elapsed / 1000
    finally:
        connection.close()


def play(address, entry, loops=1):
    return request(address, 'POST', '/play?' + urlencode({'id': entry, 'loops': loops}))


def stop(address, timeout=5):
    """End a running ASSET PLAY: {"ok":true,"playing":0|1}. Older firmware answers HTTP 404 (RuntimeError)."""
    return request(address, 'POST', '/asset/stop', timeout=timeout)


def selftest():
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
    import tempfile
    import threading
    # Local-only fake server is explicitly allowed by A3; no board/LAN access.
    region = struct.pack('<III', 2, 2, 12) + b'\x00\xf8'
    entry = b'fixture\0'.ljust(32, b'\0') + struct.pack('<12I', 3, 1, 1, 1, 30, 1, 2, 0, 112, 14, zlib.crc32(region), 1)
    data = bytearray(b'SPASSET1' + struct.pack('<6I', 1, 126, 1, 80, 32, 0) + entry + region)
    struct.pack_into('<I', data, 28, zlib.crc32(data))
    state = {'uploads': 0, 'plays': 0, 'status': 0, 'stops': 0}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def reply(self, code, result):
            body = json.dumps(result).encode('ascii')
            self.send_response(code)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            if self.path == '/asset/stop':
                state['stops'] += 1
                self.reply(200, {'ok': True, 'playing': state['plays'] - state['stops'] + 1 if state['plays'] else 0})
                return
            if self.path.startswith('/play?'):
                state['plays'] += 1
                self.reply(202, {'ok': True, 'queued': True})
                return
            length = self.headers.get('Content-Length')
            if length is None or int(length) > CAPACITY:
                self.reply(413 if length else 411, {'ok': False})
                return
            received = self.rfile.read(int(length))
            if received != data:
                self.reply(422, {'ok': False, 'reason': 'CRC'})
                return
            state['uploads'] += 1
            self.reply(200, {'ok': True, 'bytes': len(received), 'crc32': f'{struct.unpack_from("<I", data, 28)[0]:08x}',
                             'entries': 1, 'kb_s': 123})

        def do_GET(self):
            state['status'] += 1
            self.reply(200, {'wifi': {'up': True}, 'pack': {'psram_valid': True}, 'last_upload': {'ok': True}})

    root = Path(__file__).resolve().parents[1] / 'build/temp'
    root.mkdir(parents=True, exist_ok=True)
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        address = f'127.0.0.1:{server.server_port}'
        with tempfile.TemporaryDirectory(dir=root) as folder:
            pack = Path(folder) / 'fixture.bin'
            pack.write_bytes(data)
            result, rate = push(address, pack)
            assert result['bytes'] == 126 and rate > 0
            assert play(address, 'fixture')['queued']
            assert stop(address) == {'ok': True, 'playing': 1}
            assert request(address, 'GET', '/status')['pack']['psram_valid']
            pack.write_bytes(data[:-1] + b'\xff')
            try:
                push(address, pack)
            except ValueError:
                pass
            else:
                raise AssertionError('corruption accepted')
            connection = http.client.HTTPConnection(address)
            connection.request('POST', '/pack', b'bad', {'Content-Length': '3'})
            reply = connection.getresponse()
            assert reply.status == 422
            reply.read(); connection.close()
            assert state == {'uploads': 1, 'plays': 1, 'status': 1, 'stops': 1}
    finally:
        server.shutdown(); server.server_close(); thread.join()
    print('packpush selftest PASS (local fake server, streamed POST/CRC/play/status/errors)')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ip', nargs='?')
    parser.add_argument('pack', nargs='?', type=Path)
    parser.add_argument('--play')
    parser.add_argument('--stop', action='store_true', help='stop a running play (POST /asset/stop)')
    parser.add_argument('--loops', type=int, default=1)
    parser.add_argument('--polls', type=int, default=1)
    parser.add_argument('--interval', type=float, default=0.1)
    parser.add_argument('--timeout', type=float, default=120)
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args(argv)
    if args.selftest:
        selftest(); return 0
    if not args.ip or not 1 <= args.loops <= 1000 or not 1 <= args.polls <= 100000 or args.interval < 0 or args.timeout <= 0:
        parser.error('IP, positive timeout/polls and loops 1..1000 required')
    try:
        if args.pack:
            result, rate = push(args.ip, args.pack, args.timeout, progress=cli_progress())
            print(json.dumps(result), f'host_kb_s={rate:.1f}')
        if args.play:
            print(json.dumps(play(args.ip, args.play, args.loops)))
        if args.stop:
            print(json.dumps(stop(args.ip, args.timeout)))
        for i in range(args.polls):
            if i:
                time.sleep(args.interval)
            print(json.dumps(request(args.ip, 'GET', '/status', timeout=args.timeout)))
        return 0
    except (OSError, ValueError, RuntimeError, http.client.HTTPException) as error:
        print(f'PACKPUSH ERROR: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
