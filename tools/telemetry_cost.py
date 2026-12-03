"""Compare UART telemetry cost on the 16 MB CC35xx product."""

import argparse
import csv
from datetime import datetime
from pathlib import Path
import re
from statistics import mean

from benchrun import Board, fields
from demo_gui.protocol import task_line, task_names_line
from serial_config import add_baud_option


ROOT = Path(__file__).resolve().parents[1]
MODES = {'log1000': '1000', 'log250': '250', 'tasks': '250 tasks',
         'tasks_scan': '250 tasks=scan', 'syscpu4hz': '250',
         'panel_poll': '500', 'panel_stream': '500 tasks'}
POLL_MODES = {
    'syscpu4hz': (('SYS CPU', 'SYS CPU window_ms=', 0.25),),
    'panel_poll': (('FAN STATUS', 'FAN duty=', 0.25), ('SYS CPU', 'SYS CPU window_ms=', 1)),
}
COUNTERS = ('frames', 'video_frames', 'over33', 'over50', 'late', 'missed', 'dropped', 'underruns',
            'min_ring', 'p99_us', 'max_us', 'video_p99_us', 'video_max_us', 'decode_p99_us', 'decode_max_us')
METRICS = ('idle_pct_mean', 'idle_pct_min', 'idle_pct_max', 'sys_log_pct', *COUNTERS,
           'susp_us_mean', 'susp_us_max', 'susp_max_us', 'interval_ms_mean', 'interval_ms_min', 'interval_ms_max')


class CostBoard(Board):
    def clear_samples(self):
        self.rows, self.names, self.tasks, self.suspensions, self.peaks = [], {}, [], [], []

    def event(self, kind, data, at=None):
        if kind == 'sys':
            self.rows.append(data)

    def read(self):
        line = super().read()
        offset = line.find('SYS TASK')
        if offset >= 0:
            line = line[offset:]
            names = task_names_line(line)
            sample = task_line(line)
            if names is not None:
                self.names = names
            if sample is not None:
                self.suspensions.append(sample.susp_us)
                self.peaks.append(sample.susp_max_us)
                for number, name in self.names.items():
                    if name == 'sys_log' and number in sample.ticks:
                        self.tasks.append(sample.ticks[number] * 100 / sample.dt)
                        break
        return line


def avg(values):
    return mean(values) if values else None


def distribution(key, values):
    return {f'{key}_{name}': fn(values) if values else None
            for name, fn in (('mean', mean), ('min', min), ('max', max))}


def check_image(board):
    message = 'Requires a 16 MB product image with BENCH INFO tasklog=1.'
    try:
        line, _ = board.command('BENCH INFO', 'BENCH build=')
    except RuntimeError as error:
        raise ValueError(message) from error
    info = fields(line, 'BENCH ')
    if info.get('flash_mb') != 16 or str(info.get('variant', '')).startswith('lite') or info.get('tasklog') != 1:
        raise ValueError(message)
    return line


def clip_seconds(board, clip):
    _, lines = board.command('ASSET LIST', 'ASSET OK')
    video = next((line for line in lines if line.startswith(f'{clip} type=VIDEO ')), '')
    if not video or not any(line.startswith(f'{clip}_audio type=AUDIO ') for line in lines):
        raise ValueError(f'Select an asset pack containing {clip} and {clip}_audio before running.')
    entry = fields(video, clip + ' ', ('frames', 'fps'))
    numerator, denominator = map(int, entry['fps'].split('/'))
    return entry['frames'] * denominator / numerator


def wait_idle(board, until, polls):
    deadlines = dict.fromkeys(polls, board.clock())
    while deadlines:
        poll = min(deadlines, key=deadlines.get)
        due = deadlines[poll]
        if due >= until:
            break
        board.wait(due)
        if board.clock() >= until:
            break
        command, prefix, period = poll
        board.command(command, prefix)
        deadlines[poll] = due + period
        if deadlines[poll] < board.clock():
            deadlines[poll] = board.clock() + period
    board.wait(until)


