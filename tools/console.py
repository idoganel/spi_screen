"""Send console commands to the board and print everything it answers.

usage: python -B tools/console.py <COMx> <idle_s> "CMD1" "CMD2" ...
Each command waits until the port has been quiet for idle_s seconds (max 120 s
per command). An empty "" command just drains what the board already printed.
Commands that stay silent while they run (LV BENCH, long XF TEST) need an
idle_s longer than their run time.
CC35_BAUD overrides the initial console rate.
"""
import sys
import time

from serial_config import console_baud, detect_baud


def console_drain(port, idle, limit=120.0):
    out = bytearray()
    start = last = time.time()
    while time.time() - start < limit:
        chunk = port.read(4096)
        if chunk:
            out += chunk
            last = time.time()
        elif time.time() - last > idle:
            break
    return out.decode("latin-1")


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    name, idle = sys.argv[1], float(sys.argv[2])
    import serial
    with serial.Serial(name, console_baud(), timeout=0.05, write_timeout=3) as port:
        startup = detect_baud(port, report=lambda line: print(line, file=sys.stderr))
        print(startup.decode('latin-1'), end='')
        print(console_drain(port, idle), end="")
        for command in sys.argv[3:]:
            print(f"\n>>> {command}")
            port.write((command + "\r\n").encode())
            print(console_drain(port, idle), end="")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, ImportError) as error:
        sys.exit(str(error))
