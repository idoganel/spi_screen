"""Run the D9 CC35xx benchmark matrix and record UART and SIV2 verify results."""

import argparse
from collections import deque
import csv
import ipaddress
import json
import math
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import threading
import time

import bench_trace
from perfrun import parse_line
from serial_config import add_baud_option, detect_baud
from siv_pack import read_container
from siv_push import checked_path


TOOLS = Path(__file__).resolve().parent
SCENARIOS = ('fan-curve', 'B1', 'B2', 'B3', 'T1', 'T2')
OTA = ('B3', 'T1', 'T2')
VIDEO = ('B2', 'T1', 'T2')
VIDEO_PHASES = ('lz4', 'skip_raw', 'handoff', 'spi_wait', 'sleep', 'swap', 'prefetch')
VIDEO_FPS_MIN = 29.7
LV_SETUP = ('LV RESUME', 'LV PERF 0', 'LV MEM 0', 'LV MODE dtcm8s',
            'LV SCENE fan', 'LV DEMO realistic')
ERRORS = ('ERROR ', 'ASSET ERROR', 'AUDIO ERROR', 'AUDIO BUSY', 'WIFI FAIL', 'TRACE ERROR')
SAFE_LINES = ('BENCH ', 'SYS ', 'FAN ', 'ASSET ', 'AUDIO ', 'LCD ', 'OTA DATA verify ',
              'LV OK', 'WIFI UP ', 'WIFI DOWN ', 'TRACE OK', *ERRORS)


def fields(line, prefix, required=()):
    if not line.startswith(prefix):
        raise ValueError(f'expected {prefix.strip()}')
    result = {}
    for token in line[len(prefix):].split():
        key, separator, value = token.partition('=')
        if separator:
            if key in result or not value:
                raise ValueError(f'malformed {prefix.strip()} field')
            if re.fullmatch(r'-?\d+', value):
                value = int(value)
            elif re.fullmatch(r'-?\d+\.\d+', value):
                value = float(value)
            result[key] = value
    if not set(required) <= result.keys():
        raise ValueError(f'missing {prefix.strip()} fields')
    return result


def fan_stats(line):
    return fields(line, 'FAN STATS ', ('samples', 'rpm_min', 'rpm_avg', 'rpm_max',
                  'rpm_last', 'zero', 'timeouts', 'duty', 'duty_changes'))


def fan_check(line):
    return fields(line, 'FAN CHECK ', ('ms', 'edges', 'pad_rpm', 'capture_rpm',
                  'ratio', 'pwm_hz', 'gpt_hz'))


def play_result(line):
    clip, _, data = line.removeprefix('ASSET PLAY ').partition(' ')
    play = {'clip': clip, **fields(data, '', ('frames', 'achieved_fps', 'late',
            'decode_us_avg', 'decode_us_max', 'elapsed_us', 'errors', 'over33', 'periods', 'over50'))}
    play.update(gap_fps(play))
    return play


def play_profile(lines):
    profile = next((line for line in lines if line.startswith('ASSET VP1 ')), None)
    if profile is None:
        return {}
    required = ('frames', *(f'{phase}_us_{key}' for phase in VIDEO_PHASES for key in ('avg', 'max')))
    values = fields(profile, 'ASSET VP1 ', required)
    if any(type(values[key]) is not int or values[key] < 0 for key in required):
        raise ValueError('invalid ASSET VP1 timing fields')
    return values


def gap_fps(gaps):
    names = {'mean': 'avg', 'p5': 'p95', 'p1': 'p99', 'min': 'max'}
    return {f'frame_fps_{name}': 1e6 / gaps[f'gap_us_{key}'] if gaps.get(f'gap_us_{key}') else None
            for name, key in names.items()}


def audio_status(line):
    return fields(line, 'AUDIO ', ('rate', 'running', 'underruns', 'errors', 'timeouts',
                  'recoveries', 'drain_timeouts'))


def memory_status(lines):
    result = {'stack_free_min': {}}
    for line in lines:
        if line.startswith('SYS MEM DTCM '):
            layout = re.fullmatch(r'SYS MEM DTCM static=(\d+) size=(\d+) DMEM static=(\d+) '
                                  r'size=(\d+) PSRAM static=(\d+) size=(\d+) (.*)', line)
            if not layout:
                raise ValueError('malformed SYS MEM layout')
            for i, name in enumerate(('dtcm', 'dmem', 'psram'), 1):
                result[name] = {'used': int(layout[2*i-1]), 'size': int(layout[2*i])}
            result.update(fields(layout[7], '', ('heap_free', 'heap_min')))
        elif line.startswith('SYS MEM task='):
            task = fields(line, 'SYS MEM ', ('task', 'stack_free_min'))
            free, size = map(int, task['stack_free_min'].split('/'))
            result['stack_free_min'][task['task']] = {'free': free, 'size': size}
        elif line.startswith(('SYS MEM pool_total=', 'SYS MEM draw_pair_')):
            result.update(fields(line, 'SYS MEM '))
    if 'heap_min' not in result or not result['stack_free_min']:
        raise ValueError('incomplete SYS MEM response')
    return result


def verify_result(line, returncode, cap, size):
    result = json.loads(line)
    numeric = ('chunks', 'bytes', 'ms_total', 'ms_recv', 'ms_crypto',
               'slowest_chunk_us', 'kb_s', 'rate_cap')
    if (not isinstance(result, dict) or type(result.get('ok')) is not bool or
            any(type(result.get(key)) is not int or result[key] < 0 for key in numeric) or
            not isinstance(result.get('reason'), str)):
        raise ValueError('invalid siv_push JSON')
    if result['ok'] and (returncode or result['rate_cap'] != cap or result['bytes'] != size):
        raise ValueError('siv_push result disagrees with the request')
    if 'stalls' in result and (type(result['stalls']) is not int or result['stalls'] < 0):
        raise ValueError('invalid OTA stall count')
    result['stalls'] = result.get('stalls')
    return result


