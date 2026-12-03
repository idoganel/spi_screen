"""CSV session log: columns, empty cells, events, header, file handling. Synthetic data only, no Qt."""

import csv
from datetime import datetime
import io
import locale
from pathlib import Path
from queue import Empty, Queue
import sys
from tempfile import TemporaryDirectory
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from demo_gui.protocol import CpuWindow, TaskStream, Telemetry, line_kind, task_line, task_names_line
from demo_gui.recorder import Recorder, cell, columns, task_column
from demo_gui.replay import Replay
from demo_gui.session import SessionLog
from demo_gui.settings import Settings
from demo_gui.workers import BoardWorker

FIXTURE = ROOT / 'tests/fixtures/demo_gui/showcase.log'
TASKS = ('lvgl', 'media', 'IDLE')


class Clock:
    def __init__(self):
        self.now = 100.0

    def __call__(self):
        return self.now

    def wall(self):
        return datetime(2026, 12, 3, 9, 30, 5, 250000)


def read(path):
    """(# header lines, rows as dicts) the way pandas.read_csv(comment='#') sees the file."""
    text = Path(path).read_bytes().decode('utf-8-sig')
    lines = text.split('\r\n')
    header = [line for line in lines if line.startswith('# ')]
    body = '\r\n'.join(line for line in lines if not line.startswith('# '))
    return header, list(csv.DictReader(io.StringIO(body)))


