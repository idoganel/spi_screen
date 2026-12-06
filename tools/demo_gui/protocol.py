"""Console record routing and telemetry calculations."""

from collections import deque
from dataclasses import dataclass
from ipaddress import IPv4Address
from math import exp
import re

from benchrun import Board, ERRORS, fields
from siv_pack import read_container
import wifi


class Rejected(RuntimeError):
    """A command completed with an error reply."""


def line_kind(line):
    if line.startswith(('SYS t=', 'SYS TASKS ', 'SYS TASKNAMES ')):
        return 'stream'
    if line.startswith(('OTA DATA ', 'OTA TRIAL ', 'WIFI LOST ')):
        return 'notice'
    return 'reply'


class Console(Board):
    def __init__(self, port, emit, tick, networks=(), clock=None):
        super().__init__(port, **({'clock': clock} if clock else {}))
        self.emit, self.tick, self.networks = emit, tick, networks
        self.echo = ''
        self.echo_seen = False

    def event(self, kind, data, at=None):
        self.emit(kind, data)

    def send(self, command):
        self.echo = command
        self.echo_seen = False
        if not command.upper().startswith(('WIFI JOIN', 'WIFI SAVE')):
            self.emit('log', '> ' + wifi.mask(command, self.networks))
        super().send(command)

    def read(self):
        try:
            line = super().read()
        except ValueError:
            if len(self.pending) > 8192:
                raise
            self.tick()
            return ''
        self.tail.clear()
        if line == self.echo:
            self.echo_seen = True
            line = ''
        elif line.upper().startswith(('WIFI JOIN', 'WIFI SAVE')):
            line = ''
        elif 'SYS TASKNAMES ' in line or 'SYS TASKS ' in line:
            # Strip any interleaved echo before classifying the line as stream data.
            line = line[line.index('SYS TASK'):]
            names, reading = task_names_line(line), task_line(line)
            if names:
                self.emit('tasknames', names)
            elif reading:
                self.emit('tasks', reading)
        elif line.startswith('SYS t='):
            self.emit('stream_line', line)
        elif line.startswith(('TRACE BEGIN ', 'TRACE DATA ', 'TRACE END')):
            # The dump goes to the command waiting for it. Thousands of data
            # rows would crowd out the diagnostics in the Engineering pane.
            pass
        elif line:
            self.emit('log', wifi.mask(line, self.networks))
        else:
            # Firmware's prompt has no trailing newline.
            tail = bytes(self.pending).lstrip(b'\r\n')
            if tail == b'> ':
                self.pending.clear()
                line = '> '
        self.tick()
        return line

    def command(self, command, prefixes, timeout=5):
        self.send(command)
        until = self.clock() + timeout
        lines = []
        while self.clock() < until:
            line = self.read()
            if not line or line_kind(line) != 'reply':
                continue
            if line == '> ' and prefixes is None:
                if self.echo_seen or lines:
                    return line, lines
                continue
            if line == '> ':
                # A logger row can consume a prefix prompt. Typed commands
                # use explicit reply terminators and can ignore the prompt.
                continue
            lines.append(line)
            # ASSET PLAY always emits its terminal ASSET OK/ERROR after
            # any intermediate audio error and after returning the display.
            if prefixes is not None and line.startswith(prefixes):
                return line, lines
            terminal_error = line.startswith(ERRORS)
            if command.startswith('ASSET PLAY '):
                terminal_error = line.startswith('ERROR ')
            if prefixes is not None and terminal_error:
                raise Rejected(wifi.mask(line, self.networks))
        raise TimeoutError('Console reply timed out.')

    def wifi_exchange(self, port, command, prefixes, timeout):
        return self.command(command.decode('ascii').rstrip(), prefixes, timeout)[0]


DELTA_KEYS = ('t', 'frames', 'video_frames', 'over50', 'underruns', 'idle_ticks')
TICK_US = 8
U32_MASK = (1 << 32) - 1
SPI_COUNTERS = ('spi_bytes', 'spi_busy')


def has_spi_counters(row):
    return all(type(row.get(key)) is int and 0 <= row[key] <= U32_MASK for key in SPI_COUNTERS)


def counter_delta(previous, row, key):
    start, end = previous.get(key), row.get(key)
    if type(start) is int and type(end) is int and 0 <= start <= end:
        return end - start
    return None


