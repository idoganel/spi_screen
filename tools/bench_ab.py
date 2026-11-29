"""Build, flash and benchmark ordered CC35xx product variants on one board."""

import argparse
import ipaddress
import json
from pathlib import Path
import re
import subprocess
import sys
import time

import benchrun
from serial_config import add_baud_option
from siv_push import checked_path


ROOT = benchrun.TOOLS.parent
AUDIT_EXCEPTION = 'AssertionError: Signed app headroom below 64 KiB'
POWERSHELL = ('powershell', '-ExecutionPolicy', 'Bypass', '-File')
FLAGS = ('CC35_SIV_OTA', 'CC35_HSM_BLOCKING', 'CC35_MEDIA_PRIO')
VIDEO_FLAGS = {
    'CC35_VIDEO_PROFILE': ('0', '1'),
    'CC35_LZ4_FAST': ('2', '0', '1'),
    'CC35_VIDEO_PREFETCH': ('0', 'cpu'),
    'CC35_VIDEO_XFER': ('host8', 'host16dmem', 'hdr32'),
}


def token(value):
    if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_-]{0,63}', value):
        raise argparse.ArgumentTypeError('use letters, numbers, hyphens and underscores')
    return value


def variant(value):
    name, sep, assignments = value.partition('=')
    token(name)
    parts = assignments.split()
    if not sep or not all(re.fullmatch(r'[A-Za-z_]\w*=\S+', part) for part in parts):
        raise argparse.ArgumentTypeError('expected NAME=MAKE_VARIABLE=value [MAKE_VARIABLE=value ...]')
    settings = dict(part.split('=', 1) for part in parts)
    if len(settings) != len(parts) or settings.get('CC35_OTA_LITE', '0') != '0':
        raise argparse.ArgumentTypeError('use unique assignments for a product variant')
    settings.setdefault('CC35_BENCH_TRACE', settings.get('CC35_SIV_OTA', '0'))
    settings.setdefault('CC35_WIFI_BOUNCE_CPU', '1')
    # Product default since 2026-11-27 (V5); name CC35_MEDIA_PRIO=0 explicitly for the old baseline.
    settings.setdefault('CC35_MEDIA_PRIO', '2')
    for flag in (*FLAGS, 'CC35_BENCH_TRACE', 'CC35_WIFI_BOUNCE_CPU'):
        settings.setdefault(flag, '0')
        allowed = ('0', '1', '2') if flag == 'CC35_MEDIA_PRIO' else ('0', '1')
        if settings[flag] not in allowed:
            raise argparse.ArgumentTypeError(f'{flag} must be one of {", ".join(allowed)}')
    for flag, allowed in VIDEO_FLAGS.items():
        if settings.setdefault(flag, allowed[0]) not in allowed:
            raise argparse.ArgumentTypeError(f'{flag} must be one of {", ".join(allowed)}')
    settings['CC35_OTA_LITE'] = '0'
    return name, settings


def expected_info(settings):
    return {'variant': 'product-siv' if settings['CC35_SIV_OTA'] == '1' else 'product',
            'hsm': 'blocking' if settings['CC35_HSM_BLOCKING'] == '1' else 'polling',
            'prio': {'0': 'shared', '1': 'media', '2': 'media-high'}[settings['CC35_MEDIA_PRIO']],
            'trace': int(settings['CC35_BENCH_TRACE']),
            'hif': 'cpu' if settings['CC35_WIFI_BOUNCE_CPU'] == '1' else 'sdk',
            'video_profile': int(settings['CC35_VIDEO_PROFILE']),
            'lz4_fast': int(settings['CC35_LZ4_FAST']),
            'video_prefetch': 0 if settings['CC35_VIDEO_PREFETCH'] == '0' else settings['CC35_VIDEO_PREFETCH'],
            'video_xfer': settings['CC35_VIDEO_XFER']}


def accepted_build(result, settings):
    if result.returncode == 0:
        return True
    lines = result.stdout.splitlines()
    return (result.returncode == 1 and expected_info(settings)['variant'] == 'product-siv'
            and lines[-2:] == [AUDIT_EXCEPTION, 'BUILD-FW error: Firmware placement audit failed.']
            and sum(line.startswith('AssertionError:') for line in lines) == 1)


def console_info(port_name, boot_timeout, baud):
    import serial

    deadline = time.monotonic() + boot_timeout
    while time.monotonic() < deadline:
        try:
            with serial.Serial(port_name, baud, timeout=0.05, write_timeout=3) as port:
                board = benchrun.Board(port)
                baud = board.detect_baud()
                line, _ = board.command('BENCH INFO', 'BENCH build=', timeout=3)
                return benchrun.fields(line, 'BENCH ', ('build', 'variant', 'hsm', 'prio', 'trace')), baud
        except (OSError, RuntimeError, TimeoutError):
            time.sleep(1)
    raise RuntimeError('board did not answer BENCH INFO')


def joined_ip(command, retries):
    for attempt in range(retries):
        try:
            result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=300)
        except subprocess.TimeoutExpired:
            result = None
        if result and result.returncode == 0:
            for line in result.stdout.splitlines():
                if line.startswith('WIFI UP '):
                    return str(ipaddress.IPv4Address(benchrun.fields(line, 'WIFI UP ', ('ip',))['ip']))
        if attempt + 1 < retries:
            time.sleep(2)
    raise RuntimeError(f'Wi-Fi join failed after {retries} attempts')


