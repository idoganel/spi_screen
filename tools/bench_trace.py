"""Decode the board's checksummed, delta-encoded benchmark trace."""

import base64
from collections import Counter, deque
import csv
import re
import zlib


TYPES = ('frame_done', 'frame_done', 'verify_start', 'verify_end',
         'http_read', 'audio_underrun', 'lcd_timeout')
MAX_RECORDS = 65536


def read_varint(data, offset):
    value = 0
    for shift in range(0, 35, 7):
        if offset == len(data):
            break
        byte = data[offset]
        offset += 1
        value |= (byte & 127) << shift
        if byte < 128 and value <= 0xffffffff:
            return value, offset
    raise ValueError('invalid TRACE varint')


def decode(lines):
    header = footer = None
    records, elapsed, count = [], 0, 0
    for line in lines:
        if not line.startswith('TRACE '):
            continue
        if header is None:
            header = re.fullmatch(r'TRACE BEGIN us=(\d+) written=(\d+) retained=(\d+)', line)
            if not header:
                raise ValueError('invalid TRACE header')
            first, written, retained = map(int, header.groups())
            if first > 0xffffffff or retained != min(written, MAX_RECORDS):
                raise ValueError('invalid TRACE record count')
        elif line.startswith('TRACE DATA ') and footer is None:
            match = re.fullmatch(r'TRACE DATA (\d+) ([0-9a-f]{8}) (\S+)', line)
            if not match or int(match[1]) != count:
                raise ValueError('missing or out-of-order TRACE row')
            data = base64.b64decode(match[3], validate=True)
            if zlib.crc32(data) != int(match[2], 16):
                raise ValueError('TRACE checksum mismatch')
            offset = 0
            while offset < len(data):
                delta, offset = read_varint(data, offset)
                packed, offset = read_varint(data, offset)
                kind, value = packed & 7, packed >> 3
                if kind >= len(TYPES) or value > 0xffffff or count >= retained:
                    raise ValueError('invalid TRACE record')
                if count == 0 and delta:
                    raise ValueError('invalid first TRACE timestamp')
                elapsed += delta
                if kind == 1:
                    records.append((elapsed, 'late_frame', 1))
                if kind == 2:
                    records.append((elapsed, 'chunk_received', value))
                records.append((elapsed, TYPES[kind], value))
                count += 1
        elif line == 'TRACE END':
            footer = line
        else:
            raise ValueError('unexpected TRACE line')
    if not header or not footer or count != retained:
        raise ValueError('incomplete TRACE dump')
    return {'first_us': first, 'written': written, 'retained': retained}, records


def write_csv(path, records):
    with path.open('w', newline='', encoding='utf-8') as stream:
        writer = csv.writer(stream)
        writer.writerow(('elapsed_us', 'event', 'value'))
        writer.writerows(records)


def gap_context(records):
    """Count events in [gap end - 100 ms, gap end), excluding the frame itself."""
    pending, counts, gaps = deque(), Counter(), []
    index = 0
    for at, event, gap in records:
        if event != 'frame_done' or gap <= 50000:
            continue
        while index < len(records) and records[index][0] < at:
            stamp, kind, _ = records[index]
            pending.append((stamp, kind))
            counts[kind] += 1
            index += 1
        while pending and pending[0][0] < at - 100000:
            _, kind = pending.popleft()
            counts[kind] -= 1
        gaps.append({'at_us': at, 'gap_us': gap, 'counts': dict(+counts)})
    return gaps
