"""Normalize prebuilt image paths emitted by TI's repo-root make invocation."""

import json
import sys
from pathlib import Path
from fw_build_files import write_if_changed

COMPONENTS = 'programming_debug_and_ota_signed_components'


def image_paths(node, root=None):
    for key, value in node.items():
        if isinstance(value, dict):
            image_paths(value, root)
        elif isinstance(value, str) and value:
            path = Path(value)
            if root is None:
                if not path.is_absolute() or not path.is_file():
                    raise ValueError(f'{key} must name an existing absolute image path')
            else:
                node[key] = str((root / path).resolve(strict=True))


def normalize(path):
    settings = json.loads(path.read_text())
    image_paths(settings[COMPONENTS], Path.cwd())
    image_paths(settings[COMPONENTS])
    write_if_changed(path, (json.dumps(settings, indent=2) + '\n').encode('utf-8'))


if __name__ == '__main__':
    normalize(Path(sys.argv[1]))
