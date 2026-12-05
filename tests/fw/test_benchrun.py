"""Exercise bench telemetry and one HTTP-free, serial-free B2 session."""

import base64
from collections import deque
import csv
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zlib


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import benchrun
import bench_ab
import bench_compare
import bench_trace
import bench_containers
import ota_extrapolate
from serial_config import BAUD, LEGACY_BAUD, console_baud, detect_baud
from siv_pack import read_container

BUILD = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else Path('build/bench')
NATIVE = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None
SYS = ('SYS t=1000 cpu_idle=75 fps=45.000 p95_ms=10.000 spi_pct=30 heap_min=1234 '
       'frames=45 missed=0 spi_errors=0 video_frames=0')
FAN = ('FAN STATS samples=10 rpm_min=2000 rpm_avg=2010 rpm_max=2020 rpm_last=2000 '
       'zero=0 timeouts=0 duty=60 duty_changes=0')
CHECK = 'FAN CHECK ms=1000 edges=70 pad_rpm=2100 capture_rpm=2100 ratio=1.000 pwm_hz=25000 gpt_hz=80000000'
PLAY_D9 = ('ASSET PLAY v_motion src=builtin frames=30 target_fps=30/1 achieved_fps=30.000 '
           'late=0 decode_us_avg=10353 decode_us_max=11610 elapsed_us=1000000 errors=0 over33=0 periods=29 over50=0')
PLAY = (PLAY_D9 + ' '
        'gap_us_min=33333 gap_us_avg=33333 gap_us_p50=33333 gap_us_p95=33333 gap_us_p99=33333 '
        'gap_us_max=33333 gap_us_sd=0 over66=0 gap_sq_overflow=0')
PROFILE = ('ASSET VP1 frames=30 lz4_us_avg=9500 lz4_us_max=11000 skip_raw_us_avg=2 skip_raw_us_max=3 '
           'handoff_us_avg=120 handoff_us_max=150 spi_wait_us_avg=16000 spi_wait_us_max=18000 '
           'sleep_us_avg=5000 sleep_us_max=6500 swap_us_avg=0 swap_us_max=0 prefetch_us_avg=30 prefetch_us_max=40')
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


def trace_lines(rows, first=1000, stamp_order=False):
    def varint(n):
        out = bytearray()
        while n >= 128:
            out.append((n & 127) | 128)
            n >>= 7
        out.append(n)
        return out

    order = ' order=stamp' if stamp_order else ''
    yield f'TRACE BEGIN us={first} written={len(rows)} retained={len(rows)}{order}'
    for start in range(0, len(rows), 16):
        data = b''.join(varint(delta & 0xffffffff) + varint((value << 3) | (kind & 7) | ((kind & 8) << 24))
                        for delta, kind, value in rows[start:start+16])
        yield f'TRACE DATA {start} {zlib.crc32(data):08x} {base64.b64encode(data).decode()}'
    yield 'TRACE END'


class FakeSerial:
    def __init__(self, trace=1):
        self.now = 0
        self.trace = trace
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
            self.pending.append(f'BENCH build=fixture variant=product-siv spi_hz=40000000 trace={self.trace}')
        elif command == 'WIFI STATUS':
            self.pending.extend(('WIFI UP ip=192.0.2.1 rssi=-42 channel=6',
                                 'WIFI STACK wifi_free_min=4500/8192 http_free_min=4400/8192',
                                 'WIFI HIF bounce_cpu=1 secure_calls=10 reads=7 writes=3 errors=0 max_us=120',
                                 'WIFI STATS rx_packets=20 rx_bytes=4800 rx_failed=0 lwip_free=23600'))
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
        elif command == 'SYS CPU':
            self.pending.extend(('SYS CPU task=lcd_console id=2 pct=36.45 runtime_us=1093500',
                                 'SYS CPU task=sys_log id=3 pct=0.21 runtime_us=6300',
                                 'SYS CPU window_ms=3010 other_pct=unavailable unaccounted_us=0 registry_overflow=0 idle_pct=60'))
        elif command == 'SYS MEM':
            self.pending.extend(MEM)
        elif command.startswith('TRACE ') and not self.trace:
            self.pending.append('TRACE ERROR disabled')
        elif command == 'TRACE DUMP':
            rows = [(0, 0, 0)] + [(33333, 0, 33333)] * 29
            self.pending.extend(trace_lines(rows + [(1033343, 0, 0)] + rows[1:]))
        elif command.startswith('TRACE '):
            self.pending.append('TRACE OK')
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
            self.pending.extend((PLAY, PROFILE, 'ASSET PREFETCH cpu_copies=120 udma_hits=0 fallbacks=0 errors=0 quarantined=0',
                                 'ASSET OK'))
        if not self.pending and self.log_at is not None and self.log_at <= self.now:
            self.log_at += 1
            self.pending.append(('SY' if self.play_until is not None else '') + self.sys())
        if self.pending:
            self.buffer = (self.pending.popleft() + '\r\n').encode('ascii')
        result, self.buffer = self.buffer[:size], self.buffer[size:]
        return result


