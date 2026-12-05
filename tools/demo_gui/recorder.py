"""Write a recoverable session journal without importing Qt or Excel support."""

from datetime import datetime
import json
from pathlib import Path
import re
from threading import RLock
import time


JOURNAL = 'journal.jsonl'
FACT_KEYS = ('panel_version', 'started', 'stopped', 'firmware', 'slot', 'bench_info',
             'clip', 'update_file', 'rate_cap_kb_s', 'stream_period_ms', 'baud', 'timebase',
             'trace_supported', 'task_stream')
PRIVATE = re.compile(r'(?:^|[_-])(?:ssid|password|passphrase|psk|credential[s]?|token|secret)(?:$|[_-])',
                     re.IGNORECASE)


def public_data(value):
    if isinstance(value, dict):
        return {key: public_data(item) for key, item in value.items() if not PRIVATE.search(key)}
    if isinstance(value, (list, tuple)):
        return [public_data(item) for item in value]
    if isinstance(value, str):
        return re.sub(r'\b(?:wifi_)?(?:ssid|password|passphrase|psk|credentials?|token|secret)\s*=\s*'
                      r'(?:"[^"]*"|\x27[^\x27]*\x27|\S+)', '[redacted]', value, flags=re.IGNORECASE)
    return value


def read_journal(folder):
    with (Path(folder) / JOURNAL).open('rb') as file:
        for number, line in enumerate(file, 1):
            try:
                entry = json.loads(line)
            except ValueError as error:
                # A crash can leave a single incomplete JSON object at EOF.
                if not line.endswith(b'\n'):
                    break
                raise ValueError(f'Invalid journal line {number}') from error
            if not isinstance(entry, dict) or 'type' not in entry:
                raise ValueError(f'Invalid journal entry {number}')
            yield public_data(entry)


class Recorder:
    def __init__(self, log_dir, clock=time.monotonic, now=datetime.now):
        self.log_dir, self.clock, self.now = Path(log_dir), clock, now
        self.lock = RLock()
        self.file = self.path = None
        self.started = 0.0
        self.rows, self.error = 0, ''
        self.redactions = ()

    @property
    def active(self):
        return self.file is not None

    def start(self, facts):
        with self.lock:
            if self.active:
                raise RuntimeError('Already recording.')
            self.log_dir.mkdir(parents=True, exist_ok=True)
            stamp = self.now()
            base = 'session_' + stamp.strftime('%Y-%m-%d_%H%M%S')
            for number in range(1, 1000):
                path = self.log_dir / (base if number == 1 else f'{base}_{number}')
                try:
                    path.mkdir()
                except FileExistsError:
                    continue
                break
            else:
                raise OSError('Too many sessions with the same name.')
            self.file = (path / JOURNAL).open('x', encoding='utf-8', newline='\n')
            self.path, self.started, self.rows, self.error = path, self.clock(), 0, ''
            self.facts(**(facts | {'started': stamp.isoformat(timespec='milliseconds')}))
            self.event('record_start')
            return path

    def facts(self, **values):
        self.append('facts', values={key: values[key] for key in FACT_KEYS if key in values})

    def event(self, name, detail='', **values):
        self.append('event', event=name, detail=detail, **values)

    def redact(self, value):
        if isinstance(value, dict):
            return {key: self.redact(item) for key, item in value.items()}
        if isinstance(value, list):
            return [self.redact(item) for item in value]
        if isinstance(value, str):
            for text in self.redactions:
                value = re.sub(r'(?<![\w])' + re.escape(text) + r'(?![\w])', '[redacted]', value)
        return value

    def append(self, entry_type, *, at=None, **values):
        with self.lock:
            if not self.file:
                return
            stamp = self.clock() if at is None else at
            entry = dict(type=entry_type, time_s=round(stamp - self.started, 6),
                         clock=self.now().isoformat(timespec='milliseconds'), **values)
            entry = public_data(entry)
            # Keep journal routing fields intact even if a Wi-Fi name matches
            # an event or phase name such as "install".
            for key in ('detail', 'values', 'file', 'clip', 'board'):
                if key in entry:
                    entry[key] = self.redact(entry[key])
            try:
                self.file.write(json.dumps(entry, ensure_ascii=False, allow_nan=False) + '\n')
                self.file.flush()
            except (OSError, ValueError) as error:
                self.abort(str(error) or type(error).__name__)
            else:
                self.rows += 1

    def close(self):
        file, self.file = self.file, None
        if file:
            try:
                file.close()
            except OSError as error:
                self.error = str(error)

    def stop(self):
        with self.lock:
            if not self.file:
                return None
            self.event('record_stop')
            self.facts(stopped=self.now().isoformat(timespec='milliseconds'))
            self.close()
            return self.path if not self.error else None

    def abort(self, message):
        with self.lock:
            if self.file:
                self.error = message
                self.close()

    def take_error(self):
        with self.lock:
            error, self.error = self.error, ''
            return error
