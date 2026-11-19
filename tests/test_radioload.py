"""No sockets, subprocesses, credentials or board access."""
import csv
import io
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import radioload


class Clock:
    def __init__(self):
        self.value = 0

    def now(self):
        return self.value

    def sleep(self, seconds):
        self.value += seconds


def trial(kind, fail=False):
    clock = Clock()
    stream = io.StringIO()

    def http(ip, method, body, timeout):
        assert ip == '192.0.2.1' and timeout > 0
        clock.value += .02
        if fail:
            raise TimeoutError('fake timeout')
        assert (method, body) == (('GET', None) if kind == 'status' else ('POST', b'fixture'))
        return len(body or b'')

    def ping(ip, timeout):
        assert ip == '192.0.2.1' and timeout > 0
        clock.value += .03
        if fail:
            raise TimeoutError('fake ping loss')
        return 3.5

    summary, code = radioload.run('192.0.2.1', .5, stream, status=kind == 'status',
                                 upload=b'fixture' if kind == 'upload' else None, ping=kind == 'ping',
                                 http=http, icmp=ping, now=clock.now, sleep=clock.sleep)
    rows = list(csv.DictReader(io.StringIO(stream.getvalue())))
    assert rows and all(r['kind'] == kind and int(r['ok']) == int(not fail) for r in rows)
    assert code == int(fail) and f'exit={code}' in summary
    if kind == 'status':
        assert 'status_avg_ms=20.000' in summary or fail
        assert 'status_p95_ms=20.000' in summary or fail
        assert 'status_timeouts=' in summary
    if kind == 'upload' and not fail:
        assert abs(float(rows[0]['kb_s']) - .35) < .001
    if kind == 'ping':
        assert f'ping_loss_pct={100 if fail else 0:.3f}' in summary
        assert 'ping_max_ms=3.500' in summary or fail


for kind in ('status', 'upload', 'ping'):
    trial(kind)
    trial(kind, True)
rows = [dict(kind='status', ok=1, latency_ms=i, timeout=0) for i in range(1, 21)]
summary, code = radioload.summarize(rows, ['status'])
assert code == 0 and 'status_p95_ms=19.000' in summary and 'status_max_ms=20.000' in summary
assert radioload.summarize([], ['status'])[1] == 1
for path in ('secrets/nope', 'anything/SECRETS/nope'):
    try:
        radioload.safe_path(path)
        raise AssertionError('secrets path accepted')
    except ValueError:
        pass
# Exercise the CLI CSV and exit plumbing without calling either real IO adapter.
with tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parents[1] / 'build') as tmp:
    destination = Path(tmp) / 'health.csv'

    def fake_run(ip, duration, stream, **kwargs):
        assert ip == '192.0.2.1' and duration == 10
        stream.write('kind,ok\nstatus,0\n')
        return 'RADIOLOAD status_failures=1 exit=1', 1

    with patch.object(radioload, 'run', fake_run):
        assert radioload.main(['192.0.2.1', '--duration', '10', '--csv', str(destination)]) == 1
    assert destination.read_text() == 'kind,ok\nstatus,0\n'
print('radioload fake IO PASS')
