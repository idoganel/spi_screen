"""Upload an asset pack: packload.py COM17 pack.bin [--dest psram|xflash] (pyserial required).

--dest xflash programs the pack straight into the external SPI NOR flash store (X2); the
size check then uses the capacity the board reports, not the PSRAM one."""
import argparse
from collections import deque
from pathlib import Path
import struct
import sys
import time
import zlib

from serial_config import BAUD, LEGACY_BAUD, add_baud_option, parse_baud

CAPACITY = 8 * 1024 * 1024 - 4096
CHUNK = 4096
# Read-back CRC plus header/manifest/entry/block validation of up to ~16 MB, on the board.
XFLASH_DONE_TIMEOUT = 180.0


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


def check_done(line, data, dest='psram'):
    fields = line.split()
    values = dict(item.split('=', 1) for item in fields[3:] if '=' in item)
    if dest == 'xflash':
        valid = values.get('xflash_valid') == '1' and values.get('dest') == 'xflash'
    else:
        valid = values.get('psram_valid') == '1'
    if (fields[2] != '0' or int(values.get('bytes', '0')) != len(data) or
            int(values.get('crc', '0'), 16) != zlib.crc32(data) or not valid):
        raise RuntimeError(f'Upload validation failed: {line}')
    return line


def xflash_capacity(port, timeout=3.0):
    """Ask the board (ASSET XINFO) how many pack bytes its external flash store holds."""
    write_all(port, b'ASSET XINFO\n')
    line = response(port, ('ASSET XINFO ',), timeout)
    if line is None:
        raise RuntimeError('ASSET XINFO not answered (firmware without X2, or the board is busy)')
    values = dict(item.split('=', 1) for item in line.split()[2:] if '=' in item)
    if values.get('present') != '1':
        raise RuntimeError(f'No external flash on the board: {line}')
    capacity = int(values.get('capacity', '0'))
    response(port, ('ASSET OK', 'ASSET ERROR'), timeout)  # leave the console idle before LOAD
    return capacity


def upload(port, data, baud=1000000, timeout=2.0, corrupt_chunk=None, dest='psram'):
    if dest not in ('psram', 'xflash'):
        raise ValueError('Destination must be psram or xflash')
    capacity = xflash_capacity(port, max(timeout, 3.0)) if dest == 'xflash' else CAPACITY
    if not 32 <= len(data) <= capacity:
        raise ValueError(f'Pack must be 32..{capacity} bytes for {dest}')
    if data[:8] != b'SPASSET1' or struct.unpack_from('<I', data, 12)[0] != len(data):
        raise ValueError('Invalid pack header/length')
    base_baud = port.baudrate
    baud = max(base_baud, parse_baud(baud))
    crc = zlib.crc32(data)
    suffix = ' xflash' if dest == 'xflash' else ''
    command = f'ASSET LOAD {len(data)} {crc:08x} {baud}{suffix}\n'.encode('ascii')
    write_all(port, command)
    # The xflash destination erases the store's envelope sector before it answers.
    ready_timeout = max(timeout, 5.0) if dest == 'xflash' else timeout
    if response(port, ('ASSET BAUD ',), ready_timeout) != f'ASSET BAUD {baud}':
        raise RuntimeError('Baud ACK missing; board may need 10 seconds to recover')
    if baud != base_baud:
        port.baudrate = baud
    if response(port, ('ASSET READY',), ready_timeout) != 'ASSET READY':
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
                done = check_done(line, data, dest)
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
        done = response(port, ('ASSET DONE ',), max(timeout, XFLASH_DONE_TIMEOUT if dest == 'xflash' else 30.0))
        if done is None:
            # The receiver caches DONE until the X confirmation or 5s idle.
            sequence = (len(data) - 1) // CHUNK
            write_all(port, packet(sequence, data[sequence * CHUNK:]))
            done = response(port, ('ASSET DONE ',), timeout)
        if done is None:
            raise RuntimeError('DONE missing')
        done = check_done(done, data, dest)
    write_all(port, b'X')
    elapsed = max(time.monotonic() - began, 0.000001)
    return done, len(data) / elapsed / 1000