class Board:
    def __init__(self, serial_port, clock=time.monotonic):
        self.port, self.clock = serial_port, clock
        self.tail = deque(maxlen=8)
        self.events = []
        self.pending = bytearray()
        self.origin = clock()

    def detect_baud(self):
        detect_baud(self.port, clock=self.clock)
        return self.port.baudrate

    def event(self, kind, data, at=None):
        self.events.append({'event': kind, 'host_s': round(
            (self.clock() if at is None else at) - self.origin, 4), **data})

    def send(self, command):
        data = (command + '\n').encode('ascii')
        while data:
            sent = self.port.write(data)
            if not sent:
                raise OSError('serial write failed')
            data = data[sent:]

    def read(self):
        if b'\n' not in self.pending:
            # Read with one serial timeout even if a broken board emits an
            # endless fragment one byte at a time.
            self.pending.extend(self.port.read(256))
        if len(self.pending) > 8192:
            raise ValueError('unterminated console output')
        raw, delimiter, rest = self.pending.partition(b'\n')
        if not delimiter:
            return ''
        self.pending = rest
        line = raw.decode('ascii', errors='replace').strip().lstrip('> ')
        # The console echoes one character at a time. A logger line can start
        # between echoed characters, but the logger writes the whole line at once.
        offset = line.find('SYS t=')
        if offset > 0:
            line = line[offset:]
        if line.startswith(SAFE_LINES) and not line.startswith('WIFI JOIN'):
            self.tail.append(line)
        row = parse_line(line)
        if row is not None:
            self.event('sys', row)
        return line

    def command(self, command, prefixes, timeout=5):
        self.send(command)
        until = self.clock() + timeout
        lines = []
        while self.clock() < until:
            line = self.read()
            if not line or line == command:
                continue
            if not line.startswith('SYS t='):
                lines.append(line)
            if line.startswith(prefixes):
                return line, lines
            if line.startswith(ERRORS):
                raise RuntimeError(f'board rejected {command}')
        raise TimeoutError(f'waiting for {command}')

    def wait(self, until):
        while self.clock() < until:
            self.read()


def select_clip(lines, clip, source):
    listing = next((line for line in lines if line.startswith('ASSET LIST src=')), '')
    pack = fields(listing, 'ASSET LIST ', ('src', 'bytes', 'valid'))
    if pack['src'] != source or (source == 'psram' and not pack['valid']):
        raise ValueError(f'expected a valid {source} asset pack')
    for line in lines:
        if line.startswith(clip + ' type=VIDEO '):
            entry = fields(line, clip + ' ', ('frames', 'fps', 'packed', 'raw'))
            numerator, denominator = map(int, entry['fps'].split('/'))
            width, height = map(int, line.split()[2].split('x'))
            if any(row.startswith(clip + '_audio type=AUDIO ') for row in lines):
                raise ValueError(f'{clip} has an audio track. Choose a video-only clip for the matrix.')
            return {'id': clip, 'pack_bytes': pack['bytes'], 'src': source, **entry,
                    'width': width, 'height': height, 'packed_raw_ratio': entry['packed'] / entry['raw'],
                    'seconds': entry['frames'] * denominator / numerator}
    raise ValueError(f'VIDEO {clip} is missing from ASSET LIST')


def container_info(path):
    with checked_path(path).open('rb') as stream:
        info = read_container(stream)
    if info.chunk != 4096 or info.size > 0x1bb000 - 8192:
        raise ValueError(f'{path.name} does not fit the product verify route')
    return {'file': path.name, 'bytes': info.size, 'wire_bytes': path.stat().st_size,
            'chunk_bytes': info.chunk, 'chunks': info.count, 'file_id': info.file_id.hex(),
            'version': '.'.join(map(str, info.version))}


def tool_command(script, arguments):
    return [sys.executable, '-B', str(TOOLS / script), *arguments]


def run_tool(script, arguments, timeout):
    return subprocess.run(tool_command(script, arguments),
                          capture_output=True, text=True, timeout=timeout)


def verify(ip, container, cap, size, stop):
    # A subprocess deadline bounds the whole transfer even when the peer keeps
    # making progress inside the socket's per-I/O timeout.
    timeout = max(20, 15 + size / (max(cap, 1) * 1000)) if cap else 30
    deadline = time.monotonic() + timeout
    command = tool_command('siv_push.py', [ip, str(container), '--verify', '--rate', str(cap)])
    try:
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True) as process:
            try:
                while not stop.is_set() and time.monotonic() < deadline:
                    try:
                        stdout, _ = process.communicate(timeout=0.2)
                    except subprocess.TimeoutExpired:
                        continue
                    if not stdout.strip():
                        return {'ok': False, 'reason': 'transport', 'rate_cap': cap}
                    return verify_result(stdout, process.returncode, cap, size)
            finally:
                if process.poll() is None:
                    process.kill()
        return {'ok': False, 'reason': 'cancelled' if stop.is_set() else 'deadline', 'rate_cap': cap}
    except (OSError, ValueError):
        return {'ok': False, 'reason': 'invalid_response', 'rate_cap': cap}


def fan_window(board, window):
    board.command('FAN STATS RESET', 'FAN STATS RESET OK')
    samples = {}
    until = board.clock() + window
    while board.clock() < until:
        started = board.clock()
        sample = fan_stats(board.command('FAN STATS', 'FAN STATS samples=')[0])
        if sample['samples']:
            samples[sample['samples']] = sample['rpm_last']
        board.wait(min(until, started + 0.05))
    if not samples:
        raise RuntimeError('no settled tach samples')
    return median(samples.values()), samples


