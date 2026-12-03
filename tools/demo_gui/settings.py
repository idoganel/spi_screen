"""Validated, credential-free settings for the presentation panel."""

from dataclasses import asdict, dataclass, field
import json
from pathlib import Path
import re

from serial_config import LEGACY_BAUD, MAX_BAUD, console_baud
from siv_push import checked_path


ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PATH = ROOT / 'build/demo_gui.json'


@dataclass(frozen=True)
class Update:
    name: str
    path: str
    tampered: bool = False


@dataclass(frozen=True)
class Settings:
    port: str = 'COM17'
    credentials: str = 'build/wifi-tira.json'
    pack: str = 'build/demo-real-av.bin'
    clip: str = 'v_real'
    loops: int = 6
    updates: tuple = (Update('update 0.2', 'build/o1b2-2.siv'),
                      Update('tampered', 'build/o1b2-3-bad.siv', True))
    rate: int = 250
    baud: int = field(default_factory=console_baud)
    source: str = 'psram'
    flash_clip: str = 'v_new'
    # CSV session logs (the Record button). Relative to the repository root, like the other paths.
    log_dir: str = 'build/logs'

    @property
    def highlight_update(self):
        return next(item for item in self.updates if not item.tampered)


def file_path(value):
    if not isinstance(value, str) or not value.strip() or '\0' in value:
        raise ValueError('Enter a file path.')
    return checked_path(ROOT / value)


def validate(data):
    if not isinstance(data, dict):
        raise ValueError('Settings must be a JSON object.')
    defaults = asdict(Settings(baud=data['baud']) if 'baud' in data else Settings())
    if data.keys() - defaults.keys():
        raise ValueError('Settings contain an unknown field.')
    values = defaults | data
    for key, pattern in (('port', r'COM[1-9]\d*'), ('clip', r'[a-zA-Z0-9_-]{1,25}'),
                         ('flash_clip', r'[a-zA-Z0-9_-]{1,25}')):
        if not isinstance(values[key], str) or not re.fullmatch(pattern, values[key], re.ASCII | re.IGNORECASE):
            raise ValueError(f'Invalid {key}.')
    if values['source'] not in ('psram', 'flash'):
        raise ValueError('Source must be psram or flash.')
    for key, limit, start in (('loops', 1000, 1), ('rate', 0xffffffff, 0),
                              ('baud', MAX_BAUD, LEGACY_BAUD)):
        if type(values[key]) is not int or not start <= values[key] <= limit:
            raise ValueError(f'{key.capitalize()} must be between {start} and {limit}.')
    for key in ('credentials', 'pack', 'log_dir'):
        file_path(values[key])
    updates = []
    if not isinstance(values['updates'], (list, tuple)):
        raise ValueError('Updates must be a list.')
    for item in values['updates']:
        if (not isinstance(item, dict) or set(item) - {'name', 'path', 'tampered'}
                or not isinstance(item.get('name'), str)
                or not 1 <= len(item['name'].strip()) <= 60
                or not item['name'].isprintable()
                or type(item.get('tampered', False)) is not bool):
            raise ValueError('Each update needs a friendly name, path and tampered flag.')
        file_path(item.get('path'))
        updates.append(Update(**item))
    if not any(not item.tampered for item in updates):
        raise ValueError('Configure at least one untampered update for the highlights.')
    return Settings(**(values | {'updates': tuple(updates), 'port': values['port'].upper()}))


def save(path, settings):
    path = checked_path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    scratch = checked_path(path.with_suffix(path.suffix + '.tmp'))
    scratch.write_text(json.dumps(asdict(settings), indent=2) + '\n', encoding='utf-8')
    scratch.replace(path)


def load(path):
    path = checked_path(path)
    try:
        return validate(json.loads(path.read_text(encoding='utf-8-sig')))
    except FileNotFoundError:
        settings = Settings()
        save(path, settings)
        return settings
