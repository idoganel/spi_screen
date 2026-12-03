"""CSV session log for the demo panel. No Qt here, so the tests need no display.

One row per board stream sample. Values that arrive on another path (fan, per-task CPU, Wi-Fi) are held
until the next reading and carry an `<group>_age_ms` column, so the analyst can tell a fresh reading from a
repeated one. A missing value is an empty cell, never 0: zero is a real reading for drops and underruns.
"""

import csv
from datetime import datetime
from pathlib import Path
import re
from threading import Lock
import time

from .protocol import CPU_GROUPS, counter_delta

TIME = ('wall_time', 't_s', 'board_t_ms', 'interval_ms')
CONTEXT = ('playing', 'play_kind', 'source', 'event')
DISPLAY = ('fps', 'frames', 'video_frames', 'dropped', 'underruns', 'audio_running')
BOARD = ('dropped_total_board', 'underruns_total_board')
BOARD_COUNTERS = ('late', 'dropped', 'missed', 'spi_errors', 'over33', 'periods', 'http_bytes')
SINCE_RESET = ('spi_pct', 'spi_bps', 'p50_us', 'p95_ms', 'p99_us', 'max_us',
               'video_p50_us', 'video_p95_us', 'video_p99_us', 'video_max_us',
               'decode_p50_us', 'decode_p95_us', 'decode_p99_us', 'decode_max_us', 'min_ring', 'gap_us')
TELEMETRY = ('telemetry_susp_us', 'telemetry_susp_max_us')
SPI_INTERVAL = ('spi_kb_s', 'spi_busy_pct')
FAN = ('fan_rpm_raw', 'fan_rpm', 'fan_duty_pct', 'fan_age_ms')
WIFI = ('wifi_state', 'wifi_ssid', 'wifi_rssi_dbm', 'wifi_channel', 'wifi_link_uptime_ms', 'wifi_age_ms')
XFER = ('xfer_kind', 'xfer_sent_bytes', 'xfer_total_bytes', 'xfer_kb_s', 'xfer_last_kb_s', 'session_bytes',
        'ota_mode', 'ota_running_slot', 'ota_trial', 'fw_version', 'ota_state')
TASK_PREFIX, TASK_SUFFIX = 'cpu_task_', '_pct'
METADATA = ('panel', 'started', 'firmware', 'bench_info', 'clip', 'update_file',
            'rate_cap_kb_s', 'sample_rate_hz', 'baud')


def task_name(name):
    return re.sub(r'[^a-z0-9]+', '_', str(name).lower()).strip('_') or 'task'


def task_column(name):
    return TASK_PREFIX + task_name(name) + TASK_SUFFIX


def group_column(group):
    return f'cpu_{task_name(group)}_pct'


def columns(tasks=()):
    """Every column of a log, in file order. A new stat is one entry in the tuples above plus its source."""
    groups = [group_column(group) for group in (*CPU_GROUPS, 'Other')]
    tasks = dict.fromkeys(task_column(name) for name in tasks)
    return (*TIME, *CONTEXT, *DISPLAY, *BOARD, 'cpu_total_pct', *groups, *tasks,
            'cpu_window_ms', 'cpu_age_ms', *FAN, *WIFI, *XFER,
            *('board_' + key for key in BOARD_COUNTERS), 'http_kb_s', *SPI_INTERVAL,
            *(key + '_since_reset' for key in SINCE_RESET), 'heap_min', *TELEMETRY)


def stream_values(row, previous, sample):
    values = {key + '_since_reset': row.get(key) for key in SINCE_RESET}
    values.update(board_t_ms=row.get('t'), dropped_total_board=row.get('over50'),
                  underruns_total_board=row.get('underruns'), audio_running=row.get('i2s_running'),
                  heap_min=row.get('heap_min'))
    if sample is not None:
        for key in BOARD_COUNTERS:
            values['board_' + key] = counter_delta(previous, row, key)
        if values['board_http_bytes'] is not None:
            values['http_kb_s'] = values['board_http_bytes'] / (sample.seconds * 1000)
        values.update((key, getattr(sample, key)) for key in SPI_INTERVAL)
    return values


def cell(value):
    if value is None:
        return ''
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, float):
        # str() never uses the locale: always a decimal point.
        return str(round(value, 3))
    if isinstance(value, str) and value[:1] in ('=', '+', '-', '@'):
        # A spreadsheet would run this as a formula.
        return "'" + value
    return value


def clean(value):
    return re.sub(r'[\r\n]+', ' ', str(value)).strip()


