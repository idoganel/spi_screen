"""Package a Toolbox-signed vendor image as an RFC 5297 SIV1 container."""

import argparse
import re
import struct
import sys
from pathlib import Path

MAX_SIZE = 2 * 1024 * 1024
MAX_HEADER = 4096
MAX_CONTAINER_AD = 125
PRODUCT = b'cc35-siv-demo'
FIXED = struct.Struct('<4sHHII')
BLOCK = 16
# PUBLIC DEMO KEY, NOT SECRET. RFC 5297 A.1.
DEMO_KEY = bytes.fromhex('fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff')


def read_bounded(path):
    with path.open('rb') as handle:
        data = handle.read(MAX_SIZE + 1)
    if len(data) > MAX_SIZE:
        raise ValueError('input exceeds SIV1 size limit')
    return data


def validate_version(version):
    parts = version.split('.')
    if len(parts) != 4 or any(not re.fullmatch(r'0|[1-9][0-9]{0,9}', part)
                             or int(part) > limit
                             for part, limit in zip(parts, (255, 255, 65535, 4294967295))):
        raise ValueError('image version must be major.minor.revision.build')
    return version.encode('ascii')


def make_header(size, ad):
    header_size = FIXED.size + 4 * len(ad) + sum(map(len, ad))
    if (len(ad) > MAX_CONTAINER_AD or header_size > MAX_HEADER or
            not 0 <= size <= MAX_SIZE - header_size - BLOCK):
        raise ValueError('invalid SIV1 size or AD count')
    return (FIXED.pack(b'SIV1', header_size, 0, size, len(ad))
            + b''.join(struct.pack('<I', len(item)) for item in ad) + b''.join(ad))


def parse(data):
    if not FIXED.size + BLOCK <= len(data) <= MAX_SIZE:
        raise ValueError('invalid SIV1 size')
    magic, header_size, flags, size, count = FIXED.unpack_from(data)
    if (magic != b'SIV1' or flags or not FIXED.size <= header_size <= MAX_HEADER or
            header_size > len(data) - BLOCK or size != len(data) - header_size - BLOCK or
            count > MAX_CONTAINER_AD or count > (header_size - FIXED.size) // 4):
        raise ValueError('invalid SIV1 header')
    pos = FIXED.size + 4 * count
    ad = [data[:header_size]]
    for i in range(count):
        length, = struct.unpack_from('<I', data, FIXED.size + 4 * i)
        if length > header_size - pos:
            raise ValueError('invalid SIV1 AD length')
        ad.append(data[pos:pos + length])
        pos += length
    if pos != header_size:
        raise ValueError('trailing SIV1 header bytes')
    return ad, data[header_size:]


def manifest_version(data):
    if len(data) < 48 or data[16:20] != b'\xc2G\x0ci' or data[44:48] != b'\xc2G\x0ci':
        raise ValueError('expected a Toolbox signed vendor image or explicit --version')
    return '.'.join(map(str, struct.unpack_from('<BBHI', data, 36)))


def seal(key, data, ad):
    from cryptography.hazmat.primitives.ciphers.aead import AESSIV
    header = make_header(len(data), ad)
    return header + AESSIV(key).encrypt(data, [header, *ad])


def unseal(key, data):
    from cryptography.exceptions import InvalidTag
    from cryptography.hazmat.primitives.ciphers.aead import AESSIV
    ad, ciphertext = parse(data)
    try:
        return AESSIV(key).decrypt(ciphertext, ad)
    except InvalidTag as exc:
        raise ValueError('SIV authentication failed') from exc


def corrupt(data, field, truncate):
    ad, sealed = parse(data)
    header_size = len(ad[0])
    if field:
        indexes = {'header': 6, 'v': header_size, 'c': header_size + BLOCK}
        if field == 'ad':
            index = FIXED.size + 4 * (len(ad) - 1)
            if index == header_size:
                raise ValueError('there are no AD bytes to flip')
        else:
            index = indexes[field]
        if field == 'c' and len(sealed) == BLOCK:
            raise ValueError('there are no ciphertext bytes to flip')
        data = bytearray(data)
        data[index] ^= 1
    if truncate:
        if truncate < 0 or truncate > len(data):
            raise ValueError('invalid truncation size')
        data = data[:-truncate]
    return data


def read_key(args):
    if args.demo_key:
        return DEMO_KEY
    if args.key_file:
        with args.key_file.open('rb') as handle:
            raw = handle.read(129)
        if len(raw) == 32:
            return raw
        try:
            key_hex = raw.decode('ascii').strip()
        except UnicodeError:
            raise ValueError('key must be 32 raw bytes or 64 hexadecimal characters') from None
    else:
        key_hex = args.key_hex
    if not re.fullmatch(r'[0-9a-fA-F]{64}', key_hex):
        raise ValueError('key must be 32 raw bytes or 64 hexadecimal characters')
    return bytes.fromhex(key_hex)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    info = commands.add_parser('info')
    info.add_argument('input', type=Path)
    for name in ('encrypt', 'decrypt'):
        cmd = commands.add_parser(name)
        cmd.add_argument('input', type=Path)
        cmd.add_argument('output', type=Path)
        keys = cmd.add_mutually_exclusive_group(required=True)
        keys.add_argument('--demo-key', action='store_true')
        keys.add_argument('--key-hex')
        keys.add_argument('--key-file', type=Path)
        if name == 'encrypt':
            cmd.add_argument('--version', help='AD version, defaults to the signed manifest version')
            cmd.add_argument('--flip', choices=('header', 'ad', 'v', 'c'))
            cmd.add_argument('--truncate', type=int, default=0, metavar='BYTES')
    args = parser.parse_args()
    data = read_bounded(args.input)
    if args.command == 'info':
        ad, sealed = parse(data)
        print(f'SIV1 plaintext_bytes={len(sealed) - BLOCK} header_bytes={len(ad[0])} ad_count={len(ad) - 1}')
        for i, entry in enumerate(ad[1:]):
            print(f'ad[{i}]={entry!r}')
        return
    key = read_key(args)
    if args.command == 'encrypt':
        version = validate_version(args.version or manifest_version(data))
        data = corrupt(seal(key, data, [PRODUCT, version]), args.flip, args.truncate)
    else:
        data = unseal(key, data)
    args.output.write_bytes(data)
    print(f'SIV {args.command} OK bytes={len(data)}')


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, ValueError) as exc:
        print(f'SIV pack FAIL {exc}', file=sys.stderr)
        sys.exit(1)
