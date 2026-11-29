"""Record an explicitly selected board's SYS telemetry; never flashes a device."""
import argparse
import csv
import json
import math
from pathlib import Path
import re
import subprocess
import sys
import threading
import time

from serial_config import add_baud_option

SCENARIOS = ('idle', 'sweep', 'realistic', 'full-dtcm8s', 'full-dtcm8c',
             'full-dmem16', 'assets', 'av_motion', 'av_sync_cheap', 'wifi-upload')
NUMBER = re.compile(r'^\d+(?:\.\d+)?$')


def parse_line(line):
    line = line.strip().lstrip('> ')
    if not line.startswith('SYS t='):
        return None
    fields = {}
    for item in line.split()[1:]:
        pair = item.split('=', 1)
        if len(pair) != 2 or not pair[0] or pair[0] in fields or not NUMBER.fullmatch(pair[1]):
            raise ValueError('malformed SYS telemetry')
        fields[pair[0]] = float(pair[1]) if '.' in pair[1] else int(pair[1])
    if not {'t', 'cpu_idle', 'fps', 'p95_ms', 'spi_pct', 'heap_min'} <= fields.keys():
        raise ValueError('missing SYS telemetry fields')
    return fields


class Console:
    def __init__(self, port, clock=time.monotonic):
        self.port, self.clock = port, clock
        self.rows, self.scenario, self.catalog = [], None, {}
        self.diagnostics = []

    def send(self, command):
        data = (command + '\n').encode('ascii')
        while data:
            n = self.port.write(data)
            if not n:
                raise OSError('serial write failed')
            data = data[n:]
        self.port.flush()

    def read(self):
        line = self.port.readline().decode('ascii', errors='replace').strip().lstrip('> ')
        row = parse_line(line)
        if row is not None and self.scenario:
            self.rows.append({'scenario': self.scenario, **row})
        if line.startswith(('SYS CPU ', 'SYS MEM ')) and self.scenario:
            self.diagnostics.append(self.scenario + ': ' + line)
        match = re.match(r'(\w+) type=VIDEO .*?frames=(\d+) fps=(\d+)/(\d+)', line)
        if match:
            name, frames, num, den = match.groups()
            self.catalog[name] = int(frames) * int(den) / int(num)
        if line.startswith(('ERROR', 'LV START ERROR', 'ASSET ERROR', 'AUDIO ERROR', 'WIFI FAIL')):
            raise RuntimeError('board rejected a scenario command')
        if line.startswith(('ASSET AV ', 'ASSET PLAY ')) and re.search(r'\b(?:error|errors)=(?!0\b)-?\d+', line):
            raise RuntimeError('playback failed')
        return line

    def command(self, command, prefix, timeout=15):
        self.send(command)
        end = self.clock() + timeout
        while self.clock() < end:
            line = self.read()
            if line == command:
                continue
            if line.startswith(prefix):
                return line
        raise TimeoutError('console response timeout')

    def collect(self, seconds):
        end = self.clock() + seconds
        while self.clock() < end:
            self.read()


def scenario_commands(name):
    commands = ['LV RESUME', 'LV PERF 0', 'LV MEM 0', 'LV MODE dtcm8s', 'LV SCENE fan']
    if name == 'idle':
        return commands + ['LV DEMO off', 'INPUT -1000']
    if name in ('sweep', 'realistic', 'wifi-upload'):
        return commands + ['LV DEMO realistic' if name == 'realistic' else 'LV DEMO sweep']
    if name.startswith('full-'):
        return commands + ['LV SCENE full', 'LV MODE ' + name[5:]]
    if name == 'assets':
        return commands + ['LV SCENE assets']
    return commands + ['LV PAUSE']


