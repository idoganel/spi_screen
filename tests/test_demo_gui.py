"""Synthetic-only coverage of console routing, telemetry and demo workflows."""

from pathlib import Path
from queue import Empty, Queue
import sys
from tempfile import TemporaryDirectory
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from demo_gui.protocol import Console, Telemetry, clip_info, cpu_groups, demos, fan_status, line_kind
from demo_gui.replay import Replay
from demo_gui.settings import Settings, load, validate
from demo_gui.workers import BoardWorker, Cancel


FIXTURE = ROOT / 'tests/fixtures/demo_gui/showcase.log'


class ProtocolTests(unittest.TestCase):
    def test_line_demux_and_fragmented_console(self):
        self.assertEqual(line_kind('SYS t=500'), 'stream')
        self.assertEqual(line_kind('SYS CPU task=media'), 'reply')
        self.assertEqual(line_kind('OTA DATA verify {}'), 'notice')
        self.assertEqual(line_kind('ASSET AV v_real frames=15'), 'reply')
        self.assertEqual(fan_status('FAN duty=50% rpm=2450'), (2450, 50))
        self.assertEqual(clip_info(['v_real type=VIDEO 240x240 fps=30/1 frames=150',
                                    'v_real_audio type=AUDIO 1x1'], 'v_real'), (5, True))
        self.assertEqual(demos({'lvgl_demos': 'widgets,stress'}), ('widgets', 'stress'))
        self.assertEqual(demos({'lvgl_demos': 0}), ())
        self.assertEqual(demos({}), ())

        class Port:
            def __init__(self):
                self.chunks = iter((b'> FAN STA', b'TUS\r\n',
                    b'partial echo SYS t=500 cpu_idle=60 fps=30 p95_ms=33 spi_pct=20 heap_min=500\r\n',
                    b'OTA DATA verify {}\r\nFAN duty=50% rpm=2450\r\n> '))

            def read(self, count):
                return next(self.chunks)

            def write(self, data):
                return len(data)

        events = []
        console = Console(Port(), lambda *event: events.append(event), lambda: None)
        _, replies = console.command('FAN STATUS', 'FAN duty=')
        self.assertEqual(replies, ['FAN duty=50% rpm=2450'])
        self.assertEqual([item[1]['t'] for item in events if item[0] == 'sys'], [500])
        self.assertNotIn(('log', 'FAN STATUS'), events)

    def test_delta_intervals_and_reset(self):
        telemetry = Telemetry()
        first = dict(t=1000, frames=5, video_frames=30, over50=2, underruns=1, idle_ticks=600)
        second = dict(t=1500, frames=5, video_frames=45, over50=3, underruns=3,
                      idle_ticks=895, i2s_running=1)
        self.assertIsNone(telemetry.feed(first))
        sample = telemetry.feed(second)
        self.assertEqual((sample.fps(True), sample.fps(False), sample.dropped, sample.underruns, sample.cpu),
                         (30, 0, 1, 2, 41))
        self.assertTrue(sample.audio)
        self.assertIsNone(telemetry.feed(first))
        telemetry.reset(zero=True)
        self.assertEqual(telemetry.feed(first).fps(True), 30)
        self.assertIsNone(telemetry.feed({'t': 0}))

    def test_cpu_groups(self):
        rows = ['SYS CPU task=lvgl id=1 pct=10.00 runtime_us=100000',
                'SYS CPU task=media id=2 pct=25.00 runtime_us=250000',
                'SYS CPU task=lcd_console id=3 pct=3.25 runtime_us=32500',
                'SYS CPU task=tcpip id=4 pct=4.00 runtime_us=40000',
                'SYS CPU task=ota id=5 pct=5.00 runtime_us=50000',
                'SYS CPU task=IDLE id=6 pct=50.00 runtime_us=500000',
                'SYS CPU task=sys_log id=7 pct=2.75 runtime_us=27500',
                'SYS CPU window_ms=1000']
        self.assertEqual(cpu_groups(rows), {'UI': 10, 'Video': 28.25, 'Wi-Fi': 4, 'Update': 5,
                                           'Idle': 50, 'Other': 2.75})

    def test_settings(self):
        defaults = validate({})
        self.assertEqual(defaults, Settings())
        self.assertEqual((defaults.port, defaults.rate, defaults.clip, defaults.loops), ('COM17', 250, 'v_real', 6))
        self.assertEqual(defaults.highlight_update.name, 'update 0.2')
        self.assertTrue(defaults.updates[1].tampered)
        self.assertEqual(validate({'port': 'com9'}).port, 'COM9')
        for settings in ({'port': 'COM0'}, {'clip': 'test\nSTOP'}, {'loops': True}, {'rate': -1},
                         {'pack': 'build/../secrets/never-open.bin'}, {'credentials': 'SeCrEtS/never-open.json'},
                         {'updates': []}, {'updates': [{'name': 'x', 'path': None}]}):
            with self.subTest(settings=settings), self.assertRaises(ValueError):
                validate(settings)

    def test_settings_first_run(self):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory:
            path = Path(directory) / 'demo_gui.json'
            self.assertEqual(load(path), Settings())
            self.assertTrue(path.is_file())
            self.assertEqual(load(path), Settings())


