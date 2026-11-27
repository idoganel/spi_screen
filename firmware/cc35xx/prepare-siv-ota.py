"""Apply the demo's segmented CMAC adaptation to a product build input."""

from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'siv_demo'))
from prepare_build import cmac, fwu


def main():
    sdk, out = map(Path, sys.argv[1:3])
    source = sdk / 'ti/drivers/aescmac/AESCMACXXF3.c'
    out.mkdir(parents=True, exist_ok=True)
    (out / source.name).write_text(cmac(source.read_text(encoding='utf-8')), encoding='utf-8')
    if sys.argv[3:] == ['--install']:
        source = sdk / 'ti/utils/FWU/psa_fwu.c'
        (out / source.name).write_text(fwu(source.read_text(encoding='utf-8')), encoding='utf-8')


if __name__ == '__main__':
    main()
