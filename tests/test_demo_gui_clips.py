from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, call, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from demo_gui import clips  # noqa: E402
from demo_gui.settings import Settings  # noqa: E402
from demo_gui.workers import BoardWorker  # noqa: E402


class ClipListTest(unittest.TestCase):
    def good(self, **change):
        return {'clips': [dict(name='A', pack='build/a.bin', clip='clip_a') | change]}

    def test_valid_list_is_read_in_order(self):
        data = {'clips': [dict(name='A', pack='build/a.bin', clip='a'),
                          dict(name='B', pack='build/b.bin', clip='b', note='hi')]}
        self.assertEqual([c.name for c in clips.parse(data)], ['A', 'B'])

    def test_bad_lists_are_rejected(self):
        for data in ([], {'clips': 1}, {'clips': [], 'x': 1}, {'clips': [1]},
                     self.good(clip='has space'), self.good(clip='x' * 26), self.good(name=''),
                     self.good(name='a\nb'), self.good(extra=1), self.good(pack=''),
                     self.good(pack='build/secrets/x.bin'),
                     {'clips': self.good()['clips'] * 2}):
            with self.subTest(data=data), self.assertRaises(ValueError):
                clips.parse(data)

    def test_missing_file_means_no_list_and_bad_json_is_reported(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
            path = Path(directory) / 'clips.json'
            self.assertEqual(clips.load(path), ())
            path.write_text('{nope', encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'not valid JSON'):
                clips.load(path)

    def test_the_shipped_list_is_valid(self):
        path = ROOT / 'build/clips/clips.json'
        if path.exists():
            self.assertTrue(clips.load(path))


class SamePackSizeTest(unittest.TestCase):
    def setUp(self):
        self.worker = BoardWorker(Settings(), Mock())
        self.worker.ip = '192.0.2.1'
        self.worker.command = Mock()
        self.worker.network.submit = Mock()
        self.worker.wait = Mock()

    def listing(self, size):
        return ('ASSET OK', [f'ASSET LIST src=psram restored=0 seq=1 bytes={size} entries=2',
                             'v_real type=VIDEO 240x240 frames=150 fps=30/1',
                             'v_real_audio type=AUDIO 44100x2'])

    def run_with_size(self, board, local):
        self.worker.command.reset_mock()
        self.worker.network.submit.reset_mock()
        self.worker.command.side_effect = [('ASSET OK', []), self.listing(board),
                                           ('ASSET OK', []), self.listing(local)]
        with patch.object(Path, 'stat', return_value=Mock(st_size=local)):
            self.worker.ensure_clip('psram', 'v_real', True)
        return self.worker.network.submit.call_count

    def test_matching_size_skips_the_upload_and_a_different_size_uploads(self):
        self.assertEqual(self.run_with_size(1000, 1000), 0)
        self.assertEqual(self.run_with_size(1000, 2000), 1)


if __name__ == '__main__':
    unittest.main()
