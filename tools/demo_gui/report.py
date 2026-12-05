"""Rebuild a CC35xx workbook and HTML report from a recorded session folder."""

import argparse
from dataclasses import dataclass
from pathlib import Path
from tempfile import NamedTemporaryFile

from .analysis import load_report
from .report_html import render_html


@dataclass(frozen=True)
class ReportResult:
    folder: Path
    html: Path
    workbook: Path | None
    workbook_error: str = ''


def rebuild_command(folder):
    return f'py -3.14 -m tools.demo_gui.report "{folder}"'


def write_output(path, content):
    # Replace only after a complete write. A locked workbook stays intact and
    # the journal can rebuild it later. Scratch files stay in the session.
    scratch = None
    try:
        with NamedTemporaryFile(dir=path.parent, suffix='.tmp', delete=False) as file:
            scratch = Path(file.name)
            file.write(content)
        scratch.replace(path)
    finally:
        if scratch:
            scratch.unlink(missing_ok=True)


def build_report(folder):
    folder = Path(folder).resolve()
    data = load_report(folder)
    html = folder / 'report.html'
    write_output(html, render_html(data).encode('utf-8'))
    try:
        from .report_xlsx import render_xlsx
        workbook = folder / 'session.xlsx'
        write_output(workbook, render_xlsx(data))
    except (ImportError, OSError) as error:
        return ReportResult(folder, html, None, str(error))
    return ReportResult(folder, html, workbook)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    args = parser.parse_args(argv)
    try:
        result = build_report(args.folder)
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
    print(f'Saved {result.html}')
    if result.workbook:
        print(f'Saved {result.workbook}')
    else:
        print(f'Workbook unavailable ({result.workbook_error}). Rebuild with {rebuild_command(result.folder)}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
