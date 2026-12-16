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
        self.tasklog = True
        self.spi_counters = True
        self.http_counters = True
        self.http_bytes = 0
        self.http_body = None
        self.initial_tasklog = False
        # The task set and idle shares of board #2X on the 16 MB demo image (SYS CPU, 2026-12-03). The board
        # truncates "tcpip_thread" to 15 characters minus the terminator, hence `tcpip_threa`.
        self.tasks = {1: ('lvgl', 18), 2: ('lcd_console', 1.6), 3: ('audio', 0), 4: ('tcpip_threa', 1.5),
                      5: ('IDLE', 73.6), 6: ('Tmr_Svc', 0), 7: ('sys_log', 1.2), 8: ('http', 0.4),
                      9: ('http_accept', 0.1), 10: ('cme', 0.8), 11: ('transport', 1.2),
                      12: ('eventThread', 0.6), 13: ('wifi', 0.8), 14: ('input', 0.3)}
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
        if action == 'erase':
            return 200, {'ok': True, 'erased': True, 'ms_erase': 17000}
        return 200, {'ok': True}

    def transfer(self, key, progress, stop):
        self.record(key)
        began = time.monotonic()
        records = self.script[key]
        points = [(0, 0)]
        total = 0
        for offset, line in records[:-1]:
            sent, total = map(int, line.split('/'))
            points.append((offset, sent))
        reply_at, reply = records[-1]
        with self.lock:
            self.http_body = began, points
        try:
            if self.http_counters and not self.lite:
                # Windows queues the entire body immediately. The UART counter still sees the paced body.
                progress(total, total)
            else:
                for offset, sent in points[1:]:
                    if stop(max(0, began + offset - time.monotonic())):
                        return {'ok': False, 'reason': 'cancelled'}
                    progress(sent, total)
            if stop(max(0, began + reply_at - time.monotonic())):
                return {'ok': False, 'reason': 'cancelled'}
            return json.loads(reply)
        finally:
            with self.lock:
                self.http_bytes = self.http_count(time.monotonic())
                self.http_body = None

    def http_count(self, at):
        # The caller holds the lock so a row sees either the current body or its committed total.
        if self.http_body is None:
            return self.http_bytes
        began, points = self.http_body
        elapsed = max(0, at - began)
        for (start, first), (end, last) in zip(points, points[1:]):
            if elapsed < end:
                return self.http_bytes + round(first + (last - first) * (elapsed - start) / (end - start))
        return self.http_bytes + points[-1][1]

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


# Shares (percent) of the tasks that change while a highlight plays video, audio and an update; IDLE gives
# up whatever they gain. The UI idles during video, the display task and the network carry the load.
PLAY_SHARES = {'lcd_console': 30, 'lvgl': 3, 'audio': 3, 'tcpip_threa': 5, 'http': 3, 'transport': 3,
               'cme': 1, 'eventThread': 1, 'wifi': 1.5}


