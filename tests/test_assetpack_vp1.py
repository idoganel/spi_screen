"""Exercise the per-entry filters on a generated lossless wide video."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    for name in ('exe', 'sim', 'lz4', 'output'):
        parser.add_argument(f'--{name}', required=True)
    args = parser.parse_args()
    ffmpeg = shutil.which('ffmpeg')
    if not ffmpeg:
        print('SKIP: local ffmpeg not found')
        return
    out = Path(args.output)
    out.mkdir(parents=True, exist_ok=True)
    source = out / 'wide.mkv'
    subprocess.run([ffmpeg, '-v', 'error', '-y', '-f', 'lavfi', '-i',
                    "nullsrc=s=480x240:r=30:d=0.1,format=gbrp,"
                    "geq=r='if(lt(X,240),255,0)':g=24:b='if(lt(X,240),0,255)'",
                    '-c:v', 'ffv1', str(source)], check=True)
    pack = out / 'vp1.bin'
    wrapper = Path(__file__).resolve().parents[1] / 'tools' / 'assetpack.py'
    build = [sys.executable, '-B', str(wrapper), 'build', str(pack), '--exe', args.exe]
    for name, opts in (
        ('left', ['--crop-x', '0', '--bits', '4']),
        ('right', ['--crop-x', '1', '--bits', '5', '--denoise', '6:4:9:7']),
        ('center', ['--bits', '6']),
    ):
        build += ['--video', name, str(source), '--seconds', '0.1', '--no-audio', *opts]
    subprocess.run(build, check=True)
    subprocess.run([args.lz4, str(pack)], check=True)

    dumps = {}

    def pixel(name, x):
        bmp = out / f'{name}.bmp'
        if name not in dumps:
            subprocess.run([args.sim, '--pack', str(pack), '--play', name, '--dump-frame', '0', str(bmp)],
                           check=True)
            dumps[name] = bmp.read_bytes()
        offset = 54 + (119 * 240 + x) * 3
        return tuple(dumps[name][offset:offset + 3])

    blue, green, red = pixel('left', 120)
    assert red == 255 and blue == 0 and green == 32, (blue, green, red)
    blue, green, red = pixel('right', 120)
    assert blue >= 240 and red <= 8 and 12 <= green <= 36, (blue, green, red)
    assert pixel('center', 20)[2] == 255 and pixel('center', 220)[0] == 255
    assert pixel('center', 20)[1] == 24
    print('assetpack denoise, crop positions, RGB rounding and high-end clamp passed')


if __name__ == '__main__':
    main()