class RecorderTests(unittest.TestCase):
    def setUp(self):
        self.directory = TemporaryDirectory(dir=ROOT / 'build' if (ROOT / 'build').is_dir() else None)
        self.clock = Clock()
        self.recorder = Recorder(Path(self.directory.name) / 'logs', self.clock, self.clock.wall)

    def tearDown(self):
        self.recorder.stop()
        self.directory.cleanup()

    def start(self, **meta):
        return self.recorder.start({'firmware': '0.3.0.0', **meta}, TASKS)

    def test_file_layout_header_bom_and_line_endings(self):
        path = self.start(bench_info='BENCH build=x', update_file='o1b2-2.siv')
        self.recorder.sample(dict(fps=30.0))
        self.recorder.stop()
        raw = path.read_bytes()
        self.assertTrue(raw.startswith(b'\xef\xbb\xbf'))
        self.assertNotIn(b'\n', raw.replace(b'\r\n', b''))
        self.assertEqual(path.name, 'session_2026-12-03_093005.csv')
        header, rows = read(path)
        self.assertEqual(header[0], '# started=2026-12-03T09:30:05')
        self.assertIn('# firmware=0.3.0.0', header)
        self.assertIn('# update_file=o1b2-2.siv', header)
        self.assertEqual(list(rows[0]), list(columns(TASKS)))
        for name in ('fps', 'dropped', 'underruns', 'cpu_ui_pct', 'cpu_task_lvgl_pct', 'cpu_task_idle_pct',
                     'fan_rpm', 'wifi_rssi_dbm', 'xfer_kb_s', 'ota_state', 'event'):
            self.assertIn(name, rows[0])

    def test_header_values_cannot_break_the_file(self):
        path = self.start(bench_info='a\r\nb=c')
        self.recorder.stop()
        header, rows = read(path)
        self.assertIn('# bench_info=a b=c', header)
        self.assertEqual(len(rows), 1)

    def test_missing_values_are_empty_cells_and_zero_stays_zero(self):
        path = self.start()
        self.recorder.sample(dict(dropped=0, underruns=0, fps=0.0))
        self.recorder.stop()
        row = read(path)[1][0]
        self.assertEqual((row['dropped'], row['underruns'], row['fps']), ('0', '0', '0.0'))
        for name in ('fan_rpm', 'wifi_rssi_dbm', 'cpu_total_pct', 'cpu_task_lvgl_pct', 'xfer_kb_s'):
            self.assertEqual(row[name], '', name)

    def test_decimal_point_ignores_the_locale(self):
        saved = locale.setlocale(locale.LC_NUMERIC)
        try:
            try:
                locale.setlocale(locale.LC_NUMERIC, 'German_Germany')
            except locale.Error:
                pass
            self.assertEqual(cell(29.9667), '29.967')
            self.assertEqual(cell(True), 1)
            self.assertEqual(cell(None), '')
        finally:
            locale.setlocale(locale.LC_NUMERIC, saved)

    def test_text_that_looks_like_a_formula_is_defused(self):
        self.assertEqual(cell('=1+1'), "'=1+1")
        self.assertEqual(cell('-52'), "'-52")
        # Numbers keep their sign: a negative RSSI is a number, not text.
        self.assertEqual(cell(-52), -52)

    def test_held_values_age_and_fresh_ones_reset(self):
        path = self.start()
        self.recorder.hold('fan', fan_rpm=2450, fan_duty_pct=50)
        self.clock.now += 0.25
        self.recorder.sample(dict(fps=30.0))
        self.clock.now += 0.25
        self.recorder.sample(dict(fps=30.0))
        self.recorder.hold('fan', fan_rpm=2500, fan_duty_pct=50)
        self.clock.now += 0.25
        self.recorder.sample(dict(fps=30.0))
        self.recorder.stop()
        rows = read(path)[1]
        # Rows 0-2 are the samples, row 3 is record_stop. The reading is 250, then 500 ms old, then fresh again.
        self.assertEqual([row['fan_age_ms'] for row in rows[:3]], ['250', '500', '250'])
        self.assertEqual([row['fan_rpm'] for row in rows[:3]], ['2450', '2450', '2500'])
        self.assertEqual(rows[0]['t_s'], '0.25')

    def test_cleared_reading_is_empty_not_stale(self):
        path = self.start()
        self.recorder.hold('cpu', cpu_total_pct=40.0, **{task_column('lvgl'): 7.0})
        self.recorder.clear('cpu')
        self.recorder.sample(dict(fps=30.0))
        self.recorder.stop()
        row = read(path)[1][1]
        self.assertEqual((row['cpu_task_lvgl_pct'], row['cpu_age_ms']), ('', ''))

    def test_events_join_and_are_written_once(self):
        path = self.start()
        self.recorder.event('play_start')
        self.recorder.event('update_start')
        self.recorder.event('update_start')
        self.recorder.sample(dict(fps=30.0))
        self.recorder.sample(dict(fps=30.0))
        self.recorder.stop()
        rows = read(path)[1]
        self.assertEqual(rows[0]['event'], 'record_start|play_start|update_start')
        self.assertEqual((rows[1]['event'], rows[2]['event']), ('', 'record_stop'))

    def test_a_task_that_shows_up_late_is_an_event_not_a_column(self):
        path = self.start()
        self.recorder.hold('cpu', **{task_column('lvgl'): 5.0, task_column('newcomer'): 9.0})
        self.recorder.sample(dict(fps=30.0))
        self.recorder.stop()
        header, rows = read(path)
        self.assertNotIn('cpu_task_newcomer_pct', rows[0])
        self.assertEqual(rows[1]['cpu_task_lvgl_pct'], '5.0')
        self.assertIn('new_task:newcomer', rows[0]['event'] + rows[1]['event'])

    def test_counter_reset_row_has_empty_deltas(self):
        path = self.start()
        self.recorder.gap(dict(board_t_ms=100, dropped_total_board=0))
        self.recorder.sample(dict(dropped=0, underruns=0))
        self.recorder.stop()
        rows = read(path)[1]
        self.assertEqual((rows[0]['event'], rows[0]['dropped'], rows[0]['dropped_total_board']),
                         ('record_start|counters_reset', '', '0'))
        self.assertEqual((rows[1]['event'], rows[1]['dropped']), ('', '0'))

    def test_names_never_collide_and_never_overwrite(self):
        first = self.start()
        self.recorder.stop()
        second = self.start()
        self.recorder.stop()
        self.assertEqual(second.name, 'session_2026-12-03_093005_2.csv')
        self.assertTrue(first.is_file() and second.is_file())

    def test_stop_twice_and_samples_after_stop_are_ignored(self):
        path = self.start()
        self.assertEqual(self.recorder.stop(), (path, 1))
        self.assertIsNone(self.recorder.stop())
        self.recorder.sample(dict(fps=1.0))
        self.recorder.event('x')
        self.recorder.mark('y')
        self.assertEqual(len(read(path)[1]), 1)

    def test_a_write_error_stops_the_log_without_raising(self):
        self.start()

        class Broken:
            def write(self, _):
                raise OSError('disk full')

            def flush(self):
                raise OSError('disk full')

            def close(self):
                pass

        self.recorder.file.close()
        self.recorder.file = Broken()
        self.recorder.writer = csv.writer(Broken())
        self.recorder.sample(dict(fps=30.0))
        self.assertFalse(self.recorder.active)
        self.assertIsNone(self.recorder.stop())
        self.assertEqual(self.recorder.take_error(), 'disk full')

    def test_an_unwritable_folder_is_reported_by_start(self):
        blocker = Path(self.directory.name) / 'file'
        blocker.write_text('x')
        with self.assertRaises(OSError):
            Recorder(blocker / 'logs', self.clock, self.clock.wall).start({}, TASKS)


