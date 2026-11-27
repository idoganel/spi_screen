"""D8 CTest: build the short demo packs and validate each through assetpack info and the sim decoder.

Skipped with a message when ffmpeg is missing. ffmpeg is found through DEMO_FFMPEG or PATH.
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument("--exe", required=True)
parser.add_argument("--sim", required=True)
parser.add_argument("--lz4", required=True)
parser.add_argument("--output", required=True)
args = parser.parse_args()
args.exe = str(Path(args.exe).resolve())
args.sim = str(Path(args.sim).resolve())
import os
ffmpeg = shutil.which(os.environ.get("DEMO_FFMPEG") or "ffmpeg")
if not ffmpeg:
    print("SKIP demo clips test: ffmpeg not found (set DEMO_FFMPEG; unit tests still run)")
    sys.exit(0)
output = Path(args.output)
output.mkdir(parents=True, exist_ok=True)
tool = Path(__file__).resolve().parents[1] / "tools" / "demo_clips.py"
subprocess.run([sys.executable, "-B", str(tool), "--short", "--out", str(output), "--exe", args.exe,
                "--sim", args.sim, "--ffmpeg", ffmpeg], check=True, stdout=subprocess.DEVNULL)

budget = 1310656
expected = {"fan_intro": ["fan_intro"], "fan_static": ["fan_static"],
            "fan_detail30": ["fan_detail30"], "fan_detail15": ["fan_detail15"],
            "demo_0p3mb": ["fan_static", "fan_intro"],
            "demo_0p7mb": ["fan_static", "fan_intro", "fan_detail15"],
            "demo_1p3mb": ["fan_static", "fan_intro", "fan_detail15"]}
for name, ids in expected.items():
    pack = output / f"{name}.bin"
    size = pack.stat().st_size
    if size > budget:
        raise RuntimeError(f"{name}: {size} B over budget")
    subprocess.run([args.lz4, str(pack)], check=True)
    # `info` opens the pack through asset_pack_open (whole-pack and entry CRCs, block tables).
    info = subprocess.run([args.exe, "info", str(pack)], check=True, capture_output=True, text=True).stdout
    if f"pack_bytes={size} " not in info:
        raise RuntimeError(f"{name}: info size mismatch")
    for entry in ids:
        if not re.search(rf"^{entry} type=1 240x240 ", info, re.M):
            raise RuntimeError(f"{name}: entry {entry} missing")
        # Decode every frame of every entry with the real decoder.
        subprocess.run([args.sim, "--pack", str(pack), "--bench-play", entry], check=True,
                       stdout=subprocess.DEVNULL)
print("demo clips -> packs -> asset_pack_open (info) -> decode PASS")
