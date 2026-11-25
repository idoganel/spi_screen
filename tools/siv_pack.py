"""Stream Toolbox-signed images in the chunked RFC 5297 SIV2 format."""

import argparse
import os
import re
import shutil
import struct
import sys
import tempfile
import time
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

PRODUCT = b'cc35-siv-demo'.ljust(16, b'\0')
HEADER = struct.Struct('<4sHHIIIBBHII16s16s')
BLOCK = 16
CHUNK_SIZES = (4096, 8192, 16384)
UINT32_MAX = (1 << 32) - 1
# PUBLIC DEMO KEY, NOT SECRET. RFC 5297 A.1.
DEMO_KEY = bytes.fromhex('fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff')


@dataclass(frozen=True)
class Container:
    header: bytes
    size: int
    chunk: int
    count: int
    version: tuple
    file_id: bytes

    def length(self, index):
        if not 0 <= index < self.count:
            raise ValueError('chunk index outside container')
        return min(self.chunk, self.size - index * self.chunk)

    def offset(self, index):
        return HEADER.size + index * (self.chunk + BLOCK)

    def ad(self, index):
        return [self.header, struct.pack('<IB3x', index, index == self.count - 1)]


def read_exact(handle, size):
    data = handle.read(size)
    if len(data) != size:
        raise ValueError('unexpected end of file')
    return data


def parse(header, length):
    if len(header) != HEADER.size:
        raise ValueError('invalid SIV2 header size')
    magic, hdr, flags, size, chunk, count, major, minor, revision, build, reserved, file_id, product = HEADER.unpack(header)
    if (magic != b'SIV2' or hdr != HEADER.size or flags or not size or chunk not in CHUNK_SIZES or
            count != 1 + (size - 1) // chunk or reserved or product != PRODUCT or
            length != HEADER.size + BLOCK * count + size):
        raise ValueError('invalid SIV2 header or file size')
    return Container(header, size, chunk, count, (major, minor, revision, build), file_id)


def read_container(handle):
    return parse(read_exact(handle, HEADER.size), os.fstat(handle.fileno()).st_size)


def make_header(size, chunk, version, file_id):
    if not 0 < size <= UINT32_MAX or chunk not in CHUNK_SIZES or len(file_id) != BLOCK:
        raise ValueError('invalid SIV2 size, chunk size or file ID')
    return HEADER.pack(b'SIV2', HEADER.size, 0, size, chunk, 1 + (size - 1) // chunk,
                       *version, 0, file_id, PRODUCT)


def validate_version(version):
    parts = version.split('.')
    if len(parts) != 4 or any(not re.fullmatch(r'0|[1-9][0-9]{0,9}', part) or int(part) > limit
                             for part, limit in zip(parts, (255, 255, 65535, UINT32_MAX))):
        raise ValueError('image version must be major.minor.revision.build')
    return tuple(map(int, parts))


def manifest_version(data):
    if len(data) < 48 or data[16:20] != b'\xc2G\x0ci' or data[44:48] != b'\xc2G\x0ci':
        raise ValueError('expected a Toolbox signed vendor image or explicit --version')
    return struct.unpack_from('<BBHI', data, 36)


@contextmanager
def atomic_output(path):
    with tempfile.NamedTemporaryFile(mode='wb', dir=path.parent, delete=False) as handle:
        temp = Path(handle.name)
        try:
            yield handle
            handle.close()
            # Windows scanners can hold a just-written file open briefly.
            for attempt in range(20):
                try:
                    temp.replace(path)
                    break
                except PermissionError:
                    if attempt == 19:
                        raise
                    time.sleep(0.05)
        finally:
            handle.close()
            temp.unlink(missing_ok=True)


