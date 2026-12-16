"""Synthetic-only coverage of console routing, telemetry and demo workflows."""

from pathlib import Path
from queue import Empty, Queue
import sys
from tempfile import TemporaryDirectory
from threading import Event
import time
import unittest
from unittest.mock import DEFAULT, Mock, call, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from demo_gui.protocol import (Console, CpuWindow, Rejected, RpmFilter, Telemetry, ThreadRanks, clip_info, cpu_group_of,
                               cpu_groups, demos, fan_status, line_kind, update_version, wifi_status)
from demo_gui.replay import Replay
from demo_gui.settings import Settings, load, validate
from demo_gui.workers import BoardWorker, Cancel
import siv_pack
from wifi import Network


FIXTURE = ROOT / 'tests/fixtures/demo_gui/showcase.log'


def write_siv(path, version):
    """A container that passes siv_pack.parse: the header and one all-zero chunk. Nothing decrypts it."""
    path.write_bytes(siv_pack.make_header(100, 4096, version, bytes(16)) + bytes(16 + 100))


class ProtocolTests(unittest.TestCase):
    def test_line_demux_and_fragmented_console(self):
        self.assertEqual(line_kind('SYS t=500'), 'stream')
        self.assertEqual(line_kind('SYS CPU task=media'), 'reply')
        self.assertEqual(line_kind('OTA DATA verify {}'), 'notice')
        self.assertEqual(line_kind('ASSET AV v_real frames=15'), 'reply')
        self.assertEqual(fan_status('FAN duty=50% rpm=2450'), (2450, 50))
        self.assertEqual(clip_info(['v_real type=VIDEO 240x240 fps=30/1 frames=150',
                                    'v_real_audio type=AUDIO 44100x2'], 'v_real'), (5, (44100, 2)))
        self.assertEqual(demos({'lvgl_demos': 'widgets,stress'}), ('widgets', 'stress'))
        self.assertEqual(demos({'lvgl_demos': 0}), ())
        self.assertEqual(demos({}), ())

        class Port:
            def __init__(self):
                self.chunks = iter((b'> FAN STA', b'TUS\r\n',
                    b'partial echo SYS t=500 cpu_idle=60 fps=30 p95_ms=33 spi_pct=20 heap_min=500 '
                    b'spi_bytes=4294967295 spi_busy=62500\r\n',
                    b'OTA DATA verify {}\r\nFAN duty=50% rpm=2450\r\n> '))

            def read(self, count):
                return next(self.chunks)

            def write(self, data):
                return len(data)

        events = []
        console = Console(Port(), lambda *event: events.append(event), lambda: None)
        _, replies = console.command('FAN STATUS', 'FAN duty=')
        self.assertEqual(replies, ['FAN duty=50% rpm=2450'])
        row, = (data for kind, data in events if kind == 'sys')
        self.assertEqual((row['t'], row['spi_bytes'], row['spi_busy']), (500, 4294967295, 62500))
        self.assertNotIn(('log', 'FAN STATUS'), events)
        self.assertTrue(any(kind == 'stream_line' and data.startswith('SYS t=') for kind, data in events))
        self.assertFalse(any(kind == 'log' and data.startswith('SYS t=') for kind, data in events))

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

    def test_spi_interval_wrap_reset_and_legacy_rows(self):
        telemetry = Telemetry()
        base = dict(frames=0, video_frames=0, over50=0, underruns=0, idle_ticks=0)
        self.assertIsNone(telemetry.feed(dict(base, t=1000, spi_bytes=2**32 - 100, spi_busy=2**32 - 200,
                                             http_bytes=2**32 - 1000)))
        sample = telemetry.feed(dict(base, t=1500, spi_bytes=699900, spi_busy=17300, http_bytes=74000))
        self.assertEqual((sample.spi_kb_s / 1000, sample.spi_busy_pct), (1.4, 28))
        self.assertEqual(sample.http_kb_s, 150)
        # The timestamp alone marks a reset, even if the new raw values exceed the old ones.
        reset = dict(base, t=250, spi_bytes=700000, spi_busy=17500, http_bytes=90000)
        self.assertIsNone(telemetry.feed(reset))
        self.assertTrue(telemetry.discarded)
        sample = telemetry.feed(dict(reset, t=750, spi_bytes=1400000, spi_busy=35000, http_bytes=90000))
        self.assertEqual((sample.spi_kb_s, sample.spi_busy_pct), (1400, 28))
        self.assertEqual(sample.http_kb_s, 0)
        legacy = telemetry.feed(dict(base, t=1250))
        self.assertIsNone(legacy.spi_kb_s)
        self.assertIsNone(legacy.spi_busy_pct)
        self.assertIsNone(legacy.http_kb_s)

    def test_threads_refresh_values_without_changing_order_for_five_seconds(self):
        ranks = ThreadRanks()
        tasks = {'IDLE': 60, **{f'task{i}': 10 - i for i in range(10)}}
        rows, other = ranks.feed(tasks, 500)
        order = [f'task{i}' for i in range(8)]
        self.assertEqual([name for name, _ in rows], order)
        self.assertEqual(other, 3)
        tasks.update(task0=1, task9=40)
        for _ in range(9):
            rows, other = ranks.feed(tasks, 500)
            self.assertEqual([name for name, _ in rows], order)
            self.assertEqual(rows[0], ('task0', 1))
            self.assertEqual(other, 42)
        rows, _ = ranks.feed(tasks, 500)
        self.assertEqual(len(rows), 8)
        self.assertEqual(rows[0], ('task9', 40))

    def test_wifi_status_rpm_filter_and_update_version(self):
        up = wifi_status('WIFI UP ip=10.1.2.3 rssi=-52 channel=6 uptime_ms=1000 heap_free=1 reason=0')
        self.assertEqual(up, dict(up=True, ip='10.1.2.3', rssi=-52, channel=6, uptime_ms=1000))
        down = wifi_status('WIFI DOWN ip=0.0.0.0 rssi=0 channel=0 uptime_ms=0 reason=2')
        self.assertEqual(down, dict(up=False, ip='', rssi=None, channel=None, uptime_ms=None))
        self.assertEqual(wifi_status('WIFI LOST reason=2'), {})
        # A 2x outlier in any position of a window of three never reaches the chart (the first sample cannot be judged).
        median = RpmFilter()
        self.assertEqual([median.push(rpm) for rpm in (3037, 6065, 3037, 3040, 6080, 3040, 3041)],
                         [3037, 3037, 3037, 3040, 3040, 3040, 3041])
        median.clear()
        self.assertEqual(median.push(1000), 1000)
        # A real step shows up one sample later.
        self.assertEqual([median.push(rpm) for rpm in (4900, 4900, 4900)], [1000, 4900, 4900])
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory:
            good, bad = Path(directory) / 'good.siv', Path(directory) / 'bad.siv'
            write_siv(good, (0, 4, 0, 7))
            bad.write_bytes(b'not a container')
            self.assertEqual(update_version(good), '0.4.0.7')
            self.assertEqual(update_version(bad), '')
            self.assertEqual(update_version(Path(directory) / 'missing.siv'), '')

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

    def test_cpu_group_names_from_the_board(self):
        # Task names printed by SYS CPU on the 16 MB product, 2026-11-29 (tcpip_threa is truncated by FreeRTOS).
        expected = {'lvgl': 'UI', 'lcd_console': 'Video', 'tcpip_threa': 'Wi-Fi', 'wifi': 'Wi-Fi',
                    'transport': 'Wi-Fi', 'cme': 'Wi-Fi', 'eventThread': 'Wi-Fi', 'http': 'Wi-Fi',
                    'http_accept': 'Wi-Fi', 'IDLE': 'Idle', 'siv': 'Update', 'sys_log': 'Other',
                    'input': 'Other', 'Tmr Svc': 'Other'}
        for name, group in expected.items():
            with self.subTest(task=name):
                self.assertEqual(cpu_group_of(name), group)

    @staticmethod
    def cpu_reading(window_ms, **runtime_us):
        rows = [f'SYS CPU task={name} id={i} pct=0.00 runtime_us={us}' for i, (name, us) in enumerate(runtime_us.items(), 1)]
        return rows + [f'SYS CPU window_ms={window_ms} other_pct=unavailable unaccounted_us=0']

    def test_cpu_window_shows_a_burst_the_average_hides(self):
        window = CpuWindow()
        # 10 minutes of uptime at about 1% http, then 1 s in which http runs 40% of the time.
        self.assertIsNone(window.feed(self.cpu_reading(600000, lvgl=180_000_000, IDLE=390_000_000, http=6_000_000)))
        totals, tasks, elapsed = window.feed(
            self.cpu_reading(601000, lvgl=180_300_000, IDLE=390_300_000, http=6_400_000))
        self.assertAlmostEqual(totals['Wi-Fi'], 40.0)
        self.assertAlmostEqual(totals['UI'], 30.0)
        self.assertAlmostEqual(totals['Idle'], 30.0)
        self.assertEqual((tasks['http'], elapsed), (40.0, 1000))
        # The cumulative view of the same second (6.4 s of http in 601 s) is about 1%.
        cumulative = cpu_groups(['SYS CPU task=http id=1 pct=1.06 runtime_us=6400000'])
        self.assertLess(cumulative['Wi-Fi'], 2)

    def test_cpu_window_ignores_a_board_reset(self):
        window = CpuWindow()
        window.feed(self.cpu_reading(600000, lvgl=180_000_000))
        self.assertIsNone(window.feed(self.cpu_reading(2000, lvgl=600_000)))  # window restarted
        self.assertIsNone(window.feed(self.cpu_reading(1000, lvgl=900_000)))  # window shrank
        totals, _, _ = window.feed(self.cpu_reading(2000, lvgl=1_200_000))
        self.assertAlmostEqual(totals['UI'], 30.0)
        window.reset()
        self.assertIsNone(window.feed(self.cpu_reading(3000, lvgl=1_500_000)))

    def test_settings(self):
        defaults = validate({})
        self.assertEqual(defaults, Settings())
        self.assertEqual((defaults.port, defaults.rate, defaults.clip, defaults.loops), ('COM17', 250, 'v_real', 6))
        self.assertEqual((defaults.source, defaults.flash_clip), ('psram', 'v_new'))
        flash = validate({'source': 'flash', 'flash_clip': 'clip-01'})
        self.assertEqual((flash.source, flash.flash_clip), ('flash', 'clip-01'))
        self.assertEqual(defaults.highlight_update.name, 'update 0.2')
        self.assertTrue(defaults.updates[1].tampered)
        self.assertEqual(validate({'port': 'com9'}).port, 'COM9')
        self.assertEqual(validate({'baud': 115200}).baud, 115200)
        for settings in ({'port': 'COM0'}, {'clip': 'test\nSTOP'}, {'loops': True}, {'rate': -1},
                         {'source': 'xflash'}, {'source': None}, {'flash_clip': 'test\nSTOP'},
                         {'flash_clip': ''}, {'flash_clip': 'v' * 26}, {'flash_clip': 123},
                         {'baud': 0}, {'baud': '4000000'},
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


class ClipSourceTests(unittest.TestCase):
    def setUp(self):
        self.worker = BoardWorker(Settings(), Mock())
        self.worker.ip = '192.0.2.1'
        self.worker.command = Mock()
        self.worker.network.submit = Mock()
        self.worker.wait = Mock()

    def test_ram_uploads_only_if_selection_fails_or_the_clip_is_missing(self):
        ok = ('ASSET OK', [])
        loaded = ('ASSET OK', ['v_real type=VIDEO 240x240 frames=150 fps=30/1',
                               'v_real_audio type=AUDIO 44100x2'])
        select = call('ASSET SRC psram', 'ASSET OK')
        listing = call('ASSET LIST', 'ASSET OK', 15)
        for before_upload, expected_commands in (([ok, loaded], [select, listing]),
                                                  ([Rejected('ASSET ERROR')], [select, select, listing]),
                                                  ([ok, ok], [select, listing, select, listing])):
            with self.subTest(commands=expected_commands):
                self.worker.command.reset_mock()
                self.worker.network.submit.reset_mock()
                self.worker.command.side_effect = before_upload + [ok, loaded]
                self.assertEqual(self.worker.ensure_clip('psram', 'v_real', True), (5, (44100, 2)))
                self.assertEqual(self.worker.command.call_args_list, expected_commands)
                self.assertEqual(self.worker.network.submit.call_count, int(len(expected_commands) > 2))

    def test_flash_checks_for_the_video_and_requires_audio_only_for_av(self):
        video = ['v_new type=VIDEO 240x240 frames=120 fps=30/1']
        for lines, error in (([], 'no flash clip v_new'), (video, 'v_new has no audio track')):
            with self.subTest(lines=lines):
                self.worker.command.reset_mock()
                self.worker.command.side_effect = [('ASSET OK', []), ('ASSET OK', lines)]
                with self.assertRaisesRegex(Rejected, error):
                    self.worker.ensure_clip('flash', 'v_new', True)
                self.assertEqual(self.worker.command.call_args_list, [call('ASSET SRC flash', 'ASSET OK'),
                                                                      call('ASSET LIST', 'ASSET OK', 15)])
        self.worker.command.side_effect = [('ASSET OK', []), ('ASSET OK', video)]
        self.assertEqual(self.worker.ensure_clip('flash', 'v_new', False), (4, None))
        self.worker.network.submit.assert_not_called()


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
        result = worker.transfer('192.0.2.1', Settings().updates[1], False, Cancel(), Mock())
        self.assertEqual(result, {'ok': False, 'reason': 'tag', 'chunks': 5})

        class Silent:
            def update(self, *args):
                raise ConnectionResetError(10054, 'forcibly closed')

        worker.http = Silent()
        began = time.monotonic()
        self.assertEqual(worker.transfer('192.0.2.1', Settings().updates[0], False, Cancel(), Mock()),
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
        self.until('fan_stream', lambda result: result == (2450, 50, 2450))
        self.worker.submit('highlight', False)
        self.assertEqual(self.until('summary'), '150 KB/s · 30.0 fps · 0 dropped · audio off')
        commands = self.replay.commands
        self.assertEqual(commands.count('HTTP pack'), 1)
        for play in ('ASSET PLAY v_real 6', 'ASSET PLAY v_real 6 noaudio'):
            start = commands.index(play)
            self.assertEqual(commands[start - 3:start], ['SYS RESET', 'SYS LOG 500 tasks', 'LV PAUSE'])
            self.assertEqual(commands[start + 1:start + 3], ['HTTP verify', 'LV RESUME'])
        self.assertLess(commands.index('LV RESUME'), commands.index('FAN 50'))

    def test_unrecorded_play_updates_cpu_threads_fan_and_display_link(self):
        self.start()
        self.assertEqual(self.replay.commands.count('SYS LOG 500 tasks'), 1)
        idle, _ = self.until('cpu')
        idle_fan = self.until('fan_stream')
        self.worker.submit('highlight', True)
        self.until('play', lambda value: value == (True, True))
        # Simulate a board-side fan change while the play owns the console.
        self.replay.duty = 60
        active, table = self.until('cpu')
        rows, _, _ = self.until('threads')
        self.assertGreater(active['Video'], idle['Video'])
        self.assertIn(('lcd_console', 30.0), rows)
        self.assertIn('lcd_console', table)
        self.assertEqual(self.until('fan_stream'), (2940, 60, 2940))
        sample, _ = self.until('display_link', lambda value: value and value[0] and value[0].spi_kb_s == 1400)
        self.assertEqual(sample.spi_busy_pct, 28)
        self.until('summary')
        self.assertEqual(idle_fan, (0, 0, 0))
        self.assertFalse({'SYS CPU', 'FAN STATUS'} & set(self.replay.commands))
        self.worker.submit('read_cpu')
        self.assertIn('SYS CPU window_ms=', self.until('cpu_report'))
        self.assertEqual(self.replay.commands.count('SYS CPU'), 1)

    def test_flash_highlight_and_play_then_ram_and_back_without_reupload(self):
        self.start()
        self.worker.submit('highlight', True, source='flash')
        self.assertEqual(self.until('summary'), 'Flash · 150 KB/s · 30.0 fps · 0 dropped · audio OK')
        self.until('status', lambda value: 'Played from flash' in value)
        commands = self.replay.commands
        start = commands.index('ASSET SRC flash')
        self.assertEqual(commands[start:start + 8], ['ASSET SRC flash', 'ASSET LIST', 'SYS RESET',
                         'SYS LOG 500 tasks', 'LV PAUSE', 'ASSET PLAY v_new 6', 'HTTP verify', 'LV RESUME'])
        self.assertNotIn('HTTP pack', commands)

        self.worker.submit('video')
        self.until('status', lambda value: value == 'Video complete.')
        self.worker.submit('video', source='flash')
        self.assertEqual(self.until('summary'), 'Played from flash')
        self.until('status', lambda value: value == 'Video complete. Played from flash.')
        self.worker.submit('video')
        self.until('status', lambda value: value == 'Video complete.')
        self.assertEqual(commands.count('HTTP pack'), 1)
        self.assertEqual(commands.count('ASSET PLAY v_real 1'), 2)
        play = commands.index('ASSET PLAY v_new 1')
        self.assertEqual(commands[play - 5:play + 2], ['ASSET SRC flash', 'ASSET LIST', 'SYS RESET',
                                                      'SYS LOG 500 tasks', 'LV PAUSE', 'ASSET PLAY v_new 1', 'LV RESUME'])
        self.assertEqual(self.replay.asset_source, 'psram')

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

    def test_product_install_with_ota_install(self):
        # O1c: the full product reports ota=install, so the lite install workflow runs on it unchanged.
        self.replay.bench = 'install'
        self.start()
        worker = self.worker
        self.assertEqual((worker.ota_mode, worker.flash_mb, worker.product, worker.ota.get('running_slot')),
                         ('install', 16, True, 1))
        self.worker.submit('verify', Settings().updates[1])
        self.assertEqual(self.until('result')['reason'], 'tag')
        for after in ('rollback', 'accept'):
            self.worker.submit('install', Settings().highlight_update)
            self.until('connection', lambda data: data['ota'].get('state') == 'staged')
            self.worker.submit('reboot')
            self.assertEqual(self.until('reboot', lambda status: status.startswith('Trial')), 'Trial 0.2.0.0')
            # The board came back as the same product image (BENCH INFO again), now in its trial.
            self.assertEqual((worker.ota_mode, worker.product, worker.ota.get('trial')), ('install', True, True))
            self.worker.submit(after)
            self.until('reboot', lambda status: status == 'Accepted' if after == 'accept'
                       else status.startswith('Rolled back'))
        commands = self.replay.commands
        self.assertGreaterEqual(commands.count('WIFI JOIN'), 4)
        self.assertGreaterEqual(commands.count('BENCH INFO'), 5)
        for command in ('HTTP accept', 'HTTP reject'):
            self.assertEqual(commands[commands.index(command) + 1], 'HTTP reboot')

    def test_update_capability_with_and_without_the_ota_field(self):
        # BENCH INFO ota=verify wins over any status; no field falls back to today's detection.
        for bench, lite, expected in (('verify', False, 'verify'), ('', False, 'verify'), ('', True, 'install')):
            with self.subTest(bench=bench, lite=lite):
                replay = Replay(FIXTURE)
                replay.bench, replay.lite = bench, lite
                events = Queue()
                worker = BoardWorker(Settings(), lambda *event: events.put(event), replay)
                worker.start()
                try:
                    modes = set()
                    end = time.monotonic() + 9
                    while time.monotonic() < end:
                        try:
                            key, value = events.get(timeout=0.1)
                        except Empty:
                            continue
                        if key == 'connection' and value['board']:
                            modes.add(value['ota_mode'])
                        if key == 'status' and value == 'Ready':
                            break
                    self.assertEqual(modes - {''}, {expected})
                finally:
                    worker.close()
                    worker.join(6)

    def test_network_card_values_and_session_bytes(self):
        self.replay.networks = (Network('Tira-Guest', 'never-shown', 'WPA2'), Network('Lab-5GHz', 'x', 'OPEN'))
        self.start()
        net = self.until('net', lambda value: value['state'] == 'connected' and value['rssi'] is not None)
        self.assertEqual((net['ssid'], net['ip'], net['rssi'], net['channel'], net['uptime_ms']),
                         ('Tira-Guest', '192.0.2.28', -15, 12, 1000))
        self.assertEqual(net['profiles'], ('Tira-Guest', 'Lab-5GHz'))
        self.assertNotIn('never-shown', repr(net))
        # The pack and the verify each count what the board acknowledged.
        self.worker.submit('highlight', True)
        pack = self.until('pack', lambda value: 0 < value.sent < value.total)
        self.assertTrue(pack.board)
        self.assertEqual(pack.pc_sent, pack.total)
        self.until('summary')
        final = self.until('net', lambda value: value['session_bytes'] == 4_260_000)
        self.assertEqual(final['state'], 'connected')

    def test_board_rate_and_update_facts_during_buffered_upload(self):
        self.replay.bench = 'install'
        self.replay.loaded = True
        self.replay.overlap_delay = 0.75
        self.start()
        self.worker.submit('highlight', True)
        self.until('play_stats', lambda stats: stats['playing'])
        reading = self.until('progress', lambda value: 0 < value.sent < value.total)
        self.assertEqual((reading.pc_sent, reading.total, reading.board), (150000, 150000, True))
        rate, board = self.until('receive_rate')
        self.assertTrue(board)
        self.assertEqual(rate, reading.kb_s)
        self.assertGreater(rate, 0)
        self.assertLessEqual(rate, 151)
        facts = self.until('update_facts')
        self.assertEqual(facts, '150 KB · 1.0 s · 150 KB/s avg · 15% CPU · 0 dropped')
        self.until('summary')
        self.assertEqual(self.until('receive_rate', lambda value: value == (0, True)), (0, True))
        self.worker.submit('install', Settings().highlight_update)
        self.assertEqual(self.until('update_facts'),
                         '150 KB · 1.2 s · 119 KB/s avg · 5% CPU · erase/start 220 ms · max write 4.6 ms')

    def test_plain_video_reports_current_and_last_play_smoothness(self):
        self.start()
        self.worker.submit('video', source='flash')
        start = self.until('play_stats', lambda stats: stats['playing'])
        self.assertEqual((start['p99_us'], start['late'], start['underruns']), (None, 0, 0))
        stats = self.until('play_stats', lambda stats: stats['audio'])
        self.assertEqual((stats['p99_us'], stats['late'], stats['dropped']), (25700, 0, 0))
        self.assertEqual((stats['min_ring'], stats['ring'], stats['audio_format']), (3, 4, (44100, 2)))
        last = self.until('play_stats', lambda stats: not stats['playing'])
        self.assertEqual(last, dict(stats, playing=False, audio=False))

    def test_old_image_falls_back_to_pc_progress(self):
        self.replay.http_counters = False
        self.start()
        self.worker.submit('verify', Settings().highlight_update)
        reading = self.until('progress', lambda value: 0 < value.sent < value.total)
        self.assertEqual(reading.sent, reading.pc_sent)
        self.assertFalse(reading.board)
        self.assertTrue(self.until('result')['ok'])

    def test_wifi_lost_notice_rejoins_the_saved_network(self):
        self.start()
        self.until('net', lambda value: value['state'] == 'connected')
        joins = self.replay.commands.count('WIFI JOIN')
        self.replay.joined = False
        self.replay.current.inject('WIFI LOST reason=2')
        self.until('net', lambda value: value['state'] == 'lost')
        states = ['lost']
        end = time.monotonic() + 9
        while time.monotonic() < end and states[-1] != 'connected':
            try:
                key, value = self.events.get(timeout=0.1)
            except Empty:
                continue
            if key == 'net' and states[-1] != value['state']:
                states.append(value['state'])
        self.assertEqual(states, ['lost', 'connecting', 'connected'])
        self.assertEqual(self.replay.commands.count('WIFI JOIN'), joins + 1)
        # A user-requested reconnect leaves the network and joins the chosen profile again.
        self.worker.submit('reconnect', 'Demo replay')
        self.until('status', lambda status: status == 'Wi-Fi connected')
        self.assertEqual(self.replay.commands.count('WIFI JOIN'), joins + 2)

    def test_stop_uses_the_route_and_the_play_ends_early(self):
        for highlight in (True, False):
            with self.subTest(highlight=highlight):
                self.replay.commands.clear()
                if not self.worker.is_alive():
                    self.start()
                self.worker.submit('highlight', highlight)
                self.until('update_start')
                began = time.monotonic()
                self.worker.stop_transfer()
                self.until('status', lambda status: status == 'Highlight stopped. Fan screen resumed.')
                # The scripted play lasts 3.25 s; the route ends it about 0.6 s after the request.
                self.assertLess(time.monotonic() - began, 1.5)
                commands = self.replay.commands
                self.assertEqual(commands.count('HTTP stop'), 1)
                self.assertIn('LV RESUME', commands[commands.index('HTTP stop'):])
                self.until('busy', lambda value: not value)

    def test_plain_video_stop_uses_the_route(self):
        self.start()
        self.worker.submit('video')
        self.until('play', lambda value: value == (True, None))
        self.worker.stop_transfer()
        self.until('status', lambda status: status == 'Video stopped.')
        commands = self.replay.commands
        self.assertEqual(commands.count('HTTP stop'), 1)
        self.assertIn('LV RESUME', commands[commands.index('HTTP stop'):])

    def test_video_loop_plays_the_maximum_loops_and_stop_ends_it(self):
        # The board has no "until stopped" play: 1000 loops is its maximum, and Stop is the way out.
        self.replay.script['ASSET PLAY v_real 1000'] = self.replay.script['ASSET PLAY v_real 6']
        self.start()
        self.worker.submit('video_loop')
        self.until('play', lambda value: value == (True, None))
        self.worker.stop_transfer()
        self.until('status', lambda status: status == 'Video stopped.')
        commands = self.replay.commands
        self.assertIn('ASSET PLAY v_real 1000', commands)
        # The stop route is probed before the play, then used to end it.
        self.assertLess(commands.index('HTTP stop'), commands.index('ASSET PLAY v_real 1000'))
        self.assertGreaterEqual(commands.count('HTTP stop'), 2)
        self.assertIn('LV RESUME', commands[commands.index('ASSET PLAY v_real 1000'):])

    def start_loop(self):
        self.replay.bench = 'install'
        self.replay.loaded = True
        self.start()
        self.assertFalse(self.worker.request_live_install(Settings().highlight_update))  # nothing playing yet
        self.worker.submit('video_loop')
        self.until('play', lambda value: value == (True, None))

    def check_install_end(self, staged=True):
        self.until('connection', lambda data: data['ota'].get('reboot_pending') is staged)
        status = self.until('status')
        if staged:
            self.assertEqual(status, 'Install complete. Reboot to start the trial.')
        else:
            self.assertIn('tag', status)
        self.until('busy', lambda value: not value)
        commands = self.replay.commands
        play = commands.index('ASSET PLAY v_real 1000')
        self.assertEqual([cmd for cmd in commands[play:] if cmd in ('LV RESUME', 'HTTP status')],
                         ['LV RESUME', 'HTTP status'])

    def test_install_ends_loop_then_reads_slots_before_unlocking(self):
        self.start_loop()
        self.worker.recorder.event = Mock()
        self.assertTrue(self.worker.request_live_install(Settings().highlight_update))
        self.assertFalse(self.worker.request_live_install(Settings().highlight_update))  # one at a time
        self.until('update_start', lambda install: install is True)
        self.assertIn('erase/start', self.until('update_facts'))
        self.assertTrue(self.until('result')['staged'])
        self.until('log', lambda line: 'interrupted=1' in line)
        self.check_install_end()
        commands = self.replay.commands
        play = commands.index('ASSET PLAY v_real 1000')
        self.assertEqual(commands[play + 1:play + 5], ['HTTP install', 'HTTP stop', 'LV RESUME', 'HTTP status'])
        self.assertIn('install_stop', [event.args[0] for event in self.worker.recorder.event.call_args_list])

    def test_failed_install_can_retry_in_same_loop(self):
        self.start_loop()
        with patch.dict(self.replay.script, {'HTTP install': [(0, '{"ok":false,"reason":"tag"}')]}):
            self.assertTrue(self.worker.request_live_install(Settings().highlight_update))
            self.until('status', lambda text: 'tag' in text)
            self.assertFalse(self.until('result')['ok'])
        self.assertTrue(self.replay.current.playing)
        self.assertTrue(self.worker.request_live_install(Settings().highlight_update))
        self.assertTrue(self.until('result')['staged'])
        self.check_install_end()
        commands = self.replay.commands
        play = commands.index('ASSET PLAY v_real 1000')
        self.assertEqual(commands[play + 1:play + 4], ['HTTP install', 'HTTP install', 'HTTP stop'])

    def stop_during_install(self, staged):
        self.start_loop()
        release = Event()

        def install(ip, update, rate, progress, installing, cancel):
            release.wait(5)
            if staged:
                self.replay.phase = 'staged'
                return 200, {'ok': True, 'staged': True}
            return 422, {'ok': False, 'reason': 'tag'}

        self.replay.update = install
        self.assertTrue(self.worker.request_live_install(Settings().highlight_update))
        self.until('update_start')
        cancel = self.worker.playback.live_cancel
        self.worker.stop_transfer()
        self.until('status', lambda text: 'waiting for the install' in text)
        release.set()
        self.assertEqual(self.until('result')['ok'], staged)
        self.until('log', lambda line: 'interrupted=1' in line)
        self.check_install_end(staged)
        self.assertFalse(cancel.event.is_set())

    def test_stop_during_successful_install(self):
        self.stop_during_install(True)

    def test_stop_during_failed_install(self):
        self.stop_during_install(False)

    def test_clip_runs_out_before_install_finishes(self):
        self.start_loop()
        release = Event()

        def install(*args):
            release.wait(6)
            self.replay.phase = 'staged'
            return 200, {'ok': True, 'staged': True}

        self.replay.update = install
        self.assertTrue(self.worker.request_live_install(Settings().highlight_update))
        self.until('status', lambda text: 'Finishing the install' in text)
        release.set()
        self.assertTrue(self.until('result')['staged'])
        self.check_install_end()
        self.assertEqual(self.replay.commands.count('HTTP stop'), 1)  # loop probe only

    def test_stop_retries_busy_then_network_error(self):
        self.replay.loaded = True
        self.start()
        self.replay.stop = Mock(wraps=self.replay.stop, side_effect=[(409, {}), OSError(), DEFAULT])
        self.worker.submit('video')
        self.until('play')
        self.worker.stop_transfer()
        self.until('status', lambda text: text == 'Video stopped.')
        self.assertEqual(self.replay.stop.call_count, 3)

    def test_loop_retries_even_a_404_and_playing_zero(self):
        self.start_loop()
        self.replay.stop = Mock(wraps=self.replay.stop, side_effect=[
            (404, {}), (200, {'playing': 0}), TimeoutError(), DEFAULT])
        self.worker.stop_transfer()
        self.until('status', lambda text: 'retrying Stop' in text)
        self.until('status', lambda text: text == 'Video stopped.')
        self.assertEqual(self.replay.stop.call_count, 4)

    def test_old_stop_cannot_interrupt_next_play(self):
        self.start_loop()
        first = self.worker.playback
        with patch.object(self.replay, 'stop', return_value=(409, {})):
            self.worker.stop_transfer()
            self.until('status', lambda text: 'retrying Stop' in text)
            self.assertTrue(self.replay.current.interrupt())
            self.until('busy', lambda value: not value)
        self.worker.submit('video', source='flash')
        self.until('play', lambda value: value[0])
        # Even a delayed HTTP job from the first play must exit without sending a request.
        self.worker.network.submit(self.worker.stop_play, first, self.worker.ip).result(timeout=2)
        self.until('status', lambda text: text == 'Video complete. Played from flash.')
        self.assertEqual(self.replay.commands.count('HTTP stop'), 1)  # loop probe only

    def test_console_loss_discards_live_install_state_and_refreshes_on_reconnect(self):
        self.start_loop()
        self.assertTrue(self.worker.request_live_install(Settings().highlight_update))
        self.until('update_start')
        self.replay.current.read = Mock(side_effect=OSError('UART lost'))
        self.until('connection', lambda data: not data['board'])
        self.assertIsNone(self.worker.playback)
        self.until('connection', lambda data: data['ota'].get('reboot_pending'))
        commands = self.replay.commands
        self.assertLess(commands.index('LV RESUME'), commands.index('HTTP status', commands.index('HTTP install')))

    def test_video_loop_is_refused_when_the_board_cannot_stop_it(self):
        self.replay.stop_supported = False
        self.start()
        self.worker.submit('video_loop')
        self.until('status', lambda status: status.startswith('This firmware cannot stop a looping video'))
        self.assertFalse([command for command in self.replay.commands if command.startswith('ASSET PLAY')])

    def test_pre_erase_asks_the_board_and_reports_the_time(self):
        self.replay.bench = 'install'
        self.start()
        self.worker.submit('erase')
        self.assertEqual(self.until('erase', lambda value: value[0] == 'start')[0], 'start')
        state, text = self.until('erase', lambda value: value[0] == 'done')
        self.assertEqual(text, 'Slot erased in 17.0 s. Install will start writing at once.')
        commands = self.replay.commands
        self.assertEqual(commands.count('HTTP erase'), 1)
        # Status is read again afterwards so the slot states on the panel are current.
        self.assertEqual(commands[-1], 'HTTP status')

    def test_pre_erase_refusal_is_reported(self):
        self.replay.bench = 'install'
        self.replay.control = lambda ip, action: (409, {'ok': False, 'reason': 'trial'}) if action == 'erase' \
            else Replay.control(self.replay, ip, action)
        self.start()
        self.worker.submit('erase')
        self.assertEqual(self.until('erase', lambda value: value[0] == 'failed')[1], 'Erase refused (trial).')
        self.until('status', lambda status: status == 'Erase refused (trial).')

    def test_stop_without_the_route_waits_for_the_play(self):
        self.replay.stop_supported = False
        self.start()
        self.worker.submit('highlight', True)
        self.until('update_start')
        began = time.monotonic()
        self.worker.stop_transfer()
        self.until('status', lambda status: status == 'Stopping after this loop…')
        self.until('status', lambda status: status == 'Highlight stopped. Fan screen resumed.')
        # No route: the whole scripted play (3.25 s from its start) still runs.
        self.assertGreater(time.monotonic() - began, 1.0)
        self.assertEqual(self.replay.commands.count('HTTP stop'), 1)


if __name__ == '__main__':
    unittest.main()
