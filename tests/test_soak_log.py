"""UP1 console transcripts only. No pyserial, network, hardware or real sleeps."""
import contextlib
import io
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import soak_log as soak


class FakeSerial:
    def __init__(self):
        self.commands, self.pending = [], []
        self.now = 0
        self.replies = {
            'BENCH INFO': 'BENCH build=abc ota=install flash_mb=16 version=0.6.1.0',
            'SYS MEM': ('SYS MEM DTCM static=50 size=100 DMEM static=20 size=100 heap_free=5000 heap_min=3800\r\n'
                        'SYS MEM pool_total=65536 pool_used=1536 pool_high=1600 pool_frag_pct=1 cache_age_ms=250\r\n'
                        'SYS MEM task=http stack_free_min=904/8192\r\nSYS MEM END'),
            'SYS CPU': ('SYS CPU task=IDLE id=1 pct=93.40 runtime_us=42000\r\n'
                        'SYS CPU window_ms=1000 other_pct=unavailable idle_pct=94'),
            'SYS STATS': 'SYS t=1000 idle_ticks=940 spi_bytes=4294967290',
            'WIFI STATUS': ('WIFI UP ip=192.0.2.9 rssi=-44 channel=1 uptime_ms=5000 reason=0\r\n'
                            'WIFI HIF reads=12 writes=55 errors=0\r\nWIFI STATS rx_packets=60 rx_bytes=777'),
            'LV STATS': 'LV dtcm8s scene=fan fps=0.012 pool_used=1536 pool_free=64000 stack_free_min=1000/4096',
            'LED STATUS': 'LED running=1 frames=120 errors=0 mode=auto bright=25',
            'FAN STATUS': 'FAN duty=25% pwm_hz=25000 rpm=1600',
            'FAN STATS': 'FAN STATS samples=10 rpm_last=3100 duty=60 timeouts=4',
            'AUDIO STATUS': 'AUDIO rate=0 position=0 running=0 timeouts=0\r\nAUDIO failed=0',
            'OTA STATUS': 'OTA STATUS {"running_slot":2,"trial":true,"reboot_pending":false}',
            'ASSET PLAY v_real 2': ('ASSET AV v_real frames=300 late=0 dropped=0 underruns=0 i2s_errors=0 '
                                    'interrupted=0 error=0 gap_us_max=36000\r\nASSET OK'),
            'FAN 60': 'FAN OK duty=60%', 'FAN 25': 'FAN OK duty=25%',
            'LED RUN': 'LED OK', 'LED AUTO': 'LED OK'
        }

    def write(self, data):
        name = data.decode().strip()
        self.commands.append(name)
        self.pending.extend([b'> ' + data, self.replies[name].encode(), b'\r\n>', b' '])
        return len(data)

    def read(self, size):
        self.now += .1
        if self.pending:
            return self.pending.pop(0)
        raise KeyboardInterrupt

    def close(self):
        self.closed = True


