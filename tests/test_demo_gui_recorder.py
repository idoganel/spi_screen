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

from demo_gui.protocol import (Console, Rejected, TaskSample, TaskStream, Telemetry, TransferProgress,
                               line_kind, task_line, task_names_line)
from demo_gui.recorder import Recorder, cell, columns, task_column
from demo_gui.replay import Replay
from demo_gui.session import SessionLog
from demo_gui.settings import Settings
from demo_gui.workers import BoardWorker
from telemetry_cost import CostBoard, check_image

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
        self.assertEqual([line.split('=', 1)[0] for line in header],
                         ['# panel', '# started', '# firmware', '# bench_info', '# clip',
                          '# update_file', '# rate_cap_kb_s', '# sample_rate_hz', '# baud'])
        self.assertEqual(header[1], '# started=2026-12-03T09:30:05')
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

    def test_task_column_collisions_sum_the_shares(self):
        self.session.observe('cpu_load', ({'UI': 17}, {'lvgl': 7, 'LVGL': 10}, 250))
        self.recorder.sample({})
        self.assertEqual(self.rows()[1]['cpu_task_lvgl_pct'], '17.0')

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
        self.session.observe('progress', TransferProgress(1000, 4000, 148.5, 4000, True))
        self.recorder.sample(dict(fps=30.0))
        self.session.observe('progress', TransferProgress(4000, 4000, 150.0, 4000, True))
        self.recorder.sample(dict(fps=30.0))
        self.session.observe('transfer_done', (150, False))
        self.session.observe('result', dict(ok=True, kb_s=150))
        self.recorder.sample(dict(fps=30.0))
        rows = self.rows()
        self.assertEqual((rows[1]['xfer_kind'], rows[1]['xfer_sent_bytes'], rows[1]['ota_state']),
                         ('verify', '1000', 'downloading'))
        self.assertEqual(rows[1]['xfer_pc_sent_bytes'], '4000')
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
        self.session.stream_fan((2450, 50))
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
    HEAD = 'SYS TASKS t=1500 dt=31250 susp_us=12 susp_max_us=20'
    LINE = HEAD + ' 1=6250 2=12500 5=12500'

    def test_parse_the_name_table_and_a_sample(self):
        self.assertEqual(task_names_line(self.NAMES), {1: 'lvgl', 2: 'media', 5: 'IDLE'})
        self.assertEqual(task_line(self.LINE), TaskSample(1500, 31250, 12, 20, {1: 6250, 2: 12500, 5: 12500}))
        self.assertEqual((line_kind(self.NAMES), line_kind(self.LINE)), ('stream', 'stream'))

    def test_a_cut_or_damaged_line_is_ignored_whole(self):
        for line in (self.HEAD + ' 1=12x', self.HEAD, self.HEAD + ' 1=5 1=6', self.HEAD + ' a=5',
                     self.HEAD + ' 1=', self.HEAD + ' 1=4294967296', self.LINE.replace('31250', '0'),
                     'SYS TASKS t=x 1=5', 'SYS TASKS t=1500 1=5', self.LINE + ' 7'):
            with self.subTest(line=line):
                self.assertIsNone(task_line(line))
        for line in ('SYS TASKNAMES', 'SYS TASKNAMES 1=', 'SYS TASKNAMES x=lvgl', 'SYS TASKNAMES 1=a 1=b',
                     'SYS TASKNAMES 1'):
            with self.subTest(line=line):
                self.assertIsNone(task_names_line(line))

    def test_echo_prefixed_task_lines_stay_out_of_command_replies(self):
        class Port:
            def __init__(self, data):
                self.data = data

            def read(self, size):
                block, self.data = self.data[:size], self.data[size:]
                return block

            def write(self, data):
                return len(data)

        wire = ('x' + self.NAMES + '\r\ny' + self.LINE + '\r\nWIFI STATUS ok\r\n').encode('ascii')
        seen = []
        console = Console(Port(wire), lambda kind, value: seen.append((kind, value)), lambda: None)
        _, replies = console.command('WIFI STATUS', 'WIFI STATUS ok')
        self.assertEqual(replies, ['WIFI STATUS ok'])
        self.assertEqual([kind for kind, _ in seen], ['log', 'tasknames', 'tasks', 'log'])

    def test_waits_for_names_and_uses_the_board_window(self):
        stream = TaskStream()
        self.assertIsNone(stream.feed(task_line(self.LINE)))
        groups, tasks, window = stream.feed_names(task_names_line(self.NAMES))
        self.assertEqual(window, 250)
        self.assertEqual(tasks, {'lvgl': 20, 'media': 40, 'IDLE': 40})
        self.assertEqual(groups['UI'], 20)
        self.assertEqual(groups['Video'], 40)
        self.assertIsNone(stream.feed_names(task_names_line(self.NAMES)))

    def test_new_and_deleted_tasks_use_the_full_interval(self):
        stream = TaskStream()
        stream.feed_names(task_names_line(self.NAMES))
        stream.feed(task_line(self.LINE))
        stream.feed_names({1: 'lvgl', 5: 'IDLE', 7: 'Tmr_Svc'})
        groups, tasks, window = stream.feed(task_line(self.HEAD + ' 5=18750 7=3125 1=3125'))
        self.assertEqual(window, 250)
        self.assertEqual(tasks, {'IDLE': 60, 'Tmr_Svc': 10, 'lvgl': 10})
        self.assertEqual(groups['Other'], 10)
        self.assertEqual(sum(groups.values()), 80)


