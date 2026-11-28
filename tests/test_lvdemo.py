import re
import subprocess
import sys


def main():
    exe, scene = sys.argv[1:]
    # At 16 ms per step this reaches all slideshow tabs and a full benchmark cycle.
    result = subprocess.run(
        [exe, "--bench", "1200", "--scene", scene, "--format", "rgb565s", "--metrics", "1"],
        capture_output=True,
        text=True,
        timeout=40,
    )
    print(result.stdout, end="")
    print(result.stderr, end="", file=sys.stderr)
    result.check_returncode()
    stats = re.search(rf"LV STATS scene={scene} pool_used=(\d+) pool_free=(\d+) pool_high=(\d+)", result.stdout)
    assert stats, "Missing LVGL pool stats"
    used, free, high = map(int, stats.groups())
    assert free > 0 and 0 < used <= high < used + free, stats.group()
    # Budget: every demo must stay within half of the 64 KiB LVGL pool (the board also holds the fan UI).
    assert high <= 32768, f"{scene} pool high-water {high} exceeds the 32 KiB demo budget"
    rendered = re.search(rf"^scene={scene} .*\bbytes=(\d+)", result.stdout, re.MULTILINE)
    assert rendered and int(rendered[1]) > 240 * 240 * 2, "Scene did not keep refreshing"


if __name__ == "__main__":
    main()