def http_counter(row):
    count = row.get('http_bytes') if row else None
    return count if type(count) is int and 0 <= count <= U32_MASK else None


@dataclass(frozen=True)
class Sample:
    seconds: float
    frames: int
    video: int
    dropped: int
    underruns: int
    cpu: float
    audio: bool
    spi_kb_s: float | None = None
    spi_busy_pct: float | None = None
    http_bytes: int | None = None

    def fps(self, playing):
        return (self.video if playing else self.frames) / self.seconds

    @property
    def http_kb_s(self):
        return self.http_bytes / (self.seconds * 1000) if self.http_bytes is not None else None


@dataclass(frozen=True)
class TransferProgress:
    sent: int
    total: int
    kb_s: float
    pc_sent: int
    board: bool


class Telemetry:
    def __init__(self):
        self.previous = None
        # True when the last row was dropped because the board's counters went backwards (a SYS RESET or a
        # reboot), as opposed to being the first row. The journal records that as an event.
        self.discarded = False

    def reset(self, zero=False, extra_counters=()):
        self.previous = dict.fromkeys((*DELTA_KEYS, *extra_counters), 0) if zero else None
        self.discarded = False

    def feed(self, row):
        self.discarded = False
        if any(type(row.get(key)) is not int for key in DELTA_KEYS):
            return None
        previous, self.previous = self.previous, row
        if previous is None:
            return None
        ms, frames, video, drops, audio, idle = (row[key] - previous[key] for key in DELTA_KEYS)
        if ms <= 0 or min(frames, video, drops, audio, idle) < 0:
            self.discarded = True
            return None
        spi_kb_s = spi_busy_pct = None
        if has_spi_counters(previous) and has_spi_counters(row):
            spi_bytes, spi_busy = ((row[key] - previous[key]) & U32_MASK for key in SPI_COUNTERS)
            spi_kb_s = spi_bytes / ms
            spi_busy_pct = spi_busy * TICK_US / (ms * 10)
        start_http, end_http = http_counter(previous), http_counter(row)
        http_bytes = (end_http - start_http) & U32_MASK if None not in (start_http, end_http) else None
        return Sample(ms / 1000, frames, video, drops, audio,
                      min(100, max(0, 100 - 100 * idle / ms)), bool(row.get('i2s_running')),
                      spi_kb_s, spi_busy_pct, http_bytes)


def task_names_line(line):
    """`SYS TASKNAMES <id>=<name> ...` as {id: name}, or None if the line is not a whole, well-formed one."""
    if not line.startswith('SYS TASKNAMES '):
        return None
    names = {}
    for token in line.split()[2:]:
        key, separator, name = token.partition('=')
        if not separator or not key.isdigit() or not name or int(key) in names:
            return None
        names[int(key)] = name
    return names or None


@dataclass(frozen=True)
class TaskSample:
    t: int
    dt: int
    susp_us: int
    susp_max_us: int
    ticks: dict


def task_line(line):
    """Parse the board's already differenced per-task counters and snapshot timing."""
    if not line.startswith('SYS TASKS t='):
        return None
    try:
        row = fields(line, 'SYS TASKS ', ('t', 'dt', 'susp_us', 'susp_max_us'))
    except ValueError:
        return None
    if any('=' not in token for token in line.split()[2:]) or any(
            type(value) is not int or not 0 <= value < 2 ** 32 for value in row.values()):
        return None
    t, dt, susp_us, susp_max_us = (row.pop(key) for key in ('t', 'dt', 'susp_us', 'susp_max_us'))
    if row and dt and all(key.isascii() and key.isdigit() for key in row):
        ticks = {int(key): value for key, value in row.items()}
        if len(ticks) == len(row):
            return TaskSample(t, dt, susp_us, susp_max_us, ticks)
    return None


class TaskStream:
    """Join the latest task interval with its name table."""

    def __init__(self):
        self.reset()

    def reset(self):
        self.names, self.pending = {}, None

    def feed_names(self, names):
        self.names = names
        return self.join()

    def feed(self, reading):
        self.pending = reading
        return self.join()

    def join(self):
        sample = self.pending
        if sample is None or not sample.ticks.keys() <= self.names.keys():
            return None
        self.pending = None
        tasks = {}
        for number, ticks in sample.ticks.items():
            name = self.names[number]
            share = ticks * 100 / sample.dt
            tasks[name] = tasks.get(name, 0.0) + share
        return cpu_totals(tasks), tasks, sample.dt * TICK_US / 1000