def fan_setpoint(board, duty, window=4, tolerance=0.005, max_settle=24):
    # A single window right after a reflash read 4% low (V5 session, 2026-11-27): the fan
    # was still settling. Repeat windows until two consecutive medians agree.
    board.command('LV PAUSE', 'LV OK')
    board.command(f'FAN {duty}', 'FAN OK duty=')
    start = board.clock()
    board.wait(start + 4)
    previous, settled = None, False
    while True:
        rpm, samples = fan_window(board, window)
        if previous and abs(rpm - previous) <= tolerance * previous:
            settled = True
            break
        if board.clock() - start >= max_settle:
            break
        previous = rpm
    return {'duty': duty, 'rpm': rpm, 'samples': len(samples), 'window_s': window,
            'missing_samples': max(round(window * 10), max(samples)) - len(samples),
            'settled': settled, 'settle_s': round(board.clock() - start, 1)}


def fan_curve(board):
    board.command('LV PAUSE', 'LV OK')
    origin = board.clock()
    results = []
    for duty in range(0, 101, 10):
        board.command(f'FAN {duty}', 'FAN OK duty=')
        board.wait(board.clock() + 4)
        board.command('FAN STATS RESET', 'FAN STATS RESET OK')
        board.wait(board.clock() + 1)
        result = fan_stats(board.command('FAN STATS', 'FAN STATS samples=')[0])
        board.event('fan', result)
        if duty in (50, 100):
            result['check'] = fan_check(board.command('FAN CHECK', 'FAN CHECK ms=')[0])
            board.event('fan_check', {'duty': duty, **result['check']})
        results.append(result)
    return {'scenario': 'fan-curve', 'run': 1, 'duration_s': board.clock() - origin,
            'steps': results}


def metric_windows(rows, plays):
    # Consecutive cumulative snapshots give interval rates. A short final
    # snapshot still contributes to totals, but would skew a one-second minimum.
    origin = {'t': 0, 'host_s': 0, 'frames': 0, 'video_frames': 0, 'idle_ticks': 0}
    intervals = []
    for left, right in zip([origin, *rows], rows):
        duration = right['t'] - left['t']
        if duration < 750:
            continue
        lv = right['frames'] - left['frames']
        video = right['video_frames'] - left['video_frames']
        lv_active = not any(p['started_s'] < right['host_s'] and p['host_s'] > left['host_s']
                            for p in plays) and not video
        idle = (right['idle_ticks'] - left['idle_ticks']) * 100 / duration
        intervals.append((min(100, max(0, idle)), (lv + video) * 1000 / duration,
                          lv * 1000 / duration if lv_active else None))
    return intervals


def collect_metrics(board, name, fan, mem, audio, lcd, transfers, setpoint):
    rows = [e for e in board.events if e['event'] == 'sys']
    final = rows[-1]
    for key in ('over33', 'periods', 'idle_ticks', 'over50'):
        if key not in final:
            raise ValueError(f'D9 firmware required for SYS {key}')
    plays = [e for e in board.events if e['event'] == 'play']
    intervals = metric_windows(rows, plays)
    idle_min = min((row[0] for row in intervals), default=None)
    active_ms = final['t'] - sum(p['elapsed_us'] / 1000 for p in plays)
    rpm = setpoint['rpm']
    deviation = (max(abs(fan['rpm_min'] - rpm), abs(fan['rpm_max'] - rpm))
                 if fan['samples'] and name != 'B3' else None)
    return {
        'cpu_idle_avg': final['cpu_idle'],
        'cpu_idle_min': idle_min,
        'cpu_peak_pct': 100 - idle_min if idle_min is not None else None,
        'lvgl_fps_min': min((row[2] for row in intervals if row[2] is not None), default=None)
        if name != 'B3' else None,
        'lvgl_fps_avg': final['frames'] * 1000 / active_ms if name != 'B3' and active_ms > 0 else None,
        'display_fps_min': min((row[1] for row in intervals), default=None) if name != 'B3' else None,
        'periods': final['periods'], 'over33': final['over33'],
        'over33_pct': 100 * final['over33'] / final['periods'] if final['periods'] else None,
        'over50': final['over50'],
        'video': plays, 'audio': audio, 'fan': fan,
        'fan_deviation_rpm': deviation,
        'fan_deviation_pct': 100 * deviation / rpm if rpm and deviation is not None else None,
        'ota': transfers, 'ota_failures': sum(not t['ok'] for t in transfers), 'ota_retries': 0,
        'overlapping_plays': sum(any(t['ok'] and t['started_s'] < p['host_s'] and
                                     t['host_s'] > p['started_s'] for t in transfers) for p in plays),
        'memory': mem, 'lcd_timeouts': lcd, 'spi_errors': final['spi_errors'],
    }


def grade(name, metrics, tone_covered=True):
    criteria = {'peak CPU below 80%': metrics['cpu_idle_min'] is not None and metrics['cpu_idle_min'] > 20}
    if name in VIDEO:
        # A clean 30 fps play measures 29.994-29.999 (first matrix, B2), so 1% tolerance.
        criteria['video holds 30 fps'] = bool(metrics['video']) and all(
            p['achieved_fps'] >= VIDEO_FPS_MIN and not p['errors'] for p in metrics['video'])
        # Only frame periods inside video plays are graded. The LVGL fan screen redraws on
        # change and the realistic demo holds the screen for up to 1 s, so LVGL gaps and
        # per-second display fps are reported for information, never graded.
        # A dropped frame is a period over 50 ms (1.5 frame periods: the previous frame stayed
        # up for two slots). Periods of a 30 fps video jitter around 33,333 us, so about half
        # exceed it with no drop; over33 is reported, not graded (owner decision 2026-11-27).
        periods = sum(p['periods'] for p in metrics['video'])
        over50 = sum(p['over50'] for p in metrics['video'])
        criteria['zero dropped frames (period over 50 ms)'] = bool(periods) and over50 == 0
    if name in ('T1', 'T2'):
        deviation = metrics['fan_deviation_pct']
        within = deviation <= 2 if deviation is not None else (
            metrics['fan']['duty'] == 0 and metrics['fan_deviation_rpm'] == 0)
        criteria['fan within 2% through OTA'] = within and metrics['fan']['duty_changes'] == 0
        criteria['video and OTA overlap'] = metrics['overlapping_plays'] > 0
    if name in OTA:
        criteria['all OTA transfers verified without interruption'] = bool(metrics['ota']) and not metrics['ota_failures']
    if name == 'T2':
        criteria['tone covers the window with zero underruns'] = tone_covered and not metrics['audio']['underruns']
    return criteria


