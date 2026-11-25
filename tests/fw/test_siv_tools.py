"""Exercise the SIV format, UART protocol and build policy offline."""

import filecmp
import json
import random
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from collections import deque
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'firmware/siv_demo')]
import audit_build
import siv_pack
import siv_send


class FakePort:
    def __init__(self, container, mode, *, lose=(), split=None):
        self.container = container
        self.mode = mode
        self.lose = set(lose)
        self.split = split
        self.lines = deque()
        self.next = 0
        self.last = None
        self.fragments = deque()
        self.chunks = 0
        self.finishes = 0
        self.bad_frames = 0
        self.duplicates = 0
        self.ready = False
        self.aborted = False
        self.flash_busy = False
        self.fragments.append((siv_pack.HEADER.size, False))
        for i in range(container.count):
            left = siv_pack.BLOCK + container.length(i)
            while left:
                n = min(left, siv_send.PAYLOAD)
                left -= n
                self.fragments.append((n, not left))
        self.fragments.append((0, False))

    def respond(self, line):
        self.lines.append(line.encode() + b'\r\n')

    def flush(self):
        pass

    def readline(self):
        return self.lines.popleft() if self.lines else b''

    def timeout(self):
        self.aborted = True
        self.respond('SIV UPDATE FAIL reason=timeout')

    def write(self, frame):
        assert not self.flash_busy
        if not self.ready:
            size = siv_pack.HEADER.size + self.container.size + siv_pack.BLOCK * self.container.count
            assert frame == f'SIV UPDATE {self.mode} {size} {zlib.crc32(self.container.header):08x}\n'.encode()
            self.ready = True
            self.respond('SIV UPDATE READY')
            return len(frame)
        magic, seq, size = struct.unpack_from('<2sIH', frame)
        assert magic == b'SV' and len(frame) == siv_send.PAYLOAD + 12
        if zlib.crc32(frame[:-4]) != struct.unpack_from('<I', frame, len(frame) - 4)[0]:
            self.bad_frames += 1
            self.respond(f'SIV UPDATE ACK {self.next} 1')
        elif frame == self.last:
            self.duplicates += 1
            self.respond('SIV UPDATE OK' if not size else f'SIV UPDATE ACK {self.next} 3')
        elif seq == self.split:
            self.timeout()
        else:
            assert not self.aborted and seq == self.next
            expected, boundary = self.fragments.popleft()
            assert size == expected
            assert not any(frame[8 + size:-4])
            if not seq:
                assert frame[8:8 + size] == self.container.header
            if boundary:
                self.flash_busy = True
                self.chunks += 1
                self.flash_busy = False
            self.last = frame
            self.next += 1
            if not size:
                assert self.chunks == self.container.count
                self.finishes += 1
            if seq not in self.lose:
                self.respond(f'SIV UPDATE ACK {seq} 0' if size else 'SIV UPDATE OK')
        return len(frame)


def sender(build):
    with tempfile.TemporaryDirectory(dir=build) as temp:
        path = Path(temp) / 'sender.siv'
        header = siv_pack.make_header(8193, 4096, (1, 1, 0, 0), bytes(16))
        path.write_bytes(header + bytes(8193 + 3 * 16))
        with path.open('rb') as handle:
            container = siv_pack.read_container(handle)
        report = []
        # Lose an ordinary ACK, a chunk-boundary ACK and the terminal result.
        port = FakePort(container, 'INSTALL', lose=(2, 5, 12))
        with path.open('rb') as handle:
            result = siv_send.upload(port, handle, 'INSTALL', timeout=.01, boundary_timeout=.02,
                                     corrupt_chunk=1, report=report.append)
        assert result == 'SIV UPDATE OK' and port.chunks == 3 and port.finishes == 1
        assert port.bad_frames == 1 and port.duplicates == 3 and not port.fragments
        assert report[-1] == 'SIV SEND chunk=3/3 bytes=8193'

        # Frame 7 times out mid-chunk, after one chunk reached the sink.
        port = FakePort(container, 'INSTALL', split=7)
        with path.open('rb') as handle:
            try:
                siv_send.upload(port, handle, 'INSTALL', timeout=.01, boundary_timeout=.02)
            except RuntimeError as exc:
                assert str(exc) == 'SIV UPDATE FAIL reason=timeout'
            else:
                raise AssertionError('timeout must fail transfer')
        assert port.aborted and port.chunks == 1 and not port.finishes

        port = FakePort(container, 'VERIFY')
        with path.open('rb') as handle:
            assert siv_send.upload(port, handle, 'VERIFY', stop_after=2) == 'SIV SEND STOPPED chunks=2'
        assert port.chunks == 2 and not port.finishes and len(port.fragments) == 2
        port.timeout()
        assert port.readline() == b'SIV UPDATE FAIL reason=timeout\r\n'
    print('SIV sender lost ACKs, CRC retry, duplicate, timeout and interruption OK')


def reject(call):
    try:
        call()
    except ValueError:
        return
    raise AssertionError('expected failure')


