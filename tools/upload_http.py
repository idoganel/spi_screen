"""Shared socket setup and command-line progress for board uploads."""

import socket
import sys
import time

# A Wi-Fi round trip of a few ms holds only a few KB at 250 KB/s. A fixed
# 32 KiB buffer disables Windows send-buffer auto-tuning and leaves ample
# room for throughput. One queued buffer plus a write is about 0.2 s at that rate.
UPLOAD_SEND_BUFFER = 32 * 1024
UPLOAD_CHUNK_SIZE = 16 * 1024


def connect_upload(connection):
    connection.connect()
    connection.sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, UPLOAD_SEND_BUFFER)


def cli_progress():
    last = -float('inf')

    def progress(sent, total):
        nonlocal last
        now = time.monotonic()
        if now - last >= 1 or sent == total:
            print(f'Sent {sent}/{total} bytes ({100 * sent // total}%)', file=sys.stderr)
            last = now

    return progress