def read_audio(board):
    _, lines = board.command('AUDIO STATUS', 'AUDIO completed=')
    return audio_status(next((line for line in lines if line.startswith('AUDIO rate=')), ''))


def read_wifi(board, phase):
    _, lines = board.command('WIFI STATUS', 'WIFI STATS ')
    status = next((line for line in lines if line.startswith(('WIFI UP ', 'WIFI DOWN '))), '')
    up = status.startswith('WIFI UP ')
    row = {'phase': phase, 'wifi_up': up, **fields(status, 'WIFI UP ' if up else 'WIFI DOWN ',
           ('ip', 'rssi', 'channel'))}
    for prefix, required in (('WIFI STACK ', ()), ('WIFI HIF ', ()),
                             ('WIFI STATS ', ('rx_packets', 'rx_failed'))):
        line = next((line for line in lines if line.startswith(prefix)), '')
        row.update(fields(line, prefix, required))
    board.event('wifi', row)
    return row


def read_cpu(board):
    end, lines = board.command('SYS CPU', 'SYS CPU window_ms=')
    tasks = [fields(line, 'SYS CPU ', ('task', 'id', 'pct', 'runtime_us'))
             for line in lines if line.startswith('SYS CPU task=')]
    if not tasks:
        raise ValueError('missing SYS CPU task rows')
    window = fields(end, 'SYS CPU ', ('window_ms',))
    for task in tasks:
        board.event('cpu', task)
    board.event('cpu_window', window)
    return {'tasks': tasks, **window}


def start_trace(board):
    board.command('TRACE RESET', 'TRACE OK')
    board.command('TRACE ON', 'TRACE OK')


def finish_trace(board, path):
    if path is None:
        return None
    _, lines = board.command('TRACE DUMP', 'TRACE END', timeout=120)
    trace, records = bench_trace.decode(lines)
    bench_trace.write_csv(path, records)
    return {**trace, 'file': path.name, 'long_gaps': bench_trace.gap_context(records)}


def video_second_rates(rows, plays):
    windows = []
    for play in plays:
        if 'play_t_ms' in play:
            begin, end = map(int, play['play_t_ms'].split('/'))
            # Match SYS's millisecond clock and exclude ambiguous boundary ticks.
            windows.append(('t', begin + 1, end - 1))
        else:
            windows.append(('host_s', play['started_s'], play['host_s']))
    rates = []
    for left, right in zip(rows, rows[1:]):
        elapsed = right['t'] - left['t']
        # A missing or partial SYS interval should not hide or create a slow second.
        if not 750 <= elapsed <= 1250:
            continue
        if any(begin <= left[key] <= right[key] <= end for key, begin, end in windows):
            rates.append((right['video_frames'] - left['video_frames']) * 1000 / elapsed)
    return rates


def run_scenario(board, name, run, seconds, duty, clip, every, setpoint, cap=None,
                 container=None, sender=None, trace_path=None):
    board.command('SYS LOG off', 'SYS LOG OK')
    board.command('AUDIO STOP', 'AUDIO stopped')
    board.command(f'FAN {0 if name == "B3" else duty}', 'FAN OK duty=')
    for command in ('LV PAUSE',) if name == 'B3' else LV_SETUP:
        board.command(command, 'LV OK')
    lcd_before = fields(board.command('LCD STATS', 'LCD TIMEOUTS count=')[0], 'LCD TIMEOUTS ', ('count',))
    audio_before = read_audio(board)
    board.wait(board.clock() + 4)
    board.events = []
    board.origin = board.clock()
    wifi_start = read_wifi(board, 'start')
    board.command('SYS RESET', 'SYS RESET OK')
    if trace_path is not None:
        start_trace(board)
    board.command('SYS LOG 1000', 'SYS LOG OK')
    if name == 'T2':
        board.command('AUDIO TONE 1000 60000', 'AUDIO tone;')
    start = board.clock()
    deadline = start + seconds
    next_video = start
    transfers = []
    stop = threading.Event()

    def upload_loop():
        while not stop.is_set() and (not transfers or board.clock() < deadline):
            began = board.clock()
            record = sender(stop)
            transfers.append({'started_s': round(began - board.origin, 4),
                              'host_s': round(board.clock() - board.origin, 4), **record})
            if not record['ok']:
                stop.wait(0.25)

    worker = threading.Thread(target=upload_loop, daemon=True) if name in OTA else None
    if worker:
        worker.start()
    try:
        while board.clock() < deadline or (worker and worker.is_alive()):
            if name in VIDEO and board.clock() >= next_video:
                played_at = board.clock()
                ack, lines = board.command(f'ASSET PLAY {clip["id"]}', ('ASSET OK', 'ASSET ERROR'),
                                           timeout=clip['seconds'] + 8)
                play = next((play_result(line) for line in lines if line.startswith('ASSET PLAY ')), None)
                if play is None:
                    play = {'clip': clip['id'], 'frames': 0, 'late': 0, 'achieved_fps': 0,
                            'decode_us_avg': None, 'decode_us_max': None, 'elapsed_us': 0,
                            'errors': 1, 'over33': 0, 'periods': 0, 'over50': 0}
                if ack.startswith('ASSET ERROR') or play['frames'] != clip['frames']:
                    play['errors'] = max(1, play['errors'])
                profile = play_profile(lines)
                if profile:
                    play['profile'] = profile
                for line in lines:
                    if line.startswith('ASSET PREFETCH '):
                        play['prefetch'] = fields(line, 'ASSET PREFETCH ')
                board.event('play', {'started_s': round(played_at - board.origin, 4), **play})
                next_video = played_at + every
            else:
                board.read()
        elapsed = board.clock() - start
        if trace_path is not None:
            board.command('TRACE OFF', 'TRACE OK')
        board.command('SYS LOG off', 'SYS LOG OK')
        board.command('SYS STATS', 'SYS t=')
        cpu = read_cpu(board)
        fan = fan_stats(board.command('FAN STATS', 'FAN STATS samples=')[0])
        audio = read_audio(board)
        if name == 'T2':
            board.command('AUDIO STOP', 'AUDIO stopped')
        else:
            for key in ('underruns', 'errors', 'timeouts', 'recoveries', 'drain_timeouts'):
                audio[key] = (audio[key] - audio_before[key]) & 0xffffffff
        wifi_end = read_wifi(board, 'end')
        _, lines = board.command('SYS MEM', 'SYS MEM END')
        mem = memory_status(lines)
        lcd_after = fields(board.command('LCD STATS', 'LCD TIMEOUTS count=')[0], 'LCD TIMEOUTS ', ('count',))
        board.event('fan', fan)
        board.event('audio', audio)
        board.event('memory', mem)
        board.event('lcd', {'timeouts': lcd_after['count'] - lcd_before['count']})
        for transfer in transfers:
            board.events.append({'event': 'ota', **transfer})
        metrics = collect_metrics(board, name, fan, mem, audio, lcd_after['count'] - lcd_before['count'],
                                  transfers, setpoint)
        rows = [e for e in board.events if e['event'] == 'sys']
        rates = video_second_rates(rows, metrics['video'])
        metrics.update(cpu=cpu, wifi=[wifi_start, wifi_end], video_second_fps=rates,
                       sys_samples=len(rows), trace=finish_trace(board, trace_path))
        return {'scenario': name, 'run': run, 'cap_kb_s': cap, 'container': container,
                'duration_s': elapsed, 'metrics': metrics,
                'criteria': grade(name, metrics, bool(audio['running']) and elapsed < 59.5)}
    finally:
        stop.set()
        if worker:
            worker.join(timeout=2)


