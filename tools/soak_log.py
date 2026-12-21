"""Log a CC35xx demo overnight on an exclusive console, or summarize an existing log.

python -B tools/soak_log.py --port COM17 --burst-every 30 --clip v_real --loops 2
python -B tools/soak_log.py report build/soak/2026-12-21.jsonl

Close the panel first. Bursts use the selected pack. Ctrl+C stops logging.
"""
import argparse
from collections import Counter
from contextlib import suppress
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import re
import sys
import time

from serial_config import add_baud_option

# SYS TASKS is periodic output only. SYS MEM already scans every task's stack.
POLLS = ('BENCH INFO', 'SYS MEM', 'SYS CPU', 'SYS STATS', 'WIFI STATUS',
         'LV STATS', 'LED STATUS', 'FAN STATS', 'AUDIO STATUS')
BANNER = b'SPI SCREEN build='
COUNTERS = {
    'SYS STATS': 't idle_ticks frames missed spi_errors spi_bytes spi_busy video_frames '
                 'late dropped underruns http_bytes periods over33 over50 erase_ms',
    'SYS CPU': 'window_ms registry_overflow tasklog_fallbacks',
    'WIFI STATUS': 'uptime_ms rx_packets rx_bytes rx_failed secure_calls reads writes errors',
    'LED STATUS': 'frames errors',
    'FAN STATS': 'samples zero timeouts duty_changes',
    'LV STATS': 'windows_cmd windows_continued',
    'AUDIO STATUS': 'timeouts drain_timeouts',
}


def number(value):
    if re.fullmatch(r'-?\d+%?', value):
        return int(value.rstrip('%'))
    if re.fullmatch(r'-?\d+\.\d+', value):
        return float(value)
    return value


def parse(command, raw):
    result = {}
    for line in raw.splitlines():
        line = line.strip().removeprefix('> ')
        if line == command or line.startswith(('SYS TASK', 'ERROR ')):
            continue
        if command == 'SYS STATS':
            if not line.startswith('SYS t='):
                continue
        elif command.startswith('ASSET PLAY '):
            if not line.startswith(('ASSET PLAY ', 'ASSET AV ', 'AUDIO ERROR ')):
                continue
        elif not line.startswith(command if command.startswith('SYS ') else command.split()[0] + ' '):
            continue
        if line.startswith('OTA STATUS {'):
            try:
                result.update(json.loads(line[len('OTA STATUS '):]))
            except json.JSONDecodeError:
                pass
            continue
        if line.startswith(('WIFI UP ', 'WIFI DOWN ')):
            result['up'] = line.startswith('WIFI UP ')
        fields = {k: number(v) for k, v in re.findall(r'([\w/]+)=([^\s;]+)', line)}
        if line.startswith('SYS MEM DTCM'):
            for region, used, size in re.findall(r'(\w+) static=(\d+) size=(\d+)', line):
                result[region] = dict(static=int(used), size=int(size))
            fields.pop('static', None)
            fields.pop('size', None)
        if 'stack_free_min' in fields:
            free = number(str(fields.pop('stack_free_min')).split('/')[0])
            if not isinstance(free, int):
                continue
            task = fields.pop('task', 'lvgl')
            stacks = result.setdefault('stacks', {})
            stacks[task] = min(free, stacks.get(task, free))
        if line.startswith('SYS CPU task=') and 'id' in fields and 'task' in fields:
            result.setdefault('tasks', {})[str(fields['id'])] = fields
        else:
            result.update(fields)
    if result.get('pool_total') and all(isinstance(result.get(k), int) for k in ('pool_total', 'pool_used')):
        result['pool_free'] = result['pool_total'] - result['pool_used']
    return result


class Boot(Exception):
    """A new boot interrupted the current command."""


