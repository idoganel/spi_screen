"""CTest integration exercised by scripts/check.ps1; no downloads."""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument("--exe", required=True)
parser.add_argument("--sim", required=True)
parser.add_argument("--lz4", required=True)
parser.add_argument("--output", required=True)
args = parser.parse_args()
if not shutil.which("ffmpeg"):
    print("SKIP asset ffmpeg test: ffmpeg not found (unit tests still run)")
    sys.exit(0)
output = Path(args.output)
output.mkdir(parents=True, exist_ok=True)
pack = output / "short.bin"
wrapper = Path(__file__).resolve().parents[1] / "tools" / "assetpack.py"
subprocess.run([sys.executable, "-B", str(wrapper), "testpack", str(pack), "--short", "--exe", args.exe], check=True)
subprocess.run([args.exe, "info", str(pack)], check=True)
subprocess.run([args.lz4, str(pack)], check=True)
for name in ("v_motion", "v_sparse", "a_icon", "i_logo"):
    subprocess.run([args.sim, "--pack", str(pack), "--bench-play", name], check=True)
    subprocess.run([args.sim, "--pack", str(pack), "--play", name, "--dump-frame", "0",
                    str(output / f"{name}.bmp")], check=True)


def bmp_pixel(data, x, y):
    if len(data) != 172854 or data[:2] != b"BM" or struct.unpack_from("<ii", data, 18) != (240, 240):
        raise RuntimeError("Invalid dump BMP")
    offset = 54 + ((239 - y) * 240 + x) * 3
    return tuple(data[offset:offset + 3])


icon = (output / "a_icon.bmp").read_bytes()
# Transparent pixels both outside and inside the image must expose the fan background.
background = (32, 24, 16)
if bmp_pixel(icon, 0, 0) != background or bmp_pixel(icon, 74, 74) != background:
    raise RuntimeError("Alpha image did not preserve the dark screen background")
if bmp_pixel(icon, 140, 120)[0] <= background[0] + 80:
    raise RuntimeError("Alpha image did not draw/blend its visible shape")
for name in ("v_sparse", "a_icon"):
    later = output / f"{name}-5.bmp"
    subprocess.run([args.sim, "--pack", str(pack), "--play", name, "--dump-frame", "5", str(later)], check=True)
    if later.read_bytes() == (output / f"{name}.bmp").read_bytes():
        raise RuntimeError(f"Animation did not advance: {name}")
for options in (("--play", "missing"), ("--play", "a_icon", "--dump-frame", "999", str(output / "bad.bmp"))):
    result = subprocess.run([args.sim, "--pack", str(pack), *options], check=False)
    if result.returncode == 0:
        raise RuntimeError("Invalid playback arguments accepted")
for fmt in ('rgb565', 'rgb565s'):
    for ms in (0, 170):
        subprocess.run([args.sim, '--scene', 'assets', '--pack', str(pack),
                        '--dump', str(ms), str(output / f'scene-{fmt}-{ms}.bmp'), '--format', fmt], check=True)
    if (output / f'scene-{fmt}-0.bmp').read_bytes() == (output / f'scene-{fmt}-170.bmp').read_bytes():
        raise RuntimeError('Shared asset scene timer did not advance')
for ms in (0, 170):
    native = (output / f'scene-rgb565-{ms}.bmp').read_bytes()
    swapped = (output / f'scene-rgb565s-{ms}.bmp').read_bytes()
    if native != swapped:
        raise RuntimeError('Shared asset scene wire/native format mismatch')
    if bmp_pixel(native, 239, 0) != background or bmp_pixel(native, 140, 120)[0] <= background[0]:
        raise RuntimeError('Shared scene background/alpha rendering failed')
    if bmp_pixel(native, 20, 20) == background:
        raise RuntimeError('Shared scene corner IMAGE missing')
subprocess.run([args.sim, '--scene', 'assets', '--pack', str(pack), '--bench', '20'], check=True)
print("ffmpeg pack -> info -> all decoders -> shared LVGL assets scene/BMP integration PASS")