def run_scenario(console, name, seconds, period, warmup, upload=None):
    console.command('SYS LOG off', 'SYS LOG OK')
    console.scenario = None
    for command in scenario_commands(name):
        console.command(command, 'STATE ' if command.startswith('INPUT') else 'LV OK')
    console.collect(warmup)
    console.command('SYS RESET', 'SYS RESET OK')
    console.scenario = name
    console.command(f'SYS LOG {period}', 'SYS LOG OK')
    errors = []
    stop = threading.Event()
    def uploader():
        try:
            end = time.monotonic() + seconds
            while not stop.is_set() and time.monotonic() < end:
                upload()
        except Exception:
            errors.append(True)
    worker = None
    try:
        if name == 'wifi-upload':
            if upload is None:
                raise ValueError('wifi-upload requires --upload-pack and a joined board')
            worker = threading.Thread(target=uploader)
            worker.start()
        if name in ('av_motion', 'av_sync_cheap'):
            if name not in console.catalog:
                raise ValueError('selected clip missing; load an A/V pack before running')
            loops = math.ceil(seconds / console.catalog[name])
            if not 1 <= loops <= 1000:
                raise ValueError('requested duration exceeds the 1000-loop console limit')
            console.command(f'ASSET PLAY {name} {loops}', ('ASSET AV ', 'ASSET PLAY '),
                            timeout=loops * (console.catalog[name] + 4) + 15)
        else:
            console.collect(seconds)
        if worker:
            # Keep draining UART while the last bounded HTTP upload finishes.
            while worker.is_alive():
                console.read()
            worker.join()
        if errors:
            raise RuntimeError('HTTP upload failed')
        console.command('SYS STATS', 'SYS t=')
        console.command('SYS CPU', 'SYS CPU window_ms=')
        console.command('SYS MEM', 'SYS MEM END')
    finally:
        stop.set()
        if worker:
            worker.join(timeout=125)
        console.command('SYS LOG off', 'SYS LOG OK')
        console.scenario = None


