"""Open the CC35xx presentation panel or replay a synthetic session."""

import argparse
from pathlib import Path

from demo_gui.replay import Replay
from demo_gui.settings import DEFAULT_PATH, load


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--settings', type=Path, default=DEFAULT_PATH)
    parser.add_argument('--replay', type=Path, metavar='LOG')
    args = parser.parse_args(argv)
    try:
        from PySide6.QtWidgets import QApplication
        from demo_gui.window import Window
    except ImportError:
        parser.exit(1, 'CC35xx demo requires PySide6.\n')
    try:
        settings = load(args.settings)
        replay = Replay(args.replay) if args.replay else None
    except (ValueError, OSError, KeyError) as error:
        parser.error(str(error))
    app = QApplication([])
    app.setApplicationName('CC35xx demo')
    window = Window(settings, args.settings, replay)
    # Presentation use: fill the screen; the layout scales from 1280x720 up.
    window.showMaximized()
    return app.exec()


if __name__ == '__main__':
    raise SystemExit(main())
