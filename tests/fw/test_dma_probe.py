"""Probe tool helpers (M1c); never imports CCS scripting."""
import importlib.util
from pathlib import Path
import unittest

path = Path(__file__).resolve().parents[2] / "tools" / "dma_abort_watch.py"
spec = importlib.util.spec_from_file_location("dma_abort_watch", path)
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)


class Tests(unittest.TestCase):
    def test_linked_words_match_board_run(self):
        # Values read back on board #2X, 2026-11-20 (they halted only on ABORT).
        self.assertEqual(probe.dwt_words("linked"), [
            (0xE0001020, 0x41A01010), (0xE0001030, 2), (0xE0001028, 0x80D), (0xE0001038, 0x81B),
            (0xE0001040, 0x41A02010), (0xE0001050, 2), (0xE0001048, 0x80D), (0xE0001058, 0x81B),
        ])

    def test_plain_words(self):
        self.assertEqual(probe.dwt_words("plain", tx=2, rx=3), [
            (0xE0001020, 0x41A03010), (0xE0001028, 0x815),
            (0xE0001040, 0x41A04010), (0xE0001048, 0x815),
        ])

    def test_symbolize(self):
        symbols = [(0x14098B20, "SPIWFF3DMA_transferCancel"), (0x14109480, "DMAWFF3_disableChannel")]
        self.assertEqual(probe.symbolize(0x1410948E, symbols), "DMAWFF3_disableChannel+0xe")
        self.assertEqual(probe.symbolize(0x14000000, symbols), "?")


if __name__ == "__main__":
    unittest.main()