class SessionTests(unittest.TestCase):
    def setUp(self):
        self.directory = TemporaryDirectory(dir=ROOT / 'build' if (ROOT / 'build').is_dir() else None)
        self.clock = Clock()
        self.recorder = Recorder(Path(self.directory.name), self.clock, self.clock.wall)
        self.stopped = False
        self.session = SessionLog(self.recorder, lambda: self.stopped)
        self.session.observe('connection', dict(board=True, version='0.3.0.0', ota_mode='install',
                             ota=dict(running_slot=2, trial=True, slots=[dict(slot=2, version='0.3.0.0')])))
        self.path = self.recorder.start({}, TASKS)
        self.session.begin()

    def tearDown(self):
        self.recorder.stop()
        self.directory.cleanup()

    def rows(self):
        self.recorder.stop()
        return read(self.path)[1]

    def test_context_is_known_from_the_first_row(self):
        self.recorder.sample(dict(fps=30.0))
        row = self.rows()[1]
        self.assertEqual((row['fw_version'], row['ota_mode'], row['ota_running_slot'], row['ota_trial'],
                          row['ota_state']), ('0.3.0.0', 'install', '2', '1', 'idle'))

    def test_idle_then_play_does_not_skew_the_idle_rows(self):
        telemetry = Telemetry()
        stream = [(1000, 0, 0, 0, 0, 800), (1250, 7, 0, 0, 0, 1000), (1500, 14, 0, 0, 0, 1200),
                  (1750, 14, 7, 1, 2, 1250), (2000, 14, 14, 3, 2, 1300)]
        for ms, frames, video, drops, gaps, idle in stream:
            row = dict(t=ms, frames=frames, video_frames=video, over50=drops, underruns=gaps, idle_ticks=idle,
                       i2s_running=0)
            sample = telemetry.feed(row)
            if sample:
                self.clock.now += 0.25
                self.recorder.sample(dict(playing=video > 0, dropped=sample.dropped, underruns=sample.underruns))
        rows = self.rows()[1:5]
        self.assertEqual([(r['dropped'], r['underruns']) for r in rows], [('0', '0'), ('0', '0'), ('1', '2'), ('2', '0')])

    def test_play_events_and_stop_event(self):
        self.session.observe('play', (True, True))
        self.recorder.sample(dict(fps=30.0))
        self.stopped = True
        self.session.observe('play', (False, True))
        self.recorder.sample(dict(fps=30.0))
        rows = self.rows()
        self.assertEqual((rows[1]['event'], rows[1]['play_kind']), ('play_start', 'highlight'))
        self.assertEqual((rows[2]['event'], rows[2]['play_kind']), ('play_stopped', ''))

    def test_update_progress_result_and_transfer_columns(self):
        self.session.observe('update_start', False)
        self.session.observe('progress', (1000, 4000, 148.5))
        self.recorder.sample(dict(fps=30.0))
        self.session.observe('progress', (4000, 4000, 150.0))
        self.recorder.sample(dict(fps=30.0))
        self.session.observe('result', dict(ok=True, kb_s=150))
        self.recorder.sample(dict(fps=30.0))
        rows = self.rows()
        self.assertEqual((rows[1]['xfer_kind'], rows[1]['xfer_sent_bytes'], rows[1]['ota_state']),
                         ('verify', '1000', 'downloading'))
        self.assertEqual((rows[2]['ota_state'], rows[2]['xfer_kb_s']), ('authenticating', '150.0'))
        self.assertEqual((rows[3]['event'], rows[3]['ota_state'], rows[3]['xfer_kind'], rows[3]['xfer_last_kb_s']),
                         ('update_result:ok', 'verified', '', '150'))

    def test_failed_update_names_the_reason(self):
        self.session.observe('update_start', False)
        self.session.observe('result', dict(ok=False, reason='tag'))
        self.recorder.sample(dict(fps=30.0))
        row = self.rows()[1]
        self.assertEqual((row['event'], row['ota_state']), ('update_start|update_result:tag', 'failed'))

    def test_disconnect_keeps_the_file_open_and_blanks_held_readings(self):
        self.session.observe('fan', (2450, 50))
        self.session.observe('connection', dict(board=False, ota={}))
        self.assertTrue(self.recorder.active)
        self.session.observe('connection', dict(board=True, version='0.3.0.0', ota={}))
        self.recorder.sample(dict(fps=30.0))
        rows = self.rows()
        self.assertEqual(rows[1]['event'], 'board_disconnected')
        self.assertEqual(rows[1]['fan_rpm'], '')
        self.assertEqual(rows[2]['event'], 'board_connected')

    def test_wifi_changes_are_events_and_the_reading_is_held(self):
        self.session.observe('net', dict(state='connected', ssid='Lab', rssi=-52, channel=6, uptime_ms=1000,
                                         session_bytes=0))
        self.session.observe('wifi_read', dict(state='connected', ssid='Lab', rssi=-52, channel=6, uptime_ms=1000))
        self.recorder.sample(dict(fps=30.0))
        self.session.observe('net', dict(state='lost', ssid='Lab', rssi=None, channel=None, uptime_ms=None,
                                         session_bytes=0))
        self.recorder.sample(dict(fps=30.0))
        rows = self.rows()
        self.assertEqual((rows[1]['wifi_rssi_dbm'], rows[1]['wifi_ssid']), ('-52', 'Lab'))
        self.assertIn('wifi_lost', rows[2]['event'])
        self.assertEqual(rows[2]['wifi_state'], 'lost')

    def test_a_bad_event_stops_the_log_instead_of_raising(self):
        self.session.observe('progress', 'not a tuple')
        self.assertFalse(self.recorder.active)
        self.assertIn('Log stopped', self.recorder.take_error())

    def test_wifi_columns_stay_empty_on_a_uart_only_board(self):
        self.recorder.sample(dict(fps=30.0))
        row = self.rows()[1]
        for name in ('wifi_state', 'wifi_rssi_dbm', 'wifi_channel', 'wifi_age_ms'):
            self.assertEqual(row[name], '', name)