class BaudTests(unittest.TestCase):
    class Port:
        def __init__(self, rate):
            self.rate, self.baudrate = rate, BAUD
            self.now = 0
            self.probes = []
            self.clears = 0
            self.pending = bytearray()

        def clock(self):
            return self.now

        def write(self, data):
            assert data == b'\nMEM\n'
            self.probes.append(self.baudrate)
            if self.baudrate == self.rate:
                self.pending.extend(b'SPI SCREEN boot\r\n> MEM\r\nMEM DTCM used=12 free=34 '
                                    b'DMEM used=56 free=78 heap_free=90\r\n> ')
            else:
                self.pending.extend(b'> MEM\r\nMEM DTCM used=garbled\r\n')
            return len(data)

        def read(self, size):
            self.now += 0.05
            count = min(size, 13)
            data = bytes(self.pending[:count])
            del self.pending[:count]
            return data

        def reset_input_buffer(self):
            self.clears += 1
            self.pending.clear()

    def test_shared_default_and_overrides(self):
        args = ['--port', 'fake', '--ip', '192.0.2.1', '--out', 'build/test', '--scenarios', 'B2']
        with patch.dict('os.environ', clear=True):
            self.assertEqual(console_baud(), 4000000)
            self.assertEqual(benchrun.parse_args(args).baud, 4000000)
        with patch.dict('os.environ', CC35_BAUD='115200'):
            self.assertEqual(benchrun.parse_args(args).baud, LEGACY_BAUD)
            self.assertEqual(benchrun.parse_args(args + ['--baud', '3000000']).baud, 3000000)

    def test_default_and_legacy_replies(self):
        for rate, probes in ((BAUD, [BAUD]), (LEGACY_BAUD, [BAUD, LEGACY_BAUD])):
            with self.subTest(rate=rate):
                port = self.Port(rate)
                reports = []
                output = detect_baud(port, report=reports.append, clock=port.clock)
                self.assertTrue(output.startswith(b'SPI SCREEN boot\r\n'))
                self.assertNotIn(b'MEM', output)
                self.assertEqual(port.probes, probes)
                self.assertEqual(port.clears, len(probes) - 1)
                self.assertEqual(port.baudrate, rate)
                self.assertEqual(reports, [f'Console answered at {rate} baud'])

    def test_no_reply_retries_only_once(self):
        port = self.Port(None)
        with self.assertRaises(TimeoutError):
            benchrun.Board(port, clock=port.clock).detect_baud()
        self.assertEqual(port.probes, [BAUD, LEGACY_BAUD])
        self.assertEqual(port.baudrate, LEGACY_BAUD)
        with self.assertRaises(TimeoutError):
            detect_baud(port, clock=port.clock)
        self.assertEqual(port.probes, [BAUD, LEGACY_BAUD, LEGACY_BAUD])

    def test_prompt_confirms_the_rate(self):
        port = self.Port(None)
        port.pending.extend(b'> ')
        with patch.object(port, 'write', return_value=5) as write:
            output = detect_baud(port, report=lambda line: None, clock=port.clock)
        write.assert_called_once_with(b'\nMEM\n')
        self.assertEqual(output, b'> ')
        self.assertEqual(port.baudrate, BAUD)


