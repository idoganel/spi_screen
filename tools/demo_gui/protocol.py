"""Console record routing and telemetry calculations."""

from collections import deque
from dataclasses import dataclass
from ipaddress import IPv4Address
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
        elif 'SYS TASK' in line:
            # The per-task stream lines (CC35_SYS_TASKLOG=1 firmware): data for the CSV log, not for the console
            # pane. An echoed character can sit in front of them, as it can in front of SYS t=. SYS TASKNAMES
            # and SYS TASKS both contain "SYS TASK".
            text = line[line.index('SYS TASK'):]
            names, reading = task_names_line(text), task_line(text)
            if names:
                self.emit('tasknames', names)
            elif reading:
                self.emit('tasks', reading)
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


@dataclass(frozen=True)
class Sample:
    seconds: float
    frames: int
    video: int
    dropped: int
    underruns: int
    cpu: float
    audio: bool

    def fps(self, playing):
        return (self.video if playing else self.frames) / self.seconds


class Telemetry:
    def __init__(self):
        self.previous = None
        # True when the last row was dropped because the board's counters went backwards (a SYS RESET or a
        # reboot), as opposed to being the first row. The CSV log records that as an event.
        self.discarded = False

    def reset(self, zero=False):
        self.previous = dict.fromkeys(DELTA_KEYS, 0) if zero else None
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
        return Sample(ms / 1000, frames, video, drops, audio,
                      min(100, max(0, 100 - 100 * idle / ms)), bool(row.get('i2s_running')))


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


def task_line(line):
    """`SYS TASKS t=<ms> <id>=<ticks> ...` as (t, {id: ticks}), or None if the line is not a whole, well-formed one.
    Ticks are the board's 32-bit run-time counter, 8 us each (CC35_SYS_TASKLOG=1 firmware)."""
    if not line.startswith('SYS TASKS t='):
        return None
    tokens = line.split()[2:]
    head = line.split()[2].partition('=')
    if not head[2].isdigit():
        return None
    ticks = {}
    for token in tokens[1:]:
        key, separator, value = token.partition('=')
        if not separator or not key.isdigit() or not value.isdigit() or int(key) in ticks:
            return None
        ticks[int(key)] = int(value)
    return (int(head[2]), ticks) if ticks and int(max(ticks.values())) < 2 ** 32 else None


TICK_US = 8


class TaskStream:
    """Per-task run time from the `SYS TASKNAMES` / `SYS TASKS` lines.

    The sample line carries only ids and 32-bit tick counters; the names arrive on their own line, now and
    then. A sample is held back until its ids have names. Counters are unwrapped (32 bits, about 9.5 h) and
    turned into the (task, id) -> runtime_us form `CpuWindow.feed_runtime` takes, with the window length from
    the board's own `t` stamps, so the load is computed exactly as it is for SYS CPU.
    """

    def __init__(self):
        self.names, self.last, self.base, self.origin_t = {}, {}, {}, None

    def reset(self):
        self.names, self.last, self.base, self.origin_t = {}, {}, {}, None

    def feed_names(self, names):
        self.names = names

    def feed(self, reading):
        """(runtime, window_ms) for `CpuWindow.feed_runtime`, or None while the names are not known yet.

        The window is the sum of all tasks' run time, not the board's 1 ms `t` stamp: the idle task is one of
        them, so the sum is the elapsed time to the tick, and the shares add up to 100 %."""
        t, ticks = reading
        if not set(ticks) <= self.names.keys():
            return None
        if self.origin_t is None or t < self.origin_t:
            # First sample, or the board rebooted (its clock went backwards): start over.
            self.last, self.base, self.origin_t = {}, {}, t
        runtime = {}
        for number, value in ticks.items():
            previous = self.last.get(number)
            if previous is not None and value < previous:
                self.base[number] = self.base.get(number, 0) + 2 ** 32
            self.last[number] = value
            runtime[(self.names[number], number)] = (self.base.get(number, 0) + value) * TICK_US
        return runtime, sum(runtime.values()) / 1000


CPU_GROUPS = {
    'UI': ('lvgl',),
    'Video': ('lcd_console', 'spi_console', 'media', 'asset', 'video', 'audio'),
    # cme is the SDK connection manager and eventThread its event pump; http is the receive path of
    # an update, so the install's network cost shows here. Board task names, SYS CPU 2026-11-29.
    'Wi-Fi': ('transport', 'tcpip', 'wifi', 'wlan', 'hif', 'cme', 'eventthread', 'http', 'web'),
    'Update': ('siv', 'ota'),
    'Idle': ('idle',),
}


