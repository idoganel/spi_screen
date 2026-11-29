"""Volatile UART station join; adapted from doom_cc35/tools/wifi.py."""
import argparse
from dataclasses import dataclass, field
import json
from pathlib import Path
import sys
import time

from serial_config import add_baud_option


@dataclass(repr=False)
class Network:
    ssid: str
    password: str = field(repr=False)
    security: str


def parse_networks(data):
    if not isinstance(data, dict):
        raise ValueError('invalid configuration')
    entries = data.get('networks', [data])
    if not isinstance(entries, list) or not entries:
        raise ValueError('invalid configuration')
    result = []
    for entry in entries:
        if not isinstance(entry, dict) or any(not isinstance(entry.get(k), str) for k in ('ssid', 'password', 'security')):
            raise ValueError('invalid configuration')
        ssid, password, security = entry['ssid'], entry['password'], entry['security'].upper()
        if (security not in ('OPEN', 'WPA2', 'WPA3') or '\0' in ssid + password or
                not 1 <= len(ssid.encode('utf-8')) <= 32 or (security == 'OPEN' and password) or
                (security == 'WPA2' and not 8 <= len(password.encode('utf-8')) <= 63) or
                (security == 'WPA3' and not 1 <= len(password.encode('utf-8')) <= 63)):
            raise ValueError('invalid configuration')
        result.append(Network(ssid, password, security))
    return result


def join_command(network):
    return (f'WIFI JOIN {network.security} {network.ssid.encode("utf-8").hex()} '
            f'{network.password.encode("utf-8").hex()}\n').encode('ascii')


def exchange(port, command, prefixes, timeout):
    offset = 0
    while offset < len(command):
        n = port.write(command[offset:])
        if not n:
            raise OSError('UART write failed')
        offset += n
    port.flush()
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        line = port.readline().decode('ascii', errors='replace').strip().lstrip('> ')
        # Whitelist response prefixes, never relay arbitrary UART or exceptions.
        if line.startswith(prefixes):
            return line
    raise TimeoutError('command timeout')


def mask(text, networks):
    for network in networks:
        if network.password:
            for key in (network.password, network.password.encode().hex(), network.password.encode().hex().upper()):
                text = text.replace(key, '<masked>')
    return text


def join(port, networks, timeout=90, *, exchange_command=None, report=None):
    exchange_command = exchange_command or exchange
    report = report or print
    for network in networks:
        left = exchange_command(port, b'WIFI LEAVE\n', ('WIFI LEFT', 'WIFI FAIL'), timeout)
        if not left.startswith('WIFI LEFT'):
            return False
        result = exchange_command(port, join_command(network), ('WIFI UP ', 'WIFI FAIL'), timeout)
        report(mask(result, networks))
        if result.startswith('WIFI UP '):
            return True
    return False


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    add_baud_option(parser)
    parser.add_argument('--credentials', type=Path, default=Path(__file__).resolve().parents[1] / 'secrets/wifi.json')
    parser.add_argument('--timeout', type=float, default=90)
    parser.add_argument('command', choices=('join', 'status', 'stats', 'leave'))
    args = parser.parse_args(argv)
    try:
        networks = parse_networks(json.loads(args.credentials.read_text(encoding='utf-8-sig'))) if args.command == 'join' else []
        import serial
        with serial.Serial(args.port, args.baud, timeout=0.1, write_timeout=5) as port:
            if args.command == 'join':
                return 0 if join(port, networks, args.timeout) else 1
            prefix = ('WIFI UP ', 'WIFI DOWN ') if args.command == 'status' else ('WIFI STATS ',) if args.command == 'stats' else ('WIFI LEFT',)
            reply = exchange(port, f'WIFI {args.command.upper()}\n'.encode(), prefix + ('WIFI FAIL',), args.timeout)
            print(reply)
            return int(reply.startswith('WIFI FAIL'))
    except (OSError, ValueError, TypeError, TimeoutError, ImportError):
        print('WIFI ERROR: check configuration, pyserial, UART and board state', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
