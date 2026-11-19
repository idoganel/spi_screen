"""Concurrent HTTP and optional ICMP health/load recorder (stdlib only)."""
import argparse
import csv
import http.client
import ipaddress
import json
import math
from pathlib import Path
import re
import subprocess
import sys
import threading
import time


def http_request(ip, method, body, timeout):
    connection = http.client.HTTPConnection(ip, timeout=timeout)
    try:
        connection.request(method, '/status' if method == 'GET' else '/pack', body,
                           {'Content-Length': str(len(body or b'')),
                            'Content-Type': 'application/octet-stream'})
        reply = connection.getresponse()
        payload = json.loads(reply.read(65536))
        if reply.status != 200 or (method == 'POST' and payload.get('ok') is not True):
            raise ValueError(f'HTTP {reply.status}: {payload}')
        if method == 'GET' and not isinstance(payload.get('wifi'), dict):
            raise ValueError('invalid status response')
        return len(body or b'')
    finally:
        connection.close()


def ping_request(ip, timeout):
    if sys.platform == 'win32':
        args = ['ping', '-n', '1', '-w', str(int(timeout * 1000)), ip]
    else:
        args = ['ping', '-n', '-c', '1', '-W', str(max(1, math.ceil(timeout))), ip]
    reply = subprocess.run(args, capture_output=True, text=True, timeout=timeout + 1,
                           creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    # Windows English and Unix output; fail explicitly on an unrecognized locale.
    match = re.search(r'(?:time|temps|zeit|זמן)\s*([=<])\s*([\d.,]+)\s*ms', reply.stdout, re.I)
    if reply.returncode or not match:
        raise TimeoutError('ping failed or RTT could not be parsed')
    return float(match[2].replace(',', '.'))


def summarize(rows, enabled):
    parts = []
    stopped = False
    for kind in enabled:
        samples = [r for r in rows if r['kind'] == kind]
        good = [r for r in samples if r['ok']]
        times = sorted(r['latency_ms'] for r in good)
        failed = len(samples) - len(good)
        # A channel that never answered or ends in three consecutive failures
        # is unhealthy. Any individual HTTP/ICMP failure also fails the run.
        stopped |= not good or failed > 0
        prefix = f'{kind}_count={len(samples)} {kind}_ok={len(good)} {kind}_failures={failed}'
        if kind == 'status':
            prefix += (f' status_avg_ms={sum(times) / len(times) if times else 0:.3f}'
                       f' status_p95_ms={times[math.ceil(.95 * len(times)) - 1] if times else 0:.3f}'
                       f' status_max_ms={max(times, default=0):.3f}'
                       f' status_timeouts={sum(r["timeout"] for r in samples)}')
        elif kind == 'upload':
            rates = [r['kb_s'] for r in good]
            prefix += f' upload_avg_kb_s={sum(rates) / len(rates) if rates else 0:.3f}'
        else:
            prefix += (f' ping_loss_pct={100 * failed / len(samples) if samples else 100:.3f}'
                       f' ping_max_ms={max(times, default=0):.3f}')
        parts.append(prefix)
    return 'RADIOLOAD ' + ' '.join(parts) + f' exit={int(stopped)}', int(stopped)


def run(ip, duration, stream, *, status=True, upload=None, ping=False, timeout=5,
        upload_timeout=60, interval=.1, http=http_request, icmp=ping_request, now=time.monotonic, sleep=time.sleep):
    """Injected IO/clock permit deterministic tests without sockets/processes."""
    origin = now()
    deadline = origin + duration
    rows = []
    lock = threading.Lock()
    fields = ['t_s', 'kind', 'ok', 'latency_ms', 'bytes', 'kb_s', 'timeout', 'error']
    writer = csv.DictWriter(stream, fieldnames=fields)
    writer.writeheader()
    enabled = (['status'] if status else []) + (['upload'] if upload is not None else []) + (['ping'] if ping else [])

    def worker(kind):
        while now() < deadline:
            start = now()
            row = dict(t_s=round(start - origin, 6), kind=kind, ok=0, latency_ms=0,
                       bytes=0, kb_s=0, timeout=0, error='')
            try:
                # A socket timeout bounds the whole sendall (Python >= 3.5), so a
                # multi-MB upload needs its own budget, and may finish after the deadline.
                budget = upload_timeout if kind == 'upload' else max(.001, min(timeout, deadline - start))
                if kind == 'ping':
                    row['latency_ms'] = icmp(ip, budget)
                else:
                    row['bytes'] = http(ip, 'GET' if kind == 'status' else 'POST',
                                        None if kind == 'status' else upload, budget)
                    row['latency_ms'] = (now() - start) * 1000
                row['ok'] = 1
                if kind == 'upload':
                    row['kb_s'] = row['bytes'] / max(now() - start, .000001) / 1000
            except Exception as error:  # record the other workers even if one path fails
                row['latency_ms'] = (now() - start) * 1000
                row['error'] = str(error).replace('\r', ' ').replace('\n', ' ')
                row['timeout'] = int(isinstance(error, (TimeoutError, subprocess.TimeoutExpired)))
            with lock:
                rows.append(row)
                writer.writerow(row)
                stream.flush()
            pause = interval if kind == 'status' else 1 if kind == 'ping' else 0
            if pause:
                sleep(min(pause, max(0, deadline - now())))

    threads = [threading.Thread(target=worker, args=(kind,)) for kind in enabled]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    return summarize(rows, enabled)


def safe_path(path):
    resolved = Path(path).resolve()
    if any(p.lower() == 'secrets' for p in resolved.parts):
        raise ValueError('secrets directories are forbidden')
    return resolved


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ip', type=ipaddress.ip_address)
    parser.add_argument('--duration', type=float, required=True)
    parser.add_argument('--upload', type=safe_path)
    parser.add_argument('--ping', action='store_true')
    parser.add_argument('--no-status', action='store_true')
    parser.add_argument('--timeout', type=float, default=5)
    parser.add_argument('--upload-timeout', type=float, default=60)
    parser.add_argument('--interval', type=float, default=.1)
    parser.add_argument('--csv', type=safe_path, default=Path('radioload.csv'))
    args = parser.parse_args(argv)
    if (not all(math.isfinite(v) and v > 0 for v in (args.duration, args.timeout, args.upload_timeout, args.interval)) or
            (args.no_status and not args.upload and not args.ping)):
        parser.error('positive finite duration/timeout/interval and at least one channel required')
    if args.ip.version != 4:
        parser.error('this board uses IPv4')
    try:
        body = args.upload.read_bytes() if args.upload else None
        with safe_path(args.csv).open('w', newline='', encoding='utf-8') as stream:
            summary, code = run(str(args.ip), args.duration, stream, status=not args.no_status,
                                upload=body, ping=args.ping, timeout=args.timeout,
                                upload_timeout=args.upload_timeout, interval=args.interval)
        print(summary)
        return code
    except (OSError, ValueError) as error:
        print(f'RADIOLOAD error={error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