class BenchmarkTests(unittest.TestCase):
    def test_console_parsers(self):
        self.assertNotIn('over33', benchrun.parse_line(SYS))
        self.assertEqual(benchrun.parse_line(SYS + ' over33=2 periods=43 idle_ticks=750')['over33'], 2)
        self.assertEqual(benchrun.parse_line(SYS + ' over33=2 periods=43 idle_ticks=750 over50=1')['over50'], 1)
        self.assertEqual(benchrun.fan_stats(FAN)['rpm_avg'], 2010)
        self.assertEqual(benchrun.fan_check(CHECK)['ratio'], 1.0)
        self.assertEqual(benchrun.fan_check(CHECK.replace('1.000', 'na'))['ratio'], 'na')
        self.assertEqual(benchrun.play_result(PLAY)['decode_us_max'], 11610)
        self.assertIsNone(benchrun.play_result(PLAY_D9)['frame_fps_p1'])
        profile = benchrun.play_profile([PLAY, PROFILE, 'ASSET OK'])
        self.assertEqual(profile['spi_wait_us_max'], 18000)
        self.assertEqual(benchrun.play_profile([PLAY]), {})
        with self.assertRaises(ValueError):
            benchrun.play_profile([PROFILE.replace('swap_us_avg=0', 'swap_us_avg=-1')])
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
        report = (out / 'report.md').read_text(encoding='utf-8')
        self.assertIn('(scenario worst)', report)
        self.assertIn('Gap FPS mean/p5/p1/min', report)
        self.assertIn('Timeline before gaps over 50 ms', report)
        self.assertIn('0.21', report)
        self.assertIn('-42 / -42', report)
        csv = (out / 'B2-1-1.csv').read_text(encoding='utf-8')
        self.assertIn('decode_us_max', csv)
        self.assertIn('sys_log', csv)
        self.assertIn('rx_failed', csv)
        self.assertTrue((out / 'B2-1-1-trace.csv').exists())
        summary = json.loads((out / 'summary.json').read_text(encoding='utf-8'))
        self.assertEqual(summary['configuration']['setpoint']['rpm'], 2000)
        self.assertEqual(summary['runs'][0]['metrics']['trace']['retained'], 60)
        with TemporaryDirectory(dir=BUILD) as scratch:
            directories = []
            for index, variant in enumerate(('A', 'B', 'A'), 1):
                path = Path(scratch) / f'{index:02d}-{variant}'
                path.mkdir()
                summary['runs'][0]['passed'] = False  # Comparison regrades instead of copying this.
                (path / 'summary.json').write_text(json.dumps(summary), encoding='utf-8')
                (path / 'B2-1-1-trace.csv').write_bytes((out / 'B2-1-1-trace.csv').read_bytes())
                directories.append(path)
            compare = Path(scratch) / 'compare.md'
            self.assertEqual(bench_compare.main([*map(str, directories), '--out', str(compare)]), 0)
            report = compare.read_text(encoding='utf-8')
            self.assertIn('| 1 / A / 1 | PASS | 0 / 0 | 30.00 / 30.00 / 30.00 / 30.00 |', report)
            self.assertIn('**A repeated**, step 1 → 3', report)

    def test_session_without_trace(self):
        fake = FakeSerial(trace=0)
        BUILD.mkdir(exist_ok=True, parents=True)
        with TemporaryDirectory(dir=BUILD) as scratch:
            out = Path(scratch)
            args = SimpleNamespace(image=None, duty=60, caps=[250], window=3,
                                   video_every=2, ip='192.0.2.1', pack=None, clip='v_motion',
                                   scenarios=['B2'], sizes=None, runs=1, out=out)
            runs = benchrun.session(benchrun.Board(fake, fake.clock), args, [], lambda: None)
            self.assertEqual(runs[0]['failed'], [])
            self.assertEqual(len(runs[0]['metrics']['video']), 2)
            self.assertIsNone(runs[0]['metrics']['trace'])
            self.assertFalse(any(command.startswith('TRACE ') for command in fake.commands))
            self.assertFalse(list(out.glob('*-trace.csv')))
            self.assertIn('Trace capture skipped', (out / 'report.md').read_text(encoding='utf-8'))
            self.assertEqual(fake.duty, 0)

    def test_trace_and_aligned_seconds(self):
        lines = list(trace_lines([(0, 0, 33333), (1460, 4, 1460), (55, 2, 4096),
                                  (9000, 3, 8964), (55666, 1, 66181)], first=0xfffffff0))
        header, records = bench_trace.decode(lines)
        self.assertEqual(header['first_us'], 0xfffffff0)
        self.assertEqual(records[-1], (66181, 'frame_done', 66181))
        self.assertEqual(bench_trace.gap_context(records), [
            {'at_us': 66181, 'gap_us': 66181,
             'counts': {'frame_done': 1, 'http_read': 1, 'chunk_received': 1,
                        'verify_start': 1, 'verify_end': 1}}])
        damaged = lines[:]
        damaged[1] = damaged[1].replace(damaged[1].split()[3], '00000000', 1)
        with self.assertRaisesRegex(ValueError, 'checksum'):
            bench_trace.decode(damaged)
        with self.assertRaisesRegex(ValueError, 'incomplete'):
            bench_trace.decode(lines[:-1])
        snapshots = [{'t': t, 'host_s': t/1000, 'video_frames': f}
                     for t, f in ((1000, 20), (2000, 49), (3000, 80), (5000, 139))]
        self.assertEqual(benchrun.video_second_rates(snapshots, [{'started_s': 1.5, 'host_s': 5.1}]), [31.0])
        self.assertEqual(benchrun.video_second_rates(snapshots, [{'play_t_ms': '1500/3000'}]), [])
        self.assertEqual(benchrun.video_second_rates(snapshots, [{'play_t_ms': '1500/3001'}]), [31.0])

    def test_trace_stamp_order_and_erase(self):
        lines = trace_lines([(0, 0, 0), (33000, 0, 33000), (-23000, 7, 0),
                             (0, 4, 1000), (17000000, 8, 17000), (23000, 1, 0xffffff)],
                            first=0xfffffff0, stamp_order=True)
        _, records = bench_trace.decode(lines)
        self.assertEqual(records, [(0, 'frame_done', 0), (10000, 'erase_start', 0),
                                  (10000, 'http_read', 1000), (33000, 'frame_done', 33000),
                                  (17010000, 'erase_end', 17000), (17033000, 'late_frame', 17000000),
                                  (17033000, 'frame_done', 17000000)])
        self.assertEqual(bench_trace.gap_context(records), [
            {'at_us': 17033000, 'gap_us': 17000000, 'counts': {'erase_end': 1}}])
        BUILD.mkdir(exist_ok=True, parents=True)
        with TemporaryDirectory(dir=BUILD) as scratch:
            path = Path(scratch) / 'trace.csv'
            bench_trace.write_csv(path, records)
            with path.open(newline='', encoding='utf-8') as stream:
                rows = list(csv.DictReader(stream))
            self.assertEqual([row['capped'] for row in rows], ['0'] * 5 + ['1', '1'])
            self.assertEqual(rows[-1]['value'], '17000000')

    def test_ab_dry_run_and_audit_exception(self):
        ab = Path(bench_ab.__file__)
        result = subprocess.run([sys.executable, '-B', str(ab), '--dry-run', '--session', 'fixture',
                                 '--variant', 'A=CC35_SIV_OTA=1 CC35_LZ4_FAST=0',
                                 '--variant', 'B=CC35_SIV_OTA=1 CC35_MEDIA_PRIO=2 CC35_BENCH_TRACE=0 '
                                              'CC35_VIDEO_PROFILE=1 CC35_VIDEO_PREFETCH=cpu '
                                              'CC35_VIDEO_XFER=host16dmem',
                                 '--order', 'A', 'B', 'A', '--port', 'offline-port', '--serial', 'fixture',
                                 '--credentials', 'build/fixture.json', '--scenarios', 'B2', 'T1', 'T2',
                                 '--caps', '250', '--siv', 'build/fixture.siv'],
                                check=True, capture_output=True, text=True)
        self.assertIn('03-A', result.stdout)
        self.assertEqual(result.stdout.count('scripts/flash.ps1 -Serial fixture'), 3)
        self.assertIn('--scenarios B2 T1 T2 --caps 250', result.stdout)
        self.assertEqual(result.stdout.count('Trace capture skipped for trace=0.'), 1)
        self.assertEqual(result.stdout.count('CC35_BENCH_TRACE=1'), 2)
        self.assertIn("'lz4_fast': 2, 'video_prefetch': 'cpu', 'video_xfer': 'host16dmem'", result.stdout)
        self.assertEqual(result.stdout.count("'lz4_fast': 0"), 2)
        self.assertIn("'prio': 'media-high'", result.stdout)
        self.assertEqual(bench_ab.expected_info(bench_ab.variant('A=CC35_SIV_OTA=0')[1])['trace'], 0)
        self.assertEqual(bench_ab.expected_info(bench_ab.variant('A=CC35_BENCH_TRACE=1')[1])['trace'], 1)
        failure = SimpleNamespace(returncode=1, stdout=bench_ab.AUDIT_EXCEPTION +
                                  '\nBUILD-FW error: Firmware placement audit failed.\n')
        self.assertTrue(bench_ab.accepted_build(failure, bench_ab.variant('A=CC35_SIV_OTA=1')[1]))
        self.assertFalse(bench_ab.accepted_build(failure, bench_ab.variant('A=CC35_SIV_OTA=0')[1]))
        failure.stdout = failure.stdout.replace('64 KiB', '63 KiB')
        self.assertFalse(bench_ab.accepted_build(failure, bench_ab.variant('A=CC35_SIV_OTA=1')[1]))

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