CPU_GROUPS = {
    'UI': ('lvgl',),
    'Video': ('lcd_console', 'spi_console', 'media', 'asset', 'video', 'audio'),
    # cme is the SDK connection manager and eventThread its event pump; http is the receive path of
    # an update, so the install's network cost shows here. Board task names, SYS CPU 2026-11-29.
    'Wi-Fi': ('transport', 'tcpip', 'wifi', 'wlan', 'hif', 'cme', 'eventthread', 'http', 'web'),
    'Update': ('siv', 'ota'),
    'Idle': ('idle',),
}

THREAD_NAMES = {
    'lcd_console': 'Display + video',
    'lvgl': 'UI (LVGL)',
    'audio': 'Audio',
    'tcpip_thread': 'TCP/IP',
    'tcpip_threa': 'TCP/IP',
    'http': 'HTTP',
    'http_accept': 'HTTP',
    'cme': 'Wi-Fi manager',
    'transport': 'Wi-Fi transport',
    'eventThread': 'Wi-Fi events',
    'wifi': 'Wi-Fi',
    'sys_log': 'Telemetry',
    'input': 'Input',
    'Tmr_Svc': 'Timers',
}

THREAD_LIMIT = 8
THREAD_RANK_MS = 5000


class ThreadRanks:
    """Keep the visible order fixed between rankings, even when the task set changes."""

    def __init__(self):
        self.scores = {}
        self.order = None
        self.elapsed_ms = 0

    def feed(self, tasks, window_ms):
        active = {name: pct for name, pct in tasks.items() if cpu_group_of(name) != 'Idle'}
        weight = 1 - exp(-window_ms / THREAD_RANK_MS)
        if self.order is None:
            self.scores = active.copy()
        else:
            self.scores = {name: self.scores.get(name, 0) * (1 - weight) + pct * weight
                           for name, pct in active.items()}
            self.elapsed_ms += window_ms
        if self.order is None or self.elapsed_ms >= THREAD_RANK_MS:
            self.order = sorted(active, key=lambda name: (-self.scores[name], name))[:THREAD_LIMIT]
            self.elapsed_ms = 0
        rows = [(name, active.pop(name, 0)) for name in self.order]
        return rows, sum(active.values())


def cpu_group_of(name):
    name = name.lower()
    return next((group for group, prefixes in CPU_GROUPS.items() if name.startswith(prefixes)), 'Other')


def cpu_groups(lines):
    """Cumulative share since the board's last SYS RESET (what SYS CPU reports)."""
    return cpu_totals(cpu_tasks(lines))


def cpu_tasks(lines):
    tasks = {}
    for line in lines:
        if line.startswith('SYS CPU task='):
            row = fields(line, 'SYS CPU ', ('task', 'pct'))
            name = str(row['task'])
            tasks[name] = tasks.get(name, 0.0) + row['pct']
    return tasks


def cpu_totals(tasks):
    totals = dict.fromkeys((*CPU_GROUPS, 'Other'), 0.0)
    for name, pct in tasks.items():
        totals[cpu_group_of(name)] += pct
    return totals


class CpuWindow:
    """Per-interval load from successive SYS CPU readings.

    SYS CPU is an average since the last SYS RESET, so after minutes of uptime a short burst such as an
    install barely moves it. Each row carries the task's cumulative runtime_us, so the difference between
    two readings, over the elapsed window_ms, is the load in between. SYS RESET is deliberately not used:
    it also zeroes the frame, audio, SPI and fan counters that SYS LOG and the benchmarks read.
    """

    def __init__(self):
        self.previous = None

    def reset(self):
        self.previous = None

    def feed(self, lines):
        runtime, window_ms = {}, None
        for line in lines:
            if line.startswith('SYS CPU task='):
                row = fields(line, 'SYS CPU ', ('task', 'id', 'runtime_us'))
                runtime[(str(row['task']), row['id'])] = row['runtime_us']
            elif line.startswith('SYS CPU window_ms='):
                window_ms = fields(line, 'SYS CPU ', ('window_ms',))['window_ms']
        if not runtime or type(window_ms) not in (int, float):
            return None
        previous, self.previous = self.previous, (runtime, window_ms)
        if previous is None or window_ms <= previous[1]:
            # First reading, or the board reset its window: nothing to subtract yet.
            return None
        elapsed_us = (window_ms - previous[1]) * 1000
        tasks = {}
        for key, used in runtime.items():
            delta = used - previous[0].get(key, 0)
            if delta < 0:
                return None
            name = key[0]
            tasks[name] = tasks.get(name, 0.0) + 100.0 * delta / elapsed_us
        return cpu_totals(tasks), tasks, elapsed_us / 1000


