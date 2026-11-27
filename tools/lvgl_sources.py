"""Local-only source manifest: no generated files in the vendored tree.

Paths are relative to the repo root (make runs there) so a root path with spaces never reaches make."""
from pathlib import Path
import sys
from fw_build_files import write_if_changed

root = Path(__file__).resolve().parents[1]
sources = sorted((root / 'third_party/lvgl/src').rglob('*.c'))
build = root / (sys.argv[1] if len(sys.argv) > 1 else 'build/fw')
target = build / 'lvgl_sources.mk'
write_if_changed(target, ('LVGL_SOURCES := ' + ' '.join('./' + p.relative_to(root).as_posix()
                                                       for p in sources) + '\n').encode('utf-8'))
objects = [build / ('lvgl_' + p.relative_to(root / 'third_party/lvgl/src')
           .with_suffix('.obj').as_posix().replace('/', '_')) for p in sources]
assert len(set(objects)) == len(objects), 'Flattened LVGL object-name collision'
write_if_changed(build / 'lvgl_link.cmd',
                 ('\n'.join('"' + p.relative_to(root).as_posix() + '"' for p in objects) + '\n').encode('utf-8'))
