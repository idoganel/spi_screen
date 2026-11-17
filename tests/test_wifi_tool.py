"""Synthetic UART only; no credential files, serial import or hardware."""
import contextlib
import io
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import wifi


class Port:
    def __init__(self):
        self.sent = bytearray()
        self.reply = []

    def write(self, data):
        self.sent.extend(data[:3])
        if self.sent.endswith(b'\n'):
            self.reply.append(b'WIFI LEFT\n' if self.sent == b'WIFI LEAVE\n' else b'WIFI UP ip=192.0.2.1 channel=12\n')
            self.sent.clear()
        return min(len(data), 3)

    def flush(self):
        pass

    def readline(self):
        return self.reply.pop(0) if self.reply else b''


def main():
    fake = {'ssid': 'fixture', 'password': 'synthetic', 'security': 'WPA2'}
    networks = wifi.parse_networks({'networks': [fake]})
    assert wifi.parse_networks(fake)[0].security == 'WPA2'
    command = wifi.join_command(networks[0])
    assert command == b'WIFI JOIN WPA2 66697874757265 73796e746865746963\n'
    output = io.StringIO()
    with contextlib.redirect_stdout(output):
        assert wifi.join(Port(), networks, timeout=1)
    assert fake['password'] not in output.getvalue() and fake['password'].encode().hex() not in output.getvalue()
    assert wifi.mask(fake['password'] + ' ' + fake['password'].encode().hex(), networks) == '<masked> <masked>'
    for bad in (None, {}, {'networks': []}, dict(fake, password=''), dict(fake, ssid='x' * 33), dict(fake, security='unknown')):
        try:
            wifi.parse_networks(bad)
        except ValueError:
            pass
        else:
            raise AssertionError('invalid input accepted')
    print('wifi tool PASS (fake UART join/short writes/config validation/masking)')


if __name__ == '__main__':
    main()
