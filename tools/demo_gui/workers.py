"""Serial orchestration and a separate, single HTTP work queue."""

from concurrent.futures import Future, TimeoutError as FutureTimeout
from contextlib import contextmanager
from http.client import HTTPException
import json
from queue import Empty, Queue
import re
import socket
from threading import Event, Lock, Thread
import time

import bench_trace
from benchrun import fields
import packpush
from serial_config import detect_baud
import siv_push
import wifi

from pathlib import Path

from .protocol import (Console, CpuWindow, Rejected, TaskStream, Telemetry, ThreadRanks, clip_info,
                       TransferProgress, U32_MASK, counter_delta, cpu_tasks, cpu_totals, demos,
                       fan_status, has_spi_counters, http_counter, lv_status, running_slot, wifi_address,
                       wifi_status)
from .recorder import Recorder
from .report import build_report
from .session import BOARD_COUNTERS, SessionLog
from .settings import file_path

# Console poll for the Network card; WIFI STATUS is cheap but the console is shared with playback.
WIFI_POLL_SECONDS = 2
# SYS CPU group bars: one reading per second. The load is the difference between readings, so a short
# burst (an install) shows up instead of being averaged into minutes of uptime.
CPU_POLL_SECONDS = 1
# LV STATS while recording: which scene the display task draws and the fan demo profile. A busy screen at
# idle (about 30 fps with nothing to show) is invisible in the SYS t= stream. Only polled between jobs: the
# console is blocked during a play and the slot erase, so a reading is also taken just before those start.
UI_POLL_SECONDS = 3
# Board stream periods (SYS LOG, ms).
LOG_MS, RECORD_LOG_MS = 500, 250
PANEL_VERSION = 'GUI8'
STOP_RETRY_SECONDS = 0.25
# Video loop: ASSET PLAY accepts up to 1000 loops, which is the nearest the board has to "until stopped".
LOOP_FOREVER = 1000
# The whole-slot erase measured 17 s on the W25Q12PW (chip-limits #14); leave room for a slower part.
ERASE_SECONDS = 120


def update_facts(result, size, elapsed, cpu, drops, install):
    if not size and not result.get('bytes'):
        return ''
    parts = []
    if size:
        parts.append(f'{size / 1e6:.2f} MB' if size >= 1_000_000 else f'{size / 1000:.0f} KB')
    total_ms = result.get('ms_total')
    if type(total_ms) in (int, float) and total_ms > 0:
        elapsed = total_ms / 1000
    parts.append(f'{elapsed:.1f} s')
    rate = result.get('kb_s')
    if type(rate) in (int, float):
        parts.append(f'{rate:.0f} KB/s avg')
    if cpu is not None:
        parts.append(f'{cpu:.0f}% CPU')
    if drops is not None:
        parts.append(f'{drops} dropped')
    if install:
        for key, scale, label in (('ms_start', 1, 'erase/start'), ('max_write_us', 1000, 'max write')):
            value = result.get(key)
            if type(value) in (int, float):
                parts.append(f'{label} {value / scale:g} ms')
    return ' · '.join(parts)


class Cancel:
    def __init__(self):
        self.event = Event()
        self.lock = Lock()
        self.socket = None

    def stop(self):
        self.event.set()
        with self.lock:
            if self.socket is not None:
                try:
                    self.socket.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

    @contextmanager
    def watching(self, sock):
        with self.lock:
            if self.event.is_set():
                raise InterruptedError
            self.socket = sock
        try:
            yield
        finally:
            with self.lock:
                self.socket = None


class Http:
    def control(self, ip, action):
        if action == 'status':
            return siv_push.control(ip, action, timeout=5)
        if action == 'erase':
            return siv_push.control(ip, action, timeout=ERASE_SECONDS)
        return siv_push.control(ip, action)

    def pack(self, ip, path, progress):
        progress(0, path.stat().st_size)
        return packpush.push(ip, path, progress=progress)

    def stop(self, ip):
        """(HTTP status, JSON). 404 means firmware without POST /asset/stop (before PS1)."""
        try:
            return 200, packpush.stop(ip)
        except RuntimeError as error:
            if str(error).startswith('HTTP 404'):
                return 404, {}
            raise
        except ValueError:
            # A 404 page that is not JSON also lands here.
            return 404, {}

    def update(self, ip, update, rate, progress, install, cancel):
        if cancel.event.is_set():
            raise InterruptedError
        progress(0, self.bytes_for(update))
        return siv_push.push(ip, file_path(update.path), rate, progress, install=install,
                             socket_context=cancel.watching)

    def bytes_for(self, update):
        return file_path(update.path).stat().st_size


class NetworkWorker(Thread):
    def __init__(self):
        super().__init__(name='demo-http', daemon=True)
        self.jobs = Queue()

    def submit(self, call, *args):
        future = Future()
        self.jobs.put((future, call, args))
        return future

    def run(self):
        while (job := self.jobs.get()) is not None:
            future, call, args = job
            try:
                future.set_result(call(*args))
            except Exception as error:
                future.set_exception(error)


class Upload:
    """The HTTP thread publishes PC bytes. The board thread owns reported progress."""

    def __init__(self, kind, board, baseline):
        self.kind = kind
        self.board, self.baseline = board, baseline
        self.began = self.pc_at = time.monotonic()
        self.pc = (0, 0, self.began)
        self.lock = Lock()
        self.received = self.shown = 0
        self.cpu_sum = self.cpu_seconds = 0.0
        self.drops = None
        self.future = None

    def from_pc(self, sent, total):
        with self.lock:
            self.pc = (sent, total, time.monotonic())

    def pc_progress(self):
        with self.lock:
            return self.pc


class Playback:
    """Requests belong to one ASSET PLAY, even if the console disconnects."""

    def __init__(self, looping):
        self.looping = looping
        self.ended = Event()
        self.stop_job = None
        self.stop_deferred = False
        self.live_update = self.live_cancel = None
        self.install_status = ''


