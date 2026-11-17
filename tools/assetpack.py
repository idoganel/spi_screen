"""Offline ffmpeg front end. All temporary files live beside the output pack."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def executable(explicit):
    if explicit:
        return str(Path(explicit).resolve())
    for config in ("Release", "Debug"):
        candidate = ROOT / "build" / "host" / config / "assetpack.exe"
        if candidate.is_file():
            return str(candidate)
    raise ValueError("Build assetpack.exe first, or supply --exe")


def encode(exe, ffmpeg, output, entries):
    output = Path(output).resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="assetpack-", dir=output.parent) as temp:
        pack = Path(temp) / "pack.bin"
        for index, entry in enumerate(entries):
            kind, name, source, opts, lavfi = entry
            size = 240 if kind == "video" else opts.size
            seconds = opts.seconds if opts.seconds is not None else (5 if kind == "video" else 1.5)
            if kind == "video" and (opts.alpha or seconds > 5 or opts.fps > 30):
                raise ValueError("VIDEO: no alpha, at most 5 seconds and 30 fps")
            cmd = [ffmpeg, "-v", "error", "-nostdin", "-threads", "1"]
            if lavfi:
                cmd += ["-f", "lavfi"]
            cmd += ["-i", source, "-an", "-vf",
                    f"fps={opts.fps},scale={size}:{size}:force_original_aspect_ratio=increase,"
                    f"crop={size}:{size}", "-t", str(seconds)]
            if kind == "image":
                cmd += ["-frames:v", "1"]
            cmd += ["-threads", "1", "-pix_fmt", "rgba" if opts.alpha else "rgb24",
                    "-f", "rawvideo", "pipe:1"]
            converter = [exe, "add", str(pack), "--id", name, "--type", kind,
                         "--width", str(size), "--height", str(size), "--fps", str(opts.fps),
                         "--dither", str(opts.dither), "--accel", str(opts.accel), "--version", str(opts.version)]
            if opts.alpha:
                converter += ["--rgba", "--alpha"]
            if index:
                converter += ["--append"]
            process = subprocess.Popen(cmd, stdout=subprocess.PIPE)
            try:
                result = subprocess.run(converter, stdin=process.stdout, check=False)
                process.stdout.close()
                ffmpeg_result = process.wait()
                if result.returncode or ffmpeg_result:
                    raise ValueError(f"Conversion failed for {name}")
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait()
        os.replace(pack, output)
    subprocess.run([exe, "info", str(output)], check=True)


def entry_parser():
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--seconds", type=float)
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--size", type=int, default=96)
    parser.add_argument("--alpha", action="store_true")
    parser.add_argument("--dither", type=int, choices=(0, 1), default=0)
    parser.add_argument("--accel", type=int, default=1)
    parser.add_argument("--version", type=int, default=1)
    return parser


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=
        "build pack.bin --video intro clip.mp4 --seconds 5 --fps 30 "
        "--anim spinner spin.gif --size 96 --alpha (options apply to preceding entry)")
    parser.add_argument("command", choices=("build", "testpack"))
    parser.add_argument("output")
    parser.add_argument("--exe")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--short", action="store_true", help="testpack: 0.2 s per clip")
    args, remaining = parser.parse_known_args()
    ffmpeg = shutil.which(args.ffmpeg)
    if not ffmpeg:
        raise ValueError("ffmpeg not found")
    exe = executable(args.exe)
    ep = entry_parser()
    entries = []
    if args.command == "build":
        while remaining:
            key = remaining.pop(0)
            if key not in ("--video", "--anim", "--image") or len(remaining) < 2:
                raise ValueError("Expected --video|--anim|--image ID INPUT followed by entry options")
            name, source = remaining[:2]
            remaining = remaining[2:]
            end = next((i for i, item in enumerate(remaining)
                        if item in ("--video", "--anim", "--image")), len(remaining))
            opts = ep.parse_args(remaining[:end])
            remaining = remaining[end:]
            entries.append((key[2:], name, source, opts, False))
    else:
        options = ep.parse_args(remaining)
        duration = 0.2 if args.short else 5
        icon_duration = 0.2 if args.short else 1.5
        sources = [
            ("video", "v_motion", f"testsrc2=size=240x240:rate=30:duration={duration}", False),
            ("video", "v_sparse", f"color=c=0x101820:s=240x240:r=30:d={duration}[bg];"
             f"color=c=orange:s=24x24:r=30:d={duration}[fg];"
             "[bg][fg]overlay=x='mod(t*60,216)':y=100:shortest=1", False),
            ("anim", "a_icon", f"nullsrc=s=96x96:r=30:d={icon_duration},format=rgba,"
             "geq=r=40:g=180:b=240:a='if(lt(pow(X-48,2)+pow(Y-48,2),1600)*"
             "gt(cos(atan2(Y-48,X-48)-T*2*PI),0),200,0)'", True),
            ("image", "i_logo", "smptebars=size=96x96:rate=30:duration=0.04", False),
        ]
        for kind, name, source, alpha in sources:
            opts = ep.parse_args([])
            opts.seconds = icon_duration if kind == "anim" else duration
            opts.alpha = alpha
            opts.dither = options.dither
            opts.accel = options.accel
            opts.version = options.version
            entries.append((kind, name, source, opts, True))
    if not entries:
        raise ValueError("At least one entry is required")
    for _, _, _, opts, _ in entries:
        if not 1 <= opts.size <= 240 or not 1 <= opts.fps <= 120 or (opts.seconds is not None and opts.seconds <= 0):
            raise ValueError("Invalid dimensions, fps or duration")
    encode(exe, ffmpeg, args.output, entries)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"assetpack: {error}", file=sys.stderr)
        sys.exit(1)
