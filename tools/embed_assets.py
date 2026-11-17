"""Generate a TI clang .incbin stub; never expand a binary pack into C source."""
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
pack = Path(sys.argv[1])
pack = (pack if pack.is_absolute() else root / pack).resolve()
output = Path(sys.argv[2]).resolve()
if not output.is_relative_to(root / 'build'):
    raise SystemExit('Assembly output must stay under this worktree/build')
if not pack.is_file():
    raise SystemExit(f'Missing ASSET_PACK={pack}; run scripts/check.ps1 then scripts/build-fw.ps1')
if 'secrets' in (part.lower() for part in pack.parts):
    raise SystemExit('ASSET_PACK cannot use a secrets directory')
if not 32 <= pack.stat().st_size <= 3117056:
    raise SystemExit('ASSET_PACK cannot fit the application slot')
if any(c in pack.as_posix() for c in ('"', '\n', '\r')):
    raise SystemExit('Invalid ASSET_PACK path')
output.write_text('.section .asset_flash,"a",%progbits\n.balign 32\n'
                  '.global asset_flash_begin\n.global asset_flash_end\n'
                  f'asset_flash_begin:\n.incbin "{pack.as_posix()}"\nasset_flash_end:\n')
print(f'Embedded flash pack: {pack.stat().st_size} bytes (.incbin, aligned 32)')