def write_reports(rows, output, diagnostics=()):
    if not rows:
        raise ValueError('no telemetry captured')
    output.mkdir(parents=True, exist_ok=True)
    fields = list(dict.fromkeys(key for row in rows for key in row))
    with (output / 'telemetry.csv').open('w', newline='', encoding='utf-8') as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader(); writer.writerows(rows)
    last = {row['scenario']: row for row in rows}
    columns = ('scenario', 't', 'cpu_idle', 'fps', 'video_fps', 'p95_ms', 'spi_pct', 'heap_min', 'missed',
               'gap_us', 'video_p95_us', 'decode_p95_us', 'late', 'dropped', 'underruns', 'min_ring', 'http_bytes')
    lines = ['# Hardware scenarios', '', 'Final cumulative SYS snapshot per scenario; t is milliseconds.', '',
             '| ' + ' | '.join(columns) + ' |', '| ' + ' | '.join(['---'] * len(columns)) + ' |']
    for row in last.values():
        lines.append('| ' + ' | '.join(str(row.get(key, 'pending')) for key in columns) + ' |')
    lines += ['', '## Per-task CPU and live memory', '', '```text', *diagnostics, '```']
    (output / 'summary.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    payload = json.dumps(rows).replace('<', '\\u003c')
    page = '''<!doctype html><meta charset="utf-8"><title>CC35xx hardware profile</title>
<style>body{font:16px system-ui;margin:2em;background:#101820;color:#eee}canvas{background:#fff;max-width:100%}select{margin:1em}</style>
<h1>CC35xx hardware profile</h1><label>Scenario <select id="scenario"></select></label>
<label>Metric <select id="metric"></select></label><canvas id="chart" width="1000" height="420"></canvas>
<p>Cumulative windows since SYS RESET. Percentile resolution: 1 ms; last bin uses exact maximum.
Uploads pause LVGL while the asset store is owned by HTTP.</p><script>
const rows=DATA, select=document.querySelector('#scenario'), metric=document.querySelector('#metric');
for(const value of [...new Set(rows.map(r=>r.scenario))]) select.add(new Option(value,value));
for(const value of ['fps','video_fps','p95_ms','cpu_idle','spi_pct','video_p95_us','decode_p95_us','heap_min','underruns','http_bytes']) metric.add(new Option(value,value));
function draw(){const r=rows.filter(r=>r.scenario===select.value), key=metric.value,c=document.querySelector('canvas'),x=c.getContext('2d');
x.clearRect(0,0,c.width,c.height); const max=Math.max(1,...r.map(a=>a[key]||0)),end=Math.max(1,...r.map(a=>a.t));
x.fillStyle='#222';x.font='16px system-ui';x.fillText(`${key}: 0 .. ${max}; time: 0 .. ${end} ms`,45,25);
x.strokeStyle='#156f91';x.lineWidth=2;x.beginPath();r.forEach((a,i)=>{const px=45+920*a.t/end,py=380-330*(a[key]||0)/max;i?x.lineTo(px,py):x.moveTo(px,py)});x.stroke();}
select.onchange=metric.onchange=draw;draw();</script>'''.replace('DATA', payload)
    (output / 'charts.html').write_text(page, encoding='utf-8')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    add_baud_option(parser)
    parser.add_argument('--scenarios', nargs='+', choices=SCENARIOS, default=list(SCENARIOS[:-1]))
    parser.add_argument('--duration', type=float, default=10)
    parser.add_argument('--warmup', type=float, default=1)
    parser.add_argument('--period', type=int, default=1000)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--upload-pack', type=Path)
    parser.add_argument('--assets-pack', type=Path, help='stage an ANIM/IMAGE pack before the assets scene via packload')
    parser.add_argument('--av-pack', type=Path, help='stage an A/V pack before the video scenarios via packload')
    parser.add_argument('--join-credentials', type=Path,
                        help='delegate join to tools/wifi.py before opening the measurement port')
    args = parser.parse_args(argv)
    if not math.isfinite(args.duration) or args.duration < 0.25 or not math.isfinite(args.warmup) or args.warmup < 0 or not 250 <= args.period <= 60000:
        parser.error('duration >=0.25, warmup >=0 and period 250..60000 required')
    if 'wifi-upload' in args.scenarios and not args.upload_pack:
        parser.error('wifi-upload requires --upload-pack')
    rows = []
    diagnostics = []
    try:
        if args.join_credentials:
            result = subprocess.run([sys.executable, '-B', str(Path(__file__).with_name('wifi.py')),
                                     '--port', args.port, '--baud', str(args.baud),
                                     '--credentials', str(args.join_credentials), 'join'],
                                    capture_output=True, timeout=300)
            if result.returncode:
                raise RuntimeError('Wi-Fi join failed')
        import serial
        import packpush
        with serial.Serial(args.port, args.baud, timeout=0.1, write_timeout=5) as port:
            console = Console(port)
            console.command('SYS LOG off', 'SYS LOG OK')
            # LIST emits the manifest before the following queued command ACK.
            console.send('ASSET LIST')
            console.command('SYS STATS', 'SYS t=')
            upload = None
            if 'wifi-upload' in args.scenarios:
                status = console.command('WIFI STATUS', ('WIFI UP ', 'WIFI DOWN '))
                address = re.search(r'\bip=(\d+\.\d+\.\d+\.\d+)\b', status)
                if not status.startswith('WIFI UP ') or not address:
                    raise ValueError('join Wi-Fi using the existing wifi.py tool first')
                packpush.inspect_pack(args.upload_pack)
                upload = lambda: packpush.push(address[1], args.upload_pack, timeout=120)
            rows = console.rows
            diagnostics = console.diagnostics
            staged = None
            for name in args.scenarios:
                pack = args.assets_pack if name == 'assets' else args.av_pack if name in ('av_motion', 'av_sync_cheap') else None
                if pack and pack != staged:
                    import packload
                    console.command('SYS LOG off', 'SYS LOG OK')
                    try:
                        packload.upload(port, pack.read_bytes())
                        time.sleep(0.25)
                    finally:
                        if port.baudrate != args.baud:
                            port.baudrate = args.baud
                    console.catalog.clear()
                    console.send('ASSET LIST')
                    console.command('SYS STATS', 'SYS t=')
                    staged = pack
                run_scenario(console, name, args.duration, args.period, args.warmup, upload)
        write_reports(rows, args.out, console.diagnostics)
        print(f'PERFRUN OK samples={len(rows)} scenarios={len(args.scenarios)}')
        return 0
    except (OSError, ValueError, RuntimeError, TimeoutError, ImportError, subprocess.SubprocessError, KeyboardInterrupt):
        if rows:
            write_reports(rows, args.out, diagnostics)
        # Never relay arbitrary UART, exception or join-tool text (credentials).
        print('PERFRUN ERROR: check board, selected pack, joined state and pyserial; partial data retained', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
