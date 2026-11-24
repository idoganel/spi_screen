"""Upload a SIV1 file to the demo console using acknowledged CRC32 frames."""

import argparse
import struct
import sys
import time
import zlib
from pathlib import Path

from siv_pack import MAX_SIZE, read_bounded

CHUNK = 1024
BAUD = 115200


def packet(sequence, data):
    frame = struct.pack('<2sIH', b'SV', sequence, len(data)) + data.ljust(CHUNK, b'\0')
    return frame + struct.pack('<I', zlib.crc32(frame))


def write_all(port, data):
    if port.write(data) != len(data):
        raise RuntimeError('short serial write')
    port.flush()


def response(port, prefixes, timeout, report=None):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode('ascii', errors='replace').strip()
        if line.startswith(prefixes):
            return line
        if report and line.startswith('SIV DATA '):
            report(line)
    return None


def command_result(port, name, timeout, report=None):
    prefix = f'SIV {name} '
    line = response(port, (prefix + 'OK', prefix + 'FAIL '), timeout, report)
    if line is None:
        raise RuntimeError(f'{name} result timed out')
    if line != prefix + 'OK':
        raise RuntimeError(line)
    return line


def upload(port, data, timeout=1.0, corrupt_chunk=None):
    if not 32 <= len(data) <= MAX_SIZE:
        raise ValueError('invalid upload size')
    write_all(port, f'SIV LOAD {len(data)} {zlib.crc32(data):08x}\n'.encode('ascii'))
    ready = response(port, ('SIV LOAD READY', 'SIV LOAD FAIL '), 3 * timeout)
    if ready != 'SIV LOAD READY':
        raise RuntimeError(ready or 'LOAD readiness timed out')
    sequence = 0
    for offset in range(0, len(data), CHUNK):
        frame = packet(sequence, data[offset:offset + CHUNK])
        for attempt in range(8):
            wire = frame
            if sequence == corrupt_chunk and attempt == 0:
                wire = frame[:-1] + bytes([frame[-1] ^ 1])
            write_all(port, wire)
            line = response(port, ('SIV LOAD ACK ', 'SIV LOAD FAIL '), timeout)
            if line is None:
                continue
            if line.startswith('SIV LOAD FAIL '):
                raise RuntimeError(line)
            ack, status = map(int, line.split()[3:])
            if (ack == sequence and status == 0) or (ack == sequence + 1 and status == 2):
                break
        else:
            raise RuntimeError(f'chunk {sequence} retry limit')
        sequence += 1
    write_all(port, packet(sequence, b''))
    return command_result(port, 'LOAD', 3 * timeout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('container', type=Path)
    parser.add_argument('--port')
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--verify', action='store_true')
    parser.add_argument('--install', action='store_true')
    parser.add_argument('--corrupt-chunk', type=int)
    args = parser.parse_args()
    data = read_bounded(args.container)
    if not 32 <= len(data) <= MAX_SIZE:
        raise ValueError('invalid upload size')
    if args.dry_run:
        print(f'SIV LOAD {len(data)} {zlib.crc32(data):08x}')
        print(f'baud={BAUD} chunks={(len(data) + CHUNK - 1) // CHUNK} verify={args.verify} install={args.install}')
        return
    if not args.port:
        parser.error('--port is required unless --dry-run is given')
    import serial
    with serial.Serial(args.port, BAUD, timeout=0.1, write_timeout=3) as port:
        print(upload(port, data, corrupt_chunk=args.corrupt_chunk))
        for enabled, name, timeout in ((args.verify, 'VERIFY', 120), (args.install, 'INSTALL', 180)):
            if enabled:
                write_all(port, f'SIV {name}\n'.encode('ascii'))
                print(command_result(port, name, timeout, lambda line: print(line, flush=True)))


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, RuntimeError, ValueError) as exc:
        print(f'SIV send FAIL {exc}', file=sys.stderr)
        sys.exit(1)
