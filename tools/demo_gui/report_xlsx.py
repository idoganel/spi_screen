"""Write the optional Excel workbook and its native charts."""

from io import BytesIO
import json

import xlsxwriter

from .analysis import COLORS, GROUPS, PHASES, cpu_column
from .report_tables import (EVENTS, FRAMES, PHASE_TABLE, SESSION, SUMMARY, SUMMARY_COMMENTS, TIME,
                            TIMELINE, missing_frames, missing_tasks)


def cell_value(value):
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, (dict, list)):
        return json.dumps(value, ensure_ascii=False, sort_keys=True)
    return value


def write_table(sheet, columns, rows, header, decimal, *, comments=None, empty=''):
    keys = {key: column for column, (key, _) in enumerate(columns)}
    for col, (key, label) in enumerate(columns):
        strings = [str(row[key]) for row in rows if isinstance(row.get(key), str)]
        sheet.set_column(col, col, max(len(label) + 3, min(40, max(map(len, strings), default=0) + 2)))
        sheet.write_string(0, col, label, header)
        if comments and key in comments:
            sheet.write_comment(0, col, comments[key])
    for index, row in enumerate(rows, 1):
        for key, col in keys.items():
            value = cell_value(row.get(key))
            if value is not None:
                sheet.write(index, col, value, decimal if isinstance(value, float) else None)
    if empty and not rows:
        sheet.write_string(1, 0, empty)
    sheet.freeze_panes(1, 0)
    sheet.autofilter(0, 0, max(1, len(rows)), len(columns) - 1)
    return keys


def series(sheet, columns, key, last, *, first=1):
    return [sheet, first, columns[key], last, columns[key]]