def interop(exe, build):
    try:
        from cryptography.hazmat.primitives.ciphers.aead import AESSIV
    except ModuleNotFoundError as exc:
        if exc.name != 'cryptography':
            raise
        print('SIV interop skipped: cryptography is missing')
        return 77
    assert AESSIV
    rng = random.Random(5297)
    with tempfile.TemporaryDirectory(dir=build) as temp:
        work = Path(temp)
        plain, py, other, c, out, bad = (work / name for name in ('plain', 'py', 'other', 'c', 'out', 'bad'))
        for chunk in siv_pack.CHUNK_SIZES:
            for length in (1, chunk, 2 * chunk + rng.randrange(1, chunk)):
                plain.write_bytes(rng.randbytes(length))
                version = (1, 1, 0, 0)
                file_id = bytes.fromhex('ab35' + '00' * 14)
                siv_pack.encrypt(plain, py, siv_pack.DEMO_KEY, chunk, version, file_id)
                subprocess.run([exe, 'decrypt', py, out, str(chunk)], check=True, capture_output=True)
                assert filecmp.cmp(plain, out, shallow=False)
                subprocess.run([exe, 'encrypt', plain, c, str(chunk)], check=True, capture_output=True)
                assert filecmp.cmp(py, c, shallow=False)
                siv_pack.decrypt(c, out, siv_pack.DEMO_KEY)
                assert filecmp.cmp(plain, out, shallow=False)
            siv_pack.encrypt(plain, other, siv_pack.DEMO_KEY, chunk, version)
            assert not filecmp.cmp(py, other, shallow=False)
            for mutation in ({'flip': 'header'}, {'flip': 'v'}, {'flip': 'c', 'index': 2}, {'swap': (0, 1)},
                             {'duplicate': 0}, {'drop_last': True}, {'truncate': 1}, {'append': plain},
                             {'splice': other, 'index': 1}):
                siv_pack.corrupt(py, bad, **mutation)
                reject(lambda: siv_pack.decrypt(bad, out, siv_pack.DEMO_KEY))
                assert filecmp.cmp(plain, out, shallow=False)
                deleted = work / 'bad-output'
                failed = subprocess.run([exe, 'decrypt', bad, deleted, str(chunk)], capture_output=True)
                assert failed.returncode != 0 and not deleted.exists()
        assert sorted(p.name for p in work.iterdir()) == ['bad', 'c', 'other', 'out', 'plain', 'py']
    print('SIV Python/C interop and mutation cases OK')
    return 0


def policy(build):
    with tempfile.TemporaryDirectory(dir=build) as temp:
        work = Path(temp)
        for name in ('syscfg', 'toolbox'):
            (work / name).mkdir()
        flags = ('tbl_image', 'wsoc_image', 'vendor_image', 'vendor_bl3')
        safe = ('activation_type=sdk_example_key\nsigning_mode=classic_rot\nprimary_vendor_image_version=1.1.0.0\n'
                'fuse_programming_instruction_update=false\nflash_factory_reset=false\nprotected_storage=false\n'
                + ''.join(f'{name}_rollback_enabled=false\n' for name in flags))
        action = work / 'syscfg/action_request_extra.txt'
        action.write_text(safe)
        params = {
            'programming': {'payload_param': {'payload': {'prog_req_content': {
                'fuse_programming_instruction_update': False, 'flash_factory_reset': False, 'protected_storage': False}}}},
            'debug': {'payload_param': {'payload': {'vendor_debug_bypass': {'full_open_vendors_all_ns_debug': True}}}},
        }
        (work / 'syscfg/action_params.json').write_text(json.dumps(params))
        components = {'tbl_container_programming': None, 'protected_storage': ''}
        toolbox = work / 'toolbox/tool_settings.json'

        def check():
            toolbox.write_text(json.dumps({'programming_debug_and_ota_signed_components': components}))
            audit_build.audit_policy(work, '1.1.0.0')

        check()
        for name in (*flags, 'future_component'):
            action.write_text(safe + f'{name}_rollback_enabled=true\n')
            reject(check)
            action.write_text(f'{name}_rollback_enabled=true\n' + safe)
            reject(check)
        action.write_text(safe)
        for flag in (True, 'on', 'yes', None):
            components['rollback_protection'] = flag
            reject(check)
        components['rollback_protection'] = 'no'
        check()
        components['tbl_container_programming'] = 'update-fuses.bin'
        reject(check)
    print('SIV rollback policy rejects modified fixtures')


def signed(image, build):
    with tempfile.TemporaryDirectory(dir=build) as temp:
        sealed, out = Path(temp) / 'real.siv', Path(temp) / 'signed.bin'
        for chunk in siv_pack.CHUNK_SIZES:
            start = time.perf_counter()
            size = siv_pack.encrypt(image, sealed, siv_pack.DEMO_KEY, chunk)
            encrypted = time.perf_counter()
            n = siv_pack.decrypt(sealed, out, siv_pack.DEMO_KEY)
            decrypted = time.perf_counter()
            assert filecmp.cmp(image, out, shallow=False)
            print(f'SIV signed round trip chunk={chunk} plaintext={n} container={size} '
                  f'encrypt_ms={(encrypted - start) * 1000:.3f} decrypt_ms={(decrypted - encrypted) * 1000:.3f}')


if __name__ == '__main__':
    action = sys.argv[1]
    if action == 'interop':
        sys.exit(interop(sys.argv[2], Path(sys.argv[3])))
    if action == 'sender':
        sender(Path(sys.argv[2]))
    elif action == 'policy':
        policy(Path(sys.argv[2]))
    else:
        assert action == 'signed'
        signed(Path(sys.argv[2]), Path(sys.argv[3]))
