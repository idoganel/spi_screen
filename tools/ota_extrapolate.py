"""Fit B3 verify timings by rate cap and project larger OTA images."""

import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
from statistics import mean
import sys

from siv_push import checked_path


DEFAULT_INSTALL = {'erase_s': 9.77, 'slot_bytes': 1_556_480, 'data_kb_s': 270,
                   'source': 'docs/board-day1-results.md, O1b2 lite variant B, uncapped with tone'}
TARGETS = (6_700_000, 11_000_000, 12_000_000)
PHASES = {'verify_total': 'ms_total', 'receive': 'ms_recv', 'crypto': 'ms_crypto'}


def fit(points):
    """Least squares over per-size means. Return fixed seconds and seconds/MB."""
    if len({size for size, _ in points}) < 2:
        raise ValueError('need at least two distinct successful payload sizes per cap')
    scaled = [(size / 1_000_000, seconds) for size, seconds in points]
    center_x, center_y = mean(x for x, _ in scaled), mean(y for _, y in scaled)
    slope = sum((x - center_x) * (y - center_y) for x, y in scaled) / sum(
        (x - center_x) ** 2 for x, _ in scaled)
    return center_y - slope * center_x, slope


def model(summaries, install):
    if not all(type(install[key]) in (int, float) and math.isfinite(install[key]) and install[key] > 0
               for key in ('erase_s', 'slot_bytes', 'data_kb_s')):
        raise ValueError('install erase_s, slot_bytes and data_kb_s must be positive')
    caps = defaultdict(lambda: defaultdict(list))
    for summary in summaries:
        for run in summary['runs']:
            if run['scenario'] == 'B3':
                caps[run['cap_kb_s']][run['container']['bytes']].extend(
                    t for t in run['metrics']['ota'] if t['ok'])
    if not caps:
        raise ValueError('no B3 results')
    estimates = []
    models = {}
    for cap, sizes in sorted(caps.items()):
        fits = {}
        for phase, field in PHASES.items():
            points = [(size, mean(t[field] for t in records) / 1000)
                      for size, records in sorted(sizes.items()) if records]
            try:
                fits[phase] = fit(points)
            except ValueError as error:
                raise ValueError(f'cap {cap}: {error}') from error
        models[cap] = fits
        for target in TARGETS:
            verify = {phase: fixed + slope * target / 1_000_000
                      for phase, (fixed, slope) in fits.items()}
            # Preserve roughly the reference slot's free space. The proposed
            # 6.7 MB slot is used as a lower bound for all hypothetical layouts.
            slot = max(TARGETS[0], target + install['slot_bytes'] - 1_331_832)
            erase = install['erase_s'] * slot / install['slot_bytes']
            data = target / (1000 * min(cap or math.inf, install['data_kb_s']))
            estimates.append({'cap': cap, 'bytes': target, 'slot_bytes': slot, **verify,
                              'erase': erase, 'install_data': data, 'install_total': erase + data})
    return models, estimates


def report(models, estimates, install):
    lines = ['# OTA time vs image size', '',
             'B3 times use board-reported milliseconds from successful verifies. For each cap, average '
             'each payload size first, then fit time = fixed + size / rate by ordinary least squares. '
             'Receive includes cap waits. The verify total is fitted independently and already includes '
             'receive and crypto.', '',
             'The lite install reference gives one data rate and one full-slot erase time. The install '
             'model uses zero fixed cost for those two phases. Erase scales with the assumed slot size. '
             'Data uses the lower of the cap and the lite install data rate. This data phase already '
             'includes receive, crypto, and write, so the verify estimate is not added to it.', '',
             f'The install input comes from {install["source"]}. Erase {install["erase_s"]:.3f} s per '
             f'{install["slot_bytes"]:,} B slot, write-inclusive data {install["data_kb_s"]} KB/s.', '',
             'The projections assume a 16 MB flash layout, a minimum 6.7 MB slot, and constant Wi-Fi, '
             'HSM, erase-per-byte and write performance. For larger images the hypothetical slot '
             'grows to keep the lite reference slack. An 11 or 12 MB payload cannot fit in either '
             '6.7 MB A/B slot. Those rows require a different layout. Erase latency and sustained '
             'Wi-Fi rate can vary. The 4 MB board does not measure flash writes with live video.', '',
             '| Cap KB/s | Verify phase | Fixed s | s/MB |', '|---:|---|---:|---:|']
    for cap, fits in models.items():
        for phase, (fixed, slope) in fits.items():
            lines.append(f'| {cap} | {phase} | {fixed:.3f} | {slope:.3f} |')
    lines += ['', '| Result | Cap KB/s | Payload MB | Assumed slot MB | Verify total s | '
              'Receive s | Crypto s | Erase s | Install data s | Install total s |',
              '|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|']
    for e in estimates:
        lines.append(f'| Extrapolation | {e["cap"]} | {e["bytes"]/1e6:g} | {e["slot_bytes"]/1e6:.3f} | '
                     f'{e["verify_total"]:.2f} | {e["receive"]:.2f} | {e["crypto"]:.2f} | {e["erase"]:.2f} | '
                     f'{e["install_data"]:.2f} | {e["install_total"]:.2f} |')
    return '\n'.join(lines) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('summary', nargs='+', type=Path)
    parser.add_argument('--install-cost', type=Path,
                        help='JSON with source, erase_s, slot_bytes and write-inclusive data_kb_s')
    parser.add_argument('--out', required=True, type=Path, help='Markdown report path')
    args = parser.parse_args(argv)
    try:
        summaries = [json.loads(checked_path(p).read_text(encoding='utf-8')) for p in args.summary]
        install = {**DEFAULT_INSTALL, **json.loads(checked_path(args.install_cost).read_text(encoding='utf-8'))} \
            if args.install_cost else DEFAULT_INSTALL
        models, estimates = model(summaries, install)
        out = checked_path(args.out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(report(models, estimates, install), encoding='utf-8')
        print(f'OTA EXTRAPOLATION {out}')
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f'OTA EXTRAPOLATION ERROR {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
