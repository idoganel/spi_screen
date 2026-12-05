"""Render printable tables and charts with the standard library."""

from html import escape
import re

from .analysis import COLORS, GROUPS, PHASES, cpu_column
from .report_tables import PHASE_TABLE, PLAY, REPORT_NOTE, SESSION, UPDATE, missing_frames, missing_tasks


STYLE = """
body { font: 15px/1.5 system-ui, sans-serif; color: #152638; background: #f2f5f8; margin: 0; }
main { max-width: 1280px; margin: auto; padding: 28px; }
h1 { font-size: 30px; margin: 0 0 .4em; }
h2 { margin: 1.5em 0 .4em; }
h3 { margin: .4em 0; }
.note { color: #45596c; }
.table { overflow-x: auto; border: 1px solid #cbd6e2; border-radius: 6px; margin-bottom: 12px; }
table { border-collapse: collapse; width: 100%; font-size: .9rem; font-variant-numeric: tabular-nums; background: white; }
th, td { text-align: left; padding: .42em .55em; border-bottom: 1px solid #dce4ed; }
th { background: #e1e9f2; font-size: .88em; line-height: 1.2; }
tr:nth-child(even) td { background: #f6f8fa; }
td.number { text-align: right; white-space: nowrap; }
.facts td:first-child { white-space: nowrap; font-weight: 600; }
.charts { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(100%, 490px), 1fr)); gap: 12px; }
figure { border: 1px solid #cbd6e2; border-radius: 6px; background: white; margin: 0; padding: 10px; }
figcaption { font-weight: 600; }
svg { display: block; width: 100%; height: auto; font: 12px system-ui, sans-serif; color: #30485e; }
.legend { display: flex; flex-wrap: wrap; gap: .35em 1em; font-size: .9em; }
.swatch { display: inline-block; width: .8em; height: .8em; margin-right: .3em; }
@page { size: landscape; margin: 12mm; }
@media print {
  body, table, figure { background: white; }
  main { padding: 0; }
  .table { overflow: visible; }
  table { font-size: 8pt; }
  th, td { padding: .25em; overflow-wrap: anywhere; }
  thead { display: table-header-group; }
  tr, figure { break-inside: avoid; }
  .charts { display: grid; grid-template-columns: 1fr 1fr; }
  .swatch, svg, th { print-color-adjust: exact; }
}
"""


def text(value):
    if value is None:
        return ''
    if isinstance(value, float):
        return f'{value:.3f}'.rstrip('0').rstrip('.')
    # Leave any literal URL in a result as inert display text.
    return re.sub(r'(https?):(?=//)', r'\1&#58;', escape(str(value)), flags=re.IGNORECASE)


def table(columns, rows, css=''):
    headers = ''.join(f'<th scope="col">{text(label)}</th>' for _, label in columns)
    cells = []
    for row in rows:
        values = [row.get(key) for key, _ in columns]
        cells.append('<tr>' + ''.join(
            ('<td class="number">' if type(value) in (int, float) else '<td>') + text(value) + '</td>'
            for value in values) + '</tr>')
    return f'<div class="table {css}"><table><thead><tr>{headers}</tr></thead><tbody>{"".join(cells)}</tbody></table></div>'


def legend(items, opacity=1):
    return '<div class="legend">' + ''.join(
        f'<span><i class="swatch" style="background:{color};opacity:{opacity}"></i>{text(name)}</span>'
        for name, color in items) + '</div>'


def fragments(rows, keys):
    """Keep a gap in the line or stack where the stream has missing data."""
    points = []
    for row in rows:
        if any(row.get(key) is None for key in keys) or (
                points and row['time_s'] - points[-1]['time_s'] > 2):
            if points:
                yield points
                points = []
        if all(row.get(key) is not None for key in keys):
            points.append(row)
    if points:
        yield points


