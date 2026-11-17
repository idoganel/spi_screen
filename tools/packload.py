"""Upload an asset pack to PSRAM: packload.py COM17 pack.bin (pyserial required)."""
import argparse
from collections import deque
from pathlib import Path
import struct
import sys
import time
import zlib

CAPACITY = 8 * 1024 * 1024 - 4096
CHUNK = 4096


def packet(sequence, data):
    return b'AP' + struct.pack('<IH', sequence, len(data)) + data + struct.pack('<I', zlib.crc32(data))


def write_all(port, data):
    while data:
        count = port.write(data)
        if not count:
            raise OSError('UART write made no progress')
        data = data[count:]
    port.flush()


def response(port, prefixes, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode('ascii', errors='replace').strip()
        if any(line.startswith(prefix) for prefix in prefixes):
            return line
    return None


def check_done(line, data):
    fields = line.split()
    values = dict(item.split('=', 1) for item in fields[3:])
    if (fields[2] != '0' or int(values.get('bytes', '0')) != len(data) or
            int(values.get('crc', '0'), 16) != zlib.crc32(data) or values.get('psram_valid') != '1'):
        raise RuntimeError(f'Upload validation failed: {line}')
    return line


def upload(port, data, baud=1000000, timeout=2.0, corrupt_chunk=None):
    if not 32 <= len(data) <= CAPACITY:
        raise ValueError(f'Pack must be 32..{CAPACITY} bytes')
    if data[:8] != b'SPASSET1' or struct.unpack_from('<I', data, 12)[0] != len(data):
        raise ValueError('Invalid pack header/length')
    if not 115200 <= baud <= 4000000:
        raise ValueError('Baud must be 115200..4000000')
    crc = zlib.crc32(data)
    command = f'ASSET LOAD {len(data)} {crc:08x} {baud}\n'.encode('ascii')
    write_all(port, command)
    if response(port, ('ASSET BAUD ',), timeout) != f'ASSET BAUD {baud}':
        raise RuntimeError('Baud ACK missing; board may need 10 seconds to recover')
    port.baudrate = baud
    if response(port, ('ASSET READY',), timeout) != 'ASSET READY':
        raise RuntimeError('READY missing')
    began = time.monotonic()
    done = None
    for sequence, offset in enumerate(range(0, len(data), CHUNK)):
        chunk = data[offset:offset + CHUNK]
        for attempt in range(12):
            wire = packet(sequence, chunk)
            if sequence == corrupt_chunk and attempt == 0:
                wire = wire[:8] + bytes([wire[8] ^ 1]) + wire[9:]
            write_all(port, wire)
            line = response(port, ('ASSET ACK ', 'ASSET DONE '), timeout)
            if line is None:
                continue
            if line.startswith('ASSET DONE '):
                done = check_done(line, data)
                break
            _, _, seq, status = line.split()
            seq, status = int(seq), int(status)
            if (status == 0 and seq == sequence) or (status == 2 and seq == sequence + 1):
                break
        else:
            raise RuntimeError(f'Chunk {sequence}: retry limit')
        if done:
            break
    # Full transport CRC and metadata/entry CRC validation can take seconds.
    if done is None:
        done = response(port, ('ASSET DONE ',), max(timeout, 30.0))
        if done is None:
            # The receiver caches DONE until the X confirmation or 5s idle.
            sequence = (len(data) - 1) // CHUNK
            write_all(port, packet(sequence, data[sequence * CHUNK:]))
            done = response(port, ('ASSET DONE ',), timeout)
        if done is None:
            raise RuntimeError('DONE missing')
        done = check_done(done, data)
    write_all(port, b'X')
    elapsed = max(time.monotonic() - began, 0.000001)
    return done, len(data) / elapsed / 1000


def selftest():
    class FakePort:
        def __init__(self, bad_done=False):
            self.lines = deque()
            self.data = bytearray()
            self.sequence = 0
            self.baudrate = 115200
            self.bad_done = bad_done
            self.confirmed = False
            self.corruptions = 0

        def write(self, data):
            if data.startswith(b'ASSET LOAD '):
                _, _, size, crc, baud = data.decode().split()
                self.size, self.crc = int(size), crc
                self.lines.extend([f'ASSET BAUD {baud}', 'ASSET READY'])
            elif data == b'X':
                self.confirmed = True
            else:
                assert data[:2] == b'AP'
                seq, n = struct.unpack_from('<IH', data, 2)
                payload = data[8:-4]
                assert len(payload) == n
                if seq != self.sequence:
                    self.lines.append(f'ASSET ACK {self.sequence} 2')
                elif zlib.crc32(payload) != struct.unpack_from('<I', data, len(data) - 4)[0]:
                    self.corruptions += 1
                    self.lines.append(f'ASSET ACK {seq} 1')
                else:
                    self.data.extend(payload)
                    self.sequence += 1
                    # Lose one OK to exercise cumulative duplicate acknowledgement.
                    if seq != 1:
                        self.lines.append(f'ASSET ACK {seq} 0')
                    if len(self.data) == self.size:
                        self.lines.append(f'ASSET DONE {int(self.bad_done)} bytes={self.size} '
                                          f'crc={self.crc} psram_valid={int(not self.bad_done)}')
            return len(data)

        def flush(self):
            pass

        def readline(self):
            return (self.lines.popleft() + '\n').encode() if self.lines else b''

    data = bytearray(b'SPASSET1' + bytes(12000))
    struct.pack_into('<I', data, 12, len(data))
    data = bytes(data)
    port = FakePort()
    upload(port, data, timeout=0.002, corrupt_chunk=0)
    assert bytes(port.data) == data and port.confirmed and port.corruptions == 1
    try:
        upload(FakePort(bad_done=True), data, timeout=0.002)
        raise AssertionError('Bad final validation accepted')
    except RuntimeError:
        pass
    for size in (0, 31, CAPACITY + 1):
        try:
            upload(FakePort(), bytes(size))
            raise AssertionError('Invalid size accepted')
        except ValueError:
            pass
    assert packet(7, b'123456789')[-4:] == bytes.fromhex('2639f4cb')
    print('packload selftest PASS: CRC retry, lost ACK, duplicate, final failure, bounds; no serial import')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('port', nargs='?')
    parser.add_argument('pack', nargs='?', type=Path)
    parser.add_argument('--baud', type=int, default=1000000)
    parser.add_argument('--corrupt-chunk', type=int)
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args()
    if args.selftest:
        selftest()
        return
    if not args.port or args.pack is None:
        parser.error('COM port and pack.bin required')
    data = args.pack.read_bytes()
    import serial
    with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=3) as port:
        try:
            line, speed = upload(port, data, args.baud, corrupt_chunk=args.corrupt_chunk)
            print(f'{line}\nHost achieved {speed:.1f} KB/s')
            time.sleep(0.25)
        finally:
            # Board reopens at 115200 after X or a bounded receive/replay timeout.
            port.baudrate = 115200


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, ImportError, KeyboardInterrupt) as exc:
        print(f'PACKLOAD FAIL {exc or "interrupted"}', file=sys.stderr)
        sys.exit(1)
