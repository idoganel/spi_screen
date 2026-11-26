"""Generate the D8 demo clips and asset packs from local ffmpeg lavfi sources (no downloads).

Clips (240x240):
  fan_intro   graphics-like fan animation (rotating blades, airflow rings, text), 30 FPS
  fan_detail  mandelbrot zoom, worst case for LZ4, 30 and 15 FPS variants
  fan_static  nearly static screen with one small moving element, best case

Packs go under build/demo/ (not committed). Every pack is refused when it exceeds the internal
store (1,310,656 B). A clip whose nominal duration does not fit is shortened to what fits and the
table says so. See docs/demo-assets.md.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
STORE_BUDGET = 1310656          # docs/assets.md P2: internal flash store, usable bytes
NOMINAL_SECONDS = 2.0
SIZE = 240
BG = "0x101b27"                  # fan screen background used by the UI
FONT = os.environ.get("DEMO_FONT", "C:/Windows/Fonts/arialbd.ttf")


class Refused(Exception):
    pass


def run(cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def find_exe(explicit):
    explicit = explicit or os.environ.get("ASSETPACK_EXE")
    if explicit:
        return str(Path(explicit).resolve())
    for sub in ("host-mingw", "host"):
        for config in ("", "Release", "Debug"):
            candidate = ROOT / "build" / sub / config / "assetpack.exe"
            if candidate.is_file():
                return str(candidate)
    raise Refused("assetpack.exe not found: build it (scripts/check.ps1 or scripts/check-mingw.ps1) "
                  "or pass --exe / set ASSETPACK_EXE")


def find_sim(explicit):
    explicit = explicit or os.environ.get("SPI_SIM_EXE")
    if explicit:
        return str(Path(explicit).resolve())
    for sub in ("host", "host-mingw"):
        for config in ("Release", "Debug", ""):
            candidate = ROOT / "build" / sub / config / "spi_sim.exe"
            if candidate.is_file():
                return str(candidate)
    return None


def find_ffmpeg(explicit):
    explicit = explicit or os.environ.get("DEMO_FFMPEG")
    found = shutil.which(explicit or "ffmpeg")
    if not found:
        raise Refused("ffmpeg not found: pass --ffmpeg PATH or set DEMO_FFMPEG")
    return found


# --- lavfi graphs -------------------------------------------------------------------------

def intro_graph(seconds):
    """Rotating three-blade fan, expanding airflow rings, progress bar, text.

    Flat colours and hard edges (no gradients, no anti-aliasing in the geq part) keep LZ4 happy;
    the motion is a rotation of a large disc, so many bands change every frame.
    """
    rad = "hypot(X-119.5,Y-119.5)"
    # Positive angle (fmod keeps the sign): shift by whole turns so it never goes negative.
    ang = "(atan2(Y-119.5,X-119.5)+PI+62.832-T*9.4248+hypot(X-119.5,Y-119.5)*0.008)"
    hub = f"lt({rad},16)"
    hub_dot = f"lt({rad},6)"
    blade = f"lt({rad},92)*lt(mod({ang},2.0944),0.9)"
    inner = "0"
    rim = f"between({rad},92,96)"
    ring_hi = f"gt({rad},100)*lt(mod({rad}-T*45,80),5)"
    ring_lo = "0"
    bar = "between(Y,224,230)*between(X,20,220)"
    bar_fill = f"between(X,20,20+200*T/{seconds})"

    def chan(bg, hubc, dotc, in_c, out_c, rimc, hi, lo, track, fill):
        return (f"if({bar},if({bar_fill},{fill},{track}),"
                f"if({hub},if({hub_dot},{dotc},{hubc}),"
                f"if({blade},if({inner},{in_c},{out_c}),"
                f"if({rim},{rimc},if({ring_hi},{hi},if({ring_lo},{lo},{bg}))))))")

    # (r, g, b) palettes
    r = chan(16, 235, 60, 232, 150, 90, 42, 24, 40, 42)
    g = chan(27, 240, 70, 238, 195, 105, 167, 74, 55, 167)
    b = chan(39, 244, 80, 242, 225, 120, 216, 99, 70, 216)
    graph = (f"nullsrc=s={SIZE}x{SIZE}:r=30:d={seconds},format=gbrp,"
             f"geq=r='{r}':g='{g}':b='{b}'")
    if Path(FONT).is_file():
        font = FONT.replace(":", "\\:")
        for text, y in (("AIRFLOW", 12), ("TURBO", 190)):
            graph += (f",drawtext=fontfile='{font}':text='{text}':fontsize=22:fontcolor=white:"
                      f"x=(w-text_w)/2:y={y}:box=1:boxcolor={BG}@1:boxborderw=4")
    return graph


def static_graph(seconds):
    """Dark screen, static title and track; one 12 px square bounces along the track."""
    graph = (f"color=c={BG}:s={SIZE}x{SIZE}:r=30:d={seconds},format=gbrp,"
             "drawbox=x=20:y=150:w=200:h=2:color=0x2c3e50:t=fill")
    if Path(FONT).is_file():
        font = FONT.replace(":", "\\:")
        graph += (f",drawtext=fontfile='{font}':text='STANDBY':fontsize=34:fontcolor=white:"
                  "x=(w-text_w)/2:y=70,"
                  f"drawtext=fontfile='{font}':text='FAN OFF':fontsize=18:fontcolor=0x7f9bb3:"
                  "x=(w-text_w)/2:y=112")
    graph += (f"[bg];color=c=0x2aa7d8:s=12x12:r=30:d={seconds},format=gbrp[dot];"
              "[bg][dot]overlay=x='20+188*abs(mod(t,2)-1)':y=145:format=gbrp:shortest=1")
    return graph


def source_args(clip, seconds):
    """ffmpeg input args for one clip's lossless source."""
    if clip == "fan_intro":
        return ["-f", "lavfi", "-i", intro_graph(seconds)]
    if clip == "fan_static":
        return ["-f", "lavfi", "-i", static_graph(seconds)]
    if clip == "fan_detail":
        return ["-f", "lavfi", "-i", f"mandelbrot=s=480x480:rate=30", "-t", str(seconds)]
    raise ValueError(clip)


