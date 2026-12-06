"""Journal durability and worker recording against the replay board."""

import base64
from datetime import datetime
import importlib.util
from pathlib import Path
from queue import Empty, Queue
import sys
from tempfile import TemporaryDirectory
import time
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from demo_gui.analysis import load_report
from demo_gui.protocol import Console, TaskSample, TaskStream, line_kind, task_line, task_names_line
from demo_gui.recorder import JOURNAL, Recorder, read_journal
from demo_gui.replay import Replay
from demo_gui.settings import Settings
from demo_gui.workers import BoardWorker
from telemetry_cost import CostBoard, check_image

FIXTURE = ROOT / 'tests/fixtures/demo_gui/showcase.log'


class RecorderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        (ROOT / 'build').mkdir(exist_ok=True)

    def test_exclusive_folders_flushed_entries_and_wall_clock(self):
        with TemporaryDirectory(dir=ROOT / 'build') as directory:
            wall = lambda: datetime(2026, 12, 5, 9, 30, 5)
            recorder = Recorder(directory, clock=lambda: 100, now=wall)
            first = recorder.start({'firmware': '0.5.0.3', 'wifi_ssid': 'private'})
            self.assertEqual(first.name, 'session_2026-12-05_093005')
            recorder.event('counters_reset')
            recorder.event('update_result', values={'ok': True, 'ms_total': 1220, 'nested': {'password': 'private'}})
            entries = list(read_journal(first))
            self.assertEqual([r.get('event') for r in entries], [None, 'record_start', 'counters_reset', 'update_result'])
            self.assertEqual(entries[-1]['values'], {'ok': True, 'ms_total': 1220, 'nested': {}})
            self.assertEqual(entries[-1]['time_s'], 0)
            self.assertNotIn('private', (first / JOURNAL).read_text(encoding='utf-8'))
            self.assertEqual(recorder.stop(), first)
            self.assertIsNone(recorder.stop())
            second = recorder.start({})
            self.assertEqual(second.name, first.name + '_2')
            recorder.stop()
            self.assertEqual(list(read_journal(first))[-2]['event'], 'record_stop')

    def test_read_ignores_last_partial_line(self):
        with TemporaryDirectory(dir=ROOT / 'build') as directory:
            recorder = Recorder(directory)
            path = recorder.start({})
            recorder.stop()
            with (path / JOURNAL).open('ab') as file:
                file.write(b'{"type":"trace",')
            self.assertEqual(len(list(read_journal(path))), 4)
            with (path / JOURNAL).open('ab') as file:
                file.write(b'\n')
            with self.assertRaisesRegex(ValueError, 'Invalid journal line 5'):
                list(read_journal(path))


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
    def setUp(self):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        self.directory = TemporaryDirectory(dir=build)
        self.replay = Replay(FIXTURE)
        self.events = Queue()
        settings = Settings(log_dir=str(Path(self.directory.name).relative_to(ROOT)))
        self.worker = BoardWorker(settings, lambda *event: self.events.put(event), self.replay)

    def tearDown(self):
        self.worker.close()
        if self.worker.ident is not None:
            self.worker.join(8)
        self.directory.cleanup()

    def until(self, kind, match=lambda value: True, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                key, value = self.events.get(timeout=0.1)
            except Empty:
                continue
            if key == kind and match(value):
                return value
        self.fail(f'Timed out waiting for {kind}')

    def start_log(self):
        self.worker.start()
        self.until('status', lambda status: status == 'Ready')
        self.worker.submit('record_start')
        return self.until('record_started')

    def stop_log(self, path):
        self.worker.submit('record_stop')
        self.assertEqual(self.until('record_building'), path)
        output = self.until('record_saved')
        self.assertEqual(output.folder, path)
        self.assertTrue(output.html.is_file())
        self.assertTrue((path / JOURNAL).is_file())
        if importlib.util.find_spec('xlsxwriter'):
            self.assertTrue(output.workbook.is_file())
        else:
            self.assertIn('xlsxwriter', output.workbook_error)
        return load_report(path)

    def test_replay_records_a_highlight_with_trace_and_full_results(self):
        replay = self.replay
        replay.loaded = True
        replay.script['BENCH INFO'] = [(0, replay.script['BENCH INFO'][0][1] + ' trace=1')]
        for action in ('RESET', 'OFF', 'ON'):
            replay.script['TRACE ' + action] = [(0, 'TRACE OK')]
        # Two frame records in the real decoder's wire format: 0 µs, then 10 µs.
        block = bytes((0, 0, 10, 80))
        data = base64.b64encode(block).decode()
        replay.script['TRACE DUMP'] = [(0, 'TRACE BEGIN us=32768 written=2 retained=2'),
                                       (0, f'TRACE DATA 0 {zlib.crc32(block):08x} {data}'), (0, 'TRACE END')]
        path, _, _ = self.start_log()
        self.worker.submit('highlight', True)
        self.until('metrics', lambda result: result[1])
        replay.tasks[64] = ('Task-With-a-Long_Name', 0.5)
        self.until('status', lambda value: value.startswith('Highlight complete.'))
        report = self.stop_log(path)
        names = [row['event'] for row in report.events]
        for name in ('record_start', 'play_start', 'play_result', 'play_end', 'update_start',
                     'update_result', 'record_stop'):
            self.assertEqual(names.count(name), 1)
        self.assertEqual(report.frames[-1]['gap_ms'], 0.01)
        self.assertEqual(report.summary[0]['frames'], 97)
        result = next(item for item in report.events if item['event'] == 'update_result')
        self.assertEqual(result['values']['kb_s'], 150)
        self.assertIn('Task-With-a-Long_Name', {name for entry in report.tasks for name in entry['values']})
        self.assertEqual(replay.commands[replay.commands.index('ASSET PLAY v_real 6') - 2:
                                         replay.commands.index('ASSET PLAY v_real 6')],
                         ['TRACE RESET', 'TRACE ON'])
        self.assertLess(replay.commands.index('ASSET PLAY v_real 6'), replay.commands.index('TRACE OFF'))
        self.assertLess(replay.commands.index('TRACE OFF'), replay.commands.index('TRACE DUMP'))
        self.assertNotIn(replay.networks[0].ssid, (path / JOURNAL).read_text(encoding='utf-8'))

    def test_old_firmware_preserves_the_play_sequence_and_blanks_missing_fields(self):
        self.replay.tasklog = self.replay.spi_counters = self.replay.http_counters = False
        self.replay.loaded = True
        path, _, note = self.start_log()
        self.assertIn('no per-task stream', note)
        self.worker.submit('video')
        self.until('status', lambda value: value == 'Video complete.')
        report = self.stop_log(path)
        self.assertFalse(any(command.startswith('TRACE') for command in self.replay.commands))
        self.assertFalse(report.tasks)
        self.assertFalse(report.frames)
        self.assertEqual([row['phase'] for row in report.phases], ['play'])
        self.assertTrue(any(row.get('fps') for row in report.timeline))
        for key in ('frame_gap_max_ms', 'video_age_ms', 'erase_ms', 'spi_kb_s', 'receive_kb_s'):
            self.assertTrue(all(row.get(key) is None for row in report.timeline), key)

    def test_ui_state_is_polled_held_and_reaches_the_timeline(self):
        path, _, _ = self.start_log()
        self.worker.submit('fan_screen')
        self.until('busy', lambda busy: busy is False)
        # Let at least one poll and some stream samples pass before stopping.
        time.sleep(1.2)
        report = self.stop_log(path)
        self.assertIn('LV STATS', self.replay.commands)
        entries = list(read_journal(path))
        ui = [entry for entry in entries if entry['type'] == 'ui']
        self.assertTrue(ui)
        self.assertEqual(ui[0]['values']['ui_scene'], 'fan')
        self.assertEqual(ui[0]['values']['ui_demo'], 'live')
        held = [row for row in report.timeline if row.get('ui_scene')]
        self.assertTrue(held)
        self.assertEqual(held[0]['ui_scene'], 'fan')
        self.assertIsNotNone(held[0]['ui_age_ms'])

    def test_panel_actions_are_journaled_without_raw_arguments(self):
        path, _, _ = self.start_log()
        self.worker.submit('raw', 'LV STATS')
        self.worker.submit('raw', 'WIFI JOIN WPA2 6162 6364')
        # A raw command emits no `busy` event, so wait for the replay to have seen both.
        end = time.monotonic() + 10
        while time.monotonic() < end and 'WIFI JOIN' not in self.replay.commands[-3:]:
            time.sleep(0.05)
        self.assertIn('WIFI JOIN', self.replay.commands)
        report = self.stop_log(path)
        actions = [row['detail'] for row in report.events if row['event'] == 'panel_action']
        self.assertEqual(actions, ['raw LV', 'raw WIFI'])
        self.assertNotIn('6162', (path / JOURNAL).read_text(encoding='utf-8'))

    def test_ui_polling_is_off_without_a_recording(self):
        self.worker.start()
        self.until('status', lambda status: status == 'Ready')
        time.sleep(0.8)
        self.assertNotIn('LV STATS', self.replay.commands)

    def test_closing_worker_finishes_the_report(self):
        path, _, _ = self.start_log()
        self.worker.close()
        self.worker.join(8)
        self.assertFalse(self.worker.is_alive())
        self.assertTrue((path / 'report.html').is_file())
        self.assertEqual(list(read_journal(path))[-2]['event'], 'record_stop')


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