class WorkerRecordingTests(unittest.TestCase):
    """The worker against the replay board, including a blocking highlight."""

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

    def start_log(self):
        self.worker.submit('record_start')
        path, _, note = self.until('record_started')
        return path, note

    def stop_log(self, path):
        self.worker.submit('record_stop')
        self.assertEqual(self.until('record_saved')[0], path)
        return read(path)[1]

    def test_late_attach_records_full_columns_without_console_polling(self):
        self.replay.initial_tasklog = True
        self.start()
        path, note = self.start_log()
        self.assertEqual(note, '')
        for _ in range(9):
            log = self.until('cpu')
        self.assertIn('Tmr_Svc', log[1])
        rows = self.stop_log(path)
        stream = [row for row in rows if row['cpu_task_lcd_console_pct'] and row['interval_ms']]
        self.assertGreaterEqual(len(stream), 8)
        self.assertTrue(all(abs(int(row['interval_ms']) - 250) <= 20 for row in stream))
        self.assertTrue(all(row['playing'] == '0' for row in stream))
        self.assertAlmostEqual(float(stream[-1]['cpu_task_lcd_console_pct']), 1.6, places=1)
        self.assertEqual(stream[-1]['cpu_task_tmr_svc_pct'], '0.0')
        self.assertEqual(float(stream[-1]['cpu_window_ms']), 250)
        self.assertEqual(rows[0]['event'], 'record_start')
        self.assertEqual(rows[-1]['event'], 'record_stop')
        end = time.monotonic() + 3
        while self.replay.commands.count('SYS LOG 500 tasks') < 2 and time.monotonic() < end:
            time.sleep(0.01)
        start = self.replay.commands.index('SYS LOG 250 tasks')
        self.replay.commands.index('SYS LOG 500 tasks', start)
        self.assertFalse({'SYS CPU', 'FAN STATUS'} & set(self.replay.commands))

    def test_a_highlight_is_logged_with_its_events(self):
        self.start()
        path, _ = self.start_log()
        self.worker.submit('highlight', True)
        self.until('summary')
        rows = self.stop_log(path)
        events = '|'.join(row['event'] for row in rows)
        for name in ('record_start', 'play_start', 'update_start', 'update_result:ok', 'play_end', 'record_stop'):
            self.assertIn(name, events)
        playing = [row for row in rows if row['playing'] == '1' and row['interval_ms']]
        self.assertTrue(playing)
        for row in playing:
            for key in ('dropped', 'cpu_task_lcd_console_pct', 'cpu_video_pct', 'fan_rpm', 'fan_duty_pct',
                        'telemetry_susp_us', 'telemetry_susp_max_us'):
                self.assertNotEqual(row[key], '', key)
        self.assertEqual(self.replay.commands.count('SYS LOG 250 tasks'), 2)
        downloading = [row for row in rows if row['ota_state'] == 'downloading' and row['xfer_kb_s']]
        self.assertTrue(downloading)
        for row in downloading:
            self.assertEqual(row['xfer_pc_sent_bytes'], row['xfer_total_bytes'])
            self.assertLess(int(row['xfer_sent_bytes']), int(row['xfer_pc_sent_bytes']))
            self.assertEqual(row['xfer_kb_s'], row['http_kb_s'])
        authenticating = [row for row in rows if row['ota_state'] == 'authenticating']
        self.assertTrue(authenticating)
        self.assertTrue(all(row['xfer_sent_bytes'] == row['xfer_total_bytes'] for row in authenticating))

    def test_a_deleted_task_leaves_empty_cells_and_a_new_task_is_an_event(self):
        self.start()
        path, _ = self.start_log()
        self.until('cpu', lambda value: 'lcd_console' in value[1])
        self.replay.tasks = {1: ('lvgl', 7), 5: ('IDLE', 65), 20: ('asset', 28)}
        self.until('cpu', lambda value: 'asset' in value[1])
        row = next(row for row in self.stop_log(path) if 'new_task:asset' in row['event'])
        self.assertEqual(row['cpu_task_lcd_console_pct'], '')
        self.assertNotIn('cpu_task_asset_pct', row)
        self.assertAlmostEqual(float(row['cpu_video_pct']), 28, places=1)

    def test_rejected_tasks_still_records_streams(self):
        self.replay.tasklog = False
        self.replay.spi_counters = False
        self.start()
        self.until('fan')
        self.until('cpu')
        self.assertEqual([command for command in self.replay.commands if command.startswith('SYS LOG ')],
                         ['SYS LOG 500 tasks', 'SYS LOG 500'])
        path, note = self.start_log()
        self.assertEqual(note, 'This firmware has no per-task stream')
        self.until('metrics')
        self.until('metrics')
        rows = self.stop_log(path)
        self.assertTrue(any(row['board_t_ms'] and row['fan_rpm'] for row in rows))
        self.assertTrue(all(row['cpu_video_pct'] == '' for row in rows))
        self.assertTrue(all(row['spi_kb_s'] == row['spi_busy_pct'] == '' for row in rows))
        self.assertIn('SYS LOG 250', self.replay.commands)
        self.assertNotIn('SYS LOG 250 tasks', self.replay.commands)

    def test_closing_worker_saves_the_open_file(self):
        self.start()
        path, _ = self.start_log()
        self.worker.close()
        self.assertEqual(self.until('record_saved')[0], path)
        self.assertEqual(read(path)[1][-1]['event'], 'record_stop')

    def test_every_stream_value_reaches_the_csv(self):
        recorder = self.worker.recorder
        path = recorder.start({}, ('lvgl',))
        self.worker.tasklog = True
        self.worker.receive('tasknames', {1: 'lvgl'})
        counters = dict(zip(('late', 'dropped', 'missed', 'spi_errors', 'over33', 'periods', 'http_bytes'),
                            (2, 3, 4, 5, 6, 7, 1250)))
        gauges = dict(spi_pct=18, spi_bps=53000, p50_us=263, p95_ms=12.5, p99_us=2578, max_us=23000,
                      video_p50_us=155, video_p95_us=577, video_p99_us=1343, video_max_us=3200,
                      decode_p50_us=135, decode_p95_us=215, decode_p99_us=354, decode_max_us=745,
                      min_ring=4, gap_us=29000)
        base = dict(t=1000, idle_ticks=800, frames=30, video_frames=5, over50=2, underruns=1,
                    spi_bytes=10000, spi_busy=250)
        self.worker.receive('sys', dict(base, **dict.fromkeys(counters, 2)))
        self.worker.receive('tasks', TaskSample(1499, 62500, 17, 35, {1: 15625}))
        self.worker.receive('sys', dict(t=1500, idle_ticks=1100, frames=40, video_frames=12,
                            over50=3, underruns=3, heap_min=97456, fan_rpm=2499, fan_duty=51, i2s_running=1,
                            spi_bytes=710000, spi_busy=17750,
                            **gauges, **{key: value + 2 for key, value in counters.items()}))
        self.worker.receive('sys', dict(base, **dict.fromkeys(counters, 1)))
        recorder.stop()
        _, row, reset, _ = read(path)[1]
        expected = dict(board_t_ms=1500, interval_ms=500, fps=20, frames=10, video_frames=7, dropped=1,
                        underruns=2, audio_running=1, dropped_total_board=3, underruns_total_board=3,
                        http_kb_s=2.5, spi_kb_s=1400, spi_busy_pct=28,
                        cpu_total_pct=40, cpu_ui_pct=25, cpu_window_ms=500, cpu_task_lvgl_pct=25,
                        fan_rpm_raw=2499, fan_rpm=2499, fan_duty_pct=51, heap_min=97456,
                        telemetry_susp_us=17, telemetry_susp_max_us=35,
                        **{'board_' + key: value for key, value in counters.items()},
                        **{key + '_since_reset': value for key, value in gauges.items()})
        for key, value in expected.items():
            self.assertEqual(float(row[key]), value, key)
        self.assertLessEqual(int(row['fan_age_ms']), 20)
        self.assertEqual(reset['event'], 'counters_reset')
        spi_columns = list(row).index('spi_kb_s')
        self.assertEqual(list(row)[spi_columns:spi_columns + 4],
                         ['spi_kb_s', 'spi_busy_pct', 'spi_pct_since_reset', 'spi_bps_since_reset'])
        for key in ('board_http_bytes', 'cpu_task_lvgl_pct', 'fan_rpm', 'telemetry_susp_us',
                    'spi_kb_s', 'spi_busy_pct'):
            self.assertEqual(reset[key], '', key)

    def test_recording_needs_a_connected_product_board(self):
        with self.assertRaises(Rejected):
            self.worker.start_recording()


