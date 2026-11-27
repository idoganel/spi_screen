"""Compare ordered benchrun output directories and regrade the original runs."""

import argparse
from collections import defaultdict
import csv
import json
import math
from pathlib import Path
import re
from statistics import mean, pstdev
import sys

from benchrun import VIDEO_PHASES, fmt, gap_fps, grade, video_second_rates
from siv_push import checked_path


def frame_metrics(plays, trace_path):
    periods = sum(p['periods'] for p in plays)
    metrics = {'over50': sum(p['over50'] for p in plays) if plays else None,
               'over66': sum(p['over66'] for p in plays) if plays and all('over66' in p for p in plays) else None}
    if not periods:
        return metrics
    if trace_path and trace_path.is_file():
        with trace_path.open(newline='', encoding='utf-8') as stream:
            gaps = sorted(int(row['value']) for row in csv.DictReader(stream)
                          if row['event'] == 'frame_done' and int(row['value']) > 0)
        reported_max = max((p.get('gap_us_max', 0) for p in plays), default=0)
        if (len(gaps) == periods and sum(g > 50000 for g in gaps) == metrics['over50']
                and (not reported_max or gaps[-1] == reported_max)):
            metrics['gaps'] = 'trace'
            metrics.update(gap_fps({'gap_us_avg': mean(gaps), 'gap_us_max': gaps[-1],
                                    **{f'gap_us_p{p}': gaps[math.ceil(periods * p / 100) - 1]
                                       for p in (50, 95, 99)}}))
            metrics['jitter_us'] = pstdev(gaps)
            metrics['jitter_tail_us'] = gaps[math.ceil(periods * .99) - 1] - gaps[math.ceil(periods * .50) - 1]
            return metrics
    # Without the raw gaps, combined quantiles cannot be recovered. Report the
    # worst per-play p5/p1, with the source visible beside the metrics.
    active = [p for p in plays if p['periods']]
    if all(p.get('gap_us_p99') for p in active):
        avg = sum(p['gap_us_avg'] * p['periods'] for p in active) / periods
        metrics['gaps'] = 'worst play tails'
        metrics.update(gap_fps({'gap_us_avg': avg, **{
            f'gap_us_{k}': max(p[f'gap_us_{k}'] for p in active) for k in ('max', 'p95', 'p99')}}))
        metrics['jitter_tail_us'] = max(p['gap_us_p99'] - p['gap_us_p50'] for p in active)
        if all(isinstance(p['gap_us_sd'], int) and not p.get('gap_sq_overflow') for p in active):
            metrics['jitter_us'] = math.sqrt(sum(
                p['periods'] * (p['gap_us_sd'] ** 2 + (p['gap_us_avg'] - avg) ** 2)
                for p in active) / periods)
    return metrics


def second_rates(file, metrics):
    if 'video_second_fps' in metrics:
        return metrics['video_second_fps']
    if not file.is_file():
        return []
    with file.open(newline='', encoding='utf-8') as stream:
        rows = [{k: float(r[k]) for k in ('t', 'host_s', 'video_frames')}
                for r in csv.DictReader(stream) if r['event'] == 'sys']
    return video_second_rates(rows, metrics['video'])


def profile_metrics(plays):
    profiles = [p['profile'] for p in plays if p.get('profile', {}).get('frames')]
    frames = sum(p['frames'] for p in profiles)
    if not frames:
        return {}
    return {phase: (sum(p[f'{phase}_us_avg'] * p['frames'] for p in profiles) / frames,
                    max(p[f'{phase}_us_max'] for p in profiles)) for phase in VIDEO_PHASES}


def rows_from(directory, index):
    summary = json.loads((directory / 'summary.json').read_text(encoding='utf-8'))
    step_file = directory / 'step.json'
    if step_file.is_file():
        step = json.loads(step_file.read_text(encoding='utf-8'))
        variant, index = step['variant'], step['step']
    else:
        match = re.fullmatch(r'([0-9]+)-(.+)', directory.name)
        variant = match[2] if match else directory.name
    cases = defaultdict(dict)
    for run in summary['runs']:
        if 'metrics' not in run:
            continue
        scenario, cap = run['scenario'], run['cap_kb_s']
        payload = run['container']['bytes'] if run['container'] else None
        case = cases[scenario].setdefault((cap, payload), len(cases[scenario]) + 1)
        file = checked_path(directory / run.get('csv', f'{scenario}-{case}-{run["run"]}.csv'))
        metrics = run['metrics']
        trace = metrics.get('trace')
        trace_path = checked_path(directory / trace['file']) if trace and trace['written'] == trace['retained'] else None
        rates = second_rates(file, metrics)
        verifies = [t['kb_s'] for t in metrics['ota'] if t['ok']]
        audio = metrics['audio']
        tone = bool(audio.get('running')) and run['duration_s'] < 59.5
        wifi = [w['rssi'] if w.get('wifi_up', True) else None for w in metrics.get('wifi', [])]
        logger = next((t['pct'] for t in metrics.get('cpu', {}).get('tasks', []) if t['task'] == 'sys_log'), None)
        failed = [criterion for criterion, passed in grade(scenario, metrics, tone).items() if not passed]
        yield (scenario, cap, payload), {
            'step': index, 'variant': variant, 'run': run['run'], 'failed': failed,
            'profile': profile_metrics(metrics['video']),
            **frame_metrics(metrics['video'], trace_path),
            'second_min': min(rates, default=None), 'second_mean': mean(rates) if rates else None,
            'late': sum(p['late'] for p in metrics['video']) if metrics['video'] else None,
            'decode': max((p['decode_us_max'] for p in metrics['video'] if p['decode_us_max'] is not None),
                          default=None),
            'verify': mean(verifies) if verifies else None, 'cpu': metrics['cpu_peak_pct'], 'logger': logger,
            'audio': audio['underruns'], 'fan': metrics['fan_deviation_pct'], 'wifi': wifi,
        }