def timeline_charts(book, data, columns):
    count = len(data.timeline)
    if not count:
        return
    times = series('Timeline', columns, 'time_s', count)
    phases = series('Timeline', columns, 'phase_code', count)
    for title, unit, key in (('Frame rate', 'Frames/s', 'fps'), ('Worst interval frame gap', 'ms', 'frame_gap_max_ms'),
                             ('Board receive rate', 'KB/s', 'receive_kb_s')):
        if not any(row.get(key) is not None for row in data.timeline):
            continue
        chart = book.add_chart({'type': 'scatter', 'subtype': 'straight'})
        chart.add_series({'name': title, 'categories': times, 'values': series('Timeline', columns, key, count),
                          'line': {'color': '#245797'}})
        chart.add_series({'name': 'Phase code', 'categories': times, 'values': phases, 'y2_axis': True,
                          'line': {'none': True}, 'marker': {'type': 'circle', 'size': 3,
                          'border': {'none': True}, 'fill': {'color': '#89572c'}}})
        chart.set_title({'name': title})
        chart.set_x_axis({'name': 'Seconds from Record', 'min': 0})
        chart.set_y_axis({'name': unit, 'min': 0})
        chart.set_y2_axis({'name': 'Phase code', 'min': 0, 'max': len(PHASES) - 1, 'major_unit': 1})
        yield title, chart
    if any(row.get(cpu_column(GROUPS[0])) is not None for row in data.timeline):
        chart = book.add_chart({'type': 'area', 'subtype': 'stacked'})
        for group, color in zip(GROUPS, COLORS):
            chart.add_series({'name': group, 'categories': times,
                              'values': series('Timeline', columns, cpu_column(group), count),
                              'fill': {'color': color}, 'line': {'none': True}})
        phase = book.add_chart({'type': 'line'})
        phase.add_series({'name': 'Phase code', 'categories': times, 'values': phases, 'y2_axis': True,
                          'line': {'color': '#171b24', 'dash_type': 'dash'}})
        chart.combine(phase)
        chart.set_title({'name': 'CPU by group'})
        chart.set_x_axis({'name': 'Seconds from Record (stream samples)', 'num_format': '0.0',
                          'interval_unit': max(1, count // 8)})
        chart.set_y_axis({'name': '%', 'min': 0, 'max': 100})
        chart.set_y2_axis({'name': 'Phase code', 'min': 0, 'max': len(PHASES) - 1, 'major_unit': 1})
        yield 'CPU by group', chart


def frame_charts(book, rows, columns):
    ranges = {}
    for index, row in enumerate(rows, 1):
        ranges.setdefault(row['play'], [index, index])[1] = index
    for play, (first, last) in ranges.items():
        if last == first:
            continue
        title = f'Frame gaps · play {play}'
        chart = book.add_chart({'type': 'scatter'})
        chart.add_series({'name': title, 'categories': series('Frames', columns, 't_play_s', last, first=first),
                          'values': series('Frames', columns, 'gap_ms', last, first=first),
                          'marker': {'type': 'circle', 'size': 3, 'border': {'none': True},
                                     'fill': {'color': '#245797'}}})
        chart.set_title({'name': title})
        chart.set_x_axis({'name': 'Seconds from play start', 'min': 0})
        chart.set_y_axis({'name': 'Gap (ms)', 'min': 0})
        chart.set_legend({'none': True})
        yield title, chart


def render_xlsx(data):
    target = BytesIO()
    # Prevent formulas/links in result text from becoming active Excel content.
    options = dict(in_memory=True, strings_to_formulas=False, strings_to_urls=False, nan_inf_to_errors=True)
    with xlsxwriter.Workbook(target, options) as book:
        summary, phases, charts, timeline, frames, events, tasks, session = (
            book.add_worksheet(name) for name in
            ('Summary', 'Phases', 'Charts', 'Timeline', 'Frames', 'Events', 'Tasks', 'Session'))
        header = book.add_format({'bold': True, 'bg_color': '#dce8f4', 'font_color': '#152638'})
        decimal = book.add_format({'num_format': '0.###'})
        write_table(summary, SUMMARY, data.summary, header, decimal, comments=SUMMARY_COMMENTS)
        write_table(phases, PHASE_TABLE, data.phases, header, decimal)
        timeline_rows = [dict(row, phase_code=PHASES.index(row['phase'])) for row in data.timeline]
        time_columns = write_table(timeline, (*TIMELINE, ('phase_code', 'Phase code (#)')), timeline_rows, header, decimal,
                                   comments={'phase_code': 'See the phase key on the Charts sheet.'})
        frame_columns = write_table(frames, FRAMES, data.frames, header, decimal, empty=missing_frames(data))
        event_fields = tuple(dict.fromkeys(key for row in data.events for key in row.get('values', {})))
        event_rows = [dict(row, **{'board_' + key: value for key, value in row.get('values', {}).items()})
                      for row in data.events]
        write_table(events, (*EVENTS, *((f'board_{key}', key) for key in event_fields)), event_rows, header, decimal)
        names = tuple(dict.fromkeys(name for row in data.tasks for name in row['values']))
        task_columns = (*TIME, ('window_ms', 'Snapshot window (ms)'),
                        *((f'task:{name}', f'{name} (%)') for name in names))
        task_rows = [dict(time_s=row['time_s'], clock=row['clock'], window_ms=row['window_ms'],
                          **{f'task:{name}': share for name, share in row['values'].items()}) for row in data.tasks]
        write_table(tasks, task_columns, task_rows, header, decimal, empty=missing_tasks(data))
        facts = [dict(key=key, value=value) for key, value in data.facts.items()]
        write_table(session, SESSION, facts, header, decimal)
        session.set_column(1, 1, 82, book.add_format({'text_wrap': True, 'valign': 'top'}))
        plots = [*timeline_charts(book, data, time_columns), *frame_charts(book, data.frames, frame_columns)]
        codes = [f'{i} = {name}' for i, name in enumerate(PHASES)]
        rows = [dict(chart=plots[i][0] if i < len(plots) else None, phase=codes[i] if i < len(codes) else None)
                for i in range(max(len(plots), len(codes)))]
        write_table(charts, (('chart', 'Chart'), ('phase', 'Secondary axis phase key')), rows, header, decimal)
        for i, (_, chart) in enumerate(plots):
            chart.set_size({'width': 680, 'height': 320})
            charts.insert_chart(len(rows) + 3 + i * 17, 0, chart)
    return target.getvalue()
