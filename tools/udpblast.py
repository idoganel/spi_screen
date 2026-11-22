"""Send UDP datagrams to the board at a target rate; prints the achieved rate.

usage: python -B tools/udpblast.py <ip> <seconds> <kbytes_per_s> [port] [size]
The port has no listener on the board: the radio/HIF/lwIP still carry each
packet, which is the receive load we want, without touching the pack path.
"""
import socket
import sys
import time


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    ip, seconds, rate = sys.argv[1], float(sys.argv[2]), float(sys.argv[3]) * 1000
    port = int(sys.argv[4]) if len(sys.argv) > 4 else 9999
    size = int(sys.argv[5]) if len(sys.argv) > 5 else 1400
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    payload = bytes(size)
    start = time.perf_counter()
    sent = 0
    while True:
        now = time.perf_counter() - start
        if now >= seconds:
            break
        if sent < rate * now:
            sock.sendto(payload, (ip, port))
            sent += size
        else:
            # Pacing sleep keeps the sender from spinning a core at low rates.
            time.sleep(0.0005)
    print(f"UDPBLAST sent_bytes={sent} seconds={seconds:.1f} kb_s={sent / seconds / 1000:.1f}")


if __name__ == "__main__":
    main()