def drift(rows):
    variants = defaultdict(lambda: defaultdict(list))
    for row in rows:
        variants[row['variant']][row['step']].append(row)
    lines = []
    for variant, steps in variants.items():
        if len(steps) < 2:
            continue
        first, last = min(steps), max(steps)
        changes = []
        for key, label in (('over50', 'dropped'), ('over66', 'over 66 ms'),
                           ('frame_fps_p1', 'p1 fps'), ('second_min', '1 s minimum fps'),
                           ('jitter_us', 'jitter µs'), ('verify', 'verify KB/s'),
                           ('cpu', 'peak CPU pp'), ('logger', 'sys_log CPU pp')):
            ends = [[r[key] for r in steps[step] if r.get(key) is not None] for step in (first, last)]
            if all(ends):
                changes.append(f'{label} {mean(ends[1]) - mean(ends[0]):+.2f}')
        ends = [[r['wifi'][0] for r in steps[step] if r['wifi'] and r['wifi'][0] is not None]
                for step in (first, last)]
        if all(ends):
            changes.append(f'start RSSI dB {mean(ends[1]) - mean(ends[0]):+.2f}')
        lines.append(f'- **{variant} repeated**, step {first} → {last}, last minus first step means. '
                     + (', '.join(changes) or 'No matching measurements.') + '.')
    return lines


def report(directories):
    groups = defaultdict(list)
    for index, directory in enumerate(directories, 1):
        for key, row in rows_from(directory, index):
            groups[key].append(row)
    if not groups:
        raise ValueError('no completed benchmark runs')
    lines = ['# CC35xx head-to-head benchmark', '',
             'Each row is one run. Gap jitter is population SD / p99−p50 in µs. '
             'Missing metrics appear as —. For runs without a complete trace, p5 and p1 use the '
             'worst per-play tails and SD pools the rounded per-play statistics. '
             'The result uses the current benchrun grading rules.', '']
    for (scenario, cap, payload), rows in groups.items():
        heading = f'{scenario}, cap {fmt(cap)} KB/s'
        if payload is not None:
            heading += f', {payload:,} B payload'
        lines += [f'## {heading}', '',
                  '| Step / variant / run | Result | Dropped / >66 ms | Frame FPS mean/p5/p1/min | '
                  'Jitter µs | Gap source | 1 s FPS min/mean | Late | Worst decode µs | Verify KB/s | '
                  'Peak CPU % | sys_log CPU % | Audio underruns | Fan deviation % | RSSI start/end dBm |',
                  '|---|---|---:|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|']
        for row in rows:
            def values(*keys):
                return ' / '.join(fmt(row.get(key)) for key in keys)

            fps = values(*(f'frame_fps_{i}' for i in ('mean', 'p5', 'p1', 'min')))
            wifi = ' / '.join(map(fmt, row['wifi'])) or fmt(None)
            lines.append(f'| {row["step"]} / {row["variant"]} / {row["run"]} | '
                         f'{"FAIL" if row["failed"] else "PASS"} | {values("over50", "over66")} | {fps} | '
                         f'{values("jitter_us", "jitter_tail_us")} | {values("gaps")} | '
                         f'{values("second_min", "second_mean")} | {values("late")} | {values("decode")} | '
                         f'{values("verify")} | {values("cpu")} | {values("logger")} | {values("audio")} | '
                         f'{values("fan")} | {wifi} |')
        measured = [row for row in rows if row['profile']]
        if measured:
            lines += ['', 'VP1 per-frame timings in µs. Averages are weighted by frame count.', '',
                      '| Step / variant / run | ' + ' | '.join(VIDEO_PHASES) + ' |',
                      '|---|' + '---:|' * len(VIDEO_PHASES)]
            for row in measured:
                pairs = ' | '.join(f'{avg:.1f} / {maximum}' for avg, maximum in row['profile'].values())
                lines.append(f'| {row["step"]} / {row["variant"]} / {row["run"]} | {pairs} |')
        lines += ['', *drift(rows), '']
    return '\n'.join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directories', nargs='+', type=Path)
    parser.add_argument('--out', required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        for path in (*args.directories, args.out):
            checked_path(path)
        args.out.write_text(report(args.directories), encoding='utf-8')
        print(args.out)
        return 0
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f'BENCH COMPARE ERROR {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
