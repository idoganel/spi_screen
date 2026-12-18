"""Offline integration and guard checks for the private release tool."""

from datetime import date
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / 'build'
SCRIPT = ROOT / 'tools/export_public.py'
sys.path.insert(0, str(SCRIPT.parent))
import export_public as public


class ExportTest(unittest.TestCase):
    def setUp(self):
        BUILD.mkdir(exist_ok=True)
        temp = tempfile.TemporaryDirectory(dir=BUILD)
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)

    def cli(self, *args, success=True):
        result = subprocess.run([sys.executable, '-B', SCRIPT, *args], cwd=ROOT,
                                capture_output=True, text=True, errors='replace')
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result.stdout if success else result.stderr

    def test_head_export(self):
        out = self.folder / 'public'
        log = self.cli('--dest', out, '--copyright', 'Example Authors', '--allow-dirty')
        self.assertIn('Rule totals:', log)
        self.assertIn('Leak check passed', self.cli('--check', out))
        names = {path.relative_to(out).as_posix() for path in out.rglob('*')}
        self.assertFalse([name for name in names if public.denied(name)])
        for name in ('AGENTS.md', '.git', 'docs/tasks', 'docs/ROADMAP.md', 'docs/PLAN.md',
                     'tools/export_public.py', 'tools/export_public_rules.py', 'tools/export_public',
                     'tests/test_export_public.py', 'third_party/lvgl/examples/libs/ffmpeg/birds.mp4'):
            self.assertNotIn(name, names)
        self.assertIn(f'Copyright (c) {date.today().year} Example Authors',
                      (out / 'LICENSE').read_text(encoding='utf-8'))
        self.assertNotIn('export_public', (out / 'CMakeLists.txt').read_text(encoding='utf-8'))
        licence = 'third_party/lvgl/LICENCE.txt'
        self.assertEqual((out / licence).read_bytes(), public.git('show', 'HEAD:' + licence))
        self.assertIn('tools/demo_clips.py', (out / 'README.md').read_text(encoding='utf-8'))
        for doc in [out / 'README.md', *(out / 'docs').glob('*.md')]:
            content = doc.read_text(encoding='utf-8')
            self.assertNotRegex(content, r'(?i)(?:hardware-profile|spi-pinmux|benchmarks|wifi|TODO)\.md')
            for link in public.LINK.finditer(content):
                target = public.local_target(doc.relative_to(out).as_posix(), link[3])
                if target:
                    self.assertIn(target, names, f'{doc.name}: {link[0]}')
        led = 'docs/led-poc.md' if 'docs/led-poc.md' in names else 'docs/led.md'
        self.assertIn('SPI0 reset guard', (out / led).read_text(encoding='utf-8'))
        probe = out / 'third_party/lvgl/SECURITY.md'
        with probe.open('a', encoding='utf-8') as file:
            file.write('\nleak@example.org\n')
        self.assertIn('SECURITY.md:', self.cli('--check', out, success=False))

    def test_findings(self):
        seed = self.folder / 'seed.txt'
        patterns = ['ido42', r'C:\Users', 'C:/Users', 'TiRa', 'wifi-tira', 'LS420DOM',
                    'LS4205DO', '#2X', 'doom_cc35', 'secrets/', 'chip-limits',
                    'software-limitations', 'handoff', 'docs/tasks', 'codex', 'Claude',
                    'Astra', 'Bitdefender', 'COM27', 'a+b@example.com', '10.0.0.1',
                    '172.16.1.2', '172.31.255.254', '192.168.2.1']
        seed.write_text('\n'.join(patterns), encoding='utf-8')
        (self.folder / 'nested').mkdir()
        (self.folder / 'nested/KEY.PEM').touch()
        (self.folder / '.codex-local').mkdir()
        problems = self.cli('--check', self.folder, success=False)
        for line in range(1, len(patterns) + 1):
            self.assertIn(f'seed.txt:{line}:', problems)
        self.assertIn('nested/KEY.PEM:1:', problems)
        self.assertIn('.codex-local:1:', problems)
        for name in ('docs/handoff-more.md', 'docs/tasks/foo.md', 'tools/Secrets/a',
                     'test/a.SIV', 'media/movie', 'foo/BUILD/bar', 'tools/key.der'):
            self.assertTrue(public.denied(name), name)

    def test_guards(self):
        self.assertIn('--copyright', self.cli('--dest', self.folder, success=False))
        args = ['--allow-dirty', '--copyright', 'Authors', '--dest']
        for path in (ROOT, ROOT / 'ui', ROOT / 'tools' / 'new-folder'):
            self.assertIn('Refusing', self.cli(*args, path, success=False))
        keep = self.folder / 'keep.txt'
        keep.write_text('untouched', encoding='utf-8')
        marker = self.folder / public.MARKER
        for stamp in (None, b'not our marker'):
            if stamp:
                marker.write_bytes(stamp)
            self.assertIn('marker', self.cli(*args, self.folder, '--clean', success=False))
        marker.write_bytes(public.STAMP)
        self.assertIn('--clean', self.cli(*args, self.folder, success=False))
        self.assertEqual(keep.read_text(encoding='utf-8'), 'untouched')
        public.prepare(self.folder, {}, clean=True)
        self.assertEqual(list(self.folder.iterdir()), [marker])

    def test_links_and_pointers(self):
        source = (b'See [plan](PLAN.md).\n| [log](old.md) |\n'
                  b'[Video](internal.md) runs. See [audio](audio.md#pins).\n')
        content, hits = public.rewrite('docs/example.md', source, {'docs/audio.md'})
        self.assertEqual(content, b'Video runs. See [audio](audio.md#pins).\n')
        self.assertEqual(hits, {'pointer': 2, 'unlink': 1})

    def test_private_test_is_removed_after_commit(self):
        text = (ROOT / 'CMakeLists.txt').read_bytes().replace(b'\r\n', b'\n')
        clean, hits = public.rewrite('CMakeLists.txt', text, set())
        self.assertEqual(hits['private-test'], 1)
        self.assertNotIn(b'export_public', clean)


if __name__ == '__main__':
    unittest.main()
