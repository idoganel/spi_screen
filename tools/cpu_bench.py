"""CPU windows on the board for the CPU1 checks: idle UI, a clip play, or a Wi-Fi pack upload.

Each run starts a fresh `SYS RESET` window, does one piece of work and reads `SYS CPU` right
after it ends, so console waits never count as idle time (console.py's idle timeout would).

  python -B tools/cpu_bench.py COM17 idle --seconds 20 [--fan 60] [--lv pause] [--demo off]
  python -B tools/cpu_bench.py COM17 play [--clip v_real --loops 2] [--noaudio] [--led off]
                                          [--verify IP SIV]
  python -B tools/cpu_bench.py COM17 upload IP PACK
"""
import argparse
import subprocess
import sys
import threading
import time

import serial

ROWS = ('SYS CPU', 'LV ', 'ASSET AV', 'ASSET PLAY', 'ASSET OK', 'ASSET ERROR', 'AUDIO', 'LED', 'FAN')


def command(port, line, timeout=5.0):
    """Send one console line and return its reply, up to the next prompt."""
    port.reset_input_buffer()
    port.write((line + '\n').encode())
    end, out = time.time() + timeout, b''
    while time.time() < end:
        out += port.read(4096)
        if '> ' in out.decode(errors='replace').split(line, 1)[-1]:
            break
    return out.decode(errors='replace')


def show(text, keys=ROWS):
    for row in text.splitlines():
        if row.strip().startswith(keys):
            print(row.strip())


def wait_play(port, timeout):
    end, out = time.time() + timeout, b''
    while time.time() < end:
        out += port.read(4096)
        text = out.decode(errors='replace')
        if 'ASSET OK' in text or 'ASSET ERROR' in text:
            break
    return out.decode(errors='replace')


def tool(args):
    started = time.time()
    p = subprocess.run([sys.executable, '-B', *args], capture_output=True, text=True, timeout=300)
    lines = (p.stdout + p.stderr).strip().splitlines()
    return p.returncode, round(time.time() - started, 1), lines[-3:]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('port')
    parser.add_argument('--baud', type=int, default=4000000)
    sub = parser.add_subparsers(dest='mode', required=True)
    idle = sub.add_parser('idle')
    idle.add_argument('--seconds', type=float, default=20)
    idle.add_argument('--fan', type=int, help='FAN duty to set first; settles 12 s, restored to 0 after')
    idle.add_argument('--lv', choices=('pause', 'resume'), default='resume')
    idle.add_argument('--demo', choices=('live', 'off'), default='live',
                      help='off: the icon turns from the selected duty even with no tach')
    play = sub.add_parser('play')
    play.add_argument('--clip', default='v_real')
    play.add_argument('--loops', type=int, default=2)
    play.add_argument('--noaudio', action='store_true')
    play.add_argument('--led', choices=('auto', 'off'), default='auto')
    play.add_argument('--verify', nargs=2, metavar=('IP', 'SIV'), help='verify-only push 0.5 s into the play')
    upload = sub.add_parser('upload')
    upload.add_argument('ip')
    upload.add_argument('pack')
    args = parser.parse_args()

    port = serial.Serial(args.port, args.baud, timeout=0.1)
    show(command(port, 'BENCH INFO'), ('BENCH',))
    if args.mode == 'idle':
        command(port, 'LV RESUME')
        command(port, 'LV DEMO ' + args.demo)
        if args.fan is not None:
            command(port, f'FAN {args.fan}')
            time.sleep(12)
        if args.lv == 'pause':
            command(port, 'LV PAUSE')
        show(command(port, 'LV STATS'))          # resets the LVGL window too
        command(port, 'SYS RESET')
        time.sleep(args.seconds)
        show(command(port, 'SYS CPU', timeout=3))
        show(command(port, 'LV STATS'))
        show(command(port, 'FAN STATUS'))
        command(port, 'LV RESUME')
        command(port, 'LV DEMO live')
        if args.fan is not None:
            command(port, 'FAN 0')
    elif args.mode == 'play':
        command(port, 'LED ' + args.led.upper())
        command(port, 'ASSET SRC psram')
        command(port, 'LV PAUSE')
        command(port, 'SYS RESET')
        result = {}
        thread = None
        if args.verify:
            def push():
                time.sleep(0.5)
                result['verify'] = tool(['tools/siv_push.py', args.verify[0], args.verify[1],
                                         '--verify', '--rate', '250'])
            thread = threading.Thread(target=push)
        port.reset_input_buffer()
        port.write(f'ASSET PLAY {args.clip} {args.loops}{" noaudio" if args.noaudio else ""}\n'.encode())
        if thread:
            thread.start()
        show(wait_play(port, 30 + 10 * args.loops))
        show(command(port, 'SYS CPU', timeout=3))
        show(command(port, 'AUDIO STATUS'))
        show(command(port, 'LED STATUS'))
        if thread:
            thread.join()
            print('verify', result.get('verify'))
        command(port, 'LED AUTO')
        command(port, 'LV RESUME')
    else:
        command(port, 'SYS RESET')
        print('upload', tool(['tools/packpush.py', args.ip, args.pack]))
        show(command(port, 'SYS CPU', timeout=3))
        show(command(port, 'LED STATUS'))
    port.close()


if __name__ == '__main__':
    main()