class BoardWorker(Thread):
    def __init__(self, settings, emit, replay=None):
        super().__init__(name='demo-board', daemon=True)
        self.settings, self.ui_emit, self.replay = settings, emit, replay
        self.http = replay.http if replay else Http()
        self.recorder = Recorder(file_path(settings.log_dir))
        self.session = SessionLog(self.recorder)
        self.report_thread = None
        self.timebase = None
        self.capture_trace = False
        self.trace_enabled = False
        self.restore_log = False
        self.tasklog = None
        self.bench_line = ''
        self.network = NetworkWorker()
        self.jobs = Queue()
        self.quit = Event()
        self.record_stop_requested = Event()
        self.stop_requested = Event()
        self.cancel = None
        self.playback = None
        self.console = None
        self.telemetry = Telemetry()
        self.http_reported = None
        self.upload = None
        self.ip = ''
        self.info = {}
        self.ota = {}
        # BENCH INFO `ota=verify|install` and `flash_mb=` (O1c). Empty on older firmware.
        self.ota_mode = ''
        self.flash_mb = 0
        self.net = dict(state='offline', ssid='', profiles=(), ip='', rssi=None, channel=None,
                        uptime_ms=None, session_bytes=0)
        self.link_was_up = False
        self.joining = False
        # The board also prints its update verdict on the UART ("OTA DATA verify {json}").
        # It is the fallback when the board rejects early and resets the TCP connection
        # before the HTTP reply reaches the PC (seen on a tampered file, 2026-11-28).
        self.ota_notice = None
        self.ota_notice_seen = Event()
        self.version = ''
        self.product = False
        self.noaudio = True
        self.playing = False
        self.play_sample = None
        self.play_stats = None
        self.resume_needed = False
        self.next_fan = self.next_cpu = self.next_wifi = self.next_ui = 0
        self.cpu_window = CpuWindow()
        self.thread_ranks = ThreadRanks()
        self.task_stream = TaskStream()
        self.task_sample = self.task_load = None
        self.pending_reboot = ''
        self.expected_slot = None
        self.fan_lock = Lock()
        self.fan_pending = None

    def emit(self, kind, value):
        self.ui_emit(kind, value)

    def start_recording(self):
        """Negotiate the board's recording stream before opening the journal."""
        if not (self.product and self.console is not None):
            raise Rejected('Connect the board to record.')
        if self.report_thread and self.report_thread.is_alive():
            raise Rejected('The previous report is still building.')
        self.restore_log = True
        self.set_log_period(recording=True)
        if self.quit.is_set():
            return
        settings = self.settings
        clip = settings.flash_clip if settings.source == 'flash' else settings.clip
        meta = {'panel_version': PANEL_VERSION, 'firmware': self.version, 'bench_info': self.bench_line,
                'slot': running_slot(self.ota).get('slot'), 'timebase': self.timebase,
                'clip': clip, 'update_file': Path(settings.highlight_update.path).name,
                'rate_cap_kb_s': settings.rate, 'stream_period_ms': RECORD_LOG_MS,
                'baud': getattr(self.console.port, 'baudrate', settings.baud),
                'trace_supported': self.info.get('trace') == 1, 'task_stream': bool(self.tasklog)}
        path = self.session.start(meta)
        if not self.report_record_error():
            note = 'This firmware has no per-task stream' if not self.tasklog else ''
            self.emit('record_started', (path, self.recorder.started, note))

    def stop_recording(self):
        path = self.recorder.stop()
        if path:
            self.emit('record_building', path)
            self.report_thread = Thread(target=self.write_report, args=(path,), name='demo-report')
            self.report_thread.start()
        self.report_record_error()

    def write_report(self, path):
        try:
            result = build_report(path)
        except (OSError, ValueError) as error:
            self.emit('record_error', f'{error}. Journal saved to {path}.')
        else:
            self.emit('record_saved', result)

    def report_record_error(self):
        error = self.recorder.take_error()
        if error:
            self.emit('record_error', error)
        return bool(error)

    def set_log_period(self, recording=None):
        if recording is None:
            recording = self.recorder.active
        period = RECORD_LOG_MS if recording else LOG_MS
        self.task_stream.reset()
        self.task_sample = self.task_load = None
        if self.tasklog is None:
            try:
                self.command(f'SYS LOG {period} tasks', 'SYS LOG OK')
            except Rejected:
                self.command(f'SYS LOG {period}', 'SYS LOG OK')
                self.tasklog = False
                self.emit('log', 'Dashboard telemetry: console polling (per-task stream unavailable).')
            else:
                self.tasklog = True
                self.emit('log', 'Dashboard telemetry: per-task and fan stream.')
        else:
            suffix = ' tasks' if self.tasklog else ''
            self.command(f'SYS LOG {period}{suffix}', 'SYS LOG OK')
        self.restore_log = recording

    def submit(self, action, value=None, *, source=None):
        if action == 'record_stop':
            self.record_stop_requested.set()
            return
        if action in ('highlight', 'video', 'video_loop', 'verify', 'install'):
            self.stop_requested.clear()
        self.jobs.put((action, value, self.settings.source if source is None else source))

    def fan(self, duty):
        with self.fan_lock:
            self.fan_pending = duty

    def stop_transfer(self):
        self.stop_requested.set()

    def request_live_install(self, update):
        """GUI thread: install `update` now, during the running play. False if no play is ready for it."""
        play = self.playback
        if not (play and play.looping and not play.ended.is_set() and self.ip and self.upload is None
                and play.live_update is None and not self.stop_requested.is_set()):
            return False
        play.live_update = update
        return True

    def close(self):
        self.stop_transfer()
        play = self.playback
        if play and play.live_cancel:
            play.live_cancel.stop()
        self.quit.set()

    def tick(self):
        # Called inside Console.read(). Only poll here: another read could consume ASSET OK.
        self.poll_upload()
        play = self.playback
        active = play and not play.ended.is_set()
        if active and play.live_update is not None and self.upload is None:
            # A separate Cancel keeps Stop from aborting a half-written slot.
            play.live_cancel = Cancel()
            self.start_update(play.live_update, True, play.live_cancel)
            play.live_update = None
        if self.record_stop_requested.is_set() and not self.capture_trace:
            self.record_stop_requested.clear()
            self.stop_recording()
        if not self.stop_requested.is_set():
            return
        if self.cancel and not self.cancel.event.is_set():
            self.cancel.stop()
        # While an install writes, the board's HTTP server answers only status (busy), so a stop sent now would
        # be refused and the loop would run on. Send it when the install is done.
        if active and play.stop_job is None:
            if play.live_cancel and self.upload:
                if not play.stop_deferred:
                    play.stop_deferred = True
                    self.emit('status', 'Stop is waiting for the install to finish…')
            else:
                play.stop_job = self.network.submit(self.stop_play, play, self.ip)

    def stop_play(self, play, ip):
        """Runs on the HTTP queue, after the cancelled upload has released the board's HTTP server."""
        failures = 0
        while not play.ended.is_set():
            try:
                code, result = self.http.stop(ip) if ip else (404, {})
            except (OSError, ValueError, RuntimeError, HTTPException):
                code, result = None, {}
            if play.ended.is_set() or self.quit.is_set():
                return
            if code == 200 and result.get('playing') == 1:
                self.emit('status', 'Stopping…')
                return
            if code == 404 and not play.looping:
                self.emit('status', 'Stopping after this loop…')
                return
            failures += 1
            if failures == 3:
                self.emit('status', 'Still retrying Stop…')
            play.ended.wait(STOP_RETRY_SECONDS)

    def show_task_load(self, load):
        groups, tasks, window_ms = load
        ordered = sorted(tasks.items(), key=lambda item: (-item[1], item[0]))
        table = '\n'.join(f'{name:<16} {pct:6.2f}%' for name, pct in ordered)
        self.emit('cpu', (groups, table))
        self.emit('threads', (*self.thread_ranks.feed(tasks, window_ms), groups['Idle']))

    def receive(self, kind, value):
        if kind == 'tasknames':
            if self.tasklog:
                self.recorder.append('task_names', values={str(key): name for key, name in value.items()})
                pending = self.task_stream.pending
                load = self.task_stream.feed_names(value)
                if load:
                    self.session.task_sample(pending, load)
                    if self.task_sample is pending:
                        self.task_load = load
                    self.show_task_load(load)
            return
        if kind == 'tasks':
            if self.tasklog:
                self.task_sample = value
                self.task_load = self.task_stream.feed(value)
                if self.task_load:
                    self.session.task_sample(value, self.task_load)
                    self.show_task_load(self.task_load)
            return
        if kind == 'log' and isinstance(value, str):
            if value.startswith('OTA DATA ') and '{' in value:
                try:
                    self.ota_notice = json.loads(value[value.index('{'):])
                    self.ota_notice_seen.set()
                    if self.session.update is not None:
                        self.recorder.event('update_uart', self.ota_notice.get('reason', ''),
                                            update=self.session.update, values=self.ota_notice)
                except ValueError:
                    pass
            elif value.startswith('WIFI LOST') and not self.joining:
                self.emit_net(state='lost', rssi=None, uptime_ms=None)
                self.next_wifi = 0
            elif value.startswith('TIMEBASE source='):
                self.timebase = fields(value, 'TIMEBASE ').get('source')
                self.recorder.facts(timebase=self.timebase)
            elif (self.recorder.active and self.playing and 'frames=' in value
                  and value.startswith(('ASSET AV ', 'ASSET PLAY '))):
                try:
                    result = fields(value, '')
                except ValueError:
                    result = {}
                self.recorder.event('play_result', value, play=self.session.play, values=result)
        if kind != 'sys':
            self.emit(kind, value)
            return
        previous = self.telemetry.previous
        sample = self.telemetry.feed(value)
        count = http_counter(value)
        self.http_reported = count is not None
        if self.upload:
            self.sample_upload(count, sample)
        self.emit('receive_rate', (sample.http_kb_s if sample else None, self.http_reported))
        if self.tasklog or self.recorder.active:
            rpm, duty = value.get('fan_rpm'), value.get('fan_duty')
            if type(rpm) is int and type(duty) is int:
                fan = self.session.stream_fan((rpm, duty))
                if self.tasklog:
                    self.emit('fan_stream', fan)
        if self.recorder.active:
            self.session.sample(value, previous, sample, self.task_load[0] if self.task_load else {},
                                self.telemetry.discarded, self.playing)
        self.report_record_error()
        self.task_sample = self.task_load = None
        errors = counter_delta(previous, value, 'spi_errors') if sample else None
        self.emit('display_link', (sample, errors) if has_spi_counters(value) else None)
        if sample is None:
            return
        self.emit('metrics', (sample, self.playing))
        if self.playing:
            stats = self.play_stats
            stats['p99_us'] = value.get('video_p99_us') or stats['p99_us']
            stats['late'] += counter_delta(previous, value, 'late') or 0
            stats['dropped'] += sample.dropped
            # The frame-time histogram only sees frames that were produced, so a freeze (an erase, a stalled
            # decoder) leaves it untouched. The age of the last frame and the interval's worst gap do show it.
            stats['seen_frame'] = stats['seen_frame'] or sample.video > 0
            age, gap = value.get('video_age_ms'), value.get('vgap_max_us')
            stats['still_ms'] = age if stats['seen_frame'] and type(age) is int else 0
            stats['worst_gap_ms'] = max(stats['worst_gap_ms'], stats['still_ms'],
                                        gap / 1000 if stats['seen_frame'] and type(gap) is int else 0)
            stats['underruns'] += sample.underruns
            stats['audio'] = sample.audio
            if sample.audio or stats['min_ring'] is not None:
                stats['min_ring'] = value.get('min_ring', stats['min_ring'])
            self.emit('play_stats', dict(stats))
        if self.play_sample:
            self.play_sample(sample)

    def command(self, command, prefix='LV OK', timeout=5):
        return self.console.command(command, prefix, timeout)

    def emit_net(self, **changes):
        """The Network card's data; each event carries the whole picture (SSID and profile names only, no secrets)."""
        previous = self.net['state']
        self.net.update(changes)
        state = self.net['state']
        if previous != state:
            self.session.hold_wifi(self.net)
            if state in ('lost', 'connected'):
                self.recorder.event('wifi_lost' if state == 'lost' else 'wifi_up')
        self.emit('net', dict(self.net))

    def check_link(self):
        line, _ = self.command('WIFI STATUS', ('WIFI UP ', 'WIFI DOWN '))
        status = wifi_status(line)
        if status.get('up'):
            self.link_was_up = True
            profiles = self.net['profiles']
            self.emit_net(state='connected', ip=status['ip'], rssi=status['rssi'], channel=status['channel'],
                          uptime_ms=status['uptime_ms'], ssid=self.net['ssid'] or (profiles[0] if profiles else ''))
        elif status:
            # A board that never joined is "offline"; one that had a link and lost it is "lost".
            self.emit_net(state='lost' if self.link_was_up else 'offline', ip='', rssi=None,
                          channel=None, uptime_ms=None)
        if status:
            self.session.hold_wifi(self.net)
        return wifi_address(line)

    def snapshot(self, connected=True):
        if not connected:
            self.cpu_window.reset()
            self.session.disconnect()
        # `ota_mode` is the board's own claim (BENCH INFO ota=). Older firmware doesn't say, so fall back to
        # what the image has shown it can do: a running-slot status (lite SIV) means install.
        mode = self.ota_mode or ('install' if running_slot(self.ota) or self.ota.get('supported')
                                 else 'verify' if self.product else '')
        connection = dict(board=connected, ip=self.ip if connected else '',
                  product=connected and self.product, demos=demos(self.info) if connected else (),
                  version=self.version if connected else '', ota=self.ota if connected else {},
                  ota_mode=mode if connected else '', flash_mb=self.flash_mb if connected else 0,
                  noaudio=self.noaudio, tasklog=connected and self.tasklog,
                  spi_hz=self.info.get('spi_hz') if connected else None)
        self.session.connection(connection, self.bench_line)
        self.emit('connection', connection)

    def wait(self, future):
        while True:
            self.tick()
            if self.console is not None:
                try:
                    self.console.read()
                except OSError:
                    if self.upload and self.upload.future is future and self.cancel:
                        self.cancel.stop()
                    raise
            try:
                return future.result(timeout=0.04)
            except FutureTimeout:
                if future.done():
                    return future.result()
            finally:
                self.poll_upload()

    def refresh_status(self):
        self.ota = {}
        if self.ip:
            try:
                code, result = self.wait(self.network.submit(self.http.control, self.ip, 'status'))
                if code == 200 and result.get('ok') and running_slot(result):
                    self.ota = result
            except (OSError, ValueError, RuntimeError, HTTPException):
                pass
        if not self.ota and (self.info.get('variant') == 'lite-siv' or self.ota_mode == 'install'):
            # The advertised firmware is capable even if status is temporarily
            # unavailable. Trial controls still require a validated status.
            self.ota = {'supported': True}
        self.snapshot()

    def connect(self, port, networks):
        self.console = Console(port, self.receive, self.tick, networks)
        self.recorder.redactions = tuple(
            text for profile in (self.replay.networks if self.replay else networks)
            for text in (profile.ssid, profile.password, profile.password.encode().hex(),
                         profile.password.encode().hex().upper()) if text)
        self.info, self.ota, self.version, self.ip = {}, {}, '', ''
        self.ota_mode, self.flash_mb = '', 0
        self.telemetry.reset()
        self.http_reported = None
        self.task_stream.reset()
        self.tasklog = None
        self.task_sample = self.task_load = None
        self.thread_ranks = ThreadRanks()
        self.next_fan = self.next_cpu = 0
        self.session.rpm_filter.clear()
        self.noaudio = True
        self.link_was_up = False
        profiles = tuple(item.ssid for item in (self.replay.networks if self.replay else networks))
        self.emit_net(state='offline', ssid=profiles[0] if profiles else '', profiles=profiles,
                      ip='', rssi=None, channel=None, uptime_ms=None)
        try:
            line, _ = self.command('BENCH INFO', 'BENCH build=')
            self.info = fields(line, 'BENCH ')
            self.version = str(self.info.get('version', ''))
            mode = str(self.info.get('ota', '')).lower()
            self.ota_mode = mode if mode in ('verify', 'install') else ''
            flash = self.info.get('flash_mb')
            self.flash_mb = flash if type(flash) is int and flash > 0 else 0
            self.emit('bench', line)
            self.bench_line = line
            self.product = not str(self.info.get('variant', '')).startswith('lite')
        except Rejected:
            self.product = False
            line, _ = self.command('SYS VERSION', 'SYS VERSION ')
            self.version = line.removeprefix('SYS VERSION ')
            self.emit('bench', f'{line}\nBENCH INFO unavailable on this image.')
            self.bench_line = line
        if self.product:
            if self.resume_needed:
                self.command('LV RESUME')
                self.resume_needed = False
            if self.trace_enabled:
                if self.info.get('trace') == 1:
                    self.try_disable_trace()
                else:
                    self.trace_enabled = False
            self.set_log_period()
        self.snapshot()
        self.recorder.event('board_connected')
        try:
            self.ip = self.check_link()
            if not self.ip and (networks or self.replay):
                self.emit('status', 'Joining Wi-Fi…')
                self.ip = self.join_wifi(networks)
        except Rejected:
            # Some product builds omit Wi-Fi.
            self.ip = ''
        self.refresh_status()
        # Seed the counter before the first upload, even when the user acts as soon as Wi-Fi comes up.
        until = time.monotonic() + 2 * LOG_MS / 1000
        while self.product and self.http_reported is None and time.monotonic() < until and not self.quit.is_set():
            self.console.read()
        self.next_wifi = time.monotonic() + WIFI_POLL_SECONDS
        if self.pending_reboot:
            self.finish_reboot()
        else:
            self.emit('status', 'Ready' if self.ip else 'Board connected · Wi-Fi offline')

    def join_wifi(self, networks, first=None):
        """Try the saved profiles, `first` (or the one that worked last) before the others."""
        if self.replay:
            networks = self.replay.networks
        first = first or self.net['ssid']
        self.joining = True
        self.emit_net(state='connecting', rssi=None, uptime_ms=None)
        try:
            # One profile per call so we know which SSID the link belongs to.
            for network in sorted(networks, key=lambda item: item.ssid != first):
                if wifi.join(self.console.port, [network], exchange_command=self.console.wifi_exchange,
                             report=lambda line: None):
                    self.emit_net(ssid=network.ssid)
                    return self.check_link()
        finally:
            self.joining = False
        self.emit_net(state='lost' if self.link_was_up else 'offline')
        return ''

    def reconnect(self, ssid):
        if not (self.console.networks or self.replay):
            raise Rejected('No saved Wi-Fi network. Add a credentials file in Settings.')
        self.emit('status', 'Reconnecting Wi-Fi…')
        self.ip = self.join_wifi(self.console.networks, ssid)
        self.refresh_status()
        self.emit('status', 'Wi-Fi connected' if self.ip else 'Wi-Fi did not connect')

    def connect_forever(self):
        while not self.quit.is_set():
            self.tick()
            networks = ()
            try:
                if not self.replay:
                    try:
                        path = file_path(self.settings.credentials)
                        networks = wifi.parse_networks(json.loads(path.read_text(encoding='utf-8-sig')))
                    except (OSError, ValueError):
                        pass
                with self.open_port() as port:
                    if not self.replay:
                        detect_baud(port, report=lambda line: self.emit('log', line))
                    self.connect(port, networks)
                    self.idle()
                if self.pending_reboot:
                    self.snapshot(False)
                    self.quit.wait(self.replay.reboot_delay if self.replay else 2)
            except (OSError, ValueError, Rejected):
                if self.quit.is_set():
                    break
                self.snapshot(False)
                self.emit('status', 'Reconnecting…' if self.pending_reboot else 'Waiting for the board…')
                self.quit.wait(2)
            except ImportError:
                self.emit('status', 'Live mode requires pyserial.')
                return
            finally:
                self.console = None

    def open_port(self):
        if self.replay:
            return self.replay.port()
        from serial import Serial
        return Serial(self.settings.port, self.settings.baud, timeout=0.04, write_timeout=5)

    def run(self):
        self.network.start()
        try:
            self.connect_forever()
        finally:
            self.stop_recording()
            self.network.jobs.put(None)
            self.network.join()
            if self.report_thread:
                self.report_thread.join()

    def poll(self, now):
        if self.product and self.restore_log and not self.recorder.active:
            self.set_log_period()
        polling = self.product and not self.tasklog
        if polling and now >= self.next_fan:
            self.next_fan = now + 0.25
            line, _ = self.command('FAN STATUS', 'FAN duty=')
            fan = fan_status(line)
            if self.recorder.active:
                self.recorder.append('held', group='fan', values=dict(zip(('fan_rpm_raw', 'fan_duty_pct'), fan)))
            self.emit('fan', fan)
        if polling and now >= self.next_cpu:
            self.read_cpu()
        if self.product and self.recorder.active and now >= self.next_ui:
            self.read_ui()
        if now >= self.next_wifi:
            self.next_wifi = now + WIFI_POLL_SECONDS
            try:
                ip = self.check_link()
            except Rejected:
                ip = ''
            if not ip and (self.ip or self.pending_reboot) and (self.console.networks or self.replay):
                ip = self.join_wifi(self.console.networks)
            if ip != self.ip or (self.pending_reboot and not running_slot(self.ota)):
                self.ip = ip
                self.refresh_status()
                if self.pending_reboot:
                    self.finish_reboot()

    def read_ui(self):
        """Journal the display task's scene and fan demo profile. A failed reading is skipped, never raised."""
        self.next_ui = time.monotonic() + UI_POLL_SECONDS
        try:
            line, _ = self.command('LV STATS', 'LV ', 2)
            reading = lv_status(line)
        except (Rejected, TimeoutError, ValueError):
            return
        if reading:
            self.session.hold_ui(reading)

    def read_cpu(self):
        self.next_cpu = time.monotonic() + CPU_POLL_SECONDS
        _, lines = self.command('SYS CPU', 'SYS CPU window_ms=')
        # Per-interval load; the cumulative average only until the second reading, or after a board reset.
        load = self.cpu_window.feed(lines)
        if load is None:
            tasks = cpu_tasks(lines)
            load = cpu_totals(tasks), tasks, CPU_POLL_SECONDS * 1000
        elif self.recorder.active:
            groups, tasks, ms = load
            self.recorder.append('held', group='cpu', groups=groups, window_ms=ms, values=tasks)
        self.show_task_load(load)

    def idle(self):
        while not self.quit.is_set():
            self.tick()
            try:
                action, value, source = self.jobs.get_nowait()
            except Empty:
                with self.fan_lock:
                    duty, self.fan_pending = self.fan_pending, None
                if duty is not None and self.product:
                    self.command(f'FAN {duty}', 'FAN OK duty=')
                try:
                    self.poll(time.monotonic())
                except Rejected:
                    self.next_fan = time.monotonic() + 3
                self.console.read()
                continue
            try:
                if self.dispatch(action, value, source):
                    return
            except (Rejected, ValueError) as error:
                self.emit('status', str(error))
            except OSError:
                self.emit('status', 'Console connection interrupted.')
                raise
            finally:
                if action not in ('raw', 'record_start') and not self.pending_reboot:
                    self.emit('busy', False)
        self.stop_recording()
        if self.product and self.restore_log:
            self.set_log_period(recording=False)

    def dispatch(self, action, value, source):
        # A failed UART connection can leave the previous HTTP request finishing during reconnect.
        if self.upload and action in ('highlight', 'video', 'video_loop', 'verify', 'install', 'erase'):
            raise Rejected('The previous upload is still finishing.')
        # What the user asked for and the exact board commands, so a later look at the journal can tell a
        # panel-driven screen change from one the board made on its own.
        if self.product and self.recorder.active and action in (
                'highlight', 'video', 'video_loop', 'verify', 'install', 'erase', 'fan_screen', 'scene', 'raw'):
            self.read_ui()
            # A raw command can carry Wi-Fi credentials: journal only its first word, never the arguments.
            self.recorder.event('panel_action', action if action != 'raw' else 'raw ' + str(value).split(' ')[0][:20])
        if action == 'record_start':
            try:
                self.start_recording()
            except (OSError, Rejected) as error:
                self.emit('record_error', str(error) or 'Could not start the log.')
        elif action in ('highlight', 'video', 'video_loop'):
            self.play(value if action == 'highlight' else None, source, forever=action == 'video_loop')
        elif action == 'erase':
            self.erase_slot()
        elif action == 'fan_screen':
            for command in ('LV RESUME', 'LV SCENE fan', 'LV DEMO live'):
                self.command(command)
            if self.recorder.active:
                self.read_ui()
        elif action == 'scene':
            if value in demos(self.info):
                self.command('LV SCENE ' + value)
                if self.recorder.active:
                    self.read_ui()
        elif action == 'raw':
            self.command(value, None, 120)
        elif action == 'read_cpu':
            _, lines = self.command('SYS CPU', 'SYS CPU window_ms=')
            self.emit('cpu_report', '\n'.join(line for line in lines if line.startswith('SYS CPU ')))
        elif action == 'reconnect':
            self.reconnect(value)
        elif action in ('verify', 'install'):
            self.cancel = Cancel()
            try:
                self.tick()
                self.wait(self.start_update(value, action == 'install'))
                if action == 'install':
                    self.refresh_status()
            finally:
                self.cancel = None
        elif action in ('reboot', 'accept', 'rollback'):
            self.reboot(action)
            return True
        return False

    def list_clip(self, clip):
        _, lines = self.command('ASSET LIST', 'ASSET OK', 15)
        return clip_info(lines, clip)

    def board_pack_matches(self, lines):
        if self.replay:
            return True  # the recorded session's pack is not the file on disk
        header = next((line for line in lines if line.startswith('ASSET LIST ')), '')
        match = re.search(r'\bbytes=(\d+)', header)
        if not match:
            return True
        try:
            return int(match.group(1)) == file_path(self.settings.pack).stat().st_size
        except OSError:
            return True

    def ensure_clip(self, source, clip, audio):
        if source == 'flash':
            self.command('ASSET SRC flash', 'ASSET OK')
            duration, audio_format = self.list_clip(clip)
            if not duration:
                raise Rejected(f'This firmware has no flash clip {clip}. Install 0.5.0.0 or later with that clip built in.')
            if audio and not audio_format:
                raise Rejected(f'Flash clip {clip} has no audio track. Install firmware with {clip}_audio built in.')
            return duration, audio_format
        try:
            self.command('ASSET SRC psram', 'ASSET OK')
        except Rejected:
            # Selecting flash leaves the uploaded pack intact. A rejected selection means it is unavailable.
            pass
        else:
            _, lines = self.command('ASSET LIST', 'ASSET OK', 15)
            duration, audio_format = clip_info(lines, clip)
            # Different packs can share a clip ID, so the board's copy must be the same size as the chosen file.
            if duration and (not audio or audio_format) and self.board_pack_matches(lines):
                return duration, audio_format
        if not self.ip:
            raise Rejected('Connect Wi-Fi to load the demo clip.')
        self.emit('status', 'Loading the demo clip…')
        try:
            self.wait(self.start_upload('pack', self.http.pack, self.ip, file_path(self.settings.pack)))
        except (OSError, ValueError, RuntimeError, HTTPException):
            raise Rejected('Could not load the demo clip. Check the configured pack and Wi-Fi.') from None
        self.command('ASSET SRC psram', 'ASSET OK')
        duration, audio_format = self.list_clip(clip)
        if not duration or (audio and not audio_format):
            raise Rejected('The demo pack is missing the clip or its audio track.')
        return duration, audio_format

    def start_update(self, update, install=False, cancel=None):
        self.session.update_start('install' if install else 'verify', Path(update.path).name)
        self.emit('update_start', install)
        return self.start_upload('install' if install else 'verify', self.transfer,
                                 self.ip, update, install, cancel or self.cancel)

    def start_upload(self, kind, call, *args):
        board = bool(self.http_reported)
        upload = self.upload = Upload(kind, board, http_counter(self.telemetry.previous))
        upload.future = self.network.submit(call, *args, upload.from_pc)
        return upload.future

    def publish_upload(self, sent, total, rate, pc_sent):
        upload = self.upload
        sent = min(sent, total)
        event = 'pack' if upload.kind == 'pack' else 'progress'
        if event == 'progress':
            self.session.ota_state = 'authenticating' if sent == total else 'downloading'
        self.recorder.append('upload', kind=upload.kind, sent_bytes=sent, size_bytes=total,
                             receive_kb_s=rate, pc_sent_bytes=pc_sent, board=bool(upload.board))
        self.emit(event, TransferProgress(sent, total, rate, pc_sent, bool(upload.board)))
        if sent != upload.shown:
            self.emit_net(session_bytes=self.net['session_bytes'] + sent - upload.shown)
            upload.shown = sent

    def sample_upload(self, count, sample):
        upload = self.upload
        if upload.board and count is not None:
            if sample and upload.baseline is not None:
                upload.received += (count - upload.baseline) & U32_MASK
            upload.baseline = count
            pc_sent, total, _ = upload.pc_progress()
            if total and sample and sample.http_kb_s is not None:
                self.publish_upload(upload.received, total, sample.http_kb_s, pc_sent)
        if self.task_load:
            groups, _, ms = self.task_load
            upload.cpu_sum += (groups['Wi-Fi'] + groups['Update']) * (ms / 1000)
            upload.cpu_seconds += ms / 1000
        if self.playing and sample:
            upload.drops = (upload.drops or 0) + sample.dropped

    def poll_upload(self):
        upload = self.upload
        if upload is None:
            return
        pc_sent, total, at = upload.pc_progress()
        if upload.board is False and total and pc_sent != upload.shown:
            if at - upload.pc_at >= 0.25 or pc_sent == total or upload.future.done():
                rate = (pc_sent - upload.shown) / (max(at - upload.pc_at, 0.001) * 1000)
                self.publish_upload(pc_sent, total, rate, pc_sent)
                upload.pc_at = at
        if not upload.future.done():
            return
        kind = upload.kind
        if upload.future.exception() is None:
            reply = upload.future.result()
            result = reply[0] if kind == 'pack' else reply
        else:
            result = {}
        if result.get('ok') and total and upload.shown < total:
            # A successful reply acknowledges the full body between stream samples.
            self.emit_net(session_bytes=self.net['session_bytes'] + total - upload.shown)
        self.emit('transfer_done', (result.get('kb_s'), kind == 'pack' and bool(result.get('ok'))))
        self.upload = None
        if kind != 'pack':
            cpu = upload.cpu_sum / upload.cpu_seconds if upload.cpu_seconds else None
            elapsed = time.monotonic() - upload.began
            self.session.update_result(result, total, elapsed, cpu)
            self.emit('update_facts', update_facts(result, total, elapsed, cpu, upload.drops, kind == 'install'))
            play = self.playback
            if kind == 'install' and play:
                if result.get('ok') and result.get('staged'):
                    play.install_status = 'Install complete. Reboot to start the trial.'
                    if not play.ended.is_set():
                        self.recorder.event('install_stop', 'Install staged. Ending the loop.', play=self.session.play)
                        self.stop_transfer()
                else:
                    play.install_status = f'Install failed ({result.get("reason", "image not staged")}).'
                    self.emit('status', play.install_status)
            self.emit('result', result)

    def transfer(self, ip, update, install, cancel, progress):
        self.ota_notice = None
        self.ota_notice_seen.clear()
        try:
            code, result = self.http.update(ip, update, self.settings.rate, progress, install, cancel)
            if code != 200 and result.get('ok'):
                self.recorder.event('update_http', f'HTTP {code}', update=self.session.update, values=result)
                result = {'ok': False, 'reason': f'HTTP {code}'}
        except (OSError, ValueError, RuntimeError, HTTPException):
            # The board worker thread keeps reading the UART; give its verdict a moment.
            if self.ota_notice_seen.wait(2.0) and isinstance(self.ota_notice, dict):
                result = self.ota_notice
            else:
                result = {'ok': False, 'reason': 'transfer_failed'}
        if cancel.event.is_set() and not result.get('ok'):
            if result.get('reason') not in ('cancelled', 'transfer_failed'):
                self.recorder.event('update_http', 'Result before cancellation', update=self.session.update,
                                    values=result)
            result = {'ok': False, 'reason': 'cancelled'}
        return result

    def start_trace(self):
        if not self.recorder.active or self.info.get('trace') != 1:
            return False
        try:
            self.command('TRACE RESET', 'TRACE OK')
            if not self.recorder.active:
                return False
            self.trace_enabled = True
            self.command('TRACE ON', 'TRACE OK')
        except (Rejected, TimeoutError) as error:
            self.recorder.event('trace_error', f'Could not start the board trace ({error}).')
            if self.trace_enabled:
                self.try_disable_trace()
            return False
        return True

    def disable_trace(self):
        self.command('TRACE OFF', 'TRACE OK')
        self.trace_enabled = False

    def try_disable_trace(self):
        try:
            self.disable_trace()
        except (Rejected, TimeoutError) as error:
            self.recorder.event('trace_error', f'Could not turn off the board trace ({error}).')

    def stop_trace(self, play):
        self.capture_trace = True
        try:
            self.disable_trace()
            _, lines = self.command('TRACE DUMP', 'TRACE END', 120)
            if self.recorder.active:
                meta, records = bench_trace.decode(lines)
                self.recorder.append('trace_info', play=play, values=meta)
                if meta['written'] > meta['retained']:
                    self.recorder.event('trace_truncated',
                                        f'Play {play} exceeded the trace buffer. Its early frames are missing '
                                        'and its time alignment is approximate.', play=play)
                for elapsed_us, event, value, *flags in records:
                    self.recorder.append('trace', play=play, elapsed_us=elapsed_us,
                                         event=event, value=value, capped=bool(flags and flags[0]))
        except (ValueError, Rejected, TimeoutError) as error:
            self.recorder.event('trace_error', f'Could not collect the trace for play {play} ({error}).', play=play)
        finally:
            self.capture_trace = False
            self.tick()

    def require_stop_route(self):
        """Refuse to start a looping video the board cannot stop.
        POST /asset/stop with nothing playing is harmless: the board clears its stop flag when a play begins."""
        if not self.ip:
            raise Rejected('Connect Wi-Fi to loop the video: Stop reaches the board over Wi-Fi.')
        try:
            code, _ = self.wait(self.network.submit(self.http.stop, self.ip))
        except (OSError, ValueError, RuntimeError, HTTPException):
            raise Rejected('Could not check that the board can stop a looping video.') from None
        if code != 200:
            raise Rejected('This firmware cannot stop a looping video. Use the demo image.')

    def erase_slot(self):
        """Erase the inactive update slot ahead of an install, so the install starts writing at once.
        The board pauses audio and masks interrupts per sector, so the UI on screen runs slowly until it is done."""
        if not self.ip:
            raise Rejected('Connect Wi-Fi to erase the update slot.')
        self.emit('erase', ('start', 'Erasing the update slot. The screen may run slowly until it is done…'))
        self.emit('status', 'Erasing the update slot…')
        self.recorder.event('erase_start')
        try:
            code, result = self.wait(self.network.submit(self.http.control, self.ip, 'erase'))
        except (OSError, ValueError, HTTPException):
            self.emit('erase', ('failed', 'The board did not answer the erase.'))
            self.refresh_status()
            raise Rejected('The board did not answer the erase.') from None
        if code != 200 or not result.get('ok'):
            reason = result.get('reason', 'unknown')
            self.refresh_status()
            self.emit('erase', ('failed', f'Erase refused ({reason}).'))
            raise Rejected(f'Erase refused ({reason}).')
        seconds = result.get('ms_erase', 0) / 1000
        text = (f'Slot erased in {seconds:.1f} s. Install will start writing at once.' if seconds >= 0.05
                else 'Slot was already erased. Install will start writing at once.')
        self.recorder.event('erase_done', text, ms_erase=result.get('ms_erase', 0))
        self.refresh_status()
        self.emit('erase', ('done', text))
        self.emit('status', text)

    def play(self, highlight, source, forever=False):
        # None means one ordinary playback. The highlight variants carry an
        # explicit audio boolean so video-only still runs the update workflow.
        is_highlight = highlight is not None
        if is_highlight and (not self.ip or (not highlight and not self.noaudio)):
            raise Rejected('This highlight is unavailable.')
        from_flash = source == 'flash'
        clip = self.settings.flash_clip if from_flash else self.settings.clip
        update = self.settings.highlight_update
        self.cancel = Cancel() if is_highlight else None
        pending = None
        first_frame_at = None
        seconds = frames = 0
        paused = False
        waiting_for_play = False
        traced = False
        playback = Playback(forever)

        def advance(sample):
            nonlocal pending, first_frame_at, seconds, frames
            if sample.video:
                if first_frame_at is None:
                    first_frame_at = time.monotonic()
                else:
                    seconds += sample.seconds
                    frames += sample.video
            if (is_highlight and first_frame_at is not None and pending is None
                    and not self.stop_requested.is_set()
                    and time.monotonic() >= first_frame_at + (self.replay.overlap_delay if self.replay else 1)):
                pending = self.start_update(update)

        try:
            self.tick()
            needs_audio = highlight is True if from_flash else is_highlight
            seconds_per_loop, audio_format = self.ensure_clip(source, clip, needs_audio)
            loops = self.settings.loops if is_highlight else LOOP_FOREVER if forever else 1
            if forever:
                self.require_stop_route()
            if is_highlight and not self.replay:
                try:
                    size = self.http.bytes_for(update)
                except OSError:
                    raise Rejected('The configured update file is unavailable.') from None
                estimated = size / ((self.settings.rate or 125) * 1000)
                needed = int((1.5 * estimated + 3) / seconds_per_loop) + 1
                if needed > 1000:
                    raise Rejected('The update needs a higher rate cap to fit during playback.')
                loops = max(loops, needed)
            if self.stop_requested.is_set():
                self.emit('status', 'Highlight stopped.' if is_highlight else 'Video stopped.')
                return
            self.command('SYS RESET', 'SYS RESET OK')
            self.telemetry.reset(zero=True, extra_counters=BOARD_COUNTERS)
            self.recorder.event('counters_reset')
            self.set_log_period()
            paused = True
            self.resume_needed = True
            self.command('LV PAUSE')
            traced = self.start_trace()
            self.playing, self.play_sample = True, advance
            self.play_stats = dict(playing=True, audio=False, p99_us=None, late=0, dropped=0, underruns=0,
                                   still_ms=0, worst_gap_ms=0, seen_frame=False,
                                   min_ring=None, ring=self.info.get('audio_ring'),
                                   audio_format=audio_format if highlight is not False else None)
            self.emit('play_stats', dict(self.play_stats))
            self.playback = playback
            self.emit('play', (True, highlight))
            self.emit('status', 'Playing video from flash…' if from_flash else 'Playing video…')
            argument = ' noaudio' if highlight is False else ''
            waiting_for_play = True
            command = f'ASSET PLAY {clip} {loops}{argument}'
            self.session.play_start(highlight, clip, source, command, traced)
            try:
                ack, lines = self.command(command,
                                          ('ASSET OK', 'ASSET ERROR'), seconds_per_loop * loops * 2 + 15)
            except Rejected:
                waiting_for_play = False
                raise
            finally:
                playback.ended.set()
            waiting_for_play = False
            self.play_sample = None
            self.playing = False
            self.finish_play_stats()
            play = self.session.play
            result_line = next((line for line in lines if line.startswith(('ASSET AV ', 'ASSET PLAY '))), '')
            # PS1: a play ended by POST /asset/stop reports interrupted=1 (and may answer ASSET ERROR).
            stopped = self.stop_requested.is_set() and 'interrupted=1' in result_line
            self.command('LV RESUME')
            paused = self.resume_needed = False
            self.session.play_end(stopped)
            if traced:
                traced = False
                self.stop_trace(play)
            self.emit('play', (False, highlight))
            if not stopped and (ack.startswith('ASSET ERROR')
                                or (highlight is False and result_line.startswith('ASSET AV '))):
                unsupported = (first_frame_at is None and 'invalid command' in ack
                               or result_line.startswith('ASSET AV '))
                if highlight is False and unsupported:
                    self.noaudio = False
                    self.snapshot()
                    raise Rejected('This firmware rejected silent video playback.')
                raise Rejected('Video playback failed.')
            if is_highlight:
                result = self.wait(pending) if pending else {}
                if self.cancel.event.is_set() or stopped:
                    self.emit('status', 'Highlight stopped. Fan screen resumed.')
                elif not result.get('ok'):
                    status = 'Update failed.' if pending else 'Video ended before the update started.'
                    if from_flash:
                        self.emit('summary', 'Played from flash')
                        status = 'Played from flash. ' + status
                    self.emit('status', status)
                else:
                    play = fields(result_line, '')
                    fps = play.get('achieved_fps')
                    if fps is None and 'play_t_ms' in play:
                        start, end = map(int, play['play_t_ms'].split('/'))
                        if end > start:
                            fps = 1000 * play['frames'] / (end - start)
                    if fps is None and seconds:
                        fps = frames / seconds
                    fps_text = f'{fps:.1f} fps' if fps is not None else 'Frame rate unavailable'
                    dropped, gaps = play.get('over50', 0), play.get('underruns', 0)
                    audio = 'audio off' if not highlight else f'{gaps} audio gaps' if gaps else 'audio OK'
                    message = f'{result.get("kb_s", 0)} KB/s · {fps_text} · {dropped} dropped · {audio}'
                    self.emit('summary', 'Flash · ' + message if from_flash else message)
                    self.emit('status', 'Highlight complete. Played from flash. Fan screen resumed.' if from_flash
                              else 'Highlight complete. Fan screen resumed.')
            else:
                if not stopped and from_flash:
                    self.emit('summary', 'Played from flash')
                if playback.live_cancel is None:
                    self.emit('status', 'Video stopped.' if stopped else
                              'Video complete. Played from flash.' if from_flash else 'Video complete.')
        finally:
            self.play_sample = None
            self.playing = False
            self.finish_play_stats()
            try:
                # Drain an in-flight HTTP request before another ASSET PLAY can start.
                if playback.stop_job:
                    playback.stop_job.result()
                if paused and not waiting_for_play:
                    self.command('LV RESUME')
                    self.resume_needed = False
                if traced and not waiting_for_play:
                    self.stop_trace(self.session.play)
                if playback.live_update is not None:
                    self.emit('status', 'The install did not start: the video ended first.')
                # On UART loss, connect() resumes the display and reads the slots after reconnecting.
                if playback.live_cancel and not self.resume_needed:
                    if self.upload:
                        self.emit('status', 'Video ended. Finishing the install…')
                        self.wait(self.upload.future)
                    self.refresh_status()
                    self.emit('status', playback.install_status)
            finally:
                self.playback = None
                self.session.play_end(self.stop_requested.is_set())
                self.emit('play', (False, highlight))
                cancel, self.cancel = self.cancel, None
                if pending and not pending.done():
                    cancel.stop()
                    self.wait(pending)

    def finish_play_stats(self):
        if self.play_stats and self.play_stats['playing']:
            self.play_stats.update(playing=False, audio=False)
            self.emit('play_stats', dict(self.play_stats))

    def reboot(self, action):
        first_slot = running_slot(self.ota).get('slot')
        if action == 'rollback':
            primary = next((row for row in self.ota.get('slots', ()) if row.get('primary')), {})
            self.expected_slot = primary.get('slot')
        else:
            self.expected_slot = first_slot
        if action != 'reboot':
            request = 'reject' if action == 'rollback' else 'accept'
            self.control(request, 200)
        self.control('reboot', 202)
        self.pending_reboot = action
        self.session.ota_state = 'rebooting'
        self.recorder.event('reboot', action)
        self.emit('reboot', 'Rebooting…')
        self.emit('status', 'Rebooting…')

    def control(self, action, expected):
        try:
            code, result = self.wait(self.network.submit(self.http.control, self.ip, action))
        except (OSError, ValueError, HTTPException):
            raise Rejected('The board did not acknowledge the update command.') from None
        if code != expected or not result.get('ok'):
            self.refresh_status()
            raise Rejected(f'Update command rejected ({result.get("reason", "unknown")}).')

    def finish_reboot(self):
        slot = running_slot(self.ota)
        if not slot:
            self.emit('status', 'Waiting for firmware status…')
            return
        action, self.pending_reboot = self.pending_reboot, ''
        version = slot.get('version', '')
        state = 'idle'
        if self.ota.get('trial'):
            status = f'Trial {version}'
            state = 'trial'
        elif action == 'accept':
            status = ('Accepted' if slot.get('primary') and slot.get('slot') == self.expected_slot
                      else 'Acceptance could not be confirmed.')
            if status == 'Accepted':
                state = 'accepted'
        elif action == 'rollback':
            status = (f'Rolled back to {version}' if slot.get('slot') == self.expected_slot
                      else 'Rollback could not be confirmed.')
            if slot.get('slot') == self.expected_slot:
                state = 'rolled_back'
        else:
            status = f'Running {version} · trial unavailable'
        self.session.ota_state = state
        self.recorder.event('reboot_result', status)
        self.emit('reboot', status)
        self.emit('status', status)
        self.emit('busy', False)