# --- build --------------------------------------------------------------------------------

class Tool:
    def __init__(self, args):
        self.ffmpeg = find_ffmpeg(args.ffmpeg)
        self.exe = find_exe(args.exe)
        self.sim = find_sim(args.sim)
        self.out = Path(args.out).resolve()
        self.src = self.out / "src"
        self.budget = args.budget
        self.nominal = args.seconds
        self.out.mkdir(parents=True, exist_ok=True)
        self.src.mkdir(parents=True, exist_ok=True)
        self.sources = {}

    def source(self, clip, seconds=None):
        """Render (once) a lossless ffv1 source for the clip, return its path."""
        seconds = seconds or self.nominal
        path = self.src / f"{clip}_{seconds:g}s.mkv"
        if not path.is_file():
            run([self.ffmpeg, "-v", "error", "-nostdin", "-y", *source_args(clip, seconds),
                 "-an", "-pix_fmt", "gbrp", "-c:v", "ffv1", "-t", str(seconds), path])
        return path

    def build(self, pack, entries):
        """entries: list of (id, clip, seconds, fps). Returns the pack path (unchecked size)."""
        pack = Path(pack)
        cmd = [sys.executable, "-B", ROOT / "tools" / "assetpack.py", "build", pack,
               "--exe", self.exe, "--ffmpeg", self.ffmpeg]
        for name, clip, seconds, fps in entries:
            cmd += ["--video", name, self.source(clip), "--seconds", f"{seconds:g}",
                    "--fps", str(fps), "--dither", "0", "--no-audio"]
        run(cmd, stdout=subprocess.DEVNULL)
        return pack

    def info(self, pack):
        text = subprocess.run([self.exe, "info", str(pack)], check=True,
                              capture_output=True, text=True).stdout
        rows = []
        for line in text.splitlines()[1:]:
            m = re.match(r"(\S+) type=\d+ \d+x\d+ frames=(\d+) fps=([\d.]+) .*?raw_bytes=(\d+) "
                         r"packed_bytes=(\d+) packed/raw=([\d.]+) skip_pct=([\d.]+) largest_frame=(\d+)",
                         line)
            if not m:
                raise Refused(f"cannot parse info line: {line}")
            rows.append(dict(id=m[1], frames=int(m[2]), fps=float(m[3]), raw=int(m[4]),
                             packed=int(m[5]), ratio=float(m[6]), skip=float(m[7]),
                             largest=int(m[8])))
        return int(re.match(r"pack_bytes=(\d+)", text)[1]), rows

    def bench(self, pack, name):
        if not self.sim:
            return None
        r = subprocess.run([self.sim, "--pack", str(pack), "--bench-play", name],
                           capture_output=True, text=True)
        m = re.search(r"decode_us min=([\d.]+) avg=([\d.]+) max=([\d.]+)", r.stdout)
        return (float(m[1]), float(m[2]), float(m[3])) if r.returncode == 0 and m else None

    def check_budget(self, pack, label):
        size = pack.stat().st_size
        if size > self.budget:
            raise Refused(f"{label}: {size:,} B exceeds the store budget of {self.budget:,} B "
                          f"(internal store, docs/assets.md P2); over by {size - self.budget:,} B")
        return size

    def fit_pack(self, pack, entries, flex, target, label):
        """Resize entry `flex` (whole frames) until the pack is in [0.93 target, target]."""
        entries = [list(e) for e in entries]
        fps = entries[flex][3]
        frames = max(1, round(entries[flex][2] * fps))
        for _ in range(8):
            entries[flex][2] = frames / fps
            self.build(pack, [tuple(e) for e in entries])
            size = Path(pack).stat().st_size
            if 0.93 * target <= size <= target:
                return [tuple(e) for e in entries]
            mine = self.entry_bytes(pack, flex)
            per_frame = mine / frames
            want = (target * 0.97 - (size - mine)) / per_frame
            new = max(1, int(want))
            if new == frames:
                new = frames - 1 if size > target else frames + 1
            if new < 1:
                break
            frames = new
        raise Refused(f"{label}: could not fit {target:,} B")

    def entry_bytes(self, pack, index):
        return self.info(pack)[1][index]["packed"]