class Logger:
    def __init__(self, stream, connect, clock=time.monotonic, sleep=time.sleep):
        self.stream, self.connect = stream, connect
        self.clock, self.sleep = clock, sleep
        self.port = self.uptime = None
        self.tail = b''
        self.restore = {}

    def log(self, event, **fields):
        row = dict(time=datetime.now(timezone.utc).isoformat(), event=event, **fields)
        print(json.dumps(row, separators=(',', ':')), file=self.stream, flush=True)

    def read(self):
        data = self.port.read(4096)
        buf = self.tail + data
        self.tail = buf[-(len(BANNER) - 1):]
        if BANNER in buf:
            self.uptime = None
            self.log('reset', reason='boot banner', raw=buf.decode('latin-1'))
            raise Boot
        return data

    def command(self, name, raw, timeout=5):
        data = bytearray()
        try:
            request = (name + '\n').encode('ascii')
            if self.port.write(request) != len(request):
                raise OSError('short console write')
            deadline = self.clock() + timeout
            echo = -1
            while self.clock() < deadline:
                start = len(data)
                data.extend(self.read())
                # Boot output can end in a stale prompt just before the echo.
                if echo < 0:
                    echo = data.find(request[:-1], max(0, start - len(request)))
                if echo >= 0 and data.find(b'\n> ', max(echo, start - 2)) >= 0:
                    return data.decode('latin-1')
            raise TimeoutError(name)
        finally:
            raw[name] = data.decode('latin-1')

    def poll(self):
        start = self.clock()
        raw, data = {}, {}
        try:
            for name in POLLS:
                data[name] = parse(name, self.command(name, raw))
                if name == 'WIFI STATUS':
                    self.check_uptime(data[name].get('uptime_ms'))
            if data['BENCH INFO'].get('ota') == 'install':
                name = 'OTA STATUS'
                data[name] = parse(name, self.command(name, raw))
        finally:
            self.log('poll', raw=raw, data=data, ms=round(1000 * (self.clock() - start)),
                     missing=[name for name in dict.fromkeys((*POLLS, *raw)) if not data.get(name)])

    def check_uptime(self, now):
        # WIFI uptime is the RTOS tick even when DOWN. SYS t can be reset manually.
        if not isinstance(now, int):
            return
        if self.uptime is not None and now < self.uptime:
            wrap = self.uptime > 0xf0000000 and now < 0x10000000
            self.log('tick_wrap' if wrap else 'reset', reason='uptime decreased',
                     before=self.uptime, after=now)
        self.uptime = now

    def cleanup(self, raw):
        for key, name in list(self.restore.items()):
            if key + ' OK' in self.command(name, raw):
                del self.restore[key]

    def burst(self, clip, loops):
        raw, result = {}, {}
        play = f'ASSET PLAY {clip} {loops}'
        ok = False
        try:
            reply = self.command(play, raw, 30 + 10 * loops)
            result = parse(play, reply)
            if 'ASSET OK' not in reply or not result.get('frames'):
                return
            # Snapshot before LED AUTO resets its worst-gap statistic.
            led = parse('LED STATUS', self.command('LED STATUS', raw))
            result['led_before_step'] = led
            duty = parse('FAN STATUS', self.command('FAN STATUS', raw)).get('duty')
            if not isinstance(duty, int) or not 0 <= duty <= 100:
                return
            step = 60 if duty != 60 else 30
            self.restore['FAN'] = f'FAN {duty}'
            if 'FAN OK' not in self.command(f'FAN {step}', raw):
                return
            self.restore['LED'] = 'LED AUTO'
            mode = 'LED TEST' if led.get('mode') == 'run' else 'LED RUN'
            if 'LED OK' not in self.command(mode, raw):
                return
            self.sleep(5)
            tach = parse('FAN STATS', self.command('FAN STATS', raw))
            result['rpm'] = tach.get('rpm_last')
            faults = ('error', 'errors', 'i2s_errors', 'underruns', 'late', 'dropped', 'interrupted')
            ok = (bool(result['rpm']) and tach.get('duty') == step and 'mode' in led
                  and not any(result.get(k) for k in faults))
        finally:
            try:
                self.cleanup(raw)
            finally:
                self.log('burst', raw=raw, result=result, ok=ok and not self.restore,
                         pending=list(self.restore.values()))

    def run(self, every, burst_every, clip, loops):
        poll_at = self.clock()
        burst_at = poll_at + burst_every if burst_every else math.inf
        lost = False
        try:
            while True:
                try:
                    if self.port is None:
                        self.port = self.connect()
                        self.tail = b''
                        self.log('reconnect' if lost else 'open')
                        lost = False
                        poll_at = self.clock()
                    if self.restore:
                        raw = {}
                        self.cleanup(raw)
                        self.log('restore', raw=raw, pending=list(self.restore.values()))
                    if self.clock() >= poll_at:
                        self.poll()
                        poll_at = self.clock() + every
                    if self.restore:
                        self.sleep(5)
                        continue
                    if self.clock() >= burst_at:
                        burst_at = self.clock() + burst_every
                        self.burst(clip, loops)
                        burst_at = max(burst_at, self.clock() + 1)
                    self.read()  # watch for resets and USB removal even between polls
                except Boot:
                    self.sleep(5)
                    poll_at = self.clock()
                except OSError as error:
                    if not lost:
                        self.log('disconnect', reason=str(error))
                    lost = True
                    self.close()
                    self.sleep(5)
        except KeyboardInterrupt:
            pass
        finally:
            if self.port and self.restore:
                raw = {}
                with suppress(Boot, OSError):
                    self.cleanup(raw)
                self.log('restore', raw=raw, pending=list(self.restore.values()))
            self.close()
            self.log('stop', pending=list(self.restore.values()))
            if self.restore:
                print('Check board manually:', *self.restore.values(), file=sys.stderr)

    def close(self):
        if self.port is not None:
            with suppress(OSError):
                self.port.close()
            self.port = None


def counters(data):
    for name, keys in COUNTERS.items():
        fields = data.get(name, {})
        for key in keys.split():
            if isinstance(fields.get(key), int):
                yield f'{name}.{key}', fields[key]
    for task, fields in data.get('SYS CPU', {}).get('tasks', {}).items():
        if 'runtime_us' in fields:
            yield f"runtime_us.{task}.{fields['task']}", fields['runtime_us']