class ReplayTaskLogTests(unittest.TestCase):
    def test_name_table_cadence_and_task_changes(self):
        replay = Replay(FIXTURE)
        port = replay.port()
        self.assertIsNone(port.next_stream)
        board = CostBoard(port)
        board.clear_samples()
        board.command('SYS LOG 250 tasks', 'SYS LOG OK')
        self.assertTrue(board.read().startswith('SYS TASKNAMES '))
        for _ in range(19):
            self.assertTrue(port.stream().startswith('SYS TASKS '))
        self.assertTrue(port.stream().startswith('SYS TASKNAMES '))
        replay.tasks = {6: ('Tmr_Svc', 1), 5: ('IDLE', 99)}
        self.assertTrue(port.stream().startswith('SYS TASKNAMES 6=Tmr_Svc 5=IDLE\r\n'))

    def test_benchmark_refuses_lite_and_4_mb_images(self):
        for lite in (False, True):
            replay = Replay(FIXTURE)
            replay.lite, replay.bench = lite, 'verify'
            board = CostBoard(replay.port())
            board.clear_samples()
            with self.subTest(lite=lite), self.assertRaisesRegex(ValueError, 'Requires a 16 MB product'):
                check_image(board)
            self.assertEqual(replay.commands, ['BENCH INFO'])


if __name__ == '__main__':
    unittest.main()
