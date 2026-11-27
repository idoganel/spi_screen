"""Offline ffmpeg front end. All temporary files live beside the output pack."""
import argparse
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import struct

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
            # X2: the 5 s cap is gone; the format allows 18,000 frames (10 min at 30 fps) and the
            # source the pack is loaded into decides what fits.
            if kind == "video" and (opts.alpha or opts.fps > 30 or math.ceil(seconds * opts.fps) > 18000):
                raise ValueError("VIDEO: no alpha, at most 30 fps and 18,000 frames")
            cmd = [ffmpeg, "-v", "error", "-nostdin", "-threads", "1"]
            if lavfi:
                cmd += ["-f", "lavfi"]
            elif opts.start:
                cmd += ["-ss", str(opts.start)]
            filters = [f"fps={opts.fps}", f"scale={size}:{size}:force_original_aspect_ratio=increase"]
            crop = f"crop={size}:{size}"
            if opts.crop_x is not None:
                if not 0 <= opts.crop_x <= 1:
                    raise ValueError("--crop-x must be between 0 and 1")
                crop += f":x=(iw-ow)*{opts.crop_x}"
            filters.append(crop)
            if opts.denoise is not None:
                if not re.fullmatch(r"(?:\d+(?:\.\d*)?|\.\d+)(?::(?:\d+(?:\.\d*)?|\.\d+)){0,3}", opts.denoise):
                    raise ValueError("--denoise takes one to four nonnegative hqdn3d strengths")
                filters.append(f"hqdn3d={opts.denoise}")
            if opts.bits is not None:
                step = 1 << (8 - opts.bits)
                expression = f"'min(255,floor((val+{step // 2})/{step})*{step})'"
                filters += ["format=rgba" if opts.alpha else "format=rgb24",
                            "lutrgb=" + ":".join(f"{channel}={expression}" for channel in "rgb")]
            cmd += ["-i", source, "-an", "-vf", ",".join(filters), "-t", str(seconds)]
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
            if kind == "video" and not opts.no_audio:
                with pack.open("rb") as packed:
                    header = packed.read(32)
                    count = struct.unpack_from("<I", header, 16)[0]
                    packed.seek(32 + (count - 1) * 80)
                    manifest = packed.read(80)
                frames = struct.unpack_from("<I", manifest, 44)[0]
                samples = frames * opts.audio_rate // opts.fps
                audio_source = getattr(opts, "audio_source", None)
                audio_cmd = [ffmpeg, "-v", "error", "-nostdin", "-threads", "1"]
                if audio_source:
                    audio_cmd += ["-f", "lavfi", "-i", audio_source]
                elif lavfi:
                    continue  # Existing video-only fixtures have no audio stream.
                else:
                    if opts.start:
                        audio_cmd += ["-ss", str(opts.start)]
                    audio_cmd += ["-i", source]
                audio_cmd += ["-map", "0:a:0", "-vn", "-ar", str(opts.audio_rate),
                              "-ac", str(opts.audio_channels), "-af", f"aresample={opts.audio_rate},apad,atrim=end_sample={samples}",
                              "-f", "s16le", "pipe:1"]
                result = subprocess.run(audio_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                if result.returncode:
                    if not audio_source and b"matches no streams" in result.stderr:
                        continue
                    raise ValueError(f"Audio extraction failed: {result.stderr.decode(errors='replace')}")
                expected = samples * opts.audio_channels * 2
                if len(result.stdout) != expected:
                    raise ValueError("Audio extraction length differs from video timeline")
                if len(name) > 25:
                    raise ValueError("Video IDs with audio are limited to 25 characters (_audio suffix)")
                subprocess.run([exe, "add", str(pack), "--append", "--id", name + "_audio",
                                "--type", "audio", "--width", str(opts.audio_rate),
                                "--height", str(opts.audio_channels), "--fps", str(opts.fps),
                                "--codec", opts.audio_codec, "--version", str(opts.version)],
                               input=result.stdout, check=True)
        os.replace(pack, output)
    subprocess.run([exe, "info", str(output)], check=True)


def entry_parser():
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--seconds", type=float)
    parser.add_argument("--start", type=float, default=0, help="seek into local inputs before encoding (seconds)")
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--size", type=int, default=96)
    parser.add_argument("--alpha", action="store_true")
    parser.add_argument("--dither", type=int, choices=(0, 1), default=0)
    parser.add_argument("--denoise", help="hqdn3d strengths (luma/colour spatial and temporal)")
    parser.add_argument("--bits", type=int, choices=(4, 5, 6), help="round each RGB channel before RGB565 conversion")
    parser.add_argument("--crop-x", type=float, help="horizontal position for wide inputs, from 0 (left) to 1 (right)")
    parser.add_argument("--accel", type=int, default=1)
    parser.add_argument("--version", type=int, default=1)
    parser.add_argument("--audio-rate", type=int, choices=(22050, 44100), default=44100)
    parser.add_argument("--audio-channels", type=int, choices=(1, 2), default=2)
    parser.add_argument("--audio-codec", choices=("pcm", "adpcm"), default="pcm")
    parser.add_argument("--no-audio", action="store_true")
    return parser


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=
        "build pack.bin --video intro clip.mp4 --start 10 --seconds 5 --fps 30 "
        "--anim spinner spin.gif --size 96 --alpha (options apply to preceding entry)")
    parser.add_argument("command", choices=("build", "testpack"))
    parser.add_argument("output")
    parser.add_argument("--exe")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--short", action="store_true", help="testpack: 0.2 s per clip")
    parser.add_argument("--av", action="store_true", help="testpack: flash/click and motion/tone A/V fixtures")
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
        if args.av:
            entries = []
            for cheap in (False, True):
                for motion in (False, True):
                    opts = ep.parse_args([])
                    opts.seconds = duration
                    opts.audio_rate = 22050 if cheap else options.audio_rate
                    opts.audio_channels = 1 if cheap else options.audio_channels
                    opts.audio_codec = "adpcm" if cheap else options.audio_codec
                    name = ("av_motion" if motion else "av_sync") + ("_cheap" if cheap else "")
                    source = (f"testsrc2=size=240x240:rate=30:duration={duration}" if motion else
                              f"color=black:s=240x240:r=30:d={duration},drawbox=c=white:t=fill:enable='eq(mod(n,30),0)'")
                    opts.audio_source = (f"aevalsrc=0.15*sin(2*PI*(220*t+80*t*t))|0.15*sin(2*PI*(330*t+90*t*t)):s=44100:d={duration}" if motion else
                                         f"aevalsrc='if(lt(mod(t,1),0.02),0.5*sin(2*PI*1000*t),0)':s=44100:d={duration}")
                    entries.append(("video", name, source, opts, True))
    if not entries:
        raise ValueError("At least one entry is required")
    for _, _, _, opts, _ in entries:
        if (not 1 <= opts.size <= 240 or not 1 <= opts.fps <= 120
                or (opts.seconds is not None and (not math.isfinite(opts.seconds) or opts.seconds <= 0))
                or not math.isfinite(opts.start) or opts.start < 0):
            raise ValueError("Invalid dimensions, fps, start or duration")
    encode(exe, ffmpeg, args.output, entries)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"assetpack: {error}", file=sys.stderr)
        sys.exit(1)
