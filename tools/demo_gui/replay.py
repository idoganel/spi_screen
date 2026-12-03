"""Read a synthetic transcript as a serial port and a timed HTTP backend."""

from collections import deque
import json
import re
from threading import Lock
import time

from siv_push import checked_path
from wifi import Network


def read_transcript(path):
    script = {}
    command = None
    for line in checked_path(path).read_text(encoding='utf-8-sig').splitlines():
        if not line or line.startswith('#'):
            continue
        if line.startswith('> '):
            command = line[2:]
            script[command] = []
        else:
            if command is None:
                raise ValueError('Replay records need a command header.')
            seconds, separator, record = line.partition('|')
            timed = separator and re.fullmatch(r'\d+(?:\.\d+)?', seconds)
            script[command].append((float(seconds), record) if timed else (0, line))
    return script


class Replay:
    overlap_delay = 1
    reboot_delay = 0.15
    networks = (Network('Demo replay', '', 'OPEN'),)

    def __init__(self, path):
        self.script = read_transcript(path)
        self.http = self
        self.lock = Lock()
        self.commands = []
        self.loaded = False
        self.asset_source = 'builtin'
        self.joined = False
        self.lite = False
        # '' is today's product (BENCH INFO without ota=), 'verify' and 'install' answer the O1c field.
        self.bench = ''
        # False behaves like firmware before PS1: POST /asset/stop is a 404.
        self.stop_supported = True
        # True behaves like firmware built with CC35_SYS_TASKLOG=1: a SYS TASKS line before every idle stream row.
        self.tasklog = False
        self.names_every, self.stream_lines = 20, 0
        self.phase = 'initial'
        self.pending = ''
        self.duty = 0
        self.current = None

    def port(self):
        self.current = ReplayPort(self)
        return self.current

    def record(self, command):
        with self.lock:
            self.commands.append(command)

    def json_reply(self, key):
        return json.loads(self.script[key][-1][1])

    def stop(self, ip):
        self.record('HTTP stop')
        if not self.stop_supported:
            return 404, {}
        port = self.current
        return 200, {'ok': True, 'playing': int(bool(port and port.interrupt()))}

    def control(self, ip, action):
        self.record('HTTP ' + action)
        if action == 'status':
            if not (self.lite or self.bench == 'install'):
                return 404, {}
            return 200, self.json_reply('HTTP status ' + self.phase)
        if action in ('accept', 'reject'):
            self.pending = 'accepted' if action == 'accept' else 'initial'
        if action == 'reboot':
            self.phase, self.pending = self.pending or 'trial', ''
            self.joined = False
            return 202, {'ok': True}
        return 200, {'ok': True}

    def transfer(self, key, progress, stop):
        self.record(key)
        began = time.monotonic()
        for offset, line in self.script[key]:
            if stop(max(0, began + offset - time.monotonic())):
                return {'ok': False, 'reason': 'cancelled'}
            if line.startswith('{'):
                return json.loads(line)
            progress(*map(int, line.split('/')))
        raise ValueError('Replay needs an HTTP result.')

    def pack(self, ip, path, progress):
        result = self.transfer('HTTP pack', progress, lambda seconds: time.sleep(seconds))
        self.loaded = result['ok']
        self.asset_source = 'psram' if self.loaded else 'builtin'
        return result, result['kb_s']

    def update(self, ip, update, rate, progress, install, cancel):
        key = 'HTTP install' if install else 'HTTP tampered' if update.tampered else 'HTTP verify'
        result = self.transfer(key, progress, cancel.event.wait)
        if result.get('staged'):
            self.phase = 'staged'
        return (200 if result['ok'] else 422), result


