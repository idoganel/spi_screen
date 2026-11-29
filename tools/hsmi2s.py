"""Run the I2S/HSM suite over the board console and preserve the transcript."""

import argparse
from pathlib import Path
import re
import time

from serial_config import add_baud_option


CASES = (
    ("NONE", 1024, 0), ("CPU", 1024, 0), ("CMAC", 1024, 0), ("CTR", 1024, 0),
    ("SHA", 1024, 0), ("RNG", 1024, 0), ("MIX", 1024, 0), ("MIX", 64, 0),
    ("MIX", 4096, 0), ("CPU", 1024, 1), ("MIX", 1024, 1),
)
VERDICTS = ("CLEAN", "HSM_ONLY_FAULT", "LOAD_FAULT", "HSM_FAULT")
RECORD = re.compile(rb"(?:^|> )HSMI2S (START|CASE|END|REFUSED)(?: |$)(.*)")
TABLE = (
    ("Load", "load"), ("Bytes", "bytes"), ("LCD", "lcd"), ("Ops", "hsm_ops"),
    ("Tokens", "tokens"), ("Samples", "samples"), ("Expected", "expected"),
    ("Underruns", "underruns"), ("Idle%", "idle_pct"), ("Verdict", "verdict"),
)


def suite(transport, seconds, log, clock=time.monotonic):
    """Run exactly one suite using a serial-like read/write transport."""
    transport.write(f"\rHSMI2S SUITE {seconds}\r".encode("ascii"))
    deadline = clock() + 15
    started = False
    rows = []
    pending = b""
    while clock() < deadline:
        chunk = transport.read(512)
        if not chunk:
            continue
        log.write(chunk)
        log.flush()
        pending += chunk
        while b"\n" in pending:
            line, pending = pending.split(b"\n", 1)
            match = RECORD.search(line.rstrip(b"\r"))
            if not match:
                continue
            record = match[1]
            try:
                fields = dict(token.split("=", 1) for token in match[2].decode("ascii").split())
                if record == b"REFUSED":
                    raise ValueError(f"board refused suite ({fields.get('reason', 'unknown')})")
                if record == b"START":
                    if started or fields.get("suite") != "1" or int(fields["cases"]) != len(CASES):
                        raise ValueError("unexpected start record")
                    started = True
                elif record == b"CASE":
                    index = len(rows)
                    case = fields["load"], int(fields["bytes"]), int(fields["lcd"])
                    if (not started or index >= len(CASES) or case != CASES[index]
                            or int(fields["index"]) != index + 1 or int(fields["seconds"]) != seconds):
                        raise ValueError("case missing or out of order")
                    for _, key in TABLE:
                        if key not in ("load", "verdict") and int(fields[key]) < 0:
                            raise ValueError(f"invalid {key}")
                    if fields["verdict"] not in VERDICTS:
                        raise ValueError("unknown case verdict")
                    rows.append(fields)
                else:
                    if not rows or len(rows) != int(fields["cases"]):
                        raise ValueError("ending case count differs from transcript")
                    if fields["reset_needed"] not in ("0", "1") or fields["stopped"] not in ("0", "1"):
                        raise ValueError("invalid reset or stop flag")
                    worst = max((row["verdict"] for row in rows), key=VERDICTS.index)
                    if fields["verdict"] != worst:
                        raise ValueError("ending verdict differs from case verdicts")
                    if len(rows) != len(CASES) and fields["reset_needed"] != "1" and fields["stopped"] != "1":
                        raise ValueError("suite ended early without a stop or reset indication")
                    return rows, fields
            except (KeyError, ValueError) as exc:
                raise RuntimeError(f"invalid HSMI2S transcript ({exc})") from exc
            deadline = clock() + seconds + 15
        if len(pending) > 4096:
            raise RuntimeError("oversized unterminated console line")
    raise RuntimeError(f"console timed out after {len(rows)} case(s)")


def print_result(rows, end):
    table = [[heading for heading, _ in TABLE]]
    table += [[row[key] for _, key in TABLE] for row in rows]
    widths = [max(map(len, column)) for column in zip(*table)]
    for row in table:
        print("  ".join(value.ljust(width) for value, width in zip(row, widths)).rstrip())
    print(f"{end['verdict']}  {len(rows)}/{len(CASES)} cases")
    if end["reset_needed"] == "1":
        print("RESET needed")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="board console serial port, e.g. COM17")
    add_baud_option(parser)
    parser.add_argument("--seconds", type=int, default=60, help="1..600 seconds per case (default 60)")
    parser.add_argument("--out", type=Path, default=Path("hsmi2s.log"), help="raw transcript path")
    args = parser.parse_args(argv)
    if not args.port.strip() or not 1 <= args.seconds <= 600:
        parser.error("supply a port and 1..600 seconds per case")
    try:
        import serial

        with args.out.open("wb") as log, serial.Serial(args.port, args.baud, timeout=0.25, write_timeout=2) as port:
            rows, end = suite(port, args.seconds, log)
    except (ImportError, OSError, RuntimeError) as exc:
        parser.exit(2, f"HSMI2S error ({exc})\n")
    print_result(rows, end)
    print(f"Raw log saved to {args.out}")
    if end["stopped"] == "1":
        return 2
    return int(end["verdict"] != "CLEAN" or end["reset_needed"] == "1")


if __name__ == "__main__":
    raise SystemExit(main())