def cpu_group_of(name):
    name = name.lower()
    return next((group for group, prefixes in CPU_GROUPS.items() if name.startswith(prefixes)), 'Other')


def cpu_groups(lines):
    """Cumulative share since the board's last SYS RESET (what SYS CPU reports)."""
    totals = dict.fromkeys((*CPU_GROUPS, 'Other'), 0.0)
    for line in lines:
        if line.startswith('SYS CPU task='):
            row = fields(line, 'SYS CPU ', ('task', 'pct'))
            totals[cpu_group_of(str(row['task']))] += row['pct']
    return totals


def cpu_tasks(lines):
    """({task: cumulative pct}, window_ms) of one SYS CPU reading: the average since the board's last SYS RESET."""
    tasks, window_ms = {}, None
    for line in lines:
        if line.startswith('SYS CPU task='):
            row = fields(line, 'SYS CPU ', ('task', 'pct'))
            tasks[str(row['task'])] = tasks.get(str(row['task']), 0.0) + row['pct']
        elif line.startswith('SYS CPU window_ms='):
            window_ms = fields(line, 'SYS CPU ', ('window_ms',))['window_ms']
    return tasks, window_ms


def cpu_task_names(lines):
    """Task names of one SYS CPU reading, in the board's order."""
    return tuple(dict.fromkeys(str(fields(line, 'SYS CPU ', ('task',))['task'])
                               for line in lines if line.startswith('SYS CPU task=')))


class CpuWindow:
    """Per-interval group load from successive SYS CPU readings.

    SYS CPU is an average since the last SYS RESET, so after minutes of uptime a short burst such as an
    install barely moves it. Each row carries the task's cumulative runtime_us, so the difference between
    two readings, over the elapsed window_ms, is the load in between. SYS RESET is deliberately not used:
    it also zeroes the frame, audio, SPI and fan counters that SYS LOG and the benchmarks read.
    """

    def __init__(self):
        # `tasks` (load per task) and `length_ms` (the window it was averaged over) describe the last good
        # reading; both are None after a first or reset reading. The CSV log writes them per thread.
        self.previous = self.tasks = self.length_ms = None

    def reset(self):
        self.previous = self.tasks = self.length_ms = None

    def feed(self, lines):
        runtime, window_ms = {}, None
        for line in lines:
            if line.startswith('SYS CPU task='):
                row = fields(line, 'SYS CPU ', ('task', 'id', 'runtime_us'))
                runtime[(str(row['task']), row['id'])] = row['runtime_us']
            elif line.startswith('SYS CPU window_ms='):
                window_ms = fields(line, 'SYS CPU ', ('window_ms',))['window_ms']
        return self.feed_runtime(runtime, window_ms)

    def feed_runtime(self, runtime, window_ms):
        """One reading as ({(task, id): cumulative runtime_us}, window_ms). Returns the group load since the
        previous reading, or None for the first one or after a board reset."""
        self.tasks = self.length_ms = None
        if not runtime or type(window_ms) not in (int, float):
            return None
        previous, self.previous = self.previous, (runtime, window_ms)
        if previous is None or window_ms <= previous[1]:
            # First reading, or the board reset its window: nothing to subtract yet.
            return None
        elapsed_us = (window_ms - previous[1]) * 1000
        totals = dict.fromkeys((*CPU_GROUPS, 'Other'), 0.0)
        tasks = {}
        for key, used in runtime.items():
            delta = used - previous[0].get(key, 0)
            if delta < 0:
                return None
            share = 100.0 * delta / elapsed_us
            totals[cpu_group_of(key[0])] += share
            tasks[key[0]] = tasks.get(key[0], 0.0) + share
        self.tasks, self.length_ms = tasks, round(window_ms - previous[1])
        return totals


def fan_status(line):
    row = fields(line, 'FAN ', ('duty', 'rpm'))
    duty = int(row['duty'].removesuffix('%'))
    if not 0 <= duty <= 100 or type(row['rpm']) is not int or row['rpm'] < 0:
        raise ValueError('Invalid fan status.')
    return row['rpm'], duty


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
    audio = any(line.startswith(clip + '_audio type=AUDIO ') for line in lines)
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