class ResetFallbackTests(unittest.TestCase):
    def test_uart_verdict_used_when_board_resets_connection(self):
        events = []
        worker = BoardWorker(Settings(), lambda *event: events.append(event))

        class Http:
            def update(self, ip, update, rate, progress, install, cancel):
                # Board rejects after a few chunks: verdict on the UART, TCP reset on the PC.
                worker.receive('log', 'OTA DATA verify {"ok":false,"reason":"tag","chunks":5}')
                raise ConnectionResetError(10054, 'forcibly closed')

        worker.http = Http()
        result = worker.transfer('192.0.2.1', Settings().updates[1], False, Cancel())
        self.assertEqual(result, {'ok': False, 'reason': 'tag', 'chunks': 5})

        class Silent:
            def update(self, *args):
                raise ConnectionResetError(10054, 'forcibly closed')

        worker.http = Silent()
        began = time.monotonic()
        self.assertEqual(worker.transfer('192.0.2.1', Settings().updates[0], False, Cancel()),
                         {'ok': False, 'reason': 'transfer_failed'})
        self.assertLess(time.monotonic() - began, 3)


class ReplayTests(unittest.TestCase):
    def setUp(self):
        self.replay = Replay(FIXTURE)
        self.events = Queue()
        self.worker = BoardWorker(Settings(), lambda *event: self.events.put(event), self.replay)

    def tearDown(self):
        self.worker.close()
        if self.worker.ident is not None:
            self.worker.join(6)
            self.assertFalse(self.worker.is_alive())

    def until(self, kind, match=lambda value: True, timeout=9):
        end = time.monotonic() + timeout
        seen = []
        while time.monotonic() < end:
            try:
                key, value = self.events.get(timeout=0.1)
            except Empty:
                continue
            if key == kind and match(value):
                return value
            if key in ('status', 'result', 'connection'):
                seen.append((key, value))
        self.fail(f'Timed out waiting for {kind}: {seen}')

    def start(self):
        self.worker.start()
        self.until('status', lambda status: status == 'Ready')

    def test_both_highlights_and_queued_fan(self):
        self.start()
        self.worker.submit('highlight', True)
        self.until('play', lambda value: value == (True, True))
        self.worker.fan(50)
        self.assertEqual(self.until('summary'), '150 KB/s · 30.0 fps · 0 dropped · audio OK')
        self.until('fan', lambda result: result == (2450, 50))
        self.worker.submit('highlight', False)
        self.assertEqual(self.until('summary'), '150 KB/s · 30.0 fps · 0 dropped · audio off')
        commands = self.replay.commands
        self.assertEqual(commands.count('HTTP pack'), 1)
        for play in ('ASSET PLAY v_real 6', 'ASSET PLAY v_real 6 noaudio'):
            start = commands.index(play)
            self.assertEqual(commands[start - 3:start], ['SYS RESET', 'SYS LOG 500', 'LV PAUSE'])
            self.assertEqual(commands[start + 1:start + 3], ['HTTP verify', 'LV RESUME'])
        self.assertLess(commands.index('LV RESUME'), commands.index('FAN 50'))

    def test_stop_during_verify_and_noaudio_rejection(self):
        self.replay.script['ASSET PLAY v_real 6 noaudio'] = [(0, 'ASSET ERROR invalid command')]
        self.start()
        self.worker.submit('highlight', True)
        self.until('update_start')
        self.worker.stop_transfer()
        self.assertEqual(self.until('result')['reason'], 'cancelled')
        self.until('status', lambda status: 'Highlight stopped' in status)
        self.worker.submit('highlight', False)
        self.until('connection', lambda data: not data['noaudio'])
        self.assertEqual(self.replay.commands.count('HTTP verify'), 1)
        self.assertEqual(self.replay.commands.count('LV RESUME'), 2)

    def test_lite_install_rollback_accept_and_rejoin(self):
        self.replay.lite = True
        self.start()
        self.worker.submit('verify', Settings().updates[1])
        self.assertEqual(self.until('result')['reason'], 'tag')
        for after in ('rollback', 'accept'):
            self.worker.submit('install', Settings().highlight_update)
            self.until('connection', lambda data: data['ota'].get('state') == 'staged')
            self.worker.submit('reboot')
            self.assertEqual(self.until('reboot', lambda status: status.startswith('Trial')), 'Trial 0.2.0.0')
            self.worker.submit(after)
            self.until('reboot', lambda status: status == 'Accepted' if after == 'accept'
                       else status.startswith('Rolled back'))
        commands = self.replay.commands
        self.assertEqual(commands.count('WIFI JOIN'), 5)
        for command in ('HTTP accept', 'HTTP reject'):
            self.assertEqual(commands[commands.index(command) + 1], 'HTTP reboot')


if __name__ == '__main__':
    unittest.main()