class Tests(unittest.TestCase):
    def setUp(self):
        self.output, self.port = io.StringIO(), FakeSerial()
        self.logger = soak.Logger(self.output, lambda: self.port, lambda: self.port.now, lambda s: None)
        self.logger.port = self.port

    def rows(self):
        return [json.loads(line) for line in self.output.getvalue().splitlines()]

    def test_poll(self):
        self.logger.poll()
        row, = self.rows()
        self.assertFalse(row['missing'])
        self.assertIn('SYS MEM END', row['raw']['SYS MEM'])
        fields = row['data']
        self.assertEqual(fields['SYS MEM']['stacks'], {'http': 904})
        self.assertEqual(fields['SYS MEM']['pool_free'], 64000)
        self.assertEqual(fields['SYS CPU']['tasks']['1']['pct'], 93.4)
        self.assertEqual(fields['WIFI STATUS']['rssi'], -44)
        self.assertEqual(fields['BENCH INFO']['version'], '0.6.1.0')
        self.assertTrue(fields['OTA STATUS']['trial'])
        self.assertNotIn('SYS RESET', self.port.commands)
        self.assertNotIn('LV PAUSE', self.port.commands)

    def test_uptime_and_split_banner(self):
        self.logger.poll()
        self.port.replies['WIFI STATUS'] = 'WIFI DOWN ip=0.0.0.0 uptime_ms=1200'
        self.logger.poll()
        self.port.pending.extend([b'\r\nSPI SCRE', b'EN build=123\r\nSPI SCREEN version=0.6.1.0\r\n'])
        self.logger.read()
        with self.assertRaises(soak.Boot):
            self.logger.read()
        self.logger.poll()
        self.assertEqual([r['reason'] for r in self.rows() if r['event'] == 'reset'],
                         ['uptime decreased', 'boot banner'])

    def test_tick_wrap_and_optional_commands(self):
        self.logger.uptime = 4294967295
        self.port.replies['LED STATUS'] = 'ERROR unknown command'
        self.port.replies['BENCH INFO'] = 'BENCH build=abc ota=verify'
        self.port.pending.append(b'LVGL 9.6.0\r\n> ')
        self.logger.poll()
        wrap, poll = self.rows()
        self.assertEqual(wrap['event'], 'tick_wrap')
        self.assertEqual(poll['missing'], ['LED STATUS'])
        self.assertNotIn('OTA STATUS', self.port.commands)

    def test_reopen_after_minutes(self):
        calls = []
        def reconnect():
            calls.append(True)
            if len(calls) <= 36:
                raise OSError('USB missing')
            return FakeSerial()

        self.logger.connect = reconnect
        self.port.read = lambda _: (_ for _ in ()).throw(OSError('removed'))
        self.logger.run(300, None, 'x', 2)
        self.assertTrue(self.port.closed)
        self.assertEqual([r['event'] for r in self.rows()], ['poll', 'disconnect', 'reconnect', 'poll', 'stop'])
        self.assertFalse(self.rows()[-2]['missing'])

    def test_burst(self):
        self.logger.burst('v_real', 2)
        row, = self.rows()
        self.assertTrue(row['ok'])
        self.assertEqual(row['result']['frames'], 300)
        self.assertEqual(row['result']['underruns'], 0)
        self.assertEqual(self.port.commands[-5:], ['FAN 60', 'LED RUN', 'FAN STATS', 'FAN 25', 'LED AUTO'])
        self.port.replies['ASSET PLAY v_real 2'] = 'ASSET ERROR no clip'
        self.logger.burst('v_real', 2)
        self.assertFalse(self.rows()[-1]['ok'])
        self.assertEqual(self.port.commands[-1], 'ASSET PLAY v_real 2')

    def test_interrupted_restore(self):
        self.logger.sleep = lambda _: (_ for _ in ()).throw(KeyboardInterrupt)
        with self.assertRaises(KeyboardInterrupt):
            self.logger.burst('v_real', 2)
        self.assertEqual(self.port.commands[-2:], ['FAN 25', 'LED AUTO'])
        self.assertFalse(self.rows()[0]['ok'])

    def test_unplug_mid_step_restores_on_reconnect(self):
        replacement = FakeSerial()
        self.logger.connect = lambda: replacement
        original_write = self.port.write
        def unplug(data):
            if data.startswith(b'LED RUN') or self.port.commands[-1:] == ['FAN 60']:
                raise OSError('USB missing')
            return original_write(data)
        self.port.write = unplug
        with self.assertRaises(OSError):
            self.logger.burst('v_real', 2)
        self.logger.close()
        self.logger.run(300, None, 'x', 2)
        self.assertEqual(replacement.commands[:2], ['FAN 25', 'LED AUTO'])
        self.assertEqual(self.rows()[-1]['pending'], [])

    def test_silent_late_frame(self):
        self.port.replies['ASSET PLAY v_real 2'] = (
            'ASSET PLAY v_real src=psram frames=300 late=1 errors=0 elapsed_us=10005000\r\nASSET OK')
        self.logger.burst('v_real', 2)
        row, = self.rows()
        self.assertEqual(row['result']['late'], 1)
        self.assertFalse(row['ok'])

    def test_report(self):
        log = [
            {'event': 'poll', 'time': '2026-12-21T01:00:00', 'data': {
                'SYS MEM': {'heap_free': 4800, 'heap_min': 4200, 'stacks': {'http': 900}},
                'LV STATS': {'pool_free': 60000}, 'WIFI STATUS': {'up': True},
                'SYS STATS': {'spi_bytes': 4294967290}}},
            {'event': 'poll', 'time': '2026-12-21T03:00:00', 'data': {
                'SYS MEM': {'heap_free': 4600, 'heap_min': 4000, 'stacks': {'http': 880}},
                'LV STATS': {'pool_free': 60000}, 'WIFI STATUS': {'up': False},
                'SYS STATS': {'spi_bytes': 10}}},
            {'event': 'reset', 'time': '2026-12-21T03:02:00', 'reason': 'boot banner'},
            {'event': 'burst', 'ok': False}
        ]
        transcript = io.StringIO('\n'.join(map(json.dumps, log)) + '\n{"event":')
        output = io.StringIO()
        with patch.object(Path, 'open', return_value=transcript), contextlib.redirect_stdout(output):
            soak.main(['report', 'canned.jsonl'])
        for part in ('Resets: 1', 'Wi-Fi drops: 1', 'Burst failures: 1/1', 'http=880', 'min 4600',
                     'minimum-ever 4000', '-100.0 B/h', 'min 60000', 'spi_bytes (1)', 'damaged lines: 1'):
            self.assertIn(part, output.getvalue())


if __name__ == '__main__':
    unittest.main()
