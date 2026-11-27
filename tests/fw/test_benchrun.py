"""Exercise bench telemetry and one HTTP-free, serial-free B2 session."""

from collections import deque
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import benchrun
import bench_containers
import ota_extrapolate
from siv_pack import read_container

BUILD = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else Path('build/bench')
NATIVE = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None
SYS = ('SYS t=1000 cpu_idle=75 fps=45.000 p95_ms=10.000 spi_pct=30 heap_min=1234 '
       'frames=45 missed=0 spi_errors=0 video_frames=0')
FAN = ('FAN STATS samples=10 rpm_min=2000 rpm_avg=2010 rpm_max=2020 rpm_last=2000 '
       'zero=0 timeouts=0 duty=60 duty_changes=0')
CHECK = 'FAN CHECK ms=1000 edges=70 pad_rpm=2100 capture_rpm=2100 ratio=1.000 pwm_hz=25000 gpt_hz=80000000'
PLAY = ('ASSET PLAY v_motion src=builtin frames=30 target_fps=30/1 achieved_fps=30.000 '
        'late=0 decode_us_avg=10353 decode_us_max=11610 elapsed_us=1000000 errors=0 over33=0 periods=29 over50=0')
AUDIO = 'AUDIO rate=22050 running=0 underruns=0 errors=0 recoveries=0 timeouts=0 drain_timeouts=0'
MEM = [
    'SYS MEM DTCM static=5000 size=65535 DMEM static=333 size=520752 PSRAM static=234 size=8388608 heap_free=1350 heap_min=1234',
    'SYS MEM pool_total=65536 pool_used=1000 pool_high=2000 pool_frag_pct=0 cache_age_ms=10',
    'SYS MEM draw_pair_DTCM=32640 draw_pair_DMEM=32640 SPI_stage_rx_DMEM=32768',
    'SYS MEM task=sys_log stack_free_min=3000/4096',
    'SYS MEM END',
]
VERIFY = {'ok': True, 'reason': 'none', 'chunks': 74, 'bytes': 300000, 'ms_total': 1234,
          'ms_recv': 640, 'ms_crypto': 593, 'slowest_chunk_us': 34300, 'kb_s': 243,
          'rate_cap': 250, 'stalls': 1}


class FakeSerial:
    def __init__(self):
        self.now = 0
        self.zero_at = self.fan_zero_at = self.log_at = None
        self.duty = 0
        self.pending = deque()
        self.buffer = b''
        self.commands = []
        self.play_until = None
        self.video_frames = 0

    def clock(self):
        return self.now

    def sys(self):
        t = round((self.now - self.zero_at) * 1000)
        return (f'SYS t={t} cpu_idle=75 fps=45.000 p95_ms=10.000 spi_pct=30 heap_min=1234 '
                f'frames={45*t//1000} missed=0 spi_errors=0 video_frames={self.video_frames} '
                f'over33=0 periods={45*t//1000} idle_ticks={3*t//4} over50=0')

    def write(self, data):
        command = data.decode('ascii').strip()
        self.commands.append(command)
        assert self.play_until is None, f'console blocked by ASSET PLAY when receiving {command}'
        self.pending.append(command)
        if command == 'BENCH INFO':
            self.pending.append('BENCH build=fixture variant=product-siv spi_hz=40000000')
        elif command == 'WIFI STATUS':
            self.pending.append('WIFI UP ip=192.0.2.1 channel=6')
        elif command == 'AUDIO STOP':
            self.pending.append('AUDIO stopped')
        elif command == 'AUDIO STATUS':
            self.pending.extend((AUDIO, 'AUDIO completed=0 failed=0'))
        elif command == 'LCD STATS':
            self.pending.append('LCD TIMEOUTS count=0 recovered=0')
        elif command == 'ASSET LIST':
            self.pending.extend(('ASSET LIST src=builtin bytes=40000 valid=0',
                                 'v_motion type=VIDEO 240x240 frames=30 fps=30/1 packed=35000 raw=3456000',
                                 'ASSET OK'))
        elif command.startswith('ASSET SRC '):
            self.pending.append('ASSET OK')
        elif command.startswith('ASSET PLAY '):
            self.play_until = self.now + 1
        elif command.startswith('LV '):
            self.pending.append('LV OK')
        elif command == 'FAN STATS RESET':
            self.fan_zero_at = self.now
            self.pending.append('FAN STATS RESET OK')
        elif command == 'FAN STATS':
            samples = int((self.now - self.fan_zero_at) * 10)
            self.pending.append(FAN.replace('samples=10', f'samples={samples}'))
        elif command.startswith('FAN '):
            self.duty = int(command.split()[1])
            self.pending.append(f'FAN OK duty={self.duty}%')
        elif command == 'SYS RESET':
            self.zero_at = self.fan_zero_at = self.now
            self.video_frames = 0
            self.pending.append('SYS RESET OK')
        elif command.startswith('SYS LOG '):
            self.log_at = self.now + 1 if command.endswith('1000') else None
            self.pending.append('SYS LOG OK')
        elif command == 'SYS STATS':
            self.pending.append(self.sys())
        elif command == 'SYS MEM':
            self.pending.extend(MEM)
        else:
            raise AssertionError(command)
        return len(data)

    def read(self, size):
        if self.buffer:
            result, self.buffer = self.buffer[:size], self.buffer[size:]
            return result
        self.now += 0.012 if self.pending else 0.025
        if not self.pending and self.play_until is not None and self.play_until <= self.now:
            self.video_frames += 30
            self.play_until = None
            self.pending.extend((PLAY, 'ASSET OK'))
        if not self.pending and self.log_at is not None and self.log_at <= self.now:
            self.log_at += 1
            self.pending.append(('SY' if self.play_until is not None else '') + self.sys())
        if self.pending:
            self.buffer = (self.pending.popleft() + '\r\n').encode('ascii')
        result, self.buffer = self.buffer[:size], self.buffer[size:]
        return result


