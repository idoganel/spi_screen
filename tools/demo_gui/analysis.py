"""Turn a session journal into interval, frame, phase and result tables."""

from collections import defaultdict
from dataclasses import dataclass, field
import re

from .recorder import FACT_KEYS, read_journal


PHASES = ('idle', 'play', 'before_transfer', 'erase', 'write', 'transfer', 'after_transfer')
GROUPS = ('UI', 'Video', 'Wi-Fi', 'Update', 'Idle', 'Other')
COLORS = ('#64748b', '#334fb4', '#037676', '#ac3c2a', '#257447', '#7954a1', '#4f637d')


def cpu_column(group):
    return 'cpu_' + re.sub(r'[^a-z]+', '_', group.lower()) + '_pct'


def weighted(rows, key, start, end):
    total = seconds = 0.0
    for row in rows:
        at = row['time_s']
        weight = min(at, end) - max(at - (row.get('interval_s') or 0), start)
        if row.get(key) is not None and weight > 0:
            total += row[key] * weight
            seconds += weight
    return total / seconds if seconds else None


def scaled(values, key, divisor):
    value = values.get(key)
    return value / divisor if type(value) in (int, float) else None


def prefer(value, fallback):
    return fallback if value is None else value


def sum_known(rows, key):
    values = [row[key] for row in rows if row.get(key) is not None]
    return sum(values) if values else None


