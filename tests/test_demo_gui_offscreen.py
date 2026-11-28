"""Exercise the main window at the supported screen sizes without a display."""

import os
from pathlib import Path
import sys
import time
import unittest

os.environ.setdefault('QT_QPA_PLATFORM', 'offscreen')
# The offscreen platform has no font database of its own; without the Windows fonts every glyph
# renders as a box and the text-fit checks measure the wrong widths.
if os.name == 'nt':
    os.environ.setdefault('QT_QPA_FONTDIR', os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts'))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

try:
    from PySide6.QtWidgets import QApplication, QLabel, QPushButton, QComboBox, QWidget
except ModuleNotFoundError as error:
    if error.name != 'PySide6':
        raise
    print('GUI smoke test requires PySide6.')
    raise SystemExit(77) from None

from demo_gui.replay import Replay
from demo_gui.settings import DEFAULT_PATH, ROOT, Settings
from demo_gui.window import Window


class WindowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def test_dashboard_fits_at_supported_sizes(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        for size in ((1280, 720), (1366, 768), (1536, 864), (1920, 1080)):
            for lite in (False, True):
                with self.subTest(size=size, lite=lite):
                    window.resize(*size)
                    window.show()
                    ota = dict(running_slot=2, trial=True, accept=True,
                               slots=[dict(slot=2, version='0.2.0.0')]) if lite else {}
                    window.receive('connection', dict(board=True, ip='192.0.2.28',
                                   product=not lite, version='', ota=ota, noaudio=True,
                                   demos=() if lite else ('widgets', 'benchmark', 'stress', 'music')))
                    window.receive('summary', '150 KB/s · 30.0 fps · 0 dropped · audio OK')
                    window.receive('fan', (2450, 50))
                    window.show_result({'ok': True, 'kb_s': 150})
                    window.refresh()
                    self.app.processEvents()
                    self.app.processEvents()
                    self.assertEqual((window.width(), window.height()), size)
                    # Down to 1280x720 the dashboard fills the window and does not scroll.
                    scroll = window.centralWidget()
                    self.assertEqual(scroll.horizontalScrollBar().maximum(), 0)
                    self.assertEqual(scroll.verticalScrollBar().maximum(), 0)
                    self.assertEqual(window.version.isVisible(), lite)
                    self.assertFalse(window.engineering.isVisible())
                    self.assertEqual(window.install.isVisible(), lite)
                    for widget in window.findChildren(QWidget):
                        if widget.isVisible() and isinstance(widget, (QLabel, QPushButton, QComboBox)):
                            parent = widget.parentWidget()
                            self.assertTrue(parent.rect().contains(widget.geometry()), widget.objectName() or type(widget))
                            if isinstance(widget, QLabel) and widget.text():
                                if not widget.wordWrap():
                                    self.assertGreaterEqual(widget.contentsRect().width(),
                                                            widget.fontMetrics().horizontalAdvance(widget.text()),
                                                            widget.text())
                                else:
                                    self.assertGreaterEqual(widget.height(), widget.heightForWidth(widget.width()),
                                                            widget.text())
                    for chart in (window.fps.chart, window.cpu.chart, window.rpm.chart, window.speed.chart):
                        self.assertGreater(chart.plot_rect().width(), 0)
                        self.assertGreater(chart.plot_rect().height(), 30)
                    # Cards stretch with the window: nothing is left empty below the last card.
                    bottom = window.status.mapTo(window, window.status.rect().bottomLeft()).y()
                    self.assertLess(window.height() - bottom, 30)
        window.close()

    def test_engineering_panel_fits_on_a_full_hd_screen(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        window.resize(1920, 1080)
        window.show()
        window.toggle_engineering(True)
        self.app.processEvents()
        self.app.processEvents()
        self.assertTrue(window.engineering.isVisible())
        self.assertEqual(window.centralWidget().verticalScrollBar().maximum(), 0)
        window.close()

    def test_replay_buttons_and_signal_delivery(self):
        replay = Replay(ROOT / 'tests/fixtures/demo_gui/showcase.log')
        window = Window(Settings(), DEFAULT_PATH, replay)
        window.resize(1366, 768)
        window.show()
        try:
            self.wait_for(window.av.isEnabled)
            window.av.click()
            self.wait_for(lambda: not window.busy and 'audio OK' in window.summary.text())
            window.silent.click()
            self.wait_for(lambda: not window.busy and 'audio off' in window.summary.text())
        finally:
            window.close()
            self.wait_for(lambda: not window.isVisible())

    def wait_for(self, condition):
        deadline = time.monotonic() + 8
        while not condition() and time.monotonic() < deadline:
            self.app.processEvents()
            time.sleep(0.01)
        self.assertTrue(condition())


if __name__ == '__main__':
    unittest.main()
