"""Accept canonical major-zero TI image versions (also used by make)."""

import re
import sys


def valid_version(version):
    return bool(re.fullmatch(r'0(?:\.(?:0|[1-9][0-9]{0,9})){3}', version)) and all(
        int(value) <= limit for value, limit in zip(version.split('.')[1:], (255, 65535, 4294967295)))


if __name__ == '__main__':
    if len(sys.argv) != 2 or not valid_version(sys.argv[1]):
        sys.exit('Expected a major-zero TI image version')
    print(sys.argv[1])
