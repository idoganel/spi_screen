"""No COM, sockets, subprocess join or credentials: recorded/fake serial only."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import perfrun
import tracejson


class FakeSerial:
    def __init__(self):
        self.commands, self.pending, self.now = [], [], 0
    def write(self, data):
        command = data.decode().strip()
        self.commands.append(command)
        reply = ('SYS RESET OK' if command == 'SYS RESET' else
                 'SYS LOG OK' if command.startswith('SYS LOG') else
                 'SYS CPU window_ms=1000' if command == 'SYS CPU' else
                 'SYS MEM END' if command == 'SYS MEM' else
                 'ASSET AV av_motion frames=300 late=0 dropped=0 error=0' if command.startswith('ASSET PLAY') else
                 'SYS t=1000 cpu_idle=50 fps=60 p95_ms=10 spi_pct=20 heap_min=1000' if command == 'SYS STATS' else
                 'STATE speed=0' if command.startswith('INPUT') else 'LV OK')
        self.pending.extend([('> ' + command + '\n').encode(), reply.encode() + b'\n'])
        return len(data)
    def readline(self):
        self.now += 0.1
        return self.pending.pop(0) if self.pending else b'SYS t=1000 cpu_idle=50 fps=60 p95_ms=10 spi_pct=20 heap_min=1000\n'
    def flush(self):
        pass


class Tests(unittest.TestCase):
    def test_recorded_parse(self):
        rows = [perfrun.parse_line(line) for line in Path(__file__).with_name('fixtures').joinpath('sys-transcript.txt').read_text().splitlines()]
        rows = [row for row in rows if row]
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[-1]['future_field'], 7)
        self.assertEqual(rows[0]['fps'], 61.0)
        row = perfrun.parse_line('SYS t=1000 cpu_idle=50 fps=0.000 p95_ms=0.000 spi_pct=0 heap_min=1000 '
                                 'spi_bytes=0 spi_busy=0 vgap_max_us=17000000 video_age_ms=33 erase_ms=16966')
        self.assertEqual((row['vgap_max_us'], row['video_age_ms'], row['erase_ms']), (17000000, 33, 16966))
        for line in ('SYS t=1 cpu_idle=2', 'SYS t=x', 'SYS t=1 t=2', 'SYS t=nan'):
            with self.assertRaises(ValueError):
                perfrun.parse_line(line)

    def test_matrix_and_reports(self):
        port = FakeSerial(); console = perfrun.Console(port, clock=lambda: port.now)
        console.catalog = {'av_motion': 5, 'av_sync_cheap': 5}
        for name in perfrun.SCENARIOS[:-1]:
            perfrun.run_scenario(console, name, 1, 250, 0)
        self.assertIn('INPUT -1000', port.commands)
        self.assertIn('LV MODE dmem16', port.commands)
        self.assertIn('ASSET PLAY av_motion 1', port.commands)
        self.assertEqual(port.commands[-1], 'SYS LOG off')
        self.assertFalse(any('FLASH' in command for command in port.commands))
        root = Path(__file__).resolve().parents[1] / 'build/m1'
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root) as directory:
            perfrun.write_reports(console.rows, Path(directory), console.diagnostics)
            for filename in ('telemetry.csv', 'summary.md', 'charts.html'):
                self.assertGreater((Path(directory) / filename).stat().st_size, 100)
            self.assertNotIn('https://', (Path(directory) / 'charts.html').read_text())

    def test_safety_and_timeout(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            perfrun.main(['--out', 'build/m1/unused'])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            perfrun.main(['--port', 'FAKE', '--out', 'build/m1/unused', '--period', '249'])
        port = FakeSerial(); console = perfrun.Console(port, clock=lambda: port.now)
        with self.assertRaises(TimeoutError):
            console.command('LV RESUME', 'impossible', timeout=0.5)
        with self.assertRaises(ValueError):
            perfrun.run_scenario(console, 'av_motion', 1, 250, 0)
        self.assertEqual(port.commands[-1], 'SYS LOG off')

    def test_trace_wrap_and_ring_edges(self):
        data = 'TRACE tick=4294967290 tag=4 phase=E\nTRACE tick=4294967292 tag=0 phase=B\nTRACE tick=2 tag=0 phase=E\n'
        events = tracejson.convert(data)['traceEvents']
        self.assertEqual(len(events), 1)
        self.assertEqual(events[0]['dur'], 48)
        self.assertEqual(events[0]['name'], 'refresh')

    def test_upload_failure_cleanup(self):
        port = FakeSerial(); console = perfrun.Console(port, clock=lambda: port.now)
        def fail_upload():
            raise RuntimeError('fake failure; no network')
        with self.assertRaises(RuntimeError):
            perfrun.run_scenario(console, 'wifi-upload', 0.25, 250, 0, fail_upload)
        self.assertEqual(port.commands[-1], 'SYS LOG off')


if __name__ == '__main__':
    unittest.main()
