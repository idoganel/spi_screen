"""Stream SIV2 over Wi-Fi or control a CC35xx OTA trial."""

import argparse
import http.client
import ipaddress
import json
import os
from pathlib import Path
import select
from contextlib import nullcontext
import sys
import time

from siv_pack import HEADER, parse

TIMEOUT = 120  # Slot erase and failure cleanup can each stall TCP.


def checked_path(path):
    if (any(part.casefold() == 'secrets' for part in path.parts)
            or any(part.casefold() == 'secrets' for part in path.resolve().parts)):
        raise ValueError('choose a container outside secrets')
    return path


def result_json(response):
    result = json.loads(response.read(4096))
    if not isinstance(result, dict):
        raise ValueError('board reply must be a JSON object')
    return result


def control(address, command, *, timeout=TIMEOUT):
    connection = http.client.HTTPConnection(str(ipaddress.IPv4Address(address)), timeout=timeout)
    try:
        connection.request('GET' if command == 'status' else 'POST', f'/ota/{command}')
        response = connection.getresponse()
        return response.status, result_json(response)
    finally:
        connection.close()


def push(address, path, rate=None, progress=None, *, install=False, socket_context=None):
    address = str(ipaddress.IPv4Address(address))
    route = '/ota/install' if install else '/ota/verify'
    if rate is not None:
        route += f'?rate={rate}'
    with checked_path(path).open('rb') as stream:
        length = os.fstat(stream.fileno()).st_size
        header = stream.read(HEADER.size)
        stream.seek(0)
        connection = http.client.HTTPConnection(address, timeout=TIMEOUT)
        sent = 0
        try:
            connection.putrequest('POST', route)
            connection.putheader('Content-Type', 'application/octet-stream')
            connection.putheader('Content-Length', str(length))
            connection.endheaders()
            with socket_context(connection.sock) if socket_context else nullcontext():
                while sent < length and not select.select([connection.sock], [], [], 0)[0]:
                    chunk = stream.read(min(16384, length - sent))
                    if not chunk:
                        raise ValueError('container changed during upload')
                    try:
                        connection.send(chunk)
                    except OSError as error:
                        # A board can reply and close while the sender still has bytes queued.
                        try:
                            response = connection.getresponse()
                        except (OSError, http.client.HTTPException) as response_error:
                            raise error from response_error
                        break
                    sent += len(chunk)
                    if progress:
                        progress(sent, length)
                else:
                    response = connection.getresponse()
                result = result_json(response)
            if response.status == 200 and result.get('ok') is True:
                info = parse(header, length)
                if sent != length or result.get('bytes') != info.size or result.get('chunks') != info.count:
                    raise ValueError('board reply does not match the sent container')
                if install and result.get('staged') is not True:
                    raise ValueError('board did not confirm staging')
            return response.status, result
        finally:
            connection.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ip', nargs='?')
    parser.add_argument('file', nargs='?', type=Path)
    commands = parser.add_mutually_exclusive_group(required=True)
    for command in ('verify', 'install', 'status', 'accept', 'reject', 'reboot'):
        commands.add_argument(f'--{command}', action='store_const', const=command, dest='command')
    parser.add_argument('--rate', type=int, metavar='KB/S',
                        help='override the board cap (boot default 250 KB/s, 0 = uncapped)')
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args(argv)
    upload = args.command in ('verify', 'install')
    if not upload and (not args.ip or args.file or args.rate is not None or args.dry_run):
        parser.error('control commands require only the board IPv4 address')
    if upload and args.dry_run and args.file is None and args.ip:
        args.file, args.ip = Path(args.ip), None
    if upload and (args.file is None or (not args.dry_run and not args.ip)):
        parser.error('supply an IPv4 address and container, or a container with --dry-run')
    if args.rate is not None and not 0 <= args.rate <= 0xffffffff:
        parser.error('--rate must be 0..4294967295 KB/s')
    last = -float('inf')

    def progress(sent, length):
        nonlocal last
        now = time.monotonic()
        if now - last >= 1 or sent == length:
            print(f'Sent {sent}/{length} bytes ({100 * sent // length}%)', file=sys.stderr)
            last = now

    try:
        if args.dry_run:
            with checked_path(args.file).open('rb') as stream:
                length = os.fstat(stream.fileno()).st_size
                info = parse(stream.read(HEADER.size), length)
            if info.chunk != 4096:
                raise ValueError('Wi-Fi OTA requires 4096-byte chunks')
            print(f'Dry run: {length} bytes, {info.count} chunks, rate_cap={args.rate if args.rate is not None else "board default"}')
            return 0
        if upload:
            code, result = push(args.ip, args.file, args.rate, progress, install=args.command == 'install')
        else:
            code, result = control(args.ip, args.command)
        print(json.dumps(result))
        if code != (202 if args.command == 'reboot' else 200) or result.get('ok') is not True:
            print(f'SIV PUSH HTTP {code}', file=sys.stderr)
            return 1
        return 0
    except (OSError, ValueError, http.client.HTTPException) as error:
        print(f'SIV PUSH ERROR {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
