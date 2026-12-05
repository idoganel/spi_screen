"""Rebuild and validate reports from both board recordings and synthetic edge cases."""

import csv
from datetime import datetime, timedelta
import importlib.util
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from xml.etree import ElementTree as ET
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'tools')]

from benchrun import fields, parse_line
from tools.demo_gui.analysis import analyze, load_report
from tools.demo_gui.protocol import TaskStream, Telemetry, task_line, task_names_line, wifi_status
from tools.demo_gui.recorder import JOURNAL, Recorder
from tools.demo_gui.report import build_report, main
from tools.demo_gui.session import BOARD_COUNTERS, SessionLog

FIXTURES = ROOT / 'tests/fixtures/demo_gui'


def fixture_journal(name, directory):
    folder = FIXTURES / name
    summary = json.loads((folder / 'summary.json').read_text(encoding='utf-8'))
    result = summary['play']
    transfer = summary['transfer']
    stamp = 0
    base = datetime(2026, 12, 4)
    recorder = Recorder(directory, clock=lambda: stamp, now=lambda: base + timedelta(seconds=stamp))
    session = SessionLog(recorder)
    recorder.redactions = ('Private Test Network', 'test-password')
    bench = summary['before']['BENCH INFO']
    recorded = session.start(dict(panel_version='fixture', firmware=fields(bench, 'BENCH ')['version'], slot=1,
                                  bench_info=bench + ' ssid="Private Test Network"', clip=summary['clip'],
                                  update_file=Path(summary['update']).name, rate_cap_kb_s=summary['rate_kb_s'],
                                  trace_supported=True, task_stream=True, stream_period_ms=250, baud=4_000_000))
    events = [(result['sent_s'], 'start'), (result['ack_s'], 'end'),
              (transfer['start_s'], 'update'), (transfer['end_s'], 'result')]
    for line in (folder / 'console.log').read_text(encoding='utf-8').splitlines():
        at, line = line.split('\t', 1)
        if line.startswith(('SYS TASKNAMES ', 'SYS TASKS ', 'SYS t=', 'WIFI UP ')):
            events.append((float(at), line))
    telemetry = Telemetry()
    tasks = TaskStream()
    groups = {}
    for stamp, line in sorted(events):
        if line == 'start':
            session.play_start(True, summary['clip'], 'psram', f'ASSET PLAY {summary["clip"]} {summary["loops"]}', True)
            telemetry.reset(zero=True, extra_counters=BOARD_COUNTERS)
        elif line == 'end':
            recorder.event('play_result', result['result'], play=1, values=fields(result['result'], ''))
            session.play_end(False)
        elif line == 'update':
            session.update_start('install', Path(summary['update']).name)
        elif line == 'result':
            session.update_result(transfer['result'], transfer['result']['bytes'],
                                  transfer['end_s'] - transfer['start_s'], None)
        elif line.startswith('WIFI UP '):
            status = wifi_status(line)
            session.hold_wifi(dict(state='connected', rssi=status.get('rssi'), channel=status.get('channel')))
        elif names := task_names_line(line):
            tasks.feed_names(names)
        elif sample := task_line(line):
            load = tasks.feed(sample)
            if load:
                session.task_sample(sample, load)
                groups = load[0]
        elif row := parse_line(line):
            previous = telemetry.previous
            sample = telemetry.feed(row)
            if 'fan_rpm' in row:
                session.stream_fan((row['fan_rpm'], row['fan_duty']))
            session.sample(row, previous, sample, groups, telemetry.discarded, session.play is not None)
            groups = {}
    with (folder / 'trace.csv').open(newline='', encoding='utf-8') as stream:
        for row in csv.DictReader(stream):
            recorder.append('trace', play=1, elapsed_us=int(row['elapsed_us']),
                            event=row['event'], value=int(row['value']))
    recorder.stop()
    return recorded, summary


