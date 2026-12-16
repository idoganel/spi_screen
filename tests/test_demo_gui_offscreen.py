"""Exercise the main window at the supported screen sizes without a display."""

import os
from pathlib import Path
import sys
import time
import unittest
from unittest.mock import Mock, patch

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

from tempfile import TemporaryDirectory

import siv_pack
from demo_gui.analysis import load_report
from demo_gui.protocol import Sample, TransferProgress
from demo_gui.recorder import JOURNAL
from demo_gui.replay import Replay
from demo_gui.settings import DEFAULT_PATH, ROOT, Settings, Update, load
from demo_gui.window import Window


class WindowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def test_dashboard_fits_at_supported_sizes(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        for size in ((1280, 720), (1366, 768), (1536, 864), (1920, 1080)):
            # verify: product that only verifies (also today's firmware); lite: SIV lite image without BENCH INFO
            # ota=; install: product image with ota=install (O1c).
            for mode in ('verify', 'lite', 'install'):
                lite, installs = mode == 'lite', mode != 'verify'
                with self.subTest(size=size, mode=mode):
                    window.resize(*size)
                    window.show()
                    ota = dict(running_slot=2, trial=True, accept=True,
                               slots=[dict(slot=2, version='0.2.0.0')]) if installs else {}
                    window.receive('connection', dict(board=True, ip='192.0.2.28',
                                   product=not lite, version='', ota=ota, noaudio=True,
                                   ota_mode='' if lite else mode, flash_mb=0 if lite else 16,
                                   tasklog=mode == 'install', spi_hz=40000000,
                                   demos=() if lite else ('widgets', 'benchmark', 'stress', 'music')))
                    threads = mode == 'install'
                    window.cpu_view.button(int(threads)).click()
                    window.receive('threads', ([(name, i + 10) for i, name in enumerate((
                        'lcd_console', 'lvgl', 'audio', 'tcpip_threa', 'http_accept',
                        'cme', 'transport', 'long_unknown_thread'))], 3, 21))
                    link = Sample(0.5, 15, 0, 0, 0, 40, False, 1400, 28)
                    window.receive('display_link', (link, 1) if threads else None)
                    # The longest realistic SSID (32 bytes) must be shortened, not clipped or push the card wider.
                    window.receive('net', dict(state='connected', ssid='Tira-Guest-Network-With-A-Long-Name', ip='192.0.2.28',
                                   rssi=-52, channel=6, uptime_ms=754000, session_bytes=4_259_000,
                                   profiles=('Tira-Guest-Network-With-A-Long-Name', 'Lab')))
                    window.receive('summary', 'Flash · 150 KB/s · 30.0 fps · 0 dropped · audio OK')
                    window.receive('fan', (2450, 50))
                    window.show_result({'ok': True, 'kb_s': 150})
                    window.receive('play_stats', dict(playing=True, audio=True, p99_us=25700, late=1, dropped=0,
                                                      underruns=1, min_ring=3, ring=4, audio_format=(44100, 2)))
                    window.receive('receive_rate', (230, True))
                    window.receive('transfer_done', (227, False))
                    facts = '4.77 MB · 21.0 s · 227 KB/s avg · 18% CPU · 0 dropped'
                    if installs:
                        facts += ' · erase/start 220 ms · max write 4.6 ms'
                    window.receive('update_facts', facts)
                    window.refresh()
                    self.app.processEvents()
                    self.app.processEvents()
                    self.app.processEvents()
                    self.assertEqual((window.width(), window.height()), size)
                    # Down to 1280x720 the dashboard fills the window and does not scroll.
                    scroll = window.centralWidget()
                    self.assertEqual(scroll.horizontalScrollBar().maximum(), 0)
                    self.assertEqual(scroll.verticalScrollBar().maximum(), 0)
                    self.assertEqual(window.version.isVisible(), installs)
                    self.assertFalse(window.engineering.isVisible())
                    self.assertEqual(window.install.isVisible(), installs)
                    # Pre-erase is for the 16 MB product only; the lite image erases as part of its install.
                    self.assertEqual(window.pre_erase.isVisible(), mode == 'install')
                    # The install connections above are a trial, where the inactive slot is the rollback image.
                    if installs:
                        self.assertFalse(window.pre_erase.isEnabled())
                    # Video loop needs a product image and Wi-Fi (Stop travels over Wi-Fi).
                    self.assertEqual(window.video_loop.isEnabled(), not lite)
                    self.assertTrue(window.video_loop.isVisible())
                    self.assertEqual(window.thread_view.isVisible(), threads)
                    # The Display link card keeps its place; without counters its values are greyed out.
                    self.assertTrue(window.link_bar.isVisible() and window.display_link.chart.isVisible())
                    self.assertEqual(window.display_link.value.text(), '1.40 MB/s' if threads else '— MB/s')
                    self.assertEqual(window.display_link.detail.text(),
                                     'of 5.0 MB/s' if threads else 'Not reported by this image')
                    self.assertEqual(window.link_busy.text(), '28 % busy' if threads else '')
                    if threads:
                        # Counted across the sub-tests, which share one window.
                        self.assertRegex(window.link_errors.text(), r'^\d+ SPI errors?$')
                    self.assertEqual(window.chip.isVisible() and window.cpu.chart.isVisible(), not threads)
                    if threads:
                        self.assertEqual(window.thread_rows[0][0].toolTip(), 'lcd_console')
                        self.assertEqual(window.thread_rows[0][0].full, 'Display + video')
                        self.assertEqual(window.cpu_free.text(), '21% free')
                        self.assertGreater(window.display_link.chart.plot_rect().height(), 30)
                        # Rows that do not fit 1280x720 are folded into Other, never shown with elided names.
                        shown = [row for row in window.thread_rows if row[0].isVisible()]
                        self.assertGreaterEqual(len(shown), 3)
                        self.assertEqual(shown[0][0].text(), 'Display + video')
                        for name, _, _ in shown[:-1]:
                            self.assertEqual(name.text(), name.full)
                        if size[1] >= 1080:
                            self.assertEqual(len(shown), 8)
                    self.assertEqual(len(window.steps.names), 6 if installs else 2)
                    self.assertEqual(window.capability.text.text().split(' · ')[0],
                                     'Install enabled' if installs else 'Verify only')
                    self.assertTrue(window.profile.isVisible())
                    self.assertTrue(window.link.isVisible() and window.reconnect.isEnabled())
                    self.assertEqual(window.p99.text(), 'p99 25.7 ms of 33.3')
                    self.assertEqual(window.frame_counts.text(), 'late 1 · dropped 0')
                    self.assertEqual(window.audio_state.text(), 'Playing 44.1 kHz stereo')
                    self.assertIn('color:', window.underruns.styleSheet())
                    self.assertEqual(window.buffer_min.text(), 'buffer min 3/4')
                    self.assertEqual(window.update_facts.text(), facts)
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
                    for chart in (window.fps.chart, window.display_link.chart, window.rpm.chart, window.speed.chart,
                                  *([] if threads else [window.cpu.chart])):
                        self.assertGreater(chart.plot_rect().width(), 0)
                        self.assertGreater(chart.plot_rect().height(), 30)
                    # Cards stretch with the window: nothing is left empty below the last card.
                    bottom = window.status.mapTo(window, window.status.rect().bottomLeft()).y()
                    self.assertLess(window.height() - bottom, 30)
        window.close()

    def test_install_stays_pressable_while_a_loop_plays(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        window.resize(1536, 864)
        window.show()
        ota = dict(running_slot=1, trial=False, accept=False, slots=[dict(slot=1, version='0.8.0.0')])
        window.receive('connection', dict(board=True, ip='192.0.2.28', product=True, version='0.8.0.0', ota=ota,
                                          ota_mode='install', flash_mb=16, noaudio=True, demos=()))
        window.receive('busy', False)
        window.refresh_controls()
        self.assertTrue(window.install.isEnabled() and window.video_loop.isEnabled())
        # A loop is running: the panel is busy, but Install still works.
        window.worker = Mock()
        window.video_loop.click()
        window.receive('play', (True, None))
        self.assertTrue(window.install.isEnabled())
        self.assertFalse(window.video_loop.isEnabled())
        window.install.click()
        self.assertTrue(window.live_busy)
        self.assertFalse(window.install.isEnabled())
        window.receive('result', dict(ok=False, reason='tag'))
        self.assertFalse(window.live_busy)
        self.assertTrue(window.install.isEnabled())
        window.install.click()
        self.assertEqual(window.worker.request_live_install.call_count, 2)
        window.receive('result', dict(ok=True, staged=True))
        self.assertFalse(window.install.isEnabled() or window.stop.isEnabled())
        self.assertFalse(window.reboot.isEnabled())
        # Even a staged slot must not enable Reboot before playback and cleanup are done.
        window.receive('connection', dict(board=True, ip='192.0.2.28', product=True, version='0.8.0.0',
                                          ota=dict(ota, reboot_pending=True), ota_mode='install', flash_mb=16,
                                          noaudio=True, demos=()))
        self.assertFalse(window.reboot.isEnabled())
        window.receive('play', (False, None))
        self.assertFalse(window.reboot.isEnabled())
        window.receive('busy', False)
        self.assertTrue(window.reboot.isEnabled())
        window.worker = None
        # Frame timing shows a freeze that the frame-time histogram never sees.
        base = dict(playing=True, audio=False, p99_us=25700, late=0, dropped=0, underruns=0, min_ring=3, ring=4,
                    audio_format=None, still_ms=0, worst_gap_ms=0)
        window.show_play_stats(base)
        self.assertEqual(window.frame_counts.text(), 'late 0 · dropped 0')
        window.show_play_stats(dict(base, still_ms=7200, worst_gap_ms=7200))
        self.assertEqual(window.frame_counts.text(), 'late 0 · dropped 0 · STILL 7.2 s')
        window.show_play_stats(dict(base, playing=False, worst_gap_ms=7509))
        self.assertEqual(window.frame_counts.text(), 'late 0 · dropped 0 · longest still 7.5 s')
        window.close()

    def test_fan_controls_pause_but_readings_continue_for_every_play(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        window.receive('connection', dict(board=True, ip='192.0.2.28', product=True, version='0.8.0.0',
                                          ota={}, ota_mode='install', flash_mb=16, tasklog=True, demos=()))
        window.worker = Mock()
        for button, audio in ((window.video, None), (window.video_loop, None), (window.av, True), (window.silent, False)):
            with self.subTest(button=button.text()):
                button.click()
                window.receive('play', (True, audio))
                self.assertEqual(window.install.isEnabled(), button is window.video_loop)
                for control in (*window.presets, window.slider):
                    self.assertFalse(control.isEnabled())
                    self.assertIn('between plays', control.toolTip())
                window.receive('fan_stream', (2940, 60, 2940))
                self.assertEqual(window.rpm.value.text(), '2,940 RPM')
                self.assertEqual(window.slider.value(), 60)
                window.worker.fan.assert_not_called()
                window.receive('play', (False, audio))
                for control in (*window.presets, window.slider):
                    self.assertTrue(control.isEnabled())
                    self.assertFalse(control.toolTip())
                window.receive('busy', False)
        window.worker = None
        window.close()

    def test_network_card_states_and_values(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        window.resize(1280, 720)
        window.show()
        window.receive('connection', dict(board=True, ip='10.100.102.28', product=True, version='0.3.0.0',
                                          ota={}, ota_mode='install', flash_mb=16, noaudio=True, demos=()))
        net = dict(state='connected', ssid='Tira-Guest', profiles=('Tira-Guest',), ip='10.100.102.28',
                   rssi=-52, channel=6, uptime_ms=754000, session_bytes=4_259_000)
        window.receive('net', net)
        self.app.processEvents()
        texts = {widget: widget.text() for widget in (window.ssid, window.ip, window.rssi, window.channel,
                                                      window.link_up, window.sent, window.link.text, window.wifi.text)}
        self.assertEqual(list(texts.values()), ['Tira-Guest', '10.100.102.28', '-52 dBm', '6', '12 min 34 s', '4.3 MB',
                                                'Connected', 'Wi-Fi 10.100.102.28'])
        self.assertEqual((window.bars.bars, window.link.state, window.profile.isVisible()), (4, 'ok', False))
        self.assertTrue(window.reconnect.isEnabled())
        self.assertEqual((window.running.text(), window.capability.text.text()),
                         ('Running 0.3.0.0', 'Install enabled · 16 MB flash'))
        # The link drops: the card and the header both say so, and the numbers that no longer apply go blank.
        window.receive('net', dict(net, state='lost', rssi=None, uptime_ms=None, ip=''))
        self.assertEqual((window.link.text.text(), window.link.state, window.wifi.text.text(), window.wifi.state),
                         ('Lost', 'bad', 'Wi-Fi lost', 'bad'))
        self.assertEqual((window.ip.text(), window.rssi.text(), window.link_up.text(), window.bars.bars),
                         ('—', '—', '—', 0))
        # Nothing that needs the network can start until the board is back.
        self.assertFalse(window.av.isEnabled() or window.verify.isEnabled())
        window.receive('net', dict(net, state='connecting', rssi=None, uptime_ms=None, ip=''))
        self.assertEqual((window.link.text.text(), window.wifi.text.text()), ('Connecting…', 'Wi-Fi connecting…'))
        window.receive('net', net)
        self.assertTrue(window.av.isEnabled() and window.verify.isEnabled())
        window.receive('progress', TransferProgress(45000, 150000, 148.0, 150000, True))
        self.assertEqual(window.progress.value(), 300)
        self.assertEqual(window.update_message.text(), '30% · 148 KB/s · ETA 1 s')
        window.receive('receive_rate', (148.0, True))
        self.assertEqual(window.speed.value.text(), '148 KB/s')
        window.receive('progress', TransferProgress(150000, 150000, 150.0, 150000, True))
        self.assertEqual(window.update_message.text(), 'Waiting for board verdict…')
        window.receive('transfer_done', (150, False))
        window.receive('receive_rate', (0, True))
        self.assertEqual((window.speed.value.text(), window.speed.detail.text()), ('0 KB/s', 'last transfer 150 KB/s'))
        self.assertEqual([values[0] for _, values in window.speed.chart.samples], [148, 0])
        window.receive('receive_rate', (None, False))
        window.receive('progress', TransferProgress(45000, 150000, 148.0, 45000, False))
        self.assertIn('PC', window.update_message.toolTip())
        window.receive('receive_rate', (None, False))
        self.assertEqual(window.speed.value.text(), '148 KB/s')
        # The board disappears: the card goes offline but keeps the session total.
        window.receive('connection', dict(board=False, ip='', product=False, version='', ota={}, noaudio=True,
                                          demos=(), ota_mode='', flash_mb=0))
        self.assertEqual((window.link.text.text(), window.sent.text(), window.reconnect.isEnabled()),
                         ('Offline', '4.3 MB', False))
        window.close()

    def test_console_stream_is_opt_in_rate_limited_and_copy_matches_view(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        window.receive('log', 'SYS LOG OK')
        window.receive('stream_line', 'SYS t=500')
        self.assertEqual(window.raw.toPlainText(), 'SYS LOG OK')
        window.show_stream.setChecked(True)
        with patch('demo_gui.window.time.monotonic', side_effect=[10, 10.5, 11]):
            for t in (1000, 1500, 2000):
                window.receive('stream_line', f'SYS t={t}')
        self.assertEqual(window.raw.toPlainText(), 'SYS LOG OK\nSYS t=1000\nSYS t=2000')
        copy = next(button for button in window.engineering.findChildren(QPushButton) if button.text() == 'Copy log')
        copy.click()
        self.assertEqual(self.app.clipboard().text(), window.raw.toPlainText())
        window.show_stream.setChecked(False)
        self.assertEqual(window.raw.toPlainText(), 'SYS LOG OK')
        window.close()

    def test_fan_chart_plots_the_median_of_three(self):
        window = Window(Settings(), DEFAULT_PATH, start=False)
        for raw in (3037, 6065, 3037, 3040):
            window.receive('fan', (raw, 56))
        plotted = [values[0] for _, values in window.rpm.chart.samples]
        self.assertEqual(plotted, [3037, 3037, 3037, 3040])
        self.assertEqual(window.rpm.value.text(), '3,040 RPM')
        # The raw readings stay visible in the Engineering panel only.
        window.receive('fan', (3041, 56))
        self.assertIn('raw  6,065 RPM   shown  3,037 RPM', window.fan_text.toPlainText())
        # Stale samples from before a play must not vote after it.
        window.receive('play', (True, None))
        window.receive('play', (False, None))
        window.receive('fan', (6000, 56))
        self.assertEqual(window.rpm.chart.samples[-1][1][0], 6000)
        window.close()

    def test_update_list_shows_container_versions(self):
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory:
            good = Path(directory) / 'good.siv'
            good.write_bytes(siv_pack.make_header(100, 4096, (0, 4, 0, 0), bytes(16)) + bytes(16 + 100))
            settings = Settings(updates=(Update('update 0.4', str(good.relative_to(ROOT)), False),
                                         Update('tampered', 'build/not-there.siv', True)))
            window = Window(settings, DEFAULT_PATH, start=False)
            self.assertEqual([window.updates.itemText(i) for i in range(window.updates.count())],
                             ['update 0.4 · 0.4.0.0', 'tampered'])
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
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory:
            path = Path(directory) / 'demo_gui.json'
            window = Window(Settings(), path, replay)
            window.resize(1366, 768)
            window.show()
            try:
                self.wait_for(window.av.isEnabled)
                self.assertEqual(window.source_group.checkedButton().text(), 'RAM')
                self.wait_for(lambda: window.rpm.value.text() == '0 RPM' and window.groups['Video'][1].text() == '2%')
                window.cpu_view.button(1).click()
                self.assertTrue(window.read_cpu.isEnabled())
                window.av.click()
                self.wait_for(lambda: window.playing)
                self.assertFalse(window.read_cpu.isEnabled())
                replay.duty = 60
                self.wait_for(lambda: window.playing and window.rpm.value.text() == '2,940 RPM'
                              and window.groups['Video'][1].text() == '33%'
                              and window.display_link.value.text() == '1.40 MB/s'
                              and window.cpu.value.text() == '52 %')
                self.assertEqual(window.rpm.detail.text(), 'Target 60%')
                self.assertEqual(window.slider.value(), 60)
                self.assertIn('shown  2,940 RPM', window.fan_text.toPlainText())
                self.wait_for(lambda: not window.busy and 'audio OK' in window.summary.text())
                window.read_cpu.click()
                self.wait_for(lambda: not window.busy and 'SYS CPU window_ms=' in window.cpu_report.toPlainText())
                next(item for item in window.source_group.buttons() if item.text() == 'Flash').click()
                self.assertEqual(window.source_group.checkedButton().text(), 'Flash')
                self.assertEqual(load(path).source, 'flash')
                window.silent.click()
                self.wait_for(lambda: not window.busy and 'audio off' in window.summary.text())
                self.assertTrue(window.summary.text().startswith('Flash · '))
                self.assertEqual(replay.commands.count('HTTP pack'), 1)
                self.assertIn('ASSET PLAY v_new 6 noaudio', replay.commands)
            finally:
                window.close()
                self.wait_for(lambda: not window.isVisible())

    def test_record_button_saves_a_whole_highlight_and_reports_it(self):
        replay = Replay(ROOT / 'tests/fixtures/demo_gui/showcase.log')
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory:
            path = Path(directory) / 'demo_gui.json'
            settings = Settings(log_dir=str((Path(directory) / 'logs').relative_to(ROOT)))
            window = Window(settings, path, replay)
            window.resize(1366, 768)
            window.show()
            try:
                self.assertFalse(window.record.isEnabled())
                self.wait_for(window.record.isEnabled)
                window.record.click()
                self.assertEqual(window.record.text(), 'Starting…')
                self.wait_for(lambda: window.recording_since is not None and window.av.isEnabled())
                self.assertRegex(window.record.text(), r'^● Stop · \d\d:\d\d$')
                window.av.click()
                self.wait_for(lambda: not window.busy and 'Highlight complete' in window.status.text())
                window.record.click()
                self.wait_for(lambda: window.report_button.isEnabled())
                self.assertEqual(window.record.text(), 'Record')
                self.assertTrue(window.status.text().startswith('Saved '), window.status.text())
                files = list((Path(directory) / 'logs').glob('session_*'))
                self.assertEqual(len(files), 1)
                report = load_report(files[0])
                events = {row['event'] for row in report.events}
                self.assertTrue({'record_start', 'play_start', 'play_result', 'update_start', 'update_result',
                                 'play_end', 'record_stop'} <= events)
                play = [row for row in report.timeline if row['play'] is not None and row.get('interval_s')]
                self.assertGreater(len(play), 5)
                self.assertTrue(any(row['cpu_video_pct'] is not None and row['fan_rpm_raw'] is not None
                                    and row['fan_duty_pct'] is not None for row in play))
                self.assertTrue(any('lcd_console' in row['values'] for row in report.tasks))
                with patch('demo_gui.window.QDesktopServices.openUrl') as open_url:
                    window.report_button.click()
                    self.assertEqual(Path(open_url.call_args.args[0].toLocalFile()), files[0] / 'report.html')
                parent = window.record.parentWidget()
                self.assertTrue(parent.rect().contains(window.record.geometry()))
            finally:
                window.close()
                self.wait_for(lambda: not window.isVisible())

    def test_saving_settings_reports_the_recording_saved_after_restart(self):
        replay = Replay(ROOT / 'tests/fixtures/demo_gui/showcase.log')
        build = ROOT / 'build'
        build.mkdir(exist_ok=True)
        with TemporaryDirectory(dir=build) as directory:
            path = Path(directory) / 'demo_gui.json'
            settings = Settings(log_dir=str((Path(directory) / 'logs').relative_to(ROOT)))
            window = Window(settings, path, replay)
            window.show()
            try:
                self.wait_for(window.record.isEnabled)
                window.record.click()
                self.wait_for(lambda: window.recording_since is not None)
                worker = window.worker
                with patch('demo_gui.window.SettingsDialog') as dialog:
                    dialog.return_value.exec.return_value = True
                    dialog.return_value.settings = settings
                    window.open_settings()
                self.wait_for(lambda: window.worker is not worker and window.record.isEnabled())
                self.assertTrue(window.status.text().startswith('Saved '), window.status.text())
                self.assertIn('record_stop', (window.last_log / JOURNAL).read_text(encoding='utf-8'))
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