class TaskLineTests(unittest.TestCase):
    NAMES = 'SYS TASKNAMES 1=lvgl 2=media 5=IDLE'
    LINE = 'SYS TASKS t=1500 1=13125 2=46812 5=110375'

    def test_parse_the_name_table_and_a_sample(self):
        self.assertEqual(task_names_line(self.NAMES), {1: 'lvgl', 2: 'media', 5: 'IDLE'})
        self.assertEqual(task_line(self.LINE), (1500, {1: 13125, 2: 46812, 5: 110375}))
        self.assertEqual((line_kind(self.NAMES), line_kind(self.LINE)), ('stream', 'stream'))

    def test_a_cut_or_damaged_line_is_ignored_whole(self):
        for line in ('SYS TASKS t=1500 1=13125 2=4681x', 'SYS TASKS t=1500', 'SYS TASKS t=x 1=5',
                     'SYS TASKS t=1500 1=5 1=6', 'SYS TASKS t=1500 a=5', 'SYS TASKS t=1500 1=',
                     'SYS TASKS t=1500 1=4294967296', 'SYS TASKS 1=5', 'SYS CPU task=lvgl'):
            with self.subTest(line=line):
                self.assertIsNone(task_line(line))
        for line in ('SYS TASKNAMES', 'SYS TASKNAMES 1=', 'SYS TASKNAMES x=lvgl', 'SYS TASKNAMES 1=a 1=b',
                     'SYS TASKNAMES 1'):
            with self.subTest(line=line):
                self.assertIsNone(task_names_line(line))

    def test_the_console_routes_both_lines_to_data_not_to_the_log_pane(self):
        from demo_gui.protocol import Console

        class Port:
            def __init__(self, data):
                self.data, self.baudrate = bytearray(data), 4000000

            def read(self, size):
                block, self.data = bytes(self.data[:size]), self.data[size:]
                return block

            def write(self, data):
                return len(data)

        eol = chr(13) + chr(10)
        wire = (self.NAMES + eol + self.LINE + eol + 'WIFI STATUS ok' + eol).encode('ascii')
        seen = []
        console = Console(Port(wire), lambda kind, value: seen.append((kind, value)), lambda: None)
        for _ in range(12):
            console.read()
        kinds = [kind for kind, _ in seen]
        self.assertEqual(kinds.count('tasknames'), 1)
        self.assertEqual(kinds.count('tasks'), 1)
        self.assertEqual([value for kind, value in seen if kind == 'log'], ['WIFI STATUS ok'])

    def stream(self, *lines):
        stream, window, loads = TaskStream(), CpuWindow(), []
        for line in lines:
            if line.startswith('SYS TASKNAMES'):
                stream.feed_names(task_names_line(line))
                continue
            reading = stream.feed(task_line(line))
            loads.append(None if reading is None else window.feed_runtime(*reading))
        return window, loads

    def test_load_between_two_samples_matches_the_sys_cpu_method(self):
        # 125 ticks per ms. lvgl 7 %, media 25 %, IDLE 68 % of 250 ms = 31250 ticks.
        window, loads = self.stream(
            self.NAMES, 'SYS TASKS t=1000 1=8750 2=31250 5=85000',
            'SYS TASKS t=1250 1=10937 2=39062 5=106250')
        self.assertIsNone(loads[0])
        self.assertEqual(window.length_ms, 250)
        self.assertAlmostEqual(window.tasks['media'], 25.0, places=1)
        self.assertAlmostEqual(window.tasks['lvgl'], 7.0, places=1)
        # The window is the sum of the tasks' run time, so the shares add up to 100 % to the tick.
        self.assertAlmostEqual(sum(window.tasks.values()), 100.0, places=6)

    def test_a_sample_before_its_names_is_held_back_and_the_table_catches_up(self):
        window, loads = self.stream('SYS TASKS t=1000 1=8750 2=31250 5=85000', self.NAMES,
                                    'SYS TASKS t=1250 1=10937 2=39062 5=106250',
                                    'SYS TASKS t=1500 1=13125 2=46875 5=127500')
        self.assertEqual(loads[0], None)
        self.assertIsNone(loads[1])      # first sample with names: nothing to subtract yet
        self.assertIsNotNone(loads[2])

    def test_the_32_bit_counter_wraps_without_a_glitch(self):
        top = 2 ** 32
        # lvgl ran 2500 of 31250 ticks and IDLE 28750; both counters pass 2**32 between the samples, so the
        # second line carries the wrapped values (1500 and 23750).
        window, loads = self.stream(
            'SYS TASKNAMES 1=lvgl 5=IDLE', f'SYS TASKS t=1000 1={top - 1000} 5={top - 5000}',
            'SYS TASKS t=1250 1=1500 5=23750')
        self.assertAlmostEqual(window.tasks['lvgl'], 8.0, places=6)
        self.assertAlmostEqual(window.tasks['IDLE'], 92.0, places=6)
        self.assertEqual(window.length_ms, 250)

    def test_a_reboot_drops_one_sample_not_the_whole_log(self):
        window, loads = self.stream(
            self.NAMES, 'SYS TASKS t=900000 1=800000 2=2000000 5=9000000',
            'SYS TASKS t=900250 1=802187 2=2007812 5=9021250',
            'SYS TASKS t=250 1=2187 2=7812 5=21250',          # the board restarted: its clock went backwards
            'SYS TASKS t=500 1=4375 2=15625 5=42500')
        self.assertIsNotNone(loads[1])
        self.assertIsNone(loads[2])
        self.assertIsNotNone(loads[3])
        self.assertAlmostEqual(sum(window.tasks.values()), 100.0, places=6)

    def test_an_id_that_gets_a_new_name_is_followed(self):
        stream = TaskStream()
        stream.feed_names({1: 'web'})
        self.assertEqual(list(stream.feed((1000, {1: 125}))[0]), [('web', 1)])
        stream.feed_names({1: 'siv'})
        self.assertEqual(list(stream.feed((1250, {1: 250}))[0]), [('siv', 1)])


