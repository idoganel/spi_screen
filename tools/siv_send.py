"""Stream SIV2 to the demo over a stop-and-wait UART link."""

import argparse
import os
import struct
import sys
import time
import zlib
from pathlib import Path

from serial_config import add_baud_option
from siv_pack import BLOCK, read_container, read_exact

PAYLOAD = 1024
FRAME_TIMEOUT = 1.0
BOUNDARY_TIMEOUT = 180.0


def packet(sequence, data):
    frame = struct.pack('<2sIH', b'SV', sequence, len(data)) + data.ljust(PAYLOAD, b'\0')
    return frame + struct.pack('<I', zlib.crc32(frame))


def write_all(port, data):
    if port.write(data) != len(data):
        raise RuntimeError('short serial write')
    port.flush()


def response(port, prefixes, timeout, report):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode('ascii', errors='replace').strip()
        if line.startswith(prefixes):
            return line
        if report and line.startswith('SIV DATA '):
            report(line)
    return None


def frame_exchange(port, seq, data, timeout, report, corrupt=False, terminal=False):
    frame = packet(seq, data)
    for attempt in range(8):
        wire = frame[:-1] + bytes([frame[-1] ^ 1]) if corrupt and not attempt else frame
        write_all(port, wire)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            line = response(port, ('SIV UPDATE ACK ', 'SIV UPDATE FAIL ', 'SIV UPDATE OK'),
                            deadline - time.monotonic(), report)
            if line is None:
                break
            if line.startswith('SIV UPDATE FAIL '):
                raise RuntimeError(line)
            if terminal and line == 'SIV UPDATE OK':
                return
            if not line.startswith('SIV UPDATE ACK '):
                continue
            fields = line.split()
            if len(fields) != 5 or not fields[3].isdecimal() or not fields[4].isdecimal():
                continue
            ack, status = map(int, fields[3:])
            if not terminal and ((ack, status) == (seq, 0) or (ack, status) == (seq + 1, 3)):
                return
            if ack == seq and status in (1, 2):
                break
            # A late duplicate ACK for the prior frame is harmless.
    raise RuntimeError(f'frame {seq} retry limit')


def command(handle, container, mode):
    return f'SIV UPDATE {mode} {os.fstat(handle.fileno()).st_size} {zlib.crc32(container.header):08x}'


def validate_options(container, corrupt_chunk, stop_after):
    if corrupt_chunk is not None and not 0 <= corrupt_chunk < container.count:
        raise ValueError('--corrupt-chunk is a zero-based chunk index')
    if stop_after is not None and not 1 <= stop_after <= container.count:
        raise ValueError('--stop-after is the number of chunks to send before stopping')


def upload(port, handle, mode, *, timeout=FRAME_TIMEOUT, boundary_timeout=BOUNDARY_TIMEOUT,
           corrupt_chunk=None, stop_after=None, report=None):
    container = read_container(handle)
    validate_options(container, corrupt_chunk, stop_after)
    write_all(port, (command(handle, container, mode) + '\n').encode('ascii'))
    ready = response(port, ('SIV UPDATE READY', 'SIV UPDATE FAIL '), 3 * timeout, report)
    if ready != 'SIV UPDATE READY':
        raise RuntimeError(ready or 'UPDATE readiness timed out')
    frame_exchange(port, 0, container.header, boundary_timeout, report)
    sequence = 1
    for index in range(container.count):
        remaining = BLOCK + container.length(index)
        first = True
        while remaining:
            length = min(PAYLOAD, remaining)
            data = read_exact(handle, length)
            remaining -= length
            frame_exchange(port, sequence, data, timeout if remaining else boundary_timeout, report,
                           corrupt=first and index == corrupt_chunk)
            first = False
            sequence += 1
        if report:
            report(f'SIV SEND chunk={index + 1}/{container.count} bytes={min(container.size, (index + 1) * container.chunk)}')
        if index + 1 == stop_after:
            return f'SIV SEND STOPPED chunks={stop_after}'
    if handle.read(1):
        raise ValueError('input grew during transfer')
    frame_exchange(port, sequence, b'', boundary_timeout, report, terminal=True)
    return 'SIV UPDATE OK'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('container', type=Path)
    parser.add_argument('--port')
    add_baud_option(parser)
    parser.add_argument('--dry-run', action='store_true')
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--verify', dest='mode', action='store_const', const='VERIFY')
    modes.add_argument('--install', dest='mode', action='store_const', const='INSTALL')
    parser.add_argument('--corrupt-chunk', type=int, help='corrupt the first frame CRC once (zero-based chunk index)')
    parser.add_argument('--stop-after', type=int, metavar='CHUNKS', help='disconnect after this many chunks')
    args = parser.parse_args()
    if not args.dry_run and not args.port:
        parser.error('--port is required unless --dry-run is given')
    with args.container.open('rb') as handle:
        c = read_container(handle)
        validate_options(c, args.corrupt_chunk, args.stop_after)
        if args.dry_run:
            print(command(handle, c, args.mode))
            full, tail = divmod(c.size - 1, c.chunk)
            full_frames = (c.chunk + BLOCK + PAYLOAD - 1) // PAYLOAD
            frames = 2 + full * full_frames + (tail + 1 + BLOCK + PAYLOAD - 1) // PAYLOAD
            print(f'baud={args.baud} chunks={c.count} chunk_bytes={c.chunk} frames={frames}')
            return
        import serial
        handle.seek(0)
        with serial.Serial(args.port, args.baud, timeout=0.1, write_timeout=3) as port:
            print(upload(port, handle, args.mode, corrupt_chunk=args.corrupt_chunk,
                         stop_after=args.stop_after, report=lambda line: print(line, flush=True)))


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, RuntimeError, ValueError) as exc:
        print(f'SIV send FAIL {exc}', file=sys.stderr)
        sys.exit(1)
