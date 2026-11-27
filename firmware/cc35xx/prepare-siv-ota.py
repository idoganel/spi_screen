"""Apply the demo's segmented CMAC adaptation to a product build input."""

from pathlib import Path
import sys

firmware = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(firmware / 'siv_demo'), str(firmware.parent / 'tools')]
from prepare_build import cmac, fwu
from fw_build_files import write_if_changed


def main():
    sdk, out = map(Path, sys.argv[1:3])
    source = sdk / 'ti/drivers/aescmac/AESCMACXXF3.c'
    out.mkdir(parents=True, exist_ok=True)
    write_if_changed(out / source.name, cmac(source.read_text(encoding='utf-8')).encode('utf-8'))
    if sys.argv[3:] == ['--install']:
        source = sdk / 'ti/utils/FWU/psa_fwu.c'
        write_if_changed(out / source.name, fwu(source.read_text(encoding='utf-8')).encode('utf-8'))


if __name__ == '__main__':
    main()