def run_step(args, bench_options, number, name, settings):
    out = ROOT / 'build' / 'bench' / args.session / f'{number:02d}-{name}'
    make = ' '.join(f'{key}={value}' for key, value in settings.items())
    build = [*POWERSHELL, 'scripts/build-fw.ps1', '-MakeVariables', make]
    flash = [*POWERSHELL, 'scripts/flash.ps1', '-Serial', args.serial]
    join = benchrun.tool_command('wifi.py', ['--port', args.port, '--baud', str(args.baud),
                                '--credentials', str(args.credentials), 'join'])
    bench = benchrun.tool_command('benchrun.py', ['--port', args.port, '--baud', str(args.baud), '--ip', '<joined-ip>',
                                    '--out', str(out), *bench_options])
    expected = expected_info(settings)
    print(f'Step {number} {name}', flush=True)
    if not expected['trace']:
        print('Trace capture skipped for trace=0.', flush=True)
    if args.dry_run:
        for command in (build, flash):
            print(subprocess.list2cmdline(command))
        print(f'UART {args.port}: wait up to {args.boot_timeout:g} s for BENCH INFO')
        print(f'{subprocess.list2cmdline(join)} (up to {args.join_retries} attempts)')
        print(f'UART {args.port}: BENCH INFO must match {expected}')
        print(subprocess.list2cmdline(bench))
        return
    out.mkdir(parents=True, exist_ok=False)
    result = subprocess.run(build, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, errors='replace')
    (out / 'build.log').write_text(result.stdout, encoding='utf-8')
    if not accepted_build(result, settings):
        raise RuntimeError(f'firmware build failed, see {out / "build.log"}')
    if result.returncode:
        print('Accepted the product SIV signed-headroom audit exception.', flush=True)
    subprocess.run(flash, cwd=ROOT, check=True)
    _, baud = console_info(args.port, args.boot_timeout, args.baud)
    join[join.index('--baud') + 1] = str(baud)
    ip = joined_ip(join, args.join_retries)
    info, baud = console_info(args.port, args.boot_timeout, baud)
    if any(info.get(key) != value for key, value in expected.items()):
        raise RuntimeError(f'BENCH INFO mismatch for {name}: {info}, expected {expected}')
    (out / 'step.json').write_text(json.dumps({'step': number, 'variant': name,
        'make_variables': make, 'bench_info': info}, indent=2) + '\n', encoding='utf-8')
    bench[bench.index('<joined-ip>')] = ip
    bench[bench.index('--baud') + 1] = str(baud)
    subprocess.run(bench, cwd=ROOT, check=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False,
        epilog='Pass benchrun options directly, for example --scenarios B2 T1 T2 --caps 250. '
               '--port, --ip, --out and --wifi are managed by this runner.')
    parser.add_argument('--variant', type=variant, action='append', required=True, metavar='NAME=ASSIGNMENTS')
    parser.add_argument('--order', type=token, nargs='+', default=['A', 'B', 'A', 'B'])
    parser.add_argument('--session', type=token, required=True)
    parser.add_argument('--serial', required=True, help='XDS110 serial number')
    parser.add_argument('--port', required=True, help='application UART')
    add_baud_option(parser)
    parser.add_argument('--credentials', type=Path, required=True)
    parser.add_argument('--boot-timeout', type=float, default=45)
    parser.add_argument('--join-retries', type=int, default=3)
    parser.add_argument('--dry-run', action='store_true')
    args, bench_options = parser.parse_known_args(argv)
    settings = dict(args.variant)
    if len(settings) != len(args.variant) or any(name not in settings for name in args.order):
        parser.error('each variant name must be unique and every ordered step must name a variant')
    if not 0 < args.boot_timeout <= 300 or not 1 <= args.join_retries <= 10:
        parser.error('check boot timeout and join retries')
    if not re.fullmatch(r'[A-Za-z0-9]+', args.serial):
        parser.error('--serial must be an alphanumeric XDS110 serial')
    managed = ('--port', '--ip', '--out', '--wifi')
    if any(opt.startswith('--') and any(name.startswith(opt.split('=')[0]) for name in managed)
           for opt in bench_options):
        parser.error('do not override managed benchrun options')
    options = benchrun.parse_args(['--port', args.port, '--baud', str(args.baud),
                                   '--ip', '192.0.2.1', '--out', 'offline', *bench_options])
    try:
        checked_path(args.credentials)
        # Keep relative input paths consistent with the child's working directory.
        args.credentials = args.credentials.resolve()
        if not args.dry_run:
            if (ROOT / 'build' / 'bench' / args.session).exists():
                raise ValueError('choose a new benchmark session name')
            for path in (args.credentials, options.pack, options.siv, *(options.sizes or [])):
                if path is not None and not checked_path(ROOT / path).is_file():
                    raise ValueError(f'missing benchmark input {path.name}')
        for number, name in enumerate(args.order, 1):
            run_step(args, bench_options, number, name, settings[name])
        return 0
    except (OSError, ValueError, RuntimeError, ImportError, subprocess.SubprocessError) as error:
        print(f'BENCH A/B ERROR {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