class ReplayPort:
    def __init__(self, replay):
        self.replay = replay
        self.output = deque()
        self.pending = b''
        self.next_stream = None
        self.stream_lines = 0
        self.period = 500
        self.elapsed = 0
        self.playing = False
        self.clip = ''
        self.silent = False
        # The HTTP thread interrupts a play while the board thread reads, so both touch `output` under this.
        self.lock = Lock()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass

    def inject(self, line):
        """An unsolicited UART line, such as a `WIFI LOST` notice."""
        with self.lock:
            self.output.append((time.monotonic(), line + '\r\n', False))

    def interrupt(self):
        """POST /asset/stop: end the running play with the transcript's `ASSET STOP` reply. True if one was running."""
        with self.lock:
            if not self.playing:
                return False
            replies = self.replay.script['ASSET STOP noaudio' if self.silent else 'ASSET STOP']
            now = time.monotonic()
            self.output.clear()
            for offset, record in replies:
                record = record.format(clip=self.clip, source=self.replay.asset_source)
                self.output.append((now + offset, record + '\r\n', False))
            self.output.append((now + replies[-1][0], '> ', True))
            return True

    def write(self, data):
        command = data.decode('ascii').strip()
        replay = self.replay
        replay.record('WIFI JOIN' if command.startswith('WIFI JOIN ') else command)
        key = command
        if command == 'BENCH INFO' and (replay.lite or replay.bench):
            key = 'BENCH INFO ' + ('lite' if replay.lite else replay.bench)
        if command == 'WIFI STATUS':
            key += ' up' if replay.joined else ' down'
        if command.startswith('WIFI JOIN '):
            replay.joined = True
            key = 'WIFI JOIN'
            command = 'WIFI JOIN ****'
        if command == 'WIFI LEAVE':
            replay.joined = False
        if command == 'ASSET SRC flash':
            replay.asset_source = 'builtin'
        if command == 'ASSET SRC psram':
            if replay.loaded:
                replay.asset_source = 'psram'
            else:
                key += ' empty'
        if command == 'ASSET LIST':
            key += ' ' + replay.asset_source
            if key not in replay.script:
                key = command + (' loaded' if replay.asset_source == 'psram' else ' empty')
        if command.startswith('FAN ') and command[4:].isdigit():
            replay.duty = int(command[4:])
            key = 'FAN SET'
        if command == 'SYS RESET':
            self.elapsed = 0
        if command.startswith('SYS LOG ') and command[8:].isdigit():
            # The board takes any period from 250 ms; the transcript has one reply for all of them.
            self.period = int(command[8:])
            self.next_stream = time.monotonic() + self.period / 1000
            key = 'SYS LOG 500'
        if command == 'SYS LOG off':
            self.next_stream = None
        play = command.startswith('ASSET PLAY ')
        if play:
            self.playing = True
            self.clip = command.split()[2]
            mode = ' noaudio' if command.endswith(' noaudio') else ''
            self.silent = bool(mode)
            count = '1' if command.split()[3] == '1' and not mode else '6'
            key = f'ASSET PLAY {self.clip} {count}{mode}'
        fallback = 'ASSET ERROR PSRAM pack unavailable' if key == 'ASSET SRC psram empty' else 'ERROR unknown command; HELP'
        replies = replay.script.get(key, [(0, fallback)])
        now = time.monotonic()
        with self.lock:
            self.output.append((now, command + '\r\n', False))
            # Replay replies use the same line endings and unterminated prompts as UART.
            for offset, record in replies:
                record = record.replace('{duty}', str(replay.duty)).replace('{rpm}', str(49 * replay.duty))
                self.output.append((now + offset, record + '\r\n', False))
            self.output.append((now + replies[-1][0], '> ', play))
        return len(data)

    def read(self, size):
        deadline = time.monotonic() + 0.025
        while not self.pending and time.monotonic() < deadline:
            now = time.monotonic()
            with self.lock:
                due = self.output and now >= self.output[0][0]
                item_row = self.output.popleft() if due else None
            if item_row:
                _, item, play_end = item_row
                self.pending = item.encode('ascii')
                if play_end:
                    self.playing = False
                    self.next_stream = now + self.period / 1000 if self.next_stream else None
                    self.elapsed = 0
            elif not self.playing and self.next_stream is not None and now >= self.next_stream:
                self.elapsed += self.period
                self.next_stream = now + self.period / 1000
                template = self.replay.script['SYS idle'][0][1]
                row = template.format(t=self.elapsed, idle=self.elapsed * 4 // 5, frames=self.elapsed * 30 // 1000)
                if self.replay.tasklog:
                    # The CC35_SYS_TASKLOG=1 format: the name table every 20th line, then per-task run-time ticks
                    # (8 us each, 32-bit) with the shares of the SYS CPU transcript.
                    shares = (('lvgl', 1, 7), ('media', 2, 25), ('tcpip', 3, 4), ('ota', 4, 5), ('IDLE', 5, 59),
                              # Full name here, cut short ("Tmr") by SYS CPU on the board.
                              ('Tmr_Svc', 6, 0))
                    ticks = ' '.join(f'{number}={(self.elapsed * 125 * share // 100) % 2 ** 32}'
                                     for _, number, share in shares)
                    row = f'SYS TASKS t={self.elapsed} {ticks}\r\n' + row
                    if self.replay.names_every and self.stream_lines % self.replay.names_every == 0:
                        names = ' '.join(f'{number}={name}' for name, number, _ in shares)
                        row = f'SYS TASKNAMES {names}\r\n' + row
                    self.stream_lines += 1
                self.pending = (row + '\r\n').encode('ascii')
            else:
                time.sleep(0.004)
        block, self.pending = self.pending[:size], self.pending[size:]
        return block
