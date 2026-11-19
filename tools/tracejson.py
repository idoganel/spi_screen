"""Convert a SYS TRACE dump to self-contained Chrome/Perfetto trace JSON."""
import argparse
import json
from pathlib import Path
import re

NAMES = ('refresh', 'render', 'flush', 'wait', 'dma')


def convert(text):
    events, stacks = [], [[], [], []]
    previous, elapsed = None, 0
    for line in text.splitlines():
        match = re.fullmatch(r'TRACE tick=(\d+) tag=([0-4]) phase=([BE])', line.strip())
        if not match:
            continue
        tick, tag, phase = int(match[1]), int(match[2]), match[3]
        if previous is not None:
            elapsed += (tick - previous) & 0xffffffff
        previous = tick
        # Independent lanes retain overlapping refresh/render and asynchronous DMA.
        lane = 2 if tag == 4 else 0 if tag == 0 else 1
        if phase == 'B':
            stacks[lane].append((tag, elapsed))
        elif stacks[lane] and stacks[lane][-1][0] == tag:
            _, begin = stacks[lane].pop()
            events.append(dict(name=NAMES[tag], ph='X', pid=1, tid=lane,
                               ts=begin * 8, dur=(elapsed - begin) * 8))
    return {'traceEvents': events, 'displayTimeUnit': 'ms',
            'metadata': {'clock_hz': 125000, 'incomplete_edge_scopes': 'discarded'}}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dump', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(convert(args.dump.read_text(encoding='utf-8')), indent=2), encoding='utf-8')