class TaskLogWorkerTests(unittest.TestCase):
    """A CC35_SYS_TASKLOG=1 board: per-task CPU at the stream rate, and no 4 Hz SYS CPU polling."""

    def setUp(self):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        self.directory = TemporaryDirectory(dir=build)
        self.settings = Settings(log_dir=str(Path(self.directory.name).relative_to(ROOT)))
        self.replay = Replay(FIXTURE)
        self.replay.tasklog = True
        self.events = Queue()
        self.worker = BoardWorker(self.settings, lambda *event: self.events.put(event), self.replay)

    def tearDown(self):
        self.worker.close()
        if self.worker.ident is not None:
            self.worker.join(6)
        self.directory.cleanup()

    def test_rows_carry_the_stream_rate_cpu_reading_and_the_console_pane_stays_clean(self):
        self.worker.start()
        end = time.monotonic() + 9
        while not (self.worker.task_names and self.worker.tasklog_live()) and time.monotonic() < end:
            time.sleep(0.05)
        self.assertTrue(self.worker.tasklog_live())
        path = self.worker.start_recording()
        before = self.replay.commands.count('SYS CPU')
        time.sleep(2.4)
        self.worker.stop_recording()
        rows = [row for row in read(path)[1] if row['interval_ms']]
        self.assertGreaterEqual(len(rows), 6)
        fresh = [row for row in rows if row['cpu_task_media_pct']]
        self.assertGreaterEqual(len(fresh), 5)
        self.assertAlmostEqual(float(fresh[-1]['cpu_task_media_pct']), 25.0, places=1)
        # The stream line spells a task out in full where SYS CPU cuts it short: one spelling, one column,
        # and no new_task event for a name the board has always had.
        self.assertIn('cpu_task_tmr_svc_pct', rows[0])
        self.assertEqual(fresh[-1]['cpu_task_tmr_svc_pct'], '0.0')
        self.assertNotIn('new_task', '|'.join(row['event'] for row in read(path)[1]))
        self.assertLessEqual(abs(int(fresh[-1]['cpu_window_ms']) - 250), 20)
        # The age is the time since the line arrived, so well under one stream period.
        self.assertTrue(all(int(row['cpu_age_ms']) < 400 for row in fresh))
        # SYS CPU was not polled at 4 Hz: 2.4 s at the 1 Hz dashboard rate is at most a few reads.
        self.assertLessEqual(self.replay.commands.count('SYS CPU') - before, 4)
        logged = []
        while True:
            try:
                kind, value = self.events.get_nowait()
            except Empty:
                break
            if kind == 'log':
                logged.append(value)
        self.assertFalse([line for line in logged if 'SYS TASKS' in line])


