"""Build the four SIV2 verify containers for the D9 size sweep."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from siv_pack import BLOCK, DEMO_KEY, encrypt, make_header, manifest_version, read_container, validate_version
from siv_push import checked_path


SIZES = (300_000, 700_000, 1_300_000)
VERIFY_MAX = 0x1bb000 - 8192
CHUNK = 4096
ROOT = Path(__file__).resolve().parents[1]


def wrap(source, target, version, scratch, native=None):
    if native is None:
        try:
            return encrypt(source, target, DEMO_KEY, CHUNK, version)
        except ImportError:
            executables = [ROOT / 'build/fw-host-tests' / mode / 'test_siv.exe'
                           for mode in ('Debug', 'Release')]
            native = next((path for path in executables if path.is_file()), None)
            if native is None:
                raise ImportError('use Python cryptography or run scripts/check.ps1 for the offline SIV helper') from None
    checked_path(native)
    header = scratch / 'header.bin'
    encrypted = scratch / 'payload.siv'
    header.write_bytes(make_header(source.stat().st_size, CHUNK, version, os.urandom(BLOCK)))
    result = subprocess.run([str(native.resolve()), 'encrypt', str(source), str(encrypted),
                             str(CHUNK), str(header)], capture_output=True, timeout=60)
    if result.returncode:
        raise ValueError('host SIV helper rejected the verify payload')
    with encrypted.open('rb') as stream:
        info = read_container(stream)
    if info.header != header.read_bytes():
        raise ValueError('host SIV helper returned a different header')
    wire = encrypted.stat().st_size
    encrypted.replace(target)
    return wire


def build_containers(image, out, version=None, native=None):
    checked_path(image)
    checked_path(out)
    size = image.stat().st_size
    if not SIZES[-1] < size <= VERIFY_MAX:
        raise ValueError(f'full image must be {SIZES[-1]+1}..{VERIFY_MAX} bytes')
    if version is None:
        with image.open('rb') as stream:
            version = manifest_version(stream.read(48))
    out.mkdir(parents=True, exist_ok=True)
    results = {}
    with TemporaryDirectory(dir=out) as scratch:
        scratch = Path(scratch)
        payload = scratch / 'prefix.bin'
        with image.open('rb') as stream, payload.open('wb') as truncated:
            previous = 0
            for limit in SIZES:
                remaining = limit - previous
                while remaining:
                    chunk = stream.read(min(65536, remaining))
                    if not chunk:
                        raise ValueError('source image was truncated')
                    truncated.write(chunk)
                    remaining -= len(chunk)
                truncated.flush()
                target = out / f'verify-{limit}.siv'
                results[target] = (limit, wrap(payload, target, version, scratch, native))
                previous = limit
        target = out / 'verify-product.siv'
        results[target] = (size, wrap(image, target, version, scratch, native))
    return results


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--out', type=Path, default=Path('build/bench/containers'))
    parser.add_argument('--fixture-version', type=validate_version,
                        help='explicit SIV2 version for a synthetic, unsigned test payload')
    parser.add_argument('--native', type=Path, help='existing test_siv host executable')
    args = parser.parse_args(argv)
    try:
        for target, (payload, wire) in build_containers(args.image, args.out, args.fixture_version, args.native).items():
            print(f'{target} plaintext_bytes={payload} wire_bytes={wire}')
    except (OSError, ValueError, ImportError, subprocess.SubprocessError) as error:
        print(f'BENCH CONTAINERS ERROR {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