def trend(points):
    if not points:
        return 'unavailable'
    dt = (points[-1][0] - points[0][0]).total_seconds() / 3600
    change = f'{(points[-1][1] - points[0][1]) / dt:+.1f} B/h' if dt > 0 else 'n/a'
    return f'min {min(v for _, v in points)} B, {points[0][1]} -> {points[-1][1]} B ({change})'


def report(stream):
    counts, backwards = Counter(), Counter()
    stacks, previous = {}, {}
    heap, pool, low, resets = [], [], [], []
    up = None
    for line in stream:
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            counts['damaged'] += 1
            continue
        event = row['event']
        counts[event] += 1
        if event == 'reset':
            resets.append(row['time'] + ' ' + row['reason'])
        if event == 'burst' and not row['ok']:
            counts['failed'] += 1
        if event == 'stop' and row.get('pending'):
            counts['pending'] += 1
        if event != 'poll':
            continue
        counts['partial'] += bool(row.get('missing'))
        time_at = datetime.fromisoformat(row['time'])
        data = row['data']
        mem, lv = data.get('SYS MEM', {}), data.get('LV STATS', {})
        if isinstance(mem.get('heap_free'), int):
            heap.append((time_at, mem['heap_free']))
        if isinstance(mem.get('heap_min'), int):
            low.append(mem['heap_min'])
        free = lv.get('pool_free', mem.get('pool_free'))
        if isinstance(free, int):
            pool.append((time_at, free))
        ota = data.get('OTA STATUS', {})
        counts['trial'] += bool(ota.get('trial') or ota.get('reboot_pending'))
        for sample in (mem, lv):
            for task, free in sample.get('stacks', {}).items():
                stacks[task] = min(stacks.get(task, free), free)
        wifi = data.get('WIFI STATUS', {})
        if 'up' in wifi:
            counts['drops'] += bool(up and not wifi['up'])
            counts['down'] += not wifi['up']
            up = wifi['up']
        for key, value in counters(data):
            if value < previous.get(key, value):
                backwards[key] += 1
            previous[key] = value

    print('# Board soak')
    print(f"- Polls: {counts['poll']} ({counts['partial']} incomplete), damaged lines: {counts['damaged']}")
    print(f"- Resets: {len(resets)}, port reconnects (possible resets): {counts['reconnect']}, "
          f"disconnects: {counts['disconnect']}, tick wraps: {counts['tick_wrap']}")
    for reset in resets[:10]:
        print('  -', reset)
    print('- Free heap:', trend(heap), f"(minimum-ever {min(low)} B)" if low else '')
    print('- Free LVGL pool:', trend(pool))
    print('- Lowest stack free (B):', ', '.join(f'{k}={v}' for k, v in sorted(stacks.items())) or 'unavailable')
    print(f"- Wi-Fi drops: {counts['drops']} ({counts['down']} down samples)")
    print(f"- Burst failures: {counts['failed']}/{counts['burst']}")
    print(f"- Trial or reboot pending: {counts['trial']} samples, exits needing manual restore: {counts['pending']}")
    print('- Counters backwards (includes wraps and resets):',
          ', '.join(f'{k} ({v})' for k, v in sorted(backwards.items())) or 'none')


def minutes(value):
    seconds = float(value) * 60
    if not math.isfinite(seconds) or seconds <= 0:
        raise argparse.ArgumentTypeError('expected positive minutes')
    return seconds


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--port', help='exclusive serial port, e.g. COM17')
    add_baud_option(parser)
    parser.add_argument('--every', type=minutes, default='5', metavar='MIN', help='poll interval (default 5 minutes)')
    parser.add_argument('--burst-every', type=minutes, metavar='MIN', help='optional interval between bursts')
    parser.add_argument('--clip', default='v_real', help='clip in currently selected pack')
    parser.add_argument('--loops', type=int, default=2)
    parser.add_argument('--out', type=Path, default=Path('build/soak') / f'{datetime.now():%Y-%m-%d}.jsonl')
    sub = parser.add_subparsers(dest='action')
    sub.add_parser('report', help='summarize a JSONL file offline').add_argument('file', type=Path)
    args = parser.parse_args(argv)
    if args.action == 'report':
        with args.file.open(encoding='utf-8') as stream:
            report(stream)
        return
    if not args.port:
        parser.error('--port is required for logging')
    if not 1 <= args.loops <= 1000 or not re.fullmatch(r'[\w-]{1,31}', args.clip, re.ASCII):
        parser.error('expected a clip ID and 1..1000 loops')
    import serial
    args.out.parent.mkdir(parents=True, exist_ok=True)
    print(f'Logging {args.port} to {args.out}. Ctrl+C to stop.')
    with args.out.open('a', encoding='utf-8') as stream:
        logger = Logger(stream, lambda: serial.Serial(args.port, args.baud, timeout=0.1, write_timeout=3))
        logger.run(args.every, args.burst_every, args.clip, args.loops)


if __name__ == '__main__':
    main()