class ReportTests(unittest.TestCase):
    def setUp(self):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        directory = TemporaryDirectory(dir=build)
        self.addCleanup(directory.cleanup)
        self.directory = directory.name

    def test_full_and_pre_erased_fixture_results(self):
        for name in ('full1', 'pre1'):
            with self.subTest(name=name):
                path, reference = fixture_journal(name, self.directory)
                data = load_report(path)
                play, update = data.summary
                self.assertEqual(play['frames'], reference['phases']['all']['frames'] + 1)
                self.assertAlmostEqual(play['fps'], reference['phases']['all']['fps'], delta=.02)
                self.assertEqual(update['data_kb_s'], reference['transfer']['result']['data_kb_s'])
                self.assertEqual(update['longest_write_ms'], reference['transfer']['result']['max_write_us'] / 1000)
                phases = {p['phase']: p for p in data.phases}
                self.assertEqual(list(phases), ['before_transfer', *(['erase'] if name == 'full1' else []),
                                                 'write', 'after_transfer'])
                write = reference['phases']['write_after_erase' if name == 'full1' else 'transfer']
                self.assertAlmostEqual(phases['write']['fps'], write['fps'], delta=.02)
                self.assertAlmostEqual(phases['write']['gap_p99_ms'], write['gap_p99_ms'], delta=.1)
                self.assertEqual(phases['write']['late'], write['late'])
                self.assertEqual(phases['write']['still_s'], 0)
                if name == 'full1':
                    self.assertAlmostEqual(phases['erase']['still_s'], 17.0, places=1)
                    self.assertAlmostEqual(play['gap_max_ms'], reference['phases']['all']['gap_max_ms'], places=1)
                    self.assertIn('held the picture for 17.0 s during the erase', data.sentences[0])
                else:
                    self.assertEqual(play['still_s'], 0)
                    self.assertIn('had 0.0 s of still picture', data.sentences[0])
                output = build_report(path).html.read_text(encoding='utf-8')
                self.assertIn('<svg', output)
                self.assertIn(data.sentences[0], output)
                for value in ('http://', 'https://', 'Private Test Network', 'test-password', '10.100.102.41'):
                    self.assertNotIn(value, output)

    def test_gap1_timestamps_capped_and_explicit_erase_events(self):
        def event(name, at, **values):
            return dict(type='event', event=name, time_s=at, clock='', **values)

        def trace(at, name, value, **extra):
            return dict(type='trace', play=1, elapsed_us=at, event=name, value=value, time_s=21, **extra)

        data = analyze([
            event('play_start', 1, play=1, kind='highlight', clip='v_real', source='psram'),
            event('update_start', 1.5, update=1, kind='install', file='sample.siv'),
            event('update_result', 20, update=1, values={'ms_start': 0}, detail='ok'),
            event('play_result', 21, play=1, values={'held_ms': 17000, 'gap_us_max': 17_000_000}),
            trace(0, 'frame_done', 0), trace(800_000, 'erase_start', 0), trace(700_000, 'frame_done', 700_000),
            trace(17_700_000, 'late_frame', 1), trace(17_700_000, 'frame_done', 0xffffff),
            trace(17_700_000, 'erase_end', 16900), trace(17_734_000, 'frame_done', 34_000),
            trace(19_100_000, 'frame_done', 1_366_000),
        ])
        capped = [f for f in data.frames if f['capped']]
        self.assertEqual(len(capped), 1)
        self.assertEqual((capped[0]['gap_ms'], capped[0]['late'], capped[0]['phase']), (17000, 1, 'erase'))
        self.assertEqual(data.summary[0]['still_s'], 17)
        self.assertAlmostEqual(next(p['duration_s'] for p in data.phases if p['phase'] == 'erase'), 16.9)

    def test_missing_or_locked_workbook_still_writes_html_and_preserves_journal(self):
        recorder = Recorder(self.directory)
        path = recorder.start({'trace_supported': False, 'task_stream': False})
        recorder.stop()
        original = (path / JOURNAL).read_bytes()
        with patch.dict(sys.modules, {'xlsxwriter': None, 'tools.demo_gui.report_xlsx': None}):
            self.assertEqual(main([str(path)]), 0)
        html = (path / 'report.html').read_text(encoding='utf-8')
        self.assertIn('This firmware does not report a board trace.', html)
        self.assertIn('This firmware has no per-task stream.', html)
        self.assertNotIn('Frame gaps · play', html)
        self.assertEqual((path / JOURNAL).read_bytes(), original)
        from types import SimpleNamespace
        with patch.dict(sys.modules, {'tools.demo_gui.report_xlsx': SimpleNamespace(render_xlsx=lambda _: b'xlsx')}):
            replace = Path.replace

            def locked(scratch, dest):
                if dest.name == 'session.xlsx':
                    raise PermissionError('Excel holds the workbook open')
                return replace(scratch, dest)

            with patch.object(Path, 'replace', locked):
                result = build_report(path)
        self.assertTrue(result.html.is_file())
        self.assertIn('Excel holds the workbook open', result.workbook_error)
        self.assertFalse(list(path.glob('*.tmp')))
        self.assertEqual((path / JOURNAL).read_bytes(), original)

    @unittest.skipUnless(importlib.util.find_spec('xlsxwriter'), 'xlsxwriter unavailable in this Python')
    def test_native_workbook_sheets_numeric_cells_and_charts(self):
        path, _ = fixture_journal('full1', self.directory)
        result = build_report(path)
        self.assertIsNotNone(result.workbook, result.workbook_error)
        namespace = {'s': 'http://schemas.openxmlformats.org/spreadsheetml/2006/main'}
        with ZipFile(result.workbook) as archive:
            book = ET.fromstring(archive.read('xl/workbook.xml'))
            self.assertEqual([sheet.get('name') for sheet in book.findall('./s:sheets/s:sheet', namespace)],
                             ['Summary', 'Phases', 'Charts', 'Timeline', 'Frames', 'Events', 'Tasks', 'Session'])
            strings = ET.fromstring(archive.read('xl/sharedStrings.xml'))
            labels = [item.text for item in strings.findall('./s:si/s:t', namespace)]
            for index, label in enumerate(('Start (s)', 'Play (#)', 'Chart', 'time_s', 'Play (#)',
                                           'time_s', 'time_s', 'Fact'), 1):
                sheet = ET.fromstring(archive.read(f'xl/worksheets/sheet{index}.xml'))
                header = sheet.find('.//s:c[@r="A1"]/s:v', namespace)
                self.assertEqual(labels[int(header.text)], label)
                self.assertIsNotNone(sheet.find('.//s:pane[@state="frozen"]', namespace))
                self.assertIsNotNone(sheet.find('s:autoFilter', namespace))
            timeline = ET.fromstring(archive.read('xl/worksheets/sheet4.xml'))
            self.assertIsNone(timeline.find('.//s:c[@r="A2"]', namespace).get('t'))
            charts = [name for name in archive.namelist() if name.startswith('xl/charts/chart')]
            self.assertGreaterEqual(len(charts), 4)
            self.assertTrue(any(b'Frames!' in archive.read(name) for name in charts))


if __name__ == '__main__':
    unittest.main()