class ReplayPort:
    def __init__(self, replay):
        self.replay = replay
        self.output = deque()
        self.pending = b''
        self.task_mode = 'tasks' if replay.tasklog and replay.initial_tasklog else ''
        self.next_stream = time.monotonic() if self.task_mode else None
        # A late connection starts between name-table refreshes.
        self.task_table = self.task_names() if self.task_mode else {}
        self.stream_lines = 0
        self.period = 250 if self.task_mode else 500
        self.reset_counters()
        self.playing = False
        self.play_video_base = 0
        self.clip = ''
        self.silent = False
        # The HTTP thread interrupts a play while the board thread reads, so both touch `output` under this.
        self.lock = Lock()

    def reset_counters(self):
        self.elapsed = self.idle = self.frame_ms = self.video_ms = 0
        self.min_ring = 4
        with self.replay.lock:
            self.http_base = self.replay.http_count(time.monotonic())

    def task_names(self):
        return {number: name for number, (name, _) in self.replay.tasks.items()}

    def shares(self):
        """Percent per task number right now. While playing, IDLE pays for the busier tasks."""
        shares = {number: share for number, (_, share) in self.replay.tasks.items()}
        idle = next((number for number, (name, _) in self.replay.tasks.items() if name == 'IDLE'), None)
        if self.playing and idle is not None:
            for number, (name, _) in self.replay.tasks.items():
                if name in PLAY_SHARES:
                    shares[idle] += shares[number] - PLAY_SHARES[name]
                    shares[number] = PLAY_SHARES[name]
            shares[idle] = max(0, shares[idle])
        return shares

    def idle_share(self):
        idle = next((number for number, (name, _) in self.replay.tasks.items() if name == 'IDLE'), None)
        return self.shares()[idle] if idle is not None else (60 if self.playing else 80)

    def names_line(self):
        return 'SYS TASKNAMES ' + ' '.join(f'{number}={name}' for number, name in self.task_table.items())

    def stats_line(self, at=None):
        # Replay sends changed tiles during video, and only small updates on the idle screen.
        spi_bytes = self.video_ms * 1400 + self.frame_ms * 12
        spi_busy = spi_bytes // 40  # 40 bytes per 8 us at the replay's 40 MHz.
        row = dict(t=self.elapsed, cpu_idle=self.idle * 100 // max(1, self.elapsed),
                   fps=30.0, p95_ms=33.5, spi_pct=spi_busy * 100 // max(1, self.elapsed * 125), heap_min=140000,
                   frames=self.frame_ms * 30 // 1000, video_frames=self.video_ms * 30 // 1000,
                   underruns=0, i2s_running=int(self.playing and not self.silent), idle_ticks=self.idle,
                   over50=0, late=0, dropped=0, missed=0, spi_errors=0, over33=self.video_ms * 15 // 1000,
                   periods=self.elapsed * 30 // 1000,
                   spi_bps=spi_bytes * 1000 // max(1, self.elapsed),
                   p50_us=10000, p99_us=34000, max_us=35000, gap_us=35000,
                   min_ring=self.min_ring,
                   video_p50_us=22000, video_p95_us=25000, video_p99_us=25700 if self.video_ms else 0,
                   video_max_us=26000,
                   decode_p50_us=7000, decode_p95_us=10000, decode_p99_us=11000, decode_max_us=12000,
                   fan_rpm=49 * self.replay.duty, fan_duty=self.replay.duty)
        if self.replay.spi_counters:
            row.update(spi_bytes=spi_bytes & 0xffffffff, spi_busy=spi_busy & 0xffffffff)
        if self.replay.http_counters:
            with self.replay.lock:
                received = self.replay.http_count(at if at is not None else time.monotonic())
            row['http_bytes'] = (received - self.http_base) & 0xffffffff
        return 'SYS ' + ' '.join(f'{key}={value}' for key, value in row.items())

    def stream(self, at=None):
        self.elapsed += self.period
        self.idle += round(self.period * self.idle_share() / 100)
        if self.playing:
            self.video_ms += self.period
            if not self.silent:
                self.min_ring = 3
        else:
            self.frame_ms += self.period
        lines = []
        if self.task_mode:
            self.stream_lines += 1
            names = self.task_names()
            if names != self.task_table or self.stream_lines % 20 == 0:
                self.task_table = names
                lines.append(self.names_line())
            dt = self.period * 125
            susp_us = 120 if self.task_mode == 'tasks=scan' else 12
            shares = self.shares()
            ticks = ' '.join(f'{number}={round(dt * share / 100)}' for number, share in shares.items())
            lines.append(f'SYS TASKS t={self.elapsed} dt={dt} susp_us={susp_us} susp_max_us={susp_us} {ticks}')
        lines.append(self.stats_line(at))
        return '\r\n'.join(lines) + '\r\n'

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
            self.reset_counters()
        log = re.fullmatch(r'SYS LOG (\d+)(?: (tasks(?:=scan)?))?', command)
        mode = log[2] if log else None
        if command == 'SYS LOG off':
            self.next_stream = None
            self.task_mode = ''
        play = command.startswith('ASSET PLAY ')
        if play:
            self.clip = command.split()[2]
            mode = ' noaudio' if command.endswith(' noaudio') else ''
            self.silent = bool(mode)
            count = '1' if command.split()[3:4] in ([], ['1']) and not mode else '6'
            key = f'ASSET PLAY {self.clip} {count}{mode}'
        fallback = 'ASSET ERROR PSRAM pack unavailable' if key == 'ASSET SRC psram empty' else 'ERROR unknown command; HELP'
        replies = replay.script.get(key, [(0, fallback)])
        now = time.monotonic()
        with self.lock:
            if play:
                self.playing = True
                self.play_video_base = self.video_ms
                if self.next_stream is not None:
                    self.next_stream = now + self.period / 1000
            if log:
                if mode and not replay.tasklog:
                    replies = [(0, 'ERROR SYS per-task stream unavailable')]
                else:
                    self.period = int(log[1])
                    self.next_stream = now + self.period / 1000
                    self.task_mode = mode or ''
                    self.stream_lines = 0
                    replies = [(0, 'SYS LOG OK')]
                    if self.task_mode:
                        self.task_table = self.task_names()
                        replies.append((0, self.names_line()))
            if command == 'SYS STATS':
                replies = [(0, self.stats_line())]
            self.output.append((now, command + '\r\n', False))
            # Replay replies use the same line endings and unterminated prompts as UART.
            for offset, record in replies:
                record = record.replace('{duty}', str(replay.duty)).replace('{rpm}', str(49 * replay.duty))
                if record.startswith('BENCH build='):
                    record += f' tasklog={int(replay.tasklog)} audio_ring=4'
                end = play and record.startswith(('ASSET OK', 'ASSET ERROR'))
                self.output.append((now + offset, record + '\r\n', end))
            self.output.append((now + replies[-1][0], '> ', play))
        return len(data)

    def read(self, size):
        deadline = time.monotonic() + 0.025
        while not self.pending and time.monotonic() < deadline:
            now = time.monotonic()
            with self.lock:
                due = self.output and now >= self.output[0][0]
                stream_due = self.next_stream is not None and now >= self.next_stream
                # Keep play samples ahead of replies scheduled at the same time, including the final frame.
                stream_first = (stream_due and self.playing and due and self.next_stream <= self.output[0][0])
                if stream_first:
                    # Let the receiver handle the sample before delivering the queued reply.
                    _, reply, play_end = self.output[0]
                    self.output[0] = (now + 0.05, reply, play_end)
                item_row = self.output.popleft() if due and not stream_first else None
            if item_row:
                _, item, play_end = item_row
                if self.playing and item.startswith(('ASSET AV ', 'ASSET PLAY ')):
                    result = re.search(r'\bframes=(\d+)', item)
                    if result:
                        frames = int(result[1])
                        # Include the end of the play even if it fell between stream samples.
                        self.video_ms = max(self.video_ms, self.play_video_base + (frames * 1000 + 29) // 30)
                self.pending = item.encode('ascii')
                if play_end:
                    self.playing = False
            elif stream_due:
                at = self.next_stream
                self.next_stream += self.period / 1000
                self.pending = self.stream(at).encode('ascii')
            else:
                time.sleep(0.004)
        block, self.pending = self.pending[:size], self.pending[size:]
        return block