def mark_worst(runs):
    groups = {}
    for run in runs:
        if 'criteria' not in run:
            continue
        container = run['container']
        key = (run['scenario'], run['cap_kb_s'], container['bytes'] if container else None)
        run['failed'] = [criterion for criterion, passed in run['criteria'].items() if not passed]
        run['passed'] = not run['failed']
        run['worst'] = False
        run['worst_scenario'] = False
        groups.setdefault(key, []).append(run)

    def severity(run):
        fps = run['metrics']['display_fps_min']
        return len(run['failed']), -(fps if fps is not None else 0)

    for group in groups.values():
        max(group, key=severity)['worst'] = True
    for name in SCENARIOS:
        candidates = [run for group in groups.values() for run in group if run['scenario'] == name]
        if candidates:
            max(candidates, key=severity)['worst_scenario'] = True


def write_csv(path, events):
    columns = list(dict.fromkeys(key for row in events for key in row))
    if not columns:
        return
    with path.open('w', newline='', encoding='utf-8') as stream:
        writer = csv.DictWriter(stream, fieldnames=columns)
        writer.writeheader()
        for row in sorted(events, key=lambda row: row['host_s']):
            writer.writerow({k: json.dumps(v) if isinstance(v, (dict, list)) else v
                             for k, v in row.items()})


def fmt(value):
    if value is None:
        return '—'
    return f'{value:.2f}' if isinstance(value, float) else str(value)


