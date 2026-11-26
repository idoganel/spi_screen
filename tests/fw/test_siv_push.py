"""Exercise the real HTTP client against an in-memory server socket."""

from contextlib import redirect_stderr, redirect_stdout
import http.client
import io
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import siv_pack
import siv_push


class FakeServer:
    def __init__(self, code, body):
        self.code = code
        self.expected = body
        self.request = None
        self.body = bytearray()
        self.wire = None
        self.closed = False

    def sendall(self, data):
        if self.request is None:
            header, end = data.decode('ascii').split('\r\n\r\n')
            assert not end
            self.request, *headers = header.split('\r\n')
            assert f'Content-Length: {len(self.expected)}' in headers
            if self.code in (409, 413):
                self.reply({'ok': False, 'reason': 'busy' if self.code == 409 else 'size'})
            elif self.code == 0:
                self.wire = b''
            return
        assert self.code == 200 and len(data) <= 16384
        self.body.extend(data)
        if len(self.body) == len(self.expected):
            assert self.body == self.expected
            self.reply({'ok': True, 'bytes': 18000, 'chunks': 5})

    def reply(self, result):
        body = json.dumps(result).encode('ascii')
        self.wire = (f'HTTP/1.1 {self.code} Status\r\nContent-Length: {len(body)}\r\n'
                     'Connection: close\r\n\r\n').encode('ascii') + body

    def makefile(self, mode):
        assert mode == 'rb' and self.wire is not None
        return io.BytesIO(self.wire)

    def close(self):
        self.closed = True


def invoke(path, code, data, *flags):
    server = FakeServer(code, data)

    def connect(connection):
        assert connection.host == '192.0.2.17'
        connection.sock = server

    def readable(sockets, write, error, wait):
        assert sockets == [server] and not write and not error and wait == 0
        return (sockets if server.wire is not None else [], [], [])

    out, err = io.StringIO(), io.StringIO()
    with (patch.object(http.client.HTTPConnection, 'connect', connect),
          patch.object(siv_push.select, 'select', readable), redirect_stdout(out), redirect_stderr(err)):
        status = siv_push.main(['192.0.2.17', str(path), '--verify', *flags])
    assert server.closed
    if code == 200:
        assert status == 0 and json.loads(out.getvalue())['ok'] is True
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
        assert invoke(path, 200, wire, '--rate', '125').request == 'POST /ota/verify?rate=125 HTTP/1.1'
        assert invoke(path, 409, wire, '--rate', '0').request == 'POST /ota/verify?rate=0 HTTP/1.1'
        assert not invoke(path, 413, wire).body
        assert not invoke(path, 0, wire).body
        with patch.object(http.client.HTTPConnection, 'connect', side_effect=AssertionError('opened socket')):
            assert siv_push.main([str(path), '--verify', '--dry-run']) == 0