def selftest():
    class FakePort:
        def __init__(self, bad_done=False, xflash_capacity=16773120, xflash_present=True, fail_reason=None,
                     baud=BAUD):
            self.lines = deque()
            self.data = bytearray()
            self.sequence = 0
            self.baudrate = baud
            self.bad_done = bad_done
            self.confirmed = False
            self.corruptions = 0
            self.commands = []
            self.xflash = False
            self.xflash_capacity = xflash_capacity
            self.xflash_present = xflash_present
            self.fail_reason = fail_reason

        def write(self, data):
            if data.startswith(b'ASSET XINFO'):
                self.commands.append(data.decode().strip())
                if self.xflash_present:
                    self.lines.extend([f'ASSET XINFO present=1 jedec=ef8018 name=W25Q128JW device_bytes=16777216 '
                                       f'limited=0 capacity={self.xflash_capacity} hz=20000000 store=none', 'ASSET OK'])
                else:
                    self.lines.extend(['ASSET XINFO present=0 reason=absent', 'ASSET OK'])
            elif data.startswith(b'ASSET LOAD '):
                self.commands.append(data.decode().strip())
                words = data.decode().split()
                self.xflash = words[-1] == 'xflash'
                _, _, size, crc, baud = words[:5]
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
                        if self.xflash:
                            bad = self.bad_done or self.fail_reason
                            tail = f' reason={self.fail_reason}' if self.fail_reason else ''
                            self.lines.append(f'ASSET DONE {8 if bad else 0} bytes={self.size} crc={self.crc} '
                                              f'elapsed_us=1 KB/s=1 naks=0 dest=xflash xflash_valid={int(not bad)} '
                                              f'program_ms=1 erase_ms=1 verify_ms=1 entries=1 seq=1 xf_hz=40000000{tail}')
                        else:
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
    # --dest psram never asks about the external flash and sends the original command.
    assert port.commands == [f'ASSET LOAD {len(data)} {zlib.crc32(data):08x} {BAUD}'] and port.baudrate == BAUD
    # --dest xflash: capacity comes from the board, the command names the destination.
    port = FakePort()
    upload(port, data, timeout=0.002, corrupt_chunk=1, dest='xflash')
    assert bytes(port.data) == data and port.confirmed and port.corruptions == 1
    assert port.commands == ['ASSET XINFO', f'ASSET LOAD {len(data)} {zlib.crc32(data):08x} {BAUD} xflash']
    port = FakePort(baud=LEGACY_BAUD)
    upload(port, data, baud=4000000, timeout=0.002, dest='xflash')
    assert port.commands[-1].endswith('4000000 xflash') and port.baudrate == 4000000 and bytes(port.data) == data
    # A pack above the board's flash capacity is refused before LOAD is sent, even though
    # it would fit the PSRAM check; one exactly at the capacity is accepted.
    port = FakePort(xflash_capacity=len(data) - 1)
    try:
        upload(port, data, timeout=0.002, dest='xflash')
        raise AssertionError('Pack above the xflash capacity accepted')
    except ValueError:
        assert port.commands == ['ASSET XINFO']
    upload(FakePort(xflash_capacity=len(data)), data, timeout=0.002, dest='xflash')
    big = bytearray(b'SPASSET1' + bytes(CAPACITY + 100))   # above the PSRAM limit, within a 16 MB flash
    struct.pack_into('<I', big, 12, len(big))
    upload(FakePort(), bytes(big), timeout=0.002, dest='xflash')
    try:
        upload(FakePort(), bytes(big), timeout=0.002)
        raise AssertionError('PSRAM capacity check lost')
    except ValueError:
        pass
    for kwargs in (dict(xflash_present=False), dict(fail_reason='program'), dict(bad_done=True)):
        try:
            upload(FakePort(**kwargs), data, timeout=0.002, dest='xflash')
            raise AssertionError(f'xflash failure accepted: {kwargs}')
        except RuntimeError as exc:
            if kwargs.get('fail_reason'):
                assert 'reason=program' in str(exc)
    try:
        upload(FakePort(), data, dest='flash')
        raise AssertionError('Unknown destination accepted')
    except ValueError:
        pass
    print('packload selftest PASS: CRC retry, lost ACK, duplicate, final failure, bounds, xflash destination and capacity; no serial import')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('port', nargs='?')
    parser.add_argument('pack', nargs='?', type=Path)
    add_baud_option(parser, '--console-baud')
    parser.add_argument('--baud', type=parse_baud, default=1000000, help='minimum upload baud (default 1000000)')
    parser.add_argument('--corrupt-chunk', type=int)
    parser.add_argument('--dest', choices=('psram', 'xflash'), default='psram',
                        help='psram (default): PSRAM pack; xflash: external SPI NOR store (X2)')
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args()
    if args.selftest:
        selftest()
        return
    if not args.port or args.pack is None:
        parser.error('COM port and pack.bin required')
    data = args.pack.read_bytes()
    import serial
    with serial.Serial(args.port, args.console_baud, timeout=0.05, write_timeout=3) as port:
        try:
            line, speed = upload(port, data, args.baud, corrupt_chunk=args.corrupt_chunk, dest=args.dest)
            print(f'{line}\nHost achieved {speed:.1f} KB/s')
            time.sleep(0.25)
        finally:
            # The board restores the console rate after X or a receive/replay timeout.
            if port.baudrate != args.console_baud:
                port.baudrate = args.console_baud


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, ImportError, KeyboardInterrupt) as exc:
        print(f'PACKLOAD FAIL {exc or "interrupted"}', file=sys.stderr)
        sys.exit(1)
