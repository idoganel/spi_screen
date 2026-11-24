"""Exercise the SIV format and UART tools without opening a port."""

import struct
import subprocess
import sys
import tempfile
import zlib
from collections import deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import siv_pack
import siv_send


class FakePort:
    def __init__(self):
        self.data = bytearray()
        self.sequence = 0
        self.retries = 0
        self.duplicates = 0
        self.lines = deque()

    def flush(self):
        pass

    def write(self, frame):
        if frame.startswith(b'SIV LOAD '):
            _, _, size, crc = frame.split()
            self.size, self.crc = int(size), int(crc, 16)
            self.lines.append(b'SIV LOAD READY')
            return len(frame)
        if frame == b'SIV VERIFY\n':
            self.lines.append(b'SIV VERIFY OK')
            return len(frame)
        magic, seq, size = struct.unpack_from('<2sIH', frame)
        assert magic == b'SV' and len(frame) == siv_send.CHUNK + 12 and size <= siv_send.CHUNK
        expected_crc, = struct.unpack_from('<I', frame, len(frame) - 4)
        if zlib.crc32(frame[:-4]) != expected_crc:
            self.retries += 1
            self.lines.append(f'SIV LOAD ACK {self.sequence} 1'.encode())
        elif seq != self.sequence:
            self.duplicates += 1
            self.lines.append(f'SIV LOAD ACK {self.sequence} 2'.encode())
        elif size:
            self.data.extend(frame[8:8 + size])
            self.sequence += 1
            if seq != 2:
                self.lines.append(f'SIV LOAD ACK {seq} 0'.encode())
        elif len(self.data) == self.size and zlib.crc32(self.data) == self.crc:
            self.lines.append(b'SIV LOAD OK')
        else:
            self.lines.append(b'SIV LOAD FAIL reason=crc')
        return len(frame)

    def readline(self):
        return self.lines.popleft() + b'\r\n' if self.lines else b''


def sender():
    data = bytes(range(256)) * 9
    port = FakePort()
    assert siv_send.upload(port, data, timeout=0.01, corrupt_chunk=0) == 'SIV LOAD OK'
    assert port.data == data and port.retries == port.duplicates == 1
    siv_send.write_all(port, b'SIV VERIFY\n')
    assert siv_send.command_result(port, 'VERIFY', timeout=0.01) == 'SIV VERIFY OK'
    port.lines.append(b'SIV INSTALL FAIL reason=tag')
    try:
        siv_send.command_result(port, 'INSTALL', timeout=0.01)
    except RuntimeError as exc:
        assert str(exc) == 'SIV INSTALL FAIL reason=tag'
    else:
        raise AssertionError('a failing command returned success')
    print('SIV sender OK, CRC retry and lost last ACK recovered')


def interop(exe, build, signed=None):
    plain = signed.read_bytes() if signed else bytes(range(256)) * 17 + b'last'
    version = siv_pack.manifest_version(plain) if signed else '1.1.0.0'
    ad = [siv_pack.PRODUCT, version.encode('ascii')]
    with tempfile.TemporaryDirectory(prefix='siv-interop-', dir=build) as temp:
        root = Path(temp)
        source, sealed, restored = (root / n for n in ('plain.bin', 'sealed.siv', 'restored.bin'))
        source.write_bytes(plain)
        expected = siv_pack.seal(siv_pack.DEMO_KEY, plain, ad)
        sealed.write_bytes(expected)
        subprocess.run([exe, 'decrypt', sealed, restored, version], check=True)
        assert restored.read_bytes() == plain
        subprocess.run([exe, 'encrypt', source, sealed, version], check=True)
        assert sealed.read_bytes() == expected
        assert siv_pack.unseal(siv_pack.DEMO_KEY, sealed.read_bytes()) == plain
    print(f'SIV Python/C interop OK bytes={len(plain)}')


if __name__ == '__main__':
    if sys.argv[1] == 'sender':
        sender()
    else:
        try:
            from cryptography.hazmat.primitives.ciphers.aead import AESSIV  # noqa: F401
        except ImportError as exc:
            print(f'SKIP SIV Python/C interop: cannot import cryptography AESSIV ({exc})')
            sys.exit(77)
        interop(sys.argv[2], sys.argv[3], Path(sys.argv[4]) if len(sys.argv) > 4 else None)
