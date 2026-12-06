"""The clip list behind the dashboard's clip selector (one JSON file, see build/clips/clips.json)."""

from dataclasses import dataclass
import json
import re

from siv_push import checked_path

from .settings import ROOT, file_path


CLIP_ID = r'[a-zA-Z0-9_-]{1,25}'


@dataclass(frozen=True)
class Clip:
    name: str
    pack: str
    clip: str
    note: str = ''

    @property
    def available(self):
        return (ROOT / self.pack).is_file()


def parse(data):
    if not isinstance(data, dict) or set(data) - {'clips'} or not isinstance(data.get('clips'), list):
        raise ValueError('The clip list must be {"clips": [...]}.')
    clips, seen = [], set()
    for item in data['clips']:
        if (not isinstance(item, dict) or set(item) - {'name', 'pack', 'clip', 'note'}
                or not isinstance(item.get('name'), str) or not 1 <= len(item['name'].strip()) <= 60
                or not item['name'].isprintable() or not isinstance(item.get('note', ''), str)
                or not isinstance(item.get('clip'), str)
                or not re.fullmatch(CLIP_ID, item['clip'], re.ASCII)):
            raise ValueError('Each clip needs a name, a pack path and a clip ID of up to 25 letters, digits, _ or -.')
        file_path(item.get('pack'))
        if item['name'] in seen:
            raise ValueError(f'Clip name {item["name"]!r} is listed twice.')
        seen.add(item['name'])
        clips.append(Clip(**item))
    return tuple(clips)


def load(path):
    """Missing file means no selector; a broken one raises ValueError so the panel can say so."""
    path = checked_path(path)
    try:
        text = path.read_text(encoding='utf-8-sig')
    except FileNotFoundError:
        return ()
    try:
        return parse(json.loads(text))
    except json.JSONDecodeError as error:
        raise ValueError(f'The clip list is not valid JSON: {error}') from None