def plot(title, unit, rows, keys, *, xmax, phases=(), stack=False, scatter=False, xkey='time_s'):
    xmax = max(xmax, .001)
    ymax = 100 if stack else max((row.get(key) or 0 for row in rows for key in keys), default=0) or 1
    left, top, width, height = 57, 12, 551, 157

    def x(value):
        return left + width * value / xmax

    def y(value):
        return top + height * (1 - value / ymax)

    content = []
    for phase in phases:
        lo = x(phase['time_start_s'])
        span = x(phase['time_end_s']) - lo
        color = COLORS[PHASES.index(phase['phase'])]
        content.append(f'<rect x="{lo:.2f}" y="{top}" width="{span:.2f}" height="{height}" '
                       f'fill="{color}" opacity=".20"/>')
    for i in range(6):
        xx, yy = x(xmax * i / 5), y(ymax * i / 5)
        content.append(f'<path d="M{left} {yy:.2f}h{width}" stroke="#bac8d5" stroke-opacity=".7"/>'
                       f'<text x="{left-6}" y="{yy+4:.2f}" text-anchor="end">{ymax*i/5:.4g}</text>'
                       f'<text x="{xx:.2f}" y="{top+height+17}" text-anchor="middle">{xmax*i/5:.4g}</text>')
    xlabel = 'Seconds from play start' if scatter else 'Seconds from Record'
    content.append(f'<text x="{left+width/2}" y="207" text-anchor="middle">{xlabel}</text>')
    if stack:
        for points in fragments(rows, keys):
            lower = [0] * len(points)
            for i, key in enumerate(keys):
                upper = [base + row[key] for base, row in zip(lower, points)]
                edge = list(zip(points, upper)) + list(reversed(list(zip(points, lower))))
                polygon = ' '.join(f'{x(row[xkey]):.2f},{y(value):.2f}' for row, value in edge)
                content.append(f'<polygon points="{polygon}" fill="{COLORS[i]}" opacity=".88"/>')
                lower = upper
        for phase in phases:
            lo = x(phase['time_start_s'])
            span = x(phase['time_end_s']) - lo
            color = COLORS[PHASES.index(phase['phase'])]
            content.append(f'<rect x="{lo:.2f}" y="{top}" width="{span:.2f}" height="6" fill="{color}"/>')
    elif scatter:
        points = ' '.join(f'M{x(row[xkey]):.2f} {y(row[keys[0]]):.2f}h.01'
                          for row in rows if row.get(keys[0]) is not None)
        content.append(f'<path d="{points}" stroke="#245797" stroke-width="2" stroke-linecap="round"/>')
    else:
        for points in fragments(rows, keys):
            key = keys[0]
            line = ' '.join(f'{x(row[xkey]):.2f},{y(row[key]):.2f}' for row in points)
            if len(points) == 1:
                xx, yy = line.split(',')
                content.append(f'<circle cx="{xx}" cy="{yy}" r="2" fill="#245797"/>')
            else:
                content.append(f'<polyline points="{line}" fill="none" stroke="#245797" stroke-width="1.7"/>')
    label = f'{text(title)} ({text(unit)})'
    return (f'<figure><figcaption>{label}</figcaption><svg viewBox="0 0 632 213" role="img" aria-label="{label}">'
            f'{"".join(content)}</svg>' + (legend(zip(GROUPS, COLORS)) if stack else '') + '</figure>')


def render_html(data):
    plays = [row for row in data.summary if 'play' in row]
    updates = [row for row in data.summary if 'file' in row]
    rows = data.timeline
    xmax = max([0, *(e['time_s'] for e in data.events), *(row['time_s'] for row in rows),
                *(phase['time_end_s'] for phase in data.phases)])
    charts = []
    for title, unit, key in (('Frame rate', 'frames/s', 'fps'), ('Worst interval frame gap', 'ms', 'frame_gap_max_ms'),
                             ('Board receive rate', 'KB/s', 'receive_kb_s')):
        if any(row.get(key) is not None for row in rows):
            charts.append(plot(title, unit, rows, (key,), xmax=xmax, phases=data.phases))
    cpu = tuple(cpu_column(group) for group in GROUPS)
    if any(row.get(cpu[0]) is not None for row in rows):
        charts.append(plot('CPU by group', '%', rows, cpu, xmax=xmax, phases=data.phases, stack=True))
    frames_by_play = {}
    for frame in data.frames:
        frames_by_play.setdefault(frame['play'], []).append(frame)
    for play, frames in frames_by_play.items():
        charts.append(plot(f'Frame gaps · play {play}', 'ms', frames, ('gap_ms',),
                           xmax=frames[-1]['t_play_s'], scatter=True, xkey='t_play_s'))
    phases = {phase['phase'] for phase in data.phases}
    phase_legend = legend(((name.replace('_', ' '), color) for name, color in zip(PHASES, COLORS)
                           if name in phases), opacity=.25)
    sentences = ''.join(f'<p>{text(sentence)}</p>' for sentence in data.sentences)
    trace_notes = ''.join(f'<p class="note">{text(entry["detail"])}</p>' for entry in data.events
                          if entry['event'] in ('trace_error', 'trace_truncated'))
    facts = [dict(key=key, value=value) for key, value in data.facts.items()]
    summary = ('<h3>Playback</h3>' + table(PLAY, plays) if plays else '') + (
        '<h3>Updates</h3>' + table(UPDATE, updates) if updates else '')
    return (f'<!doctype html><html lang="en"><head><meta charset="utf-8">'
            f'<meta name="viewport" content="width=device-width, initial-scale=1">'
            f'<title>CC35xx session report</title><style>{STYLE}</style></head><body><main>'
            f'<h1>CC35xx session report</h1><h2>Summary</h2>{sentences}{summary or "<p>No plays or updates recorded.</p>"}'
            f'<h2>Phases</h2>{table(PHASE_TABLE, data.phases)}'
            f'<p class="note">{text(REPORT_NOTE)}</p>'
            f'<h2>Charts</h2>{trace_notes}{phase_legend}<div class="charts">{"".join(charts)}</div>'
            + (f'<p class="note">{text(missing_frames(data))}</p>' if not data.frames else '')
            + (f'<p class="note">{text(missing_tasks(data))}</p>' if not data.tasks else '')
            + f'<h2>Session</h2>{table(SESSION, facts, "facts")}</main></body></html>')