def encrypt(source, target, key, chunk, version=None, file_id=None):
    from cryptography.hazmat.primitives.ciphers.aead import AESSIV

    cipher = AESSIV(key)
    with atomic_output(target) as out, source.open('rb') as inp:
        size = os.fstat(inp.fileno()).st_size
        if version is None:
            version = manifest_version(inp.read(48))
            inp.seek(0)
        header = make_header(size, chunk, version, os.urandom(BLOCK) if file_id is None else file_id)
        out.write(header)
        container = parse(header, HEADER.size + size + BLOCK * (1 + (size - 1) // chunk))
        for index in range(container.count):
            out.write(cipher.encrypt(read_exact(inp, container.length(index)), container.ad(index)))
        if inp.read(1):
            raise ValueError('input grew during encryption')
        return out.tell()


def decrypt(source, target, key):
    from cryptography.exceptions import InvalidTag
    from cryptography.hazmat.primitives.ciphers.aead import AESSIV

    cipher = AESSIV(key)
    with atomic_output(target) as out, source.open('rb') as inp:
        container = read_container(inp)
        for index in range(container.count):
            sealed = read_exact(inp, BLOCK + container.length(index))
            try:
                out.write(cipher.decrypt(sealed, container.ad(index)))
            except InvalidTag as exc:
                raise ValueError(f'SIV authentication failed at chunk {index}') from exc
        if inp.read(1):
            raise ValueError('input grew during decryption')
        return out.tell()


def corrupt(source, target, *, flip=None, index=0, swap=None, duplicate=None, drop_last=False,
            truncate=None, append=None, splice=None):
    with atomic_output(target) as out, source.open('rb') as inp:
        container = read_container(inp)
        if flip in ('v', 'c') or splice:
            container.length(index)
        if duplicate is not None:
            container.length(duplicate)
        if swap:
            for item in swap:
                container.length(item)
            if swap[0] == swap[1]:
                raise ValueError('swap requires two different chunks')
        header = bytearray(container.header)
        if flip == 'header':
            header[32] ^= 1
        out.write(header)
        for i in range(container.count - int(drop_last)):
            src = i
            if swap and i in swap:
                src = swap[1] if i == swap[0] else swap[0]
            inp.seek(container.offset(src))
            data = bytearray(read_exact(inp, BLOCK + container.length(src)))
            if i == index and flip in ('v', 'c'):
                data[0 if flip == 'v' else BLOCK] ^= 1
            if i == index and splice:
                with splice.open('rb') as other:
                    second = read_container(other)
                    if second.length(i) != container.length(i):
                        raise ValueError('splice requires equal chunk lengths')
                    other.seek(second.offset(i))
                    data = read_exact(other, BLOCK + second.length(i))
            out.write(data)
            if i == duplicate:
                out.write(data)
        if truncate is not None:
            if not 0 < truncate <= out.tell():
                raise ValueError('invalid truncation size')
            out.seek(-truncate, os.SEEK_END)
            out.truncate()
        if append:
            with append.open('rb') as extra:
                shutil.copyfileobj(extra, out, length=CHUNK_SIZES[-1])
        return out.tell()


def read_key(args):
    if args.demo_key:
        return DEMO_KEY
    if args.key_file:
        with args.key_file.open('rb') as handle:
            raw = handle.read(129)
            if handle.read(1):
                raise ValueError('key file is too large')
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
    commands.add_parser('info').add_argument('input', type=Path)
    for name in ('encrypt', 'decrypt', 'corrupt'):
        cmd = commands.add_parser(name)
        cmd.add_argument('input', type=Path)
        cmd.add_argument('output', type=Path)
        if name in ('encrypt', 'decrypt'):
            keys = cmd.add_mutually_exclusive_group(required=True)
            keys.add_argument('--demo-key', action='store_true')
            keys.add_argument('--key-hex')
            keys.add_argument('--key-file', type=Path)
        if name == 'encrypt':
            cmd.add_argument('--version', help='defaults to the signed manifest version')
            cmd.add_argument('--chunk', type=int, choices=CHUNK_SIZES, default=CHUNK_SIZES[-1])
            cmd.add_argument('--file-id', help='32 hex digits, random by default')
        if name == 'corrupt':
            cmd.add_argument('--index', type=int, default=0, help='zero-based index for flip or splice')
            mutations = cmd.add_mutually_exclusive_group(required=True)
            mutations.add_argument('--flip', choices=('header', 'v', 'c'))
            mutations.add_argument('--swap', type=int, nargs=2)
            mutations.add_argument('--duplicate', type=int)
            mutations.add_argument('--drop-last', action='store_true')
            mutations.add_argument('--truncate', type=int, metavar='BYTES')
            mutations.add_argument('--append', type=Path, metavar='FILE')
            mutations.add_argument('--splice', type=Path, metavar='CONTAINER')
    args = parser.parse_args()
    if args.command == 'info':
        with args.input.open('rb') as handle:
            c = read_container(handle)
        version = '.'.join(map(str, c.version))
        print(f'SIV2 plaintext_bytes={c.size} chunk_bytes={c.chunk} chunks={c.count} '
              f'version={version} file_id={c.file_id.hex()}')
        return
    if args.command == 'encrypt':
        if args.file_id is not None and not re.fullmatch(r'[0-9a-fA-F]{32}', args.file_id):
            raise ValueError('file ID must be 32 hexadecimal digits')
        n = encrypt(args.input, args.output, read_key(args), args.chunk,
                    validate_version(args.version) if args.version is not None else None,
                    bytes.fromhex(args.file_id) if args.file_id is not None else None)
    elif args.command == 'decrypt':
        n = decrypt(args.input, args.output, read_key(args))
    else:
        n = corrupt(args.input, args.output, flip=args.flip, index=args.index, swap=args.swap,
                    duplicate=args.duplicate, drop_last=args.drop_last, truncate=args.truncate,
                    append=args.append, splice=args.splice)
    print(f'SIV {args.command} OK bytes={n}')


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, ValueError) as exc:
        print(f'SIV pack FAIL {exc}', file=sys.stderr)
        sys.exit(1)