def gap_stats(frames):
    gaps = sorted(row['gap_ms'] for row in frames if row['gap_ms'] is not None)
    if not gaps:
        return {}
    return dict(gap_p50_ms=gaps[len(gaps) // 2], gap_p99_ms=gaps[int(len(gaps) * .99)],
                gap_max_ms=gaps[-1], still_s=sum(gap for gap in gaps if gap > 100) / 1000,
                gaps_over50=sum(gap > 50 for gap in gaps), gaps_over100=sum(gap > 100 for gap in gaps))


@dataclass
class ReportData:
    facts: dict = field(default_factory=dict)
    summary: list = field(default_factory=list)
    phases: list = field(default_factory=list)
    timeline: list = field(default_factory=list)
    frames: list = field(default_factory=list)
    events: list = field(default_factory=list)
    tasks: list = field(default_factory=list)
    sentences: list = field(default_factory=list)


def timeline_row(entry):
    values = entry['values']
    groups = values.get('groups', {})
    return dict(values, time_s=entry['time_s'], clock=entry['clock'], play=entry.get('play'), phase='idle',
                **{cpu_column(group): groups.get(group) for group in GROUPS})


def trace_frames(records, start, play, legacy):
    stamped = [r for r in records if r['event'] == 'frame_done']
    late = {r['elapsed_us'] for r in records if r['event'] == 'late_frame'}
    capped_at = {r['elapsed_us'] for r in records if r['event'] == 'capped'}
    frames, previous = [], None
    origin = stamped[0]['elapsed_us'] if stamped else 0
    for record in stamped:
        at, period = record['elapsed_us'], record['value']
        delta = at - previous if previous is not None else None
        capped = record.get('capped') or period >= 0xffffff or at in capped_at
        # Legacy SKIP-only frames were traced at the caller, sometimes 25 ms late.
        # Their recorded period is the reliable value unless the RTC spans a hold.
        gap = period if legacy and delta is not None and delta <= 500_000 and not capped else delta
        t_play = (at - origin) / 1e6
        frames.append(dict(play=play, t_play_s=t_play, time_s=start + t_play,
                           gap_ms=gap / 1000 if gap else None, late=int(at in late),
                           capped=int(bool(capped))))
        previous = at
    return frames, origin


def erase_span(records, reads, origin, start, result):
    began = None
    for record in records:
        if record['event'] == 'erase_start':
            began = record['elapsed_us']
        elif record['event'] == 'erase_end' and began is not None:
            return tuple(start + (at - origin) / 1e6 for at in (began, record['elapsed_us']))
    if result.get('ms_start', 0) > 1000:
        gap, lo, hi = max(((b - a, a, b) for a, b in zip(reads, reads[1:])), default=(0, 0, 0))
        if gap > 1.0:
            return lo, hi
    return None


def phase_bounds(start, end, transfer, kind, erase):
    if transfer is None:
        return [('play', start, end)]
    lo, hi = (max(start, transfer[0]), min(end, transfer[1]))
    if lo >= hi:
        return [('play', start, end)]
    if erase and min(hi, erase[1]) > max(lo, erase[0]):
        a, b = max(lo, erase[0]), min(hi, erase[1])
        bounds = [('before_transfer', start, a), ('erase', a, b), ('write', b, hi)]
    else:
        bounds = [('before_transfer', start, lo), ('write' if kind == 'install' else 'transfer', lo, hi)]
    bounds.append(('after_transfer', hi, end))
    return [bound for bound in bounds if bound[1] < bound[2]]


def phase_at(bounds, at):
    return next((i for i, (_, lo, hi) in enumerate(bounds) if lo <= at < hi), len(bounds) - 1)


def describe(play, phases):
    label = f'Play {play["play"]}'
    erase = next((p for p in phases if p['phase'] == 'erase'), None)
    write = next((p for p in reversed(phases) if p['phase'] in ('write', 'transfer')), None)
    if write is None:
        write = play
    part = 'write' if write.get('phase') == 'write' else 'transfer' if write.get('phase') == 'transfer' else 'play'
    if erase and erase.get('still_s', 0):
        opening = f'{label} held the picture for {erase["still_s"]:.1f} s during the erase'
    elif play.get('still_s') == 0:
        opening = f'{label} had 0.0 s of still picture'
    elif play.get('still_s') is not None:
        opening = f'{label} held the picture for {play["still_s"]:.1f} s'
    else:
        opening = f'{label} has no measurement of still-picture time'
    details = [f'{write[key]:{fmt}} {unit}' for key, fmt, unit in (
        ('fps', '.2f', 'fps'), ('gap_max_ms', '.1f', 'ms worst frame gap'),
        ('late', 'g', 'late'), ('underruns', 'g', 'underruns')) if write.get(key) is not None]
    return opening + (f', with {", ".join(details)} during the {part}.' if details else '.')


def play_report(event, result, end, records, rows, transfer, modern):
    play = event['play']
    start = event['time_s']
    values = result['values'] if result else {}
    records.sort(key=lambda r: r['elapsed_us'])
    frames, origin = trace_frames(records, start, play, legacy=not modern)
    end = max(end, frames[-1]['time_s'] + 1e-6 if frames else start + 1e-6)
    reads = [start + (r['elapsed_us'] - origin) / 1e6 for r in records if r['event'] == 'http_read'] if frames else []
    underruns = [start + (r['elapsed_us'] - origin) / 1e6 for r in records if r['event'] == 'audio_underrun']
    kind, span, erase = None, None, None
    if transfer:
        begin, finish = transfer
        kind = begin['kind']
        span = (reads[0], reads[-1] + 1e-6) if len(reads) >= 2 else (begin['time_s'], finish['time_s'])
        erase = erase_span(records, reads, origin, start, finish.get('values', {})) if kind == 'install' else None
        if erase:
            span = min(span[0], erase[0]), max(span[1], erase[1])
    # The trace span defines the video phase denominator. Command/ack latency
    # still appears in Summary if the board doesn't report its own play duration.
    phase_end = frames[-1]['time_s'] + 1e-6 if len(frames) > 1 else end
    bounds = phase_bounds(start, phase_end, span, kind, erase)
    by_phase = [[] for _ in bounds]
    for frame in frames:
        at = frame['time_s']
        index = phase_at(bounds, at)
        gap = frame['gap_ms']
        if gap and gap > 100:
            # A frame completes after the hold. Attribute the freeze to the
            # erase if most of that frame's gap elapsed within it.
            for i, (name, lo, hi) in enumerate(bounds):
                if name == 'erase' and min(at, hi) - max(at - gap / 1000, lo) > gap / 2000:
                    index = i
                    break
        frame['phase'] = bounds[index][0]
        by_phase[index].append(frame)
    phases = []
    for (name, lo, hi), phase_frames in zip(bounds, by_phase):
        samples = [row for row in rows if lo <= row['time_s'] < hi]
        stats = gap_stats(phase_frames)
        if frames:
            # Count completions by timestamp, including the first completion
            # after erase. Gap attribution above is independent of completion.
            count = sum(lo <= frame['time_s'] < hi and frame['gap_ms'] is not None for frame in frames)
            stats.update(fps=count / (hi - lo), late=sum(f['late'] for f in phase_frames),
                         underruns=sum(lo <= at < hi for at in underruns))
            stats.setdefault('still_s', 0)
        else:
            stats.update(fps=weighted(rows, 'fps', lo, hi), late=sum_known(samples, 'late'),
                         underruns=sum_known(samples, 'underruns'), gap_max_ms=max(
                             (r['frame_gap_max_ms'] for r in samples if r.get('frame_gap_max_ms') is not None),
                             default=None))
        phases.append(dict(stats, play=play, phase=name, start_s=lo - start, end_s=hi - start,
                           time_start_s=lo, time_end_s=hi, duration_s=hi - lo,
                           receive_kb_s=weighted(rows, 'receive_kb_s', lo, hi),
                           cpu_pct=weighted(rows, 'cpu_total_pct', lo, hi)))
    stats = gap_stats(frames)
    duration = prefer(scaled(values, 'elapsed_us', 1e6), end - start)
    board_times = str(values.get('play_t_ms', '')).split('/')
    if len(board_times) == 2 and all(part.isdecimal() for part in board_times):
        span_s = (int(board_times[1]) - int(board_times[0])) / 1000
        if span_s > 0:
            duration = span_s
    frame_count = values.get('frames', len(frames) if frames else sum_known(rows, 'frames'))
    fps = values.get('achieved_fps', frame_count / duration if frame_count is not None and duration else None)
    summary = dict(play=play, time_s=start, clock=event['clock'], kind=event['kind'], clip=event['clip'],
                   source=event['source'], duration_s=duration, frames=frame_count, fps=fps,
                   still_s=prefer(scaled(values, 'held_ms', 1000), stats.get('still_s')),
                   gaps_over50=prefer(values.get('over50'), stats.get('gaps_over50')),
                   gaps_over100=prefer(values.get('over100'), stats.get('gaps_over100')))
    for name, field in (('gap_p50_ms', 'gap_us_p50'), ('gap_p99_ms', 'gap_us_p99'), ('gap_max_ms', 'gap_us_max')):
        board = scaled(values, field, 1000)
        # GAP1's play line and trace agree. For a legacy long hold the board's
        # maximum can undercount by seconds, so preserve the RTC measurement.
        if name == 'gap_max_ms' and not modern and stats.get('still_s', 0):
            board = max(board or 0, stats[name])
        summary[name] = prefer(board, stats.get(name))
    for name in ('late', 'dropped', 'underruns'):
        summary[name] = prefer(values.get(name), sum_known(rows, name))
    idle = values.get('idle_pct')
    summary['cpu_pct'] = 100 - idle if idle is not None else weighted(rows, 'cpu_total_pct', start, end)
    return summary, phases, frames


def update_summary(event, finish, timeline):
    values = finish.get('values', {})
    start, end = event['time_s'], finish['time_s']
    erase_ms = scaled(values, 'ms_start', 1)
    if erase_ms is None:
        erase_ms = sum_known([r for r in timeline if start <= r['time_s'] <= end], 'erase_ms')
    return dict(time_s=start, clock=event['clock'], kind=event['kind'], file=event['file'],
                size_bytes=finish.get('size_bytes') or values.get('bytes'), result=finish.get('detail', 'incomplete'),
                duration_s=prefer(scaled(values, 'ms_total', 1000), finish.get('elapsed_s')),
                erase_ms=erase_ms if event['kind'] == 'install' else None,
                longest_write_ms=scaled(values, 'max_write_us', 1000), stalls=values.get('stalls'),
                data_kb_s=prefer(values.get('data_kb_s'), values.get('kb_s')),
                cpu_pct=weighted(timeline, 'cpu_total_pct', start, end),
                transfer_cpu_pct=finish.get('transfer_cpu_pct'))


def analyze(entries):
    data = ReportData()
    starts, results, ends = {}, {}, {}
    update_starts, update_results, board_results = {}, {}, {}
    traces, samples = defaultdict(list), defaultdict(list)
    now = 0
    for entry in entries:
        kind, at = entry['type'], entry['time_s']
        now = max(now, at)
        if kind == 'facts':
            data.facts.update({key: value for key, value in entry['values'].items()
                               if key in FACT_KEYS and value is not None})
        elif kind == 'sample':
            row = timeline_row(entry)
            data.timeline.append(row)
            samples[row['play']].append(row)
        elif kind == 'tasks':
            data.tasks.append(entry)
        elif kind == 'trace':
            traces[entry['play']].append(entry)
        elif kind == 'event':
            data.events.append(entry)
            name = entry['event']
            if name == 'play_start':
                starts[entry['play']] = entry
            elif name == 'play_result':
                results[entry['play']] = entry
            elif name in ('play_end', 'play_stopped'):
                ends[entry['play']] = at
            elif name == 'update_start':
                update_starts[entry['update']] = entry
            elif name == 'update_result':
                update_results[entry['update']] = entry
            elif name in ('update_uart', 'update_http'):
                board_results[entry['update']] = entry
    transfers = []
    for number, start in update_starts.items():
        finish = update_results.get(number) or board_results.get(number) or {'time_s': now}
        if number in board_results:
            finish = dict(finish, values=board_results[number]['values'] | finish.get('values', {}))
        data.summary.append(update_summary(start, finish, data.timeline))
        transfers.append((start, finish))
    for number, start in starts.items():
        result = results.get(number)
        rows = samples[number]
        end = result['time_s'] if result else ends.get(number, rows[-1]['time_s'] if rows else start['time_s'])
        transfer = next(((a, b) for a, b in transfers if a['time_s'] < end and b['time_s'] > start['time_s']), None)
        modern = (bool(result and 'held_ms' in result['values'])
                  or any(row.get('video_age_ms') is not None for row in rows)
                  or any(r['event'] in ('erase_start', 'erase_end') for r in traces[number]))
        play, phases, frames = play_report(start, result, end, traces[number], rows, transfer, modern)
        data.summary.append(play)
        data.phases.extend(phases)
        data.frames.extend(frames)
        data.sentences.append(describe(play, phases))
        bounds = [(p['phase'], p['time_start_s'], p['time_end_s']) for p in phases]
        for row in rows:
            row['phase'] = bounds[phase_at(bounds, row['time_s'])][0]
    data.summary.sort(key=lambda row: row['time_s'])
    return data


def load_report(folder):
    return analyze(read_journal(folder))
