"""Check upload progress against a paced loopback receiver without Qt or hardware."""

import http.client
from http.server import BaseHTTPRequestHandler
import json
from pathlib import Path
import socket
from socketserver import TCPServer
import struct
import sys
from tempfile import TemporaryDirectory
from threading import Thread
import time
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from demo_gui.settings import Settings, Update
from demo_gui.workers import BoardWorker, Cancel
import siv_pack
import siv_push

PAYLOAD_SIZE = 2 * 1024 * 1024
RECEIVE_BUFFER = 16 * 1024
READ_RATE = 2 * 1024 * 1024
TIMEOUT = 3


class SlowReceiver(BaseHTTPRequestHandler):
    # Exclude read-ahead from the amount of data the server has consumed.
    rbufsize = 0
    timeout = TIMEOUT

    def log_message(self, *args):
        pass

    def do_POST(self):
        self.server.receive_buffer = self.connection.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)
        self.server.route = self.path
        length = int(self.headers['Content-Length'])
        began = time.monotonic()
        while len(self.server.received) < length:
            count = min(16 * 1024, length - len(self.server.received))
            deadline = began + (len(self.server.received) + count) / READ_RATE
            time.sleep(max(0, deadline - time.monotonic()))
            chunk = self.rfile.read(count)
            if not chunk:
                return
            self.server.received.extend(chunk)

        body = json.dumps(self.server.result).encode('ascii')
        self.send_response(200)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


class UploadProgressTests(unittest.TestCase):
    def check_upload(self, filename, payload, route, result, event, upload):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory, \
                TCPServer(('127.0.0.1', 0), SlowReceiver, bind_and_activate=False) as server:
            path = Path(directory) / filename
            path.write_bytes(payload)
            server.socket.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, RECEIVE_BUFFER)
            server.server_bind()
            server.server_activate()
            server.timeout = TIMEOUT
            server.received = bytearray()
            server.result = result
            thread = Thread(target=server.handle_request, daemon=True)
            thread.start()

            callbacks, meter_ticks, session_totals = [], [], []

            def observe(kind, value):
                if kind == event:
                    meter_ticks.append((value[0], worker.session.ota_state))
                if kind == 'net':
                    session_totals.append(value['session_bytes'])

            worker = BoardWorker(Settings(), observe)
            if event == 'progress':
                worker.emit('update_start', False)
            meter = worker.meter(event)

            def progress(sent, total):
                callbacks.append((sent, total, len(server.received)))
                meter(sent, total)

            try:
                self.assertEqual(upload(worker, path, server.server_address[1], progress), result)
            finally:
                thread.join(TIMEOUT)

            self.assertFalse(thread.is_alive())
            self.assertEqual(server.route, route)
            self.assertEqual(server.received, payload)

        self.assertGreater(len(callbacks), 1)
        self.assertLess(callbacks[0][0], len(payload) // 4)
        self.assertEqual(callbacks[-1][0], len(payload))
        max_ahead = 64 * 1024 + server.receive_buffer + 16 * 1024
        for sent, total, received in callbacks:
            self.assertEqual(total, len(payload))
            self.assertLessEqual(sent - received, max_ahead,
                                 f'callback at {sent:,} bytes, receiver at {received:,}')
        self.assertGreater(len(meter_ticks), 1)
        self.assertEqual(session_totals, [sent for sent, _ in meter_ticks])
        self.assertEqual(session_totals, sorted(set(session_totals)))
        self.assertEqual(session_totals[-1], len(payload))
        if event == 'progress':
            self.assertEqual([state for _, state in meter_ticks],
                             ['downloading'] * (len(meter_ticks) - 1) + ['authenticating'])

    def test_siv_progress(self):
        chunk = 4096
        count = PAYLOAD_SIZE // chunk
        header = siv_pack.make_header(PAYLOAD_SIZE, chunk, (1, 0, 0, 0), bytes(siv_pack.BLOCK))
        payload = header + bytes(PAYLOAD_SIZE + count * siv_pack.BLOCK)
        result = {'ok': True, 'bytes': PAYLOAD_SIZE, 'chunks': count, 'kb_s': 2000}

        def upload(worker, path, port, progress):
            cancel = Cancel()

            def watched_progress(sent, total):
                self.assertIsNotNone(cancel.socket)
                progress(sent, total)

            # Keep the production address IPv4-only while using an unprivileged test port.
            with patch.object(http.client.HTTPConnection, 'default_port', port), \
                    patch.object(siv_push, 'TIMEOUT', TIMEOUT):
                code, reply = worker.http.update('127.0.0.1', Update('fixture', str(path)),
                                                 0, watched_progress, False, cancel)
            self.assertEqual(code, 200)
            self.assertIsNone(cancel.socket)
            return reply

        self.check_upload('fixture.siv', payload, '/ota/verify?rate=0', result, 'progress', upload)

    def test_pack_progress(self):
        payload = bytearray(b'SPASSET1' + struct.pack('<6I', 1, PAYLOAD_SIZE, 1, 80, 32, 0))
        payload.extend(bytes(PAYLOAD_SIZE - len(payload)))
        crc = zlib.crc32(payload)
        struct.pack_into('<I', payload, 28, crc)
        result = {'ok': True, 'bytes': len(payload), 'crc32': f'{crc:08x}', 'entries': 1, 'kb_s': 2000}

        def upload(worker, path, port, progress):
            reply, rate = worker.http.pack(f'127.0.0.1:{port}', path, progress)
            self.assertGreater(rate, 0)
            return reply

        self.check_upload('fixture.bin', payload, '/pack', result, 'pack', upload)


if __name__ == '__main__':
    unittest.main()
