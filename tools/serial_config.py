"""Shared settings and legacy-rate detection for the CC35 console."""

import os
import re
import time


BAUD = 4000000
LEGACY_BAUD = 115200
MAX_BAUD = 4000000
_MEM_REPLY = re.compile(rb'^MEM DTCM used=\d+ free=\d+ DMEM used=\d+ free=\d+ [ -~]*\r?\n', re.M)
_MEM_ECHO = re.compile(rb'^(?:> )?MEM\r?\n', re.M)


def parse_baud(value):
    baud = int(value)
    if not LEGACY_BAUD <= baud <= MAX_BAUD:
        raise ValueError(f'Baud must be {LEGACY_BAUD}..{MAX_BAUD}')
    return baud


def console_baud():
    return parse_baud(os.environ.get('CC35_BAUD', BAUD))


def add_baud_option(parser, option='--baud'):
    parser.add_argument(option, type=parse_baud, default=os.environ.get('CC35_BAUD', BAUD),
                        help=f'console baud (CC35_BAUD or {BAUD} by default)')


def detect_baud(port, report=print, clock=time.monotonic):
    """Probe with MEM, which is read-only and supported by product and lite."""
    requested = port.baudrate
    rates = (requested,) if requested == LEGACY_BAUD else (requested, LEGACY_BAUD)
    for baud in rates:
        if baud != requested:
            port.baudrate = baud
            port.reset_input_buffer()
        if port.write(b'\nMEM\n') != 5:
            raise OSError('Console probe write incomplete')
        deadline = clock() + 1
        output = b''
        while clock() < deadline:
            output = (output + port.read(256))[-8192:]
            match = _MEM_REPLY.search(output)
            if match:
                output = output[:match.start()] + output[match.end():]
                break
        else:
            if output.rsplit(b'\n', 1)[-1] != b'> ':
                continue
        report(f'Console answered at {baud} baud')
        return _MEM_ECHO.sub(b'', output)
    raise TimeoutError('No console reply at ' + ' or '.join(map(str, rates)) + ' baud')
