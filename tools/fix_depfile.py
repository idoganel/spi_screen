"""Normalise a compiler-written dependency file so GNU Make can read it.

tiarmclang -MMD writes Windows backslash paths ("platform\\cc35xx\\fan.c"). GNU Make treats
those as literal filenames and stops with "No rule to make target". This rewrites every
backslash that is part of a path to a forward slash and keeps the line-continuation
backslash at the end of a line. Usage: fix_depfile.py FILE.d
"""
import re
import sys


def fix(text):
    out = []
    for line in text.splitlines():
        stripped = line.rstrip()
        continued = stripped.endswith("\\")
        body = stripped[:-1].rstrip() if continued else stripped
        body = re.sub(r"\\(?=[A-Za-z0-9_.\-])", "/", body)
        out.append(body + (" \\" if continued else ""))
    return "\n".join(out) + "\n"


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: fix_depfile.py FILE.d")
    with open(sys.argv[1], "r", encoding="utf-8") as handle:
        text = handle.read()
    with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as handle:
        handle.write(fix(text))


if __name__ == "__main__":
    main()
