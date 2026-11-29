"""Insert sector-boundary hooks into a build-local copy of SDK XMEM."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from fw_build_files import write_if_changed


def main():
    original, generated = map(Path, sys.argv[1:])
    source = original.read_text(encoding="utf-8")
    include = "#include <ti/drivers/xmem/flash/FlashWFF3.h>"
    sector = """        status = (uint32_t)FlashSectorErase(startAddrPhy, object->deviceNum);

        HwiP_restore(key);"""
    if source.count(include) != 1 or source.count(sector) != 1:
        raise SystemExit("FE1: review changes to the SDK XMEM sector erase before rebuilding")
    source = source.replace(include, include + '\n#include "audio_erase.h"')
    source = source.replace(sector, """#if CC35_ERASE_AUDIO == 2
        status = (uint32_t)audio_erase_sector(startAddrPhy, object->deviceNum);
#else
        status = (uint32_t)FlashSectorErase(startAddrPhy, object->deviceNum);
#endif

        HwiP_restore(key);
        audio_i2s_sector_restored();""")
    generated.parent.mkdir(parents=True, exist_ok=True)
    write_if_changed(generated, source.encode("utf-8"))


if __name__ == "__main__":
    main()