class Recorder:
    def __init__(self, log_dir, clock=time.monotonic, now=datetime.now):
        self.log_dir, self.clock, self.now = Path(log_dir), clock, now
        # Callers on the console thread and the HTTP thread both feed it.
        self.lock = Lock()
        self.file = self.writer = None
        self.path, self.rows, self.error = None, 0, ''
        self.columns = columns()
        self.state, self.held, self.pending = {}, {}, []
        self.new_tasks = set()
        self.started = 0.0

    @property
    def active(self):
        return self.file is not None

    def start(self, meta, tasks=()):
        """Open a new file and write its header. Raises OSError if the folder or file cannot be written."""
        with self.lock:
            if self.file:
                raise RuntimeError('Already recording.')
            self.log_dir.mkdir(parents=True, exist_ok=True)
            stamp = self.now()
            base = 'session_' + stamp.strftime('%Y-%m-%d_%H%M%S')
            for number in range(1, 1000):
                path = self.log_dir / (base + ('' if number == 1 else f'_{number}') + '.csv')
                try:
                    # Exclusive create: a log is never overwritten.
                    file = path.open('x', encoding='utf-8-sig', newline='')
                    break
                except FileExistsError:
                    continue
            else:
                raise OSError('Too many logs with the same name.')
            self.columns = columns(tasks)
            try:
                header = dict(meta, panel='CC35xx demo', started=stamp.isoformat(timespec='seconds'))
                for key in METADATA:
                    file.write(f'# {key}={clean(header.get(key, ""))}\r\n')
                writer = csv.writer(file, lineterminator='\r\n')
                writer.writerow(self.columns)
                file.flush()
            except OSError:
                file.close()
                raise
            self.file, self.writer, self.path = file, writer, path
            self.rows, self.error = 0, ''
            self.started = self.clock()
            self.state, self.held, self.new_tasks = {}, {}, set()
            self.pending = ['record_start']
            return path

    def set_state(self, **values):
        """Values that are always current (play kind, transfer, OTA state). They have no age column."""
        with self.lock:
            if self.file:
                self.state.update(values)

    def hold(self, group, stamp=None, **values):
        """A reading of `group` (cpu, fan or wifi), kept for the following rows with its age.
        `stamp` is when it was really read, if that was before now."""
        with self.lock:
            if not self.file:
                return
            for key in list(values):
                if key.startswith(TASK_PREFIX) and key not in self.columns:
                    # The column set is fixed for the file: a late task is an event, not a column.
                    if key not in self.new_tasks:
                        self.new_tasks.add(key)
                        self.add_event('new_task:' + key[len(TASK_PREFIX):-len(TASK_SUFFIX)])
                    del values[key]
            self.held[group] = (self.clock() if stamp is None else stamp, values)

    def clear(self, group):
        with self.lock:
            self.held.pop(group, None)

    def event(self, name):
        with self.lock:
            if self.file:
                self.add_event(name)

    def add_event(self, name):
        if name not in self.pending:
            self.pending.append(name)

    def sample(self, values):
        with self.lock:
            self.write(values)

    def gap(self, values):
        """A stream row the deltas cannot use (the board reset its counters): a row with empty deltas."""
        with self.lock:
            self.add_event('counters_reset')
            self.write(values)

    def snapshot(self):
        """A row with the current context and any queued events, for the moment a log opens."""
        with self.lock:
            self.write({})

    def mark(self, name):
        """A row that carries only an event and the held context, for moments with no stream sample."""
        with self.lock:
            if self.file:
                self.add_event(name)
                self.write({})

    def write(self, values):
        if not self.file:
            return
        now = self.clock()
        row = {'wall_time': self.now().isoformat(timespec='milliseconds'), 't_s': now - self.started}
        row.update(self.state)
        for group, (stamp, held) in self.held.items():
            row.update(held)
            row[group + '_age_ms'] = round((now - stamp) * 1000)
        row.update(values)
        row['event'] = '|'.join(self.pending)
        self.pending = []
        try:
            self.writer.writerow([cell(row.get(name)) for name in self.columns])
            self.file.flush()
        except OSError as error:
            self.error = str(error) or type(error).__name__
            self.close()
        else:
            self.rows += 1

    def close(self):
        file, self.file, self.writer = self.file, None, None
        try:
            if file:
                file.close()
        except OSError:
            pass

    def stop(self):
        """Write the closing row and close. Safe to call again; returns the finished (path, rows) or None."""
        with self.lock:
            if not self.file:
                return None
            self.add_event('record_stop')
            self.write({})
            self.close()
            return None if self.error else (self.path, self.rows)

    def abort(self, message):
        """Stop after a fault the panel must report (a bug in the logging code, not only a write error)."""
        with self.lock:
            if self.file:
                self.error = message
                self.close()

    def take_error(self):
        with self.lock:
            error, self.error = self.error, ''
            return error