def write_table(tool, packs, path):
    """packs: list of (label, pack path, note). Writes markdown, returns text."""
    head = ("| Pack / entry | Pack bytes | Frames | FPS | Seconds | Packed/raw | SKIP % | "
            "Bytes/frame avg | Bytes/frame max | Host decode us avg (max) | Seconds per MB of store | Note |\n"
            "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|")
    lines = [head]
    for label, pack, note in packs:
        size, rows = tool.info(pack)
        for row in rows:
            blocks = row["frames"] * 8 * 12
            avg = (row["packed"] - blocks) / row["frames"] if row["frames"] else 0
            seconds = row["frames"] / row["fps"]
            bench = tool.bench(pack, row["id"])
            decode = f"{bench[1]:.0f} ({bench[2]:.0f})" if bench else "pending (no spi_sim)"
            lines.append(f"| {label}:{row['id']} | {size:,} | {row['frames']} | {row['fps']:g} | "
                         f"{seconds:.2f} | {row['ratio']:.4f} | {row['skip']:.1f} | {avg:,.0f} | "
                         f"{row['largest']:,} | {decode} | {seconds / (row['packed'] / 1e6):.2f} | {note} |")
    text = "\n".join(lines) + "\n"
    Path(path).write_text(text, encoding="utf-8")
    return text


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", default=str(ROOT / "build" / "demo"))
    p.add_argument("--exe", help="assetpack.exe (default: ASSETPACK_EXE or build/host*)")
    p.add_argument("--sim", help="spi_sim.exe for the host decode bench (default: SPI_SIM_EXE or build/host)")
    p.add_argument("--ffmpeg", help="ffmpeg executable (default: DEMO_FFMPEG or PATH)")
    p.add_argument("--budget", type=int, default=STORE_BUDGET, help="max bytes per pack")
    p.add_argument("--seconds", type=float, default=NOMINAL_SECONDS, help="nominal clip length")
    p.add_argument("--short", action="store_true",
                   help="test mode: 0.2 s clips, one pack per clip and three combined variants, no fitting")
    args = p.parse_args()
    if args.short:
        args.seconds = 0.2
    tool = Tool(args)
    packs = []
    notes = []
    s = args.seconds

    def keep(label, pack, note=""):
        tool.check_budget(Path(pack), label)
        packs.append((label, Path(pack), note))

    # One pack per clip. A clip that does not fit at its nominal length is shortened to fit.
    singles = [("fan_intro", "fan_intro", "fan_intro", 30),
               ("fan_static", "fan_static", "fan_static", 30),
               ("fan_detail30", "fan_detail", "fan_detail30", 30),
               ("fan_detail15", "fan_detail", "fan_detail15", 15)]
    measured = {}
    for pack_name, clip, entry, fps in singles:
        pack = tool.out / f"{pack_name}.bin"
        tool.build(pack, [(entry, clip, s, fps)])
        size = pack.stat().st_size
        note = ""
        if size > args.budget and not args.short:
            print(f"REFUSED {pack_name}: {s:g} s pack is {size:,} B > budget {args.budget:,} B; "
                  f"shortening", file=sys.stderr)
            full_seconds = s
            ((_, _, secs, _),) = tool.fit_pack(pack, [(entry, clip, s, fps)], 0, args.budget,
                                               pack_name)
            note = f"nominal {full_seconds:g} s = {size:,} B refused; shortened to {secs:g} s"
            notes.append(note)
            s_used = secs
        else:
            s_used = s
        measured[pack_name] = (s_used, pack.stat().st_size)
        keep(pack_name, pack, note)

    # Combined packs (OTA size variants). Each ends with one flexible clip that is lengthened or
    # shortened by whole frames to land near the target; no filler bytes.
    full = args.budget
    variants = [("demo_0p3mb", 300_000, [("fan_static", "fan_static", s, 30),
                                         ("fan_intro", "fan_intro", s, 30)], 1),
                ("demo_0p7mb", 700_000, [("fan_static", "fan_static", s, 30),
                                         ("fan_intro", "fan_intro", min(s, 1.0), 30),
                                         ("fan_detail15", "fan_detail", s, 15)], 2),
                ("demo_1p3mb", full, [("fan_static", "fan_static", s, 30),
                                      ("fan_intro", "fan_intro", s, 30),
                                      ("fan_detail15", "fan_detail", s, 15)], 2)]
    for name, target, entries, flex in variants:
        pack = tool.out / f"{name}.bin"
        if args.short:
            tool.build(pack, entries)
        else:
            tool.fit_pack(pack, entries, flex, target, name)
        keep(name, pack, "combined")
    text = write_table(tool, packs, tool.out / "demo-table.md")
    print(text)
    for n in notes:
        print("NOTE:", n)
    print(f"budget {args.budget:,} B; all {len(packs)} packs within budget")


if __name__ == "__main__":
    try:
        main()
    except (Refused, subprocess.CalledProcessError, OSError) as error:
        print(f"demo_clips: {error}", file=sys.stderr)
        sys.exit(1)
