"""Decode the board's checksummed, delta-encoded benchmark trace.

Unwrap RTC deltas, then stably sort by timestamp before recovering capped
periods or analyzing gaps. A SKIP-only frame may be written before an event
with an earlier timestamp.
"""

import base64
from collections import Counter, deque
import csv
import re
import zlib


TYPES = ('frame_done', 'frame_done', 'verify_start', 'verify_end',
         'http_read', 'audio_underrun', 'lcd_timeout', 'erase_start', 'erase_end')
MAX_RECORDS = 65536
MAX_VALUE = 0xffffff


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
            header = re.fullmatch(r'TRACE BEGIN us=(\d+) written=(\d+) retained=(\d+)( order=stamp)?', line)
            if not header:
                raise ValueError('invalid TRACE header')
            first, written, retained = map(int, header.groups()[:3])
            stamp_order = header[4] is not None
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
                # Bit 27 extends the original three type bits without shifting the value.
                kind = (packed & 7) | ((packed >> 24) & 8) if stamp_order else packed & 7
                value = (packed >> 3) & MAX_VALUE
                if kind >= len(TYPES) or packed >> (28 if stamp_order else 27) or count >= retained:
                    raise ValueError('invalid TRACE record')
                if count == 0 and delta:
                    raise ValueError('invalid first TRACE timestamp')
                elapsed += delta - (1 << 32) if stamp_order and delta >= (1 << 31) else delta
                records.append((elapsed, kind, value))
                count += 1
        elif line == 'TRACE END':
            footer = line
        else:
            raise ValueError('unexpected TRACE line')
    if not header or not footer or count != retained:
        raise ValueError('incomplete TRACE dump')
    records.sort(key=lambda record: record[0])
    previous, events = None, []
    for at, kind, value in records:
        if kind in (0, 1):
            if value == MAX_VALUE and previous is not None:
                # Keep the lower bound if an older dump's call stamps disagree with the period.
                value = max(MAX_VALUE, at - previous)
            previous = at
        if kind == 1:
            events.append((at, 'late_frame', value if stamp_order else 1))
        if kind == 2:
            events.append((at, 'chunk_received', value))
        events.append((at, TYPES[kind], value))
    return {'first_us': first, 'written': written, 'retained': retained}, events


def write_csv(path, records):
    with path.open('w', newline='', encoding='utf-8') as stream:
        writer = csv.writer(stream)
        writer.writerow(('elapsed_us', 'event', 'value', 'capped'))
        writer.writerows((at, event, value, int(event in ('frame_done', 'late_frame') and value >= MAX_VALUE))
                         for at, event, value in records)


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