def write_reports(out, config, runs, failure=None):
    mark_worst(runs)
    summary = {'configuration': config, 'runs': runs, 'error': failure}
    (out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    lines = ['# CC35xx benchmark results', '']
    if failure:
        lines += [f'Run stopped. {failure}', '']
    setpoint = config.get('setpoint')
    if setpoint:
        lines += [f'Setpoint is the median of {setpoint["samples"]} distinct 10 Hz tach samples '
                  f'over {setpoint["window_s"]} s at {setpoint["duty"]}% duty, taken once two consecutive '
                  f'{setpoint["window_s"]} s medians agree within 0.5% '
                  f'(settled after {setpoint.get("settle_s", "?")} s'
                  f'{"" if setpoint.get("settled", True) else ", **NOT settled within 24 s**"}), '
                  f'with LVGL paused, audio stopped and Wi-Fi joined but idle. '
                  f'Setpoint **{setpoint["rpm"]} RPM**. '
                  f'Missed host reads {setpoint["missing_samples"]}.', '']
    for name in SCENARIOS:
        group = [run for run in runs if run['scenario'] == name]
        if not group:
            continue
        lines += [f'## {name}', '']
        if name == 'fan-curve':
            lines += ['| Duty % | Samples | RPM min / avg / max | Zero / timeouts | Pad / capture RPM, ratio | PWM / GPT Hz |',
                      '|---:|---:|---:|---:|---:|---:|']
            for step in group[0]['steps']:
                check = step.get('check')
                ratio = f'{check["pad_rpm"]} / {check["capture_rpm"]}, {check["ratio"]}' if check else '—'
                clock = f'{check["pwm_hz"]} / {check["gpt_hz"]}' if check else '—'
                lines.append(f'| {step["duty"]} | {step["samples"]} | {step["rpm_min"]} / '
                             f'{step["rpm_avg"]} / {step["rpm_max"]} | {step["zero"]} / '
                             f'{step["timeouts"]} | {ratio} | {clock} |')
        else:
            lines += ['| Run | Cap KB/s | Payload B | Result | Idle avg/min % | Peak CPU % | LVGL min/avg fps | '
                      'Display min fps | >33.3 ms count/% | >50 ms (dropped) | RPM min/avg/max and deviation % | '
                      'OTA ok/failed/retried | Audio underruns/errors | LCD timeouts/SPI errors | Heap min B |',
                      '|---|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|']
            for run in group:
                m = run['metrics']
                fan, audio = m['fan'], m['audio']
                worst = ' (scenario worst)' if run.get('worst_scenario') else ' (cap/size worst)' if run['worst'] else ''
                payload = run['container']['bytes'] if run['container'] else None
                lines.append(f'| {run["run"]}{worst} | {fmt(run["cap_kb_s"])} | {fmt(payload)} | '
                             f'{"FAIL" if run["failed"] else "PASS"} | {fmt(m["cpu_idle_avg"])} / {fmt(m["cpu_idle_min"])} | '
                             f'{fmt(m["cpu_peak_pct"])} | '
                             f'{fmt(m["lvgl_fps_min"])} / {fmt(m["lvgl_fps_avg"])} | {fmt(m["display_fps_min"])} | '
                             f'{m["over33"]} / {fmt(m["over33_pct"])} | {m["over50"]} | {fan["rpm_min"]} / {fan["rpm_avg"]} / '
                             f'{fan["rpm_max"]}, {fmt(m["fan_deviation_pct"])} | '
                             f'{len(m["ota"])-m["ota_failures"]} / {m["ota_failures"]} / {m["ota_retries"]} | '
                             f'{audio["underruns"]} / {audio["errors"]} | {m["lcd_timeouts"]} / {m["spi_errors"]} | '
                             f'{m["memory"]["heap_min"]} |')
            lines.append('')
            for run in group:
                m = run['metrics']
                tag = f'Run {run["run"]}, cap {fmt(run["cap_kb_s"])}'
                if run['container']:
                    tag += f', payload {run["container"]["bytes"]:,} B'
                if run['failed']:
                    lines.append(f'- {tag} failed {", ".join(run["failed"])}.')
                for p in m['video']:
                    lines.append(f'- {tag}, play at {p["started_s"]:.2f} s, FPS {p["achieved_fps"]:.3f}, '
                                 f'late {p["late"]}, over 33,333 µs {p["over33"]}/{p["periods"]}, '
                                 f'dropped (over 50 ms) {p["over50"]}, '
                                 f'decode avg/max {p["decode_us_avg"]}/{p["decode_us_max"]} µs.')
                    if p.get('profile'):
                        profile = p['profile']
                        times = ', '.join(f'{phase} {profile[f"{phase}_us_avg"]}/{profile[f"{phase}_us_max"]}'
                                          for phase in VIDEO_PHASES)
                        lines.append(f'  VP1 per-frame average/max µs over {profile["frames"]} frames, {times}.')
                    if p.get('prefetch'):
                        counts = ', '.join(f'{key} {value}' for key, value in p['prefetch'].items())
                        lines.append(f'  Prefetch {counts}.')
                    if p.get('gap_us_p99'):
                        sd = None if p.get('gap_sq_overflow') else p['gap_us_sd']
                        lines.append(f'  Gap FPS mean/p5/p1/min {fmt(p["frame_fps_mean"])} / '
                                     f'{fmt(p["frame_fps_p5"])} / {fmt(p["frame_fps_p1"])} / '
                                     f'{fmt(p["frame_fps_min"])}, jitter SD {fmt(sd)} µs, '
                                     f'p99−p50 {p["gap_us_p99"] - p["gap_us_p50"]} µs, '
                                     f'over 66,667 µs {p["over66"]}.')
                for t in m['ota']:
                    lines.append(f'- {tag}, OTA at {t["started_s"]:.2f} s, {t["reason"]}, '
                                 f'{fmt(t.get("kb_s"))} KB/s, total/crypto {fmt(t.get("ms_total"))}/'
                                 f'{fmt(t.get("ms_crypto"))} ms, slowest chunk {fmt(t.get("slowest_chunk_us"))} µs, '
                                 f'stalls {fmt(t.get("stalls"))}.')
        lines.append('')
    lines += ['## Per-task CPU and Wi-Fi', '',
              '| Scenario | Cap | Run | SYS samples | Video 1 s fps min/mean (samples) | sys_log CPU % | Top tasks by CPU % | RSSI start/end dBm |',
              '|---|---:|---:|---:|---|---:|---|---|']
    for run in runs:
        m = run.get('metrics', {})
        cpu = m.get('cpu', run.get('cpu', {}))
        tasks = cpu.get('tasks', [])
        top = sorted(tasks, key=lambda task: task['pct'], reverse=True)[:5]
        logger = next((task['pct'] for task in tasks if task['task'] == 'sys_log'), None)
        wifi = m.get('wifi', run.get('wifi', []))
        rates = m.get('video_second_fps', [])
        second = f'{fmt(min(rates))} / {fmt(sum(rates) / len(rates))} ({len(rates)})' if rates else fmt(None)
        top_text = ', '.join(f'{task["task"]} {fmt(task["pct"])}%' for task in top)
        lines.append(f'| {run["scenario"]} | {fmt(run.get("cap_kb_s"))} | {run["run"]} | '
                     f'{fmt(m.get("sys_samples"))} | {second} | {fmt(logger)} | {top_text} | '
                     f'{" / ".join(fmt(w["rssi"]) if w["wifi_up"] else "down" for w in wifi)} |')
    lines += ['', '## Timeline before gaps over 50 ms', '']
    if config.get('trace') == 0:
        lines += ['Trace capture skipped because firmware reports `trace=0`.', '']
    else:
        lines += ['Each row counts events in the 100 ms before a frame completed. Rows in the '
                  'first 100 ms can have partial context.', '']
    for run in runs:
        trace = run.get('metrics', run).get('trace')
        if trace is None:
            continue
        missing = trace['written'] - trace['retained']
        lines += [f'### {trace["file"]}', '',
                  f'{trace["retained"]:,} records retained, {missing:,} overwritten.', '']
        if trace['long_gaps']:
            lines += ['| End s from first retained event | Gap ms | Events in preceding 100 ms |',
                      '|---:|---:|---|']
            for gap in trace['long_gaps']:
                counts = ', '.join(f'{k} {v}' for k, v in sorted(gap['counts'].items()))
                lines.append(f'| {gap["at_us"] / 1e6:.6f} | {gap["gap_us"] / 1000:.3f} | {counts} |')
        else:
            lines.append('No retained frame gaps over 50 ms.')
        lines.append('')
    lines += ['## Measurement and configuration', '',
              '- B3 sets fan duty to zero and pauses the LVGL refresh loop with `LV PAUSE`. '
              'The LCD keeps its last frame and firmware housekeeping continues.',
              '- SYS counters span the run and the completion of any in-flight play or verify. '
              'Minimum idle and display rates use adjacent ~1 s SYS snapshots. LVGL minimum uses intervals '
              'without playback. LVGL average uses window time minus reported playback duration.',
              '- Frame periods are measured between completed frames within a render or playback segment. '
              'The first frame of each segment has no period. A **dropped frame** is a period over '
              '50,000 µs (1.5 frame periods at 30 fps, so the previous frame stayed on screen for two '
              'slots); only drops inside video plays are graded. The count over 33,333 µs is reported '
              'for information: a 30 fps video\'s periods jitter around 33,333 µs, so about half '
              'exceed it with no visible drop.',
              '- T1/T2 use host timestamps to check play and transfer overlap. '
              'Fan min/max use the full measurement window, including the gaps between verifies. '
              'Zero-RPM setpoints have undefined percent deviation. At 0% duty every sample '
              'must stay at zero to match a zero setpoint.',
              '- T2 starts a 60 s tone and stops it at capture end. A transfer tail that outlasts '
              'the tone fails the audio coverage criterion.',
              '- OTA stalls count chunk verification calls over 33,333 µs. Transfer failures are reported '
              'separately. Each POST is a fresh transfer, with no retries. Heap and stack minima are lifetime watermarks.',
              '- B3 has no LCD or fan stability criterion. B1 grades CPU only. B2, T1 and T2 grade frame '
              'periods and 30 fps inside each video play. LVGL frame gaps and per-second display FPS '
              'are information only: the fan screen redraws on change and the realistic demo holds '
              'the screen for up to 1 s by design.',
              '- Worst run in each scenario/cap/size group is chosen by failed criteria, then lowest '
              'minimum display FPS. A tie keeps the first run.', '',
              '```json', json.dumps(config, indent=2), '```', '',
              '## Stand-ins and not built', '',
              '- D5 melody uses `AUDIO TONE` after Wi-Fi joins.',
              '- D7 UI-triggered video uses `ASSET PLAY` in P2 streaming mode.',
              '- P1 preload is not built.',
              '- T1/T2 run download + HSM AES-SIV verify only. Install measurements come from '
              'the O1b2 lite measurements in `docs/board-day1-results.md`.',
              '- D10 live flash writes under video await the 16 MB layout in O1c.', '',
              'See the per-run CSVs and `summary.json` for memory, audio and fan details.', '']
    (out / 'report.md').write_text('\n'.join(lines), encoding='utf-8')


def cleanup(board, trace_enabled):
    problems = []
    commands = [('FAN 0', 'FAN OK duty=0%'), ('AUDIO STOP', 'AUDIO stopped'),
                ('SYS LOG off', 'SYS LOG OK')]
    if trace_enabled:
        commands.insert(0, ('TRACE OFF', 'TRACE OK'))
    for command, prefix in commands:
        try:
            board.command(command, prefix, timeout=3)
        except (OSError, ValueError, RuntimeError, TimeoutError):
            problems.append(command)
    return problems


def session(board, args, sizes, stage_pack, sender=verify):
    config, runs = {}, []
    current = 'setup'
    failure = None
    try:
        board.command('SYS LOG off', 'SYS LOG OK')
        board.command('AUDIO STOP', 'AUDIO stopped')
        info = fields(board.command('BENCH INFO', 'BENCH build=')[0], 'BENCH ',
                      ('build', 'variant', 'spi_hz'))
        # D9b firmware has the timeline but predates the capability field.
        trace_enabled = info.setdefault('trace', 1)
        if type(trace_enabled) is not int or trace_enabled not in (0, 1):
            raise ValueError('invalid BENCH trace field')
        config.update(info)
        config.update({'image_bytes': args.image.stat().st_size if args.image else None,
                       'cpu_hz': 160000000, 'flash_bytes': 4194304, 'psram_bytes': 8388608,
                       'display': 'ST7789 240x240 RGB565', 'lvgl': '9.6.0 dtcm8s',
                       'buffers': '2 x 34-row bands, 16320 bytes each', 'duty': args.duty,
                       'caps_kb_s': args.caps, 'window_s': args.window,
                       'video_every_s': args.video_every, 'containers': [info for _, info in sizes]})
        wifi = read_wifi(board, 'setup')
        if not wifi['wifi_up'] or wifi['ip'] != args.ip:
            raise ValueError('board is not joined at --ip')
        if any(name in OTA for name in args.scenarios) and config['variant'] != 'product-siv':
            raise ValueError('OTA scenarios require the CC35_SIV_OTA=1 product firmware')
        clip = None
        if args.pack:
            stage_pack()
        if args.pack or any(name in VIDEO for name in args.scenarios):
            source = 'psram' if args.pack else 'builtin'
            board.command(f'ASSET SRC {"psram" if args.pack else "flash"}', 'ASSET OK')
            _, lines = board.command('ASSET LIST', 'ASSET OK', timeout=15)
            clip = select_clip(lines, args.clip, source)
            config['clip'] = clip
        setpoint = None
        if any(name != 'fan-curve' for name in args.scenarios):
            current = 'settled fan setpoint'
            setpoint = fan_setpoint(board, args.duty)
            config['setpoint'] = setpoint
        for name in args.scenarios:
            cases = [(cap, path, info) for path, info in sizes for cap in args.caps] if name in OTA else [(None, None, None)]
            for case, (cap, path, info) in enumerate(cases, 1):
                for index in range(1, (1 if name == 'fan-curve' or args.sizes else args.runs) + 1):
                    current = f'{name} case {case} run {index}'
                    print(f'Running {current}', flush=True)
                    board.events = []
                    stem = f'{name}-{case}-{index}'
                    trace_path = args.out / f'{stem}-trace.csv' if trace_enabled else None
                    try:
                        if name == 'fan-curve':
                            board.origin = board.clock()
                            wifi_start = read_wifi(board, 'start')
                            board.command('SYS RESET', 'SYS RESET OK')
                            if trace_path is not None:
                                start_trace(board)
                            result = fan_curve(board)
                            if trace_path is not None:
                                board.command('TRACE OFF', 'TRACE OK')
                            result.update(cpu=read_cpu(board), wifi=[wifi_start, read_wifi(board, 'end')],
                                          trace=finish_trace(board, trace_path))
                        else:
                            result = run_scenario(board, name, index, args.window, args.duty,
                                                  clip, args.video_every, setpoint, cap, info,
                                                  lambda stop: sender(args.ip, path, cap, info['bytes'], stop),
                                                  trace_path)
                        runs.append({**result, 'csv': f'{stem}.csv'})
                    finally:
                        write_csv(args.out / f'{stem}.csv', board.events)
    except (OSError, ValueError, RuntimeError, TimeoutError, subprocess.SubprocessError, KeyboardInterrupt) as error:
        detail = str(error) or type(error).__name__
        failure = f'{current}: {detail}. Last console lines: ' + ' / '.join(board.tail)
    finally:
        problems = cleanup(board, config.get('trace') == 1)
        if problems:
            failure = (failure or current) + '. Cleanup unconfirmed for ' + ', '.join(problems)
        write_reports(args.out, config, runs, failure)
    if failure:
        raise RuntimeError(failure)
    return runs


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    add_baud_option(parser)
    parser.add_argument('--ip', required=True, type=ipaddress.IPv4Address)
    containers = parser.add_mutually_exclusive_group()
    containers.add_argument('--siv', type=Path, help='container used in B3, T1 and T2')
    containers.add_argument('--sizes', type=Path, nargs='+', help='B3 once per container and rate cap')
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--runs', type=int, default=3)
    parser.add_argument('--caps', type=int, nargs='+', default=[250, 0], metavar='KB/S')
    parser.add_argument('--duty', type=int, default=60)
    parser.add_argument('--clip', default='v_motion')
    parser.add_argument('--video-every', type=float, default=5)
    parser.add_argument('--window', type=float, default=30)
    parser.add_argument('--scenarios', nargs='+', choices=SCENARIOS)
    parser.add_argument('--pack', type=Path)
    parser.add_argument('--wifi', type=Path, help='explicit Wi-Fi credentials file passed to wifi.py')
    default_image = TOOLS.parent / 'build/fw/toolbox/primary_vendor_image.sign.bin'
    parser.add_argument('--image', type=Path, default=default_image if default_image.is_file() else None,
                        help='signed image running on the board, defaults to the local product build if present')
    args = parser.parse_args(argv)
    args.ip = str(args.ip)
    args.scenarios = args.scenarios or (['B3'] if args.sizes else list(SCENARIOS))
    if args.sizes and args.scenarios != ['B3']:
        parser.error('--sizes is the B3 size sweep')
    if not args.siv and not args.sizes and any(name in OTA for name in args.scenarios):
        parser.error('OTA scenarios require --siv or --sizes')
    if (not 0 <= args.duty <= 100 or args.runs < 1 or not 1 <= args.window <= 3600
            or not math.isfinite(args.video_every) or args.video_every <= 0
            or any(not 0 <= cap <= 0xffffffff for cap in args.caps)
            or len(set(args.caps)) != len(args.caps)
            or len(set(args.scenarios)) != len(args.scenarios)
            or not re.fullmatch(r'[a-zA-Z0-9_-]{1,31}', args.clip)):
        parser.error('check duty, runs, caps, window, scenario list, video cadence and clip ID')
    if 'T2' in args.scenarios and args.window >= 59:
        parser.error('T2 needs a window below 59 s because AUDIO TONE is limited to 60 s')
    return args


def main(argv=None):
    args = parse_args(argv)
    try:
        sizes = [(path, container_info(path)) for path in args.sizes or ([args.siv] if args.siv else [])]
        for path in (args.wifi, args.pack, args.image, args.out):
            if path is not None:
                checked_path(path)
        args.out.mkdir(parents=True, exist_ok=True)
        import serial
        baud = args.baud
        if args.wifi:
            # An earlier session may have left audio active. Stop it before
            # wifi.py takes exclusive ownership of the UART to rejoin.
            with serial.Serial(args.port, baud, timeout=0.05, write_timeout=3) as port:
                board = Board(port)
                baud = board.detect_baud()
                problems = cleanup(board)
                if problems:
                    raise RuntimeError('pre-join cleanup unconfirmed for ' + ', '.join(problems) +
                                       '. Last console lines: ' + ' / '.join(board.tail))
            result = run_tool('wifi.py', ['--port', args.port, '--baud', str(baud),
                                          '--credentials', str(args.wifi), 'join'], 300)
            if result.returncode:
                raise RuntimeError('Wi-Fi join failed')

        def stage_pack():
            result = run_tool('packpush.py', [args.ip, str(args.pack)], 130)
            if result.returncode:
                raise RuntimeError('PSRAM pack staging failed')

        with serial.Serial(args.port, baud, timeout=0.05, write_timeout=3) as port:
            board = Board(port)
            board.detect_baud()
            session(board, args, sizes, stage_pack)
        print(f'BENCH complete. {args.out / "report.md"}')
        return 0
    except (OSError, ValueError, RuntimeError, ImportError, subprocess.SubprocessError, KeyboardInterrupt) as error:
        print(f'BENCH ERROR {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