def fan_status(line):
    row = fields(line, 'FAN ', ('duty', 'rpm'))
    duty = int(row['duty'].removesuffix('%'))
    if not 0 <= duty <= 100 or type(row['rpm']) is not int or row['rpm'] < 0:
        raise ValueError('Invalid fan status.')
    return row['rpm'], duty


def lv_status(line):
    """`LV <mode> scene=... fps=... demo=...` as the values worth journaling, or {} if the line is not one.

    `LV STATS` reports the display task's own view (which scene it draws, how many frames it pushed
    in its window, and the fan demo profile), which the `SYS t=` stream does not carry."""
    if not line.startswith('LV ') or ' scene=' not in line:
        return {}
    row = fields(line, 'LV ' + line.split()[1] + ' ')
    result = {'ui_scene': str(row.get('scene', '')), 'ui_demo': str(row.get('demo', ''))}
    for key, name in (('fps', 'ui_fps'), ('task_busy_pct', 'ui_busy_pct'), ('window_ms', 'ui_window_ms'),
                      ('frames', 'ui_frames')):
        if type(row.get(key)) in (int, float):
            result[name] = row[key]
    return result


def wifi_address(line):
    if line.startswith('WIFI UP '):
        return str(IPv4Address(fields(line, 'WIFI UP ', ('ip',))['ip']))
    return ''


def wifi_status(line):
    """`WIFI UP ...` / `WIFI DOWN ...` as numbers. Zero RSSI and channel (the board's "no link") become None."""
    for prefix, up in (('WIFI UP ', True), ('WIFI DOWN ', False)):
        if line.startswith(prefix):
            row = fields(line, prefix)
            number = {key: row[key] if type(row.get(key)) is int and row[key] else None
                      for key in ('rssi', 'channel')}
            uptime = row.get('uptime_ms')
            return dict(up=up, ip=str(row.get('ip', '')) if up else '', **number,
                        uptime_ms=uptime if up and type(uptime) is int else None)
    return {}


class RpmFilter:
    """Median of the last three fan readings, so one bad tach sample cannot spike the chart.

    With fewer than three samples the lower median is used: a lone outlier after a good reading stays hidden."""

    def __init__(self, size=3):
        self.samples = deque(maxlen=size)

    def push(self, rpm):
        self.samples.append(rpm)
        return sorted(self.samples)[(len(self.samples) - 1) // 2]

    def clear(self):
        self.samples.clear()


def update_version(path):
    """Version from the SIV container header ("0.3.0.0"), or '' if the file is missing or not a container."""
    try:
        with path.open('rb') as stream:
            return '.'.join(map(str, read_container(stream).version))
    except (OSError, ValueError):
        return ''


def clip_info(lines, clip):
    audio = None
    prefix = clip + '_audio type=AUDIO '
    for line in lines:
        if line.startswith(prefix):
            match = re.match(r'(\d+)x(\d+)\b', line[len(prefix):])
            if match:
                audio = tuple(map(int, match.groups()))
            break
    for line in lines:
        if line.startswith(clip + ' type=VIDEO '):
            row = fields(line, clip + ' ', ('frames', 'fps'))
            num, den = map(int, row['fps'].split('/'))
            if min(num, den, row['frames']) > 0:
                return row['frames'] * den / num, audio
    return 0, audio


def demos(info):
    return tuple(name for name in str(info.get('lvgl_demos', '')).split(',')
                 if re.fullmatch(r'[a-z][a-z0-9_]*', name))


def running_slot(status):
    slot = status.get('running_slot')
    slots = status.get('slots', ())
    if slot not in (1, 2) or not isinstance(slots, (list, tuple)):
        return {}
    return next((row for row in slots if isinstance(row, dict) and row.get('slot') == slot), {})
