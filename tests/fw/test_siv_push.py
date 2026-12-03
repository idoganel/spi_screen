"""Exercise the real HTTP client against an in-memory server socket."""

from contextlib import redirect_stderr, redirect_stdout
import http.client
import io
import json
from pathlib import Path
import socket
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import siv_pack
import siv_push
from upload_http import UPLOAD_SEND_BUFFER


class FakeServer:
    def __init__(self, code, body):
        self.code = code
        self.expected = body
        self.request = None
        self.body = bytearray()
        self.wire = None
        self.closed = False
        self.stall = 0
        self.timeout = 0
        self.send_buffer = None

    def setsockopt(self, level, option, value):
        assert self.request is None and self.send_buffer is None
        assert (level, option) == (socket.SOL_SOCKET, socket.SO_SNDBUF)
        self.send_buffer = value

    def sendall(self, data):
        if self.request is None:
            header, end = data.decode('ascii').split('\r\n\r\n')
            assert not end
            self.request, *headers = header.split('\r\n')
            if self.expected:
                assert f'Content-Length: {len(self.expected)}' in headers
            if self.code in (409, 413):
                self.reply({'ok': False, 'reason': 'busy' if self.code == 409 else 'size'})
            elif self.code == 0:
                self.wire = b''
            elif not self.expected:
                self.reply({'ok': True})
            return
        assert self.code == 200 and len(data) <= 16384
        self.body.extend(data)
        if self.request.startswith('POST /ota/install') and len(self.body) == len(data):
            # Advance a fake network wait while the firmware erases its slot.
            self.stall += 65
            if self.stall >= self.timeout:
                raise TimeoutError('peer stalled during erase')
        if len(self.body) == len(self.expected):
            assert self.body == self.expected
            self.reply({'ok': True, 'bytes': 18000, 'chunks': 5,
                        'staged': self.request.startswith('POST /ota/install')})

    def reply(self, result):
        body = json.dumps(result).encode('ascii')
        self.wire = (f'HTTP/1.1 {self.code} Status\r\nContent-Length: {len(body)}\r\n'
                     'Connection: close\r\n\r\n').encode('ascii') + body

    def makefile(self, mode):
        assert mode == 'rb' and self.wire is not None
        return io.BytesIO(self.wire)

    def close(self):
        self.closed = True


def invoke(path, code, data, command, *flags):
    server = FakeServer(code, data)

    def connect(connection):
        assert connection.host == '192.0.2.17'
        server.timeout = connection.timeout
        connection.sock = server

    def readable(sockets, write, error, wait):
        assert sockets == [server] and not write and not error and wait == 0
        return (sockets if server.wire is not None else [], [], [])

    out, err = io.StringIO(), io.StringIO()
    with (patch.object(http.client.HTTPConnection, 'connect', connect),
          patch.object(siv_push.select, 'select', readable), redirect_stdout(out), redirect_stderr(err)):
        status = siv_push.main(['192.0.2.17', *([str(path)] if path else []), f'--{command}', *flags])
    assert server.closed
    assert server.send_buffer == (UPLOAD_SEND_BUFFER if path else None)
    if code in (200, 202):
        assert status == 0 and json.loads(out.getvalue())['ok'] is True
        if path:
            assert '100%' in err.getvalue()
    elif code:
        assert status == 1 and json.loads(out.getvalue())['ok'] is False
        assert f'HTTP {code}' in err.getvalue()
    else:
        assert status == 1 and not out.getvalue() and 'closed connection' in err.getvalue()
    return server


if __name__ == '__main__':
    header = siv_pack.make_header(18000, 4096, (0, 1, 0, 0), bytes(16))
    wire = header + bytes(18000 + 5 * 16)
    with tempfile.TemporaryDirectory(dir=sys.argv[1]) as folder:
        path = Path(folder) / 'fixture.siv'
        path.write_bytes(wire)
        assert invoke(path, 200, wire, 'verify', '--rate', '125').request == 'POST /ota/verify?rate=125 HTTP/1.1'
        assert invoke(path, 409, wire, 'verify', '--rate', '0').request == 'POST /ota/verify?rate=0 HTTP/1.1'
        install = invoke(path, 200, wire, 'install', '--rate', '250')
        assert install.request == 'POST /ota/install?rate=250 HTTP/1.1' and install.stall == 65
        assert not invoke(path, 409, wire, 'install').body
        assert not invoke(path, 413, wire, 'verify').body
        assert not invoke(path, 0, wire, 'verify').body
        for command in ('status', 'accept', 'reject', 'reboot'):
            method = 'GET' if command == 'status' else 'POST'
            assert invoke(None, 202 if command == 'reboot' else 200, b'', command).request == \
                f'{method} /ota/{command} HTTP/1.1'
            assert invoke(None, 409, b'', command).request == f'{method} /ota/{command} HTTP/1.1'
        with patch.object(http.client.HTTPConnection, 'connect', side_effect=AssertionError('opened socket')):
            assert siv_push.main([str(path), '--verify', '--dry-run']) == 0