def measure(board, mode, scenario, clip, duration, idle_seconds=10, loops=1):
    board.command('SYS LOG off', 'SYS LOG OK')
    if scenario == 'play':
        board.command('LV PAUSE', 'LV OK')
    log_on = False
    try:
        board.command('SYS RESET', 'SYS RESET OK')
        board.clear_samples()
        log_on = True
        board.command('SYS LOG ' + MODES[mode], 'SYS LOG OK')
        if scenario == 'play':
            _, lines = board.command(f'ASSET PLAY {clip} {loops}', 'ASSET OK', duration * loops * 2 + 15)
            av = next((line for line in lines if line.startswith(f'ASSET AV {clip} ')), '')
            if not av or fields(av, 'ASSET AV ').get('interrupted'):
                raise ValueError('Playback did not finish with an audio/video result.')
        else:
            wait_idle(board, board.clock() + idle_seconds, POLL_MODES.get(mode, ()))
        board.command('SYS LOG off', 'SYS LOG OK')
        log_on = False
        # Capture frames between the last periodic row and the play's end.
        rows = board.rows[:]
        board.command('SYS STATS', 'SYS t=')
        final = board.rows[-1]
    finally:
        try:
            if log_on:
                board.command('SYS LOG off', 'SYS LOG OK')
        finally:
            if scenario == 'play':
                board.command('LV RESUME', 'LV OK')

    intervals = [after['t'] - before['t'] for before, after in zip(rows, rows[1:])
                 if after['t'] > before['t']]
    idle = []
    for before, after in zip([{'t': 0, 'idle_ticks': 0}, *rows], rows):
        dt, ticks = after['t'] - before['t'], after['idle_ticks'] - before['idle_ticks']
        if dt > 0 and ticks >= 0:
            idle.append(100 * ticks / dt)
    if not rows or ('tasks' in MODES[mode] and not board.tasks):
        raise ValueError(f'Missing periodic telemetry for {mode} {scenario}.')
    return {**distribution('idle_pct', idle), 'sys_log_pct': avg(board.tasks),
            **{key: final.get(key) for key in COUNTERS},
            'susp_us_mean': avg(board.suspensions), 'susp_us_max': max(board.suspensions, default=None),
            'susp_max_us': max(board.peaks, default=None), **distribution('interval_ms', intervals)}


def fmt(value):
    if value is None:
        return ''
    return f'{value:.3f}'.rstrip('0').rstrip('.') if isinstance(value, float) else str(value)


def table(labels, rows):
    print('| ' + ' | '.join(labels) + ' |')
    print('| ' + ' | '.join('---' for _ in labels) + ' |')
    for row in rows:
        print('| ' + ' | '.join(fmt(value) for value in row) + ' |')


def report(out, info, clip, baud, runs):
    out.mkdir(parents=True, exist_ok=True)
    path = out / datetime.now().strftime('telemetry_cost_%Y-%m-%d_%H%M%S_%f.csv')
    with path.open('x', newline='', encoding='utf-8') as file:
        writer = csv.DictWriter(file, fieldnames=('bench_info', 'clip', 'baud', 'scenario', 'mode', 'run', *METRICS))
        writer.writeheader()
        writer.writerows(dict(row, bench_info=info, clip=clip, baud=baud) for row in runs)
    labels = ('scenario', 'mode', 'run', *METRICS)
    table(labels, ([row[key] for key in labels] for row in runs))
    print('\nMean [min–max] across runs\n')
    summary = []
    for (scenario, mode) in dict.fromkeys((row['scenario'], row['mode']) for row in runs):
        group = [row for row in runs if (row['scenario'], row['mode']) == (scenario, mode)]
        values = ([row[key] for row in group if row[key] is not None] for key in METRICS)
        summary.append([scenario, mode, *(f'{fmt(mean(v))} [{fmt(min(v))}–{fmt(max(v))}]' if v else ''
                                          for v in values)])
    table(('scenario', 'mode', *METRICS), summary)
    print(f'\nCSV: {path}')


def run(port, args):
    board = CostBoard(port)
    board.clear_samples()
    info = check_image(board)
    duration = clip_seconds(board, args.clip)
    board.command('LV RESUME', 'LV OK')
    print('syscpu4hz and panel_poll run idle only because ASSET PLAY holds the console.')
    results = []
    for scenario in ('idle', 'play'):
        for number in range(1, args.runs + 1):
            for mode in MODES:
                if scenario == 'play' and mode in POLL_MODES:
                    continue
                print(f'{scenario} {mode} {number}/{args.runs}', flush=True)
                results.append(dict(scenario=scenario, mode=mode, run=number,
                                    **measure(board, mode, scenario, args.clip, duration, loops=args.loops)))
    results.sort(key=lambda row: (row['scenario'], tuple(MODES).index(row['mode']), row['run']))
    report(ROOT / 'build/telemetry_cost', info, args.clip, args.baud, results)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--port')
    source.add_argument('--replay', type=Path, help='run against a synthetic demo transcript')
    parser.add_argument('--runs', type=int, default=3)
    parser.add_argument('--clip', default='v_real')
    # v_real is 5 s; 6 loops give the 30 s, 900-frame play the earlier A/B used.
    parser.add_argument('--loops', type=int, default=1, help='ASSET PLAY loop count per play run')
    add_baud_option(parser)
    args = parser.parse_args(argv)
    if args.runs < 1 or args.loops < 1 or not re.fullmatch(r'[A-Za-z0-9_]+', args.clip):
        parser.error('Specify a positive run count and an asset ID.')
    try:
        if args.replay:
            from demo_gui.replay import Replay
            replay = Replay(args.replay)
            replay.bench, replay.asset_source = 'install', 'psram'
            port = replay.port()
        else:
            from serial import Serial
            port = Serial(args.port, args.baud, timeout=0.04, write_timeout=5)
        with port:
            run(port, args)
    except (ImportError, OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f'telemetry_cost: {error}\n')


if __name__ == '__main__':
    main()