class BenchmarkTests(unittest.TestCase):
    def test_console_parsers(self):
        self.assertNotIn('over33', benchrun.parse_line(SYS))
        self.assertEqual(benchrun.parse_line(SYS + ' over33=2 periods=43 idle_ticks=750')['over33'], 2)
        self.assertEqual(benchrun.parse_line(SYS + ' over33=2 periods=43 idle_ticks=750 over50=1')['over50'], 1)
        self.assertEqual(benchrun.fan_stats(FAN)['rpm_avg'], 2010)
        self.assertEqual(benchrun.fan_check(CHECK)['ratio'], 1.0)
        self.assertEqual(benchrun.fan_check(CHECK.replace('1.000', 'na'))['ratio'], 'na')
        self.assertEqual(benchrun.play_result(PLAY)['decode_us_max'], 11610)
        self.assertEqual(benchrun.audio_status(AUDIO)['rate'], 22050)
        mem = benchrun.memory_status(MEM)
        self.assertEqual(mem['dtcm']['size'], 65535)
        self.assertEqual(mem['stack_free_min']['sys_log']['free'], 3000)
        self.assertEqual(mem['pool_high'], 2000)
        self.assertEqual(benchrun.verify_result(json.dumps(VERIFY), 0, 250, 300000)['stalls'], 1)
        no_stalls = {key: value for key, value in VERIFY.items() if key != 'stalls'}
        self.assertIsNone(benchrun.verify_result(json.dumps(no_stalls), 0, 250, 300000)['stalls'])
        with self.assertRaises(ValueError):
            benchrun.verify_result(json.dumps(VERIFY), 1, 250, 300000)
        with self.assertRaises(ValueError):
            benchrun.fan_stats('FAN STATS samples=10')

    def test_fake_b2_full_session(self):
        fake = FakeSerial()
        BUILD.mkdir(exist_ok=True, parents=True)
        # Persist a named offline deliverable under the build tree.
        out = BUILD / 'd9-fake-board'
        out.mkdir(exist_ok=True)
        args = SimpleNamespace(image=None, duty=60, caps=[250, 0], window=3,
                               video_every=2, ip='192.0.2.1', pack=None, clip='v_motion',
                               scenarios=['B2'], sizes=None, runs=1, out=out)
        runs = benchrun.session(benchrun.Board(fake, fake.clock), args, [], lambda: None)
        self.assertEqual(runs[0]['failed'], [])
        self.assertEqual(len(runs[0]['metrics']['video']), 2)
        self.assertTrue(runs[0]['worst'])
        self.assertEqual(fake.duty, 0)
        self.assertEqual(fake.commands[-3:], ['FAN 0', 'AUDIO STOP', 'SYS LOG off'])
        self.assertIn('(scenario worst)', (out / 'report.md').read_text(encoding='utf-8'))
        self.assertIn('decode_us_max', (out / 'B2-1-1.csv').read_text(encoding='utf-8'))
        summary = json.loads((out / 'summary.json').read_text(encoding='utf-8'))
        self.assertEqual(summary['configuration']['setpoint']['rpm'], 2000)

    def test_timeout_has_context_and_cleans_up(self):
        fake = FakeSerial()
        original = fake.write

        def lose_ack(data):
            count = original(data)
            if data == b'LV MODE dtcm8s\n':
                fake.pending.pop()
            return count

        fake.write = lose_ack
        BUILD.mkdir(exist_ok=True, parents=True)
        with TemporaryDirectory(dir=BUILD) as scratch:
            args = SimpleNamespace(image=None, duty=60, caps=[250], window=3, video_every=2,
                                   ip='192.0.2.1', pack=None, clip='v_motion', scenarios=['B1'],
                                   sizes=None, runs=1, out=Path(scratch))
            with self.assertRaisesRegex(RuntimeError, 'B1 case 1 run 1: waiting for LV MODE.*Last console lines'):
                benchrun.session(benchrun.Board(fake, fake.clock), args, [], lambda: None)
            self.assertIn('Run stopped', (args.out / 'report.md').read_text(encoding='utf-8'))
        self.assertEqual(fake.duty, 0)

    def test_grade_and_worst(self):
        metrics = {'cpu_idle_min': 21, 'video': [{'achieved_fps': 30, 'errors': 0, 'over33': 0, 'periods': 59,
                                                  'over50': 0}],
                   'periods': 80, 'over33': 0, 'over50': 0, 'display_fps_min': 30,
                   'fan_deviation_pct': 2, 'fan': {'duty_changes': 0},
                   'overlapping_plays': 1, 'ota': [VERIFY], 'ota_failures': 0,
                   'audio': {'underruns': 0}}
        self.assertTrue(all(benchrun.grade('T2', metrics).values()))
        # LVGL gaps (window over33, low display fps during a demo hold) are not graded.
        lvgl_gaps = {**metrics, 'over33': 5, 'display_fps_min': 3}
        self.assertTrue(all(benchrun.grade('T2', lvgl_gaps).values()))
        # Periods just over 33,333 us are jitter, not drops: only over50 is graded.
        jitter = {**metrics, 'video': [{'achieved_fps': 30, 'errors': 0, 'over33': 70, 'periods': 149,
                                        'over50': 0}]}
        self.assertTrue(all(benchrun.grade('T2', jitter).values()))
        bumped = {**metrics, 'cpu_idle_min': 20, 'fan_deviation_pct': 2.01,
                  'video': [{'achieved_fps': 30, 'errors': 0, 'over33': 1, 'periods': 59, 'over50': 1}]}
        self.assertEqual(sum(not passed for passed in benchrun.grade('T2', bumped).values()), 3)
        b2 = {**metrics, 'over33': 1, 'video': [benchrun.play_result(PLAY)]}
        self.assertTrue(all(benchrun.grade('B2', b2).values()))
        runs = [{'scenario': 'T2', 'cap_kb_s': 250, 'container': {'bytes': 300000},
                 'metrics': {'display_fps_min': fps}, 'criteria': {'A': a, 'B': b}}
                for fps, a, b in ((40, True, True), (10, True, False),
                                  (20, False, False), (19, False, False))]
        benchrun.mark_worst(runs)
        self.assertEqual([run['worst'] for run in runs], [False, False, False, True])

    def test_extrapolation(self):
        def row(size):
            mb = size / 1e6
            result = {**VERIFY, 'ms_total': 1000 + 2000 * mb, 'ms_recv': 300 + 1000 * mb,
                      'ms_crypto': 400 + 800 * mb}
            return {'scenario': 'B3', 'cap_kb_s': 250, 'container': {'bytes': size},
                    'metrics': {'ota': [result]}}

        rows = [row(size) for size in (300000, 700000, 1300000)]
        install = ota_extrapolate.DEFAULT_INSTALL
        models, estimates = ota_extrapolate.model([{'runs': rows}], install)
        self.assertAlmostEqual(models[250]['verify_total'][0], 1)
        self.assertAlmostEqual(models[250]['verify_total'][1], 2)
        self.assertAlmostEqual(estimates[1]['verify_total'], 23)
        self.assertAlmostEqual(estimates[1]['install_data'], 44)
        self.assertGreater(estimates[1]['erase'], estimates[0]['erase'])
        self.assertIn('| Extrapolation |', ota_extrapolate.report(models, estimates, install))
        with self.assertRaisesRegex(ValueError, 'two distinct'):
            ota_extrapolate.model([{'runs': rows[:1]}], install)

    @unittest.skipUnless(NATIVE, 'offline SIV helper is built by check.ps1')
    def test_containers(self):
        BUILD.mkdir(exist_ok=True, parents=True)
        with TemporaryDirectory(dir=BUILD) as scratch:
            root = Path(scratch)
            image = root / 'fixture.bin'
            data = bytes(range(256)) * 5200
            image.write_bytes(data)
            sizes = bench_containers.build_containers(image, root / 'out', (0, 1, 2, 3), NATIVE)
            self.assertEqual([payload for payload, _ in sizes.values()], [300000, 700000, 1300000, len(data)])
            ids = set()
            for path, (payload, wire) in sizes.items():
                with path.open('rb') as stream:
                    info = read_container(stream)
                ids.add(info.file_id)
                self.assertEqual((info.version, info.chunk, path.stat().st_size), ((0, 1, 2, 3), 4096, wire))
                decoded = root / 'decoded.bin'
                subprocess.run([str(NATIVE), 'decrypt', str(path), str(decoded), '4096'],
                               check=True, capture_output=True, timeout=30)
                self.assertEqual(decoded.read_bytes(), data[:payload])
            self.assertEqual(len(ids), 4)


if __name__ == '__main__':
    unittest.main()