class WorkerRecordingTests(unittest.TestCase):
    """The worker against the replay board: 4 Hz stream, per-task CPU, a highlight, and a clean file."""

    def setUp(self):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        self.directory = TemporaryDirectory(dir=build)
        self.settings = Settings(log_dir=str(Path(self.directory.name).relative_to(ROOT)))
        self.replay = Replay(FIXTURE)
        self.events = Queue()
        self.worker = BoardWorker(self.settings, lambda *event: self.events.put(event), self.replay)

    def tearDown(self):
        self.worker.close()
        if self.worker.ident is not None:
            self.worker.join(6)
        self.directory.cleanup()

    def until(self, kind, match=lambda value: True, timeout=9):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                key, value = self.events.get(timeout=0.1)
            except Empty:
                continue
            if key == kind and match(value):
                return value
        self.fail(f'Timed out waiting for {kind}')

    def start(self):
        self.worker.start()
        self.until('status', lambda status: status == 'Ready')
        end = time.monotonic() + 5
        while not self.worker.task_names and time.monotonic() < end:
            time.sleep(0.05)

    def test_idle_recording_runs_at_4_hz_with_per_task_cpu(self):
        self.start()
        path = self.worker.start_recording()
        time.sleep(3.2)
        done = self.worker.stop_recording()
        self.assertEqual(done[0], path)
        self.assertIn('SYS LOG 250', self.replay.commands)
        rows = read(path)[1]
        stream = [row for row in rows if row['interval_ms']]
        self.assertGreaterEqual(len(stream), 8)
        self.assertTrue(all(abs(int(row['interval_ms']) - 250) <= 20 for row in stream), [r['interval_ms'] for r in stream])
        self.assertTrue(all(row['playing'] == '0' for row in stream))
        self.assertEqual(stream[-1]['cpu_task_media_pct'], '25.0')
        self.assertEqual(rows[0]['event'], 'record_start')
        self.assertEqual(rows[-1]['event'], 'record_stop')
        # Back to the 2 Hz stream once the log is closed.
        end = time.monotonic() + 6
        while self.replay.commands[-1] != 'SYS LOG 500' and time.monotonic() < end:
            time.sleep(0.1)
        self.assertEqual(self.replay.commands[self.replay.commands.index('SYS LOG 250'):].count('SYS LOG 500'), 1)

    def test_a_highlight_is_logged_with_its_events(self):
        self.start()
        path = self.worker.start_recording()
        self.worker.submit('highlight', True)
        self.until('summary')
        self.until('play', lambda value: value == (False, True))
        done = self.worker.stop_recording()
        self.assertEqual(done[0], path)
        rows = read(path)[1]
        events = '|'.join(row['event'] for row in rows)
        for name in ('record_start', 'play_start', 'update_start', 'update_result:ok', 'play_end', 'record_stop'):
            self.assertIn(name, events)
        playing = [row for row in rows if row['playing'] == '1' and row['interval_ms']]
        self.assertTrue(playing)
        self.assertTrue(all(row['dropped'] != '' and row['cpu_task_media_pct'] == '' for row in playing))

    def test_recording_needs_a_connected_product_board(self):
        with self.assertRaises(Exception):
            self.worker.start_recording()


if __name__ == '__main__':
    unittest.main()
