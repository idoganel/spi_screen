"""Qt widgets for the audience dashboard and the presenter controls."""

from collections import deque
from dataclasses import replace
from html import escape
import json
import math
import re
from string import Template
import time

from PySide6.QtCore import (QEvent, QPointF, QRectF, QObject, QSignalBlocker, Qt, QTimer, QUrl, Signal, Slot)
from PySide6.QtGui import (QColor, QDesktopServices, QFont, QFontMetricsF, QKeySequence, QLinearGradient, QPainter,
                           QPainterPath, QPen, QShortcut)
from PySide6.QtWidgets import (QApplication, QButtonGroup, QCheckBox, QComboBox, QDialog, QDialogButtonBox,
    QFormLayout, QFrame, QGridLayout, QHBoxLayout, QHeaderView, QLabel, QLineEdit,
    QMainWindow, QMessageBox, QPlainTextEdit, QProgressBar, QPushButton, QScrollArea,
    QSizePolicy, QSlider, QTabWidget, QTableWidget, QTableWidgetItem, QVBoxLayout, QWidget)

from .protocol import CPU_GROUPS, THREAD_LIMIT, THREAD_NAMES, RpmFilter, running_slot, update_version
from .report import rebuild_command
from .clips import load as load_clips
from .settings import ROOT, file_path, save, validate
from .workers import BoardWorker


BG, PANEL, INSET, EDGE = '#101b27', '#162634', '#0e1924', '#2a3f50'
TEXT, DIM, MUTED = '#e8f2f7', '#56697a', '#9fb3c2'
TEAL, AMBER, RED = '#50dcca', '#ffc478', '#ff858b'
FAMILIES = ('Segoe UI', 'Segoe UI Variable', 'Arial')
CLIP_LIST = ROOT / 'build/clips/clips.json'
WIFI_CREDENTIAL_COMMAND = re.compile(r'^\s*WIFI\s+(?:JOIN|SAVE)\b', re.IGNORECASE)
# The layout is designed for 1280x720 and every size below scales with the window.
BASE_WIDTH, BASE_HEIGHT, ENGINEERING_HEIGHT = 1280, 720, 190
# A gap between two frames this long is a visible freeze (the report counts it as still picture too).
STILL_MS = 100
INSTALL_STEPS = ('Download', 'Authenticate', 'Write', 'Reboot', 'Trial', 'Accepted')
VERIFY_STEPS = ('Download', 'Authenticate')
# Network card: state word and pill colour for each link state the worker reports.
LINK_STATES = {'connected': ('Connected', 'ok'), 'connecting': ('Connecting…', 'warn'),
               'lost': ('Lost', 'bad'), 'offline': ('Offline', 'idle')}


def uptime_text(ms):
    seconds = int(ms // 1000)
    if seconds < 60:
        return f'{seconds} s'
    if seconds < 3600:
        return f'{seconds // 60} min {seconds % 60:02d} s'
    if seconds < 86400:
        return f'{seconds // 3600} h {seconds % 3600 // 60:02d} min'
    return f'{seconds // 86400} d {seconds % 86400 // 3600} h'


def bytes_text(count):
    if count < 1000:
        return f'{count} B'
    return f'{count / 1000:.0f} KB' if count < 1_000_000 else f'{count / 1e6:.1f} MB'


def signal_bars(rssi):
    """0-4 bars from RSSI in dBm."""
    return 0 if rssi is None else sum(rssi >= limit for limit in (-85, -75, -65, -55))

THEME = Template("""
QWidget { background: $bg; color: $text; font-family: "Segoe UI", "Segoe UI Variable", sans-serif;
    font-size: $p14; }
QLabel { background: transparent; }
QScrollArea { border: none; }
QScrollBar:vertical { background: $bg; width: $p10; margin: 0; }
QScrollBar::handle:vertical { background: #2d4254; border-radius: $p5; min-height: $p30; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar:horizontal { background: $bg; height: $p10; margin: 0; }
QScrollBar::handle:horizontal { background: #2d4254; border-radius: $p5; min-width: $p30; }
QFrame[panel="true"] { background: $panel; border: 1px solid $edge; border-radius: $p12; }
QFrame[metric="true"] { background: transparent; border: none; }
QFrame[tile="true"] { background: $inset; border: 1px solid #243747; border-radius: $p10; }
QFrame[pill="true"] { background: $panel; border: 1px solid $edge; border-radius: $p16; }
QFrame[badge="true"] { background: transparent; border: 1px solid #7a6540; border-radius: $p10; }
QLabel[muted="true"] { color: $muted; }
QLabel[caption="true"] { color: $muted; font-size: $p14; }
QLabel[hint="true"] { color: #8ea3b3; font-size: $p13; }
QLabel[tilesub="true"] { color: #b4c6d3; font-size: $p14; }
QLabel[title="true"] { font-size: $p30; font-weight: 700; }
QLabel[section="true"] { color: $muted; font-size: $p13; font-weight: 700; }
QLabel[subtitle="true"] { color: #6f8497; font-size: $p13; }
QLabel[pilltext="true"] { font-size: $p14; font-weight: 600; }
QLabel[badgetext="true"] { color: $amber; font-size: $p12; font-weight: 700; }
QLabel[result="true"] { font-size: $p21; font-weight: 600; }
QLabel[status="true"] { color: $muted; font-size: $p14; }
QLabel[group="true"] { color: $muted; font-size: $p13; }
QLabel[fact="true"] { font-weight: 600; }
QPushButton, QComboBox, QLineEdit {
    background: #233a4b; border: 1px solid #44596b; border-radius: $p8; padding: $p6 $p14;
    min-height: $p22; font-weight: 600;
}
QPushButton:hover, QComboBox:hover { border-color: $teal; background: #2a4356; }
QPushButton:pressed { background: #1c2f3d; }
QPushButton:disabled, QComboBox:disabled { color: #7f93a3; background: #16262f; border-color: #2a3e4d; }
QPushButton:checked { border-color: $teal; color: $teal; }
QPushButton[compact="true"] { padding: $p2 $p8; min-height: $p16; font-size: $p13; }
QPushButton[primary="true"]:enabled { background: $teal; color: #0b1620; border: 1px solid $teal; font-weight: 700; }
QPushButton[primary="true"]:enabled:hover { background: #72eadc; border-color: #72eadc; }
QPushButton[primary="true"]:enabled:pressed { background: #3fc3b2; }
QPushButton[primary="true"]:disabled { background: #17333a; color: #6fa59f; border: 1px solid #25494f; }
QPushButton[hero="true"] { font-size: $p20; padding: $p5 $p22; min-height: $p32; border-radius: $p10; }
QPushButton[stop="true"] { font-size: $p16; padding: $p5 $p20; min-height: $p32; border-radius: $p10; }
QPushButton[stop="true"]:enabled { color: #ffb3b7; border: 1px solid #b45860; }
QPushButton[record="true"]:checked { color: #ffb3b7; border: 1px solid #b45860; }
QPushButton:focus, QComboBox:focus, QLineEdit:focus { border: 2px solid $teal; }
QComboBox { padding-right: $p8; }
QComboBox::drop-down { border: none; width: $p24; }
QComboBox QAbstractItemView { background: $panel; color: $text; border: 1px solid #44596b;
    selection-background-color: #2a4356; selection-color: $text; outline: 0; }
QProgressBar { background: #22384a; border: none; border-radius: $p4; }
QProgressBar::chunk { background: $teal; border-radius: $p4; }
QProgressBar[thick="true"] { border-radius: $p7; }
QProgressBar[thick="true"]::chunk { border-radius: $p7; }
QProgressBar[failed="true"]::chunk { background: $red; }
QSlider::groove:horizontal { height: $p8; background: #22384a; border-radius: $p4; }
QSlider::sub-page:horizontal { background: $teal; border-radius: $p4; }
QSlider { background: transparent; }
QSlider::handle:horizontal { background: $text; border: 1px solid $text; width: $p20; height: $p20;
    margin: -$p7 0; border-radius: $p10; }
QSlider::handle:horizontal:hover { background: $teal; border-color: $teal; }
QSlider::sub-page:horizontal:disabled { background: #34505a; }
QSlider::handle:horizontal:disabled { background: #56697a; border-color: #56697a; }
QPlainTextEdit, QTableWidget { background: $inset; border: 1px solid #243747; border-radius: $p6;
    font-family: "Cascadia Mono", Consolas, monospace; font-size: $p12; }
QTabWidget::pane { border: 1px solid $edge; border-radius: $p6; top: -1px; }
QTabBar::tab { background: $panel; color: $muted; padding: $p6 $p14; border: 1px solid $edge;
    border-bottom: none; border-top-left-radius: $p6; border-top-right-radius: $p6; margin-right: 2px; }
QTabBar::tab:selected { background: #223646; color: $text; }
QToolTip { background: $panel; color: $text; border: 1px solid $edge; }
""")


class Pixels(dict):
    """Template values: `$p14` is 14 px scaled for the window, `$bg` and friends are colours."""

    def __init__(self, scale):
        super().__init__(bg=BG, panel=PANEL, inset=INSET, edge=EDGE, text=TEXT, muted=MUTED,
                         teal=TEAL, amber=AMBER, red=RED)
        self.scale = scale

    def __missing__(self, key):
        if key[0] == 'p' and key[1:].isdigit():
            return f'{max(1, round(int(key[1:]) * self.scale))}px'
        raise KeyError(key)


def theme(scale):
    return THEME.substitute(Pixels(scale))


def label(text='', role=None):
    widget = QLabel(text)
    widget.setTextFormat(Qt.TextFormat.PlainText)
    if role:
        widget.setProperty(role, True)
    return widget


def button(text, action, *roles):
    widget = QPushButton(text)
    widget.clicked.connect(action)
    for role in roles:
        widget.setProperty(role, True)
    return widget


def panel(title, subtitle=None):
    """A card: the title row (also holds right-aligned controls) and the body layout."""
    frame = QFrame()
    frame.setProperty('panel', True)
    layout = QVBoxLayout(frame)
    layout.setContentsMargins(16, 8, 16, 10)
    layout.setSpacing(5)
    head = QHBoxLayout()
    head.setSpacing(10)
    head.addWidget(label(title.upper(), 'section'))
    if subtitle:
        head.addWidget(label(subtitle, 'subtitle'))
    head.addStretch()
    layout.addLayout(head)
    frame.head = head
    return frame, layout


def meter():
    bar = QProgressBar()
    bar.setRange(0, 1000)
    bar.setTextVisible(False)
    bar.setFixedHeight(8)
    return bar


def play_tile(title):
    """A small card on the Display card: caption, one big reading (a RichLabel), then detail lines the caller adds."""
    frame = QFrame()
    frame.setProperty('tile', True)
    layout = QVBoxLayout(frame)
    layout.setContentsMargins(10, 4, 10, 5)
    layout.setSpacing(0)
    caption, reading = label(title, 'hint'), RichLabel()
    # Letters with descenders ('Playing') need more line height than the digits-only big numbers.
    reading.tight, reading.line = True, 1.3
    layout.addWidget(caption)
    layout.addWidget(reading)
    return frame, caption, reading


# kind: (pixels at 1280x720, weight, colour)
RICH = {
    'big': (46, 600, TEXT), 'unit': (20, 500, '#8ea3b3'),
    'med': (28, 600, TEXT), 'medunit': (15, 500, '#8ea3b3'),
    'num': (28, 700, TEXT), 'numunit': (16, 500, MUTED), 'sep': (16, 400, '#6f8497'),
    'hint': (16, 400, '#7f93a3'),
    # The Display card's smoothness and audio readings: the number is what a viewer reads from across the room.
    'tnum': (26, 700, TEXT), 'tunit': (16, 500, MUTED),
    'facts': (13, 400, MUTED), 'factsep': (13, 400, '#6f8497'),
}


class RichLabel(QLabel):
    """Mixed-size text on one baseline. text() stays the plain string for tests and screen readers."""

    def __init__(self):
        super().__init__()
        self.setTextFormat(Qt.TextFormat.RichText)
        self.parts, self.plain, self.scale, self.tight, self.line = [], '', 1.0, False, 1.12

    def set_parts(self, parts, plain=None):
        self.parts = [part if len(part) == 3 else (*part, None) for part in parts]
        self.plain = ''.join(part[0] for part in self.parts) if plain is None else plain
        self.render_parts()

    def render_parts(self):
        spans = []
        for text, kind, color in self.parts:
            size, weight, default = RICH[kind]
            spans.append(f'<span style="font-size:{max(1, round(size * self.scale))}px;'
                         f'font-weight:{weight};color:{color or default}">{escape(text)}</span>')
        super().setText(''.join(spans))
        if self.tight and self.parts:
            # Digits need less line height than the font reserves; the saved pixels go to the chart.
            self.setFixedHeight(round(max(RICH[kind][0] for _, kind, _ in self.parts) * self.scale * self.line))

    def text(self):
        return self.plain


class Summary(RichLabel):
    """The highlight result, for example "150 KB/s · 30.0 fps · 0 dropped · audio OK" with the numbers emphasised."""

    PLACEHOLDER = 'The result appears here when a highlight finishes.'

    def __init__(self):
        super().__init__()
        self.setWordWrap(True)
        self.clear()

    def setText(self, text):
        parts = []
        for index, item in enumerate(filter(None, (piece.strip() for piece in text.split(' · ')))):
            if index:
                parts.append((' · ', 'sep'))
            first, _, rest = item.partition(' ')
            if re.fullmatch(r'[\d.,]+', first):
                parts += [(first, 'num'), (' ' + rest if rest else '', 'numunit')]
            elif first == 'audio' and rest:
                color = TEAL if rest.upper() == 'OK' else AMBER if 'gap' in rest or 'under' in rest else None
                parts += [('audio ', 'numunit'), (rest, 'num', color)]
            else:
                parts.append((item, 'numunit'))
        self.set_parts(parts or [(self.PLACEHOLDER, 'hint')], text)

    def clear(self):
        self.setText('')


class Chart(QWidget):
    """A 60 s time chart: grid, y scale, teal line over a light area. Samples are (time, values)."""

    def __init__(self, maximum, target=False, step=None):
        super().__init__()
        self.minimum_max = self.maximum = maximum
        self.target, self.step = target, step
        self.samples = deque()
        self.now = time.monotonic()
        self.unit = 1.0
        self.setMinimumHeight(56)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)

    def set_scale(self, scale):
        self.unit = scale
        self.update()

    def append(self, *values):
        self.samples.append((time.monotonic(), values))

    def refresh(self, now):
        self.now = now
        while self.samples and self.samples[0][0] < now - 60:
            self.samples.popleft()
        self.maximum = max(self.minimum_max, max((max(v) * 1.08 for _, v in self.samples), default=0))
        self.update()

    def ticks(self):
        """Three grid lines on round numbers: 30 fps reads as the top line of a 0-36 scale."""
        height = self.height() / self.unit
        raw = self.maximum / (3 if height >= 120 else 2 if height >= 90 else 1)
        magnitude = 10 ** math.floor(math.log10(raw))
        step = self.step or next(m * magnitude for m in (1, 2, 2.5, 5, 10) if m * magnitude >= raw)
        return [i * step for i in range(int(self.maximum // step) + 1)]

    def axis_font(self):
        font = QFont(self.font())
        font.setPixelSize(max(9, round(12 * self.unit)))
        return font

    def plot_rect(self):
        unit = self.unit
        widest = max(QFontMetricsF(self.axis_font()).horizontalAdvance(f'{v:,.0f}') for v in self.ticks())
        left = widest + 14 * unit
        return QRectF(left, 8 * unit, max(0.0, self.width() - left - 16 * unit),
                      max(0.0, self.height() - 8 * unit - 22 * unit))

    def paintEvent(self, _):
        unit, plot = self.unit, self.plot_rect()
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        p.setPen(QPen(QColor('#243747'), 1))
        p.setBrush(QColor(INSET))
        p.drawRoundedRect(QRectF(self.rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9 * unit, 9 * unit)
        if plot.width() <= 0 or plot.height() <= 0:
            return
        p.setFont(self.axis_font())
        metrics = QFontMetricsF(p.font())
        axis, grid = QColor('#7f93a3'), QColor('#223545')

        def y_of(value):
            return plot.bottom() - min(max(value, 0), self.maximum) / self.maximum * plot.height()

        for fraction in (0.25, 0.5, 0.75):
            x = plot.left() + fraction * plot.width()
            p.setPen(QPen(grid, 1, Qt.PenStyle.DotLine))
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()))
        for value in self.ticks():
            y = y_of(value)
            p.setPen(QPen(grid if value else QColor('#34495b'), 1))
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y))
            p.setPen(axis)
            p.drawText(QRectF(0, y - metrics.height() / 2, plot.left() - 8 * unit, metrics.height()),
                       Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter, f'{value:,.0f}')
        base = plot.bottom() + 4 * unit
        p.setPen(axis)
        p.drawText(QRectF(plot.left(), base, plot.width() / 2, metrics.height()),
                   Qt.AlignmentFlag.AlignLeft | Qt.AlignmentFlag.AlignTop, '60 s ago')
        p.drawText(QRectF(plot.center().x(), base, plot.width() / 2, metrics.height()),
                   Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignTop, 'now')
        if not self.samples:
            return
        p.setClipRect(plot.adjusted(-4 * unit, -6 * unit, 8 * unit, 6 * unit))
        for index in reversed(range(2 if self.target else 1)):
            points = [QPointF(plot.left() + (t - self.now + 60) / 60 * plot.width(), y_of(values[index]))
                      for t, values in self.samples]
            if index:
                p.setPen(QPen(QColor(AMBER), 2 * unit, Qt.PenStyle.DashLine))
                p.setBrush(Qt.BrushStyle.NoBrush)
                p.drawPolyline(points)
                continue
            if len(points) > 1:
                area = QPainterPath(QPointF(points[0].x(), plot.bottom()))
                for point in points:
                    area.lineTo(point)
                area.lineTo(points[-1].x(), plot.bottom())
                fill = QLinearGradient(0, plot.top(), 0, plot.bottom())
                fill.setColorAt(0, QColor(80, 220, 202, 80))
                fill.setColorAt(1, QColor(80, 220, 202, 8))
                p.setPen(Qt.PenStyle.NoPen)
                p.fillPath(area, fill)
                pen = QPen(QColor(TEAL), 2.6 * unit)
                pen.setJoinStyle(Qt.PenJoinStyle.RoundJoin)
                pen.setCapStyle(Qt.PenCapStyle.RoundCap)
                p.setPen(pen)
                p.setBrush(Qt.BrushStyle.NoBrush)
                p.drawPolyline(points)
            p.setPen(QPen(QColor(BG), 2 * unit))
            p.setBrush(QColor(TEAL))
            p.drawEllipse(points[-1], 4.5 * unit, 4.5 * unit)


class Stepper(QWidget):
    """Update progress as a stepper: done steps filled, the current one ringed, the rest pending."""

    def __init__(self, names):
        super().__init__()
        self.names = names
        self.states = ['pending'] * len(names)
        self.unit = 1.0
        self.setMinimumHeight(42)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)

    def set_scale(self, scale):
        self.unit = scale
        self.setFixedHeight(round(42 * scale))
        self.update()

    def set_states(self, states):
        self.states = list(states)
        self.update()

    def set_names(self, names):
        """Install shows the whole path to an accepted image; verify-only just download and authenticate."""
        if tuple(names) != tuple(self.names):
            self.names = tuple(names)
            self.states = ['pending'] * len(self.names)
            self.update()

    def paintEvent(self, _):
        unit, count = self.unit, len(self.names)
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        radius, cy = 10 * unit, 10.5 * unit
        # A short strip would stretch its steps across the card, so cap the cell and centre the group.
        width = min(self.width() / count, 190 * unit)
        left = (self.width() - width * count) / 2
        font = QFont(self.font())
        font.setPixelSize(max(9, round(14 * unit)))
        # Six steps in a third-width card: shrink the labels (bold is the widest) until the longest fits its cell.
        font.setBold(True)
        while font.pixelSize() > 9 and max(QFontMetricsF(font).horizontalAdvance(n) for n in self.names) > width - 2 * unit:
            font.setPixelSize(font.pixelSize() - 1)
        for i, (name, state) in enumerate(zip(self.names, self.states)):
            cx = left + (i + 0.5) * width
            if i:
                lit = self.states[i - 1] == 'done'
                p.setPen(QPen(QColor(TEAL if lit else '#2f4455'), 3 * unit, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap))
                p.drawLine(QPointF(cx - width + radius + 4 * unit, cy), QPointF(cx - radius - 4 * unit, cy))
            if state == 'current':
                p.setPen(Qt.PenStyle.NoPen)
                p.setBrush(QColor(80, 220, 202, 50))
                p.drawEllipse(QPointF(cx, cy), radius + 4 * unit, radius + 4 * unit)
            fill = {'done': TEAL, 'error': RED}.get(state, INSET)
            ring = {'done': TEAL, 'error': RED, 'current': TEAL}.get(state, '#44596b')
            p.setPen(QPen(QColor(ring), 2.4 * unit))
            p.setBrush(QColor(fill))
            p.drawEllipse(QPointF(cx, cy), radius, radius)
            if state == 'current':
                p.setPen(Qt.PenStyle.NoPen)
                p.setBrush(QColor(TEAL))
                p.drawEllipse(QPointF(cx, cy), radius * 0.42, radius * 0.42)
            elif state in ('done', 'error'):
                p.setPen(QPen(QColor('#0b1620'), 2.6 * unit, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap,
                              Qt.PenJoinStyle.RoundJoin))
                if state == 'done':
                    p.drawPolyline([QPointF(cx - 4.6 * unit, cy + 0.4 * unit), QPointF(cx - 1.4 * unit, cy + 3.6 * unit),
                                    QPointF(cx + 4.8 * unit, cy - 3.4 * unit)])
                else:
                    d = 3.8 * unit
                    p.drawLine(QPointF(cx - d, cy - d), QPointF(cx + d, cy + d))
                    p.drawLine(QPointF(cx - d, cy + d), QPointF(cx + d, cy - d))
            font.setBold(state in ('current', 'error'))
            p.setFont(font)
            p.setPen(QColor({'done': TEXT, 'current': TEAL, 'error': RED}.get(state, '#7f93a3')))
            p.drawText(QRectF(cx - width / 2, cy + radius + 3 * unit, width, 20 * unit),
                       Qt.AlignmentFlag.AlignHCenter | Qt.AlignmentFlag.AlignTop, name)


class SignalBars(QWidget):
    """Four rising bars for the Wi-Fi signal: teal when strong, amber when weak, dim when there is no link."""

    def __init__(self):
        super().__init__()
        self.bars, self.unit = 0, 1.0
        self.setFixedSize(22, 16)

    def set_scale(self, scale):
        self.unit = scale
        self.setFixedSize(round(22 * scale), round(16 * scale))
        self.update()

    def set_bars(self, bars):
        self.bars = bars
        self.update()

    def paintEvent(self, _):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        p.setPen(Qt.PenStyle.NoPen)
        width, gap = 4 * self.unit, 1.6 * self.unit
        lit = AMBER if 0 < self.bars <= 2 else TEAL
        for i in range(4):
            height = (0.35 + 0.65 * i / 3) * self.height()
            p.setBrush(QColor(lit if i < self.bars else '#34495b'))
            p.drawRoundedRect(QRectF(i * (width + gap), self.height() - height, width, height), 1.2 * self.unit, 1.2 * self.unit)


class Elided(QLabel):
    """One-line text that shortens with an ellipsis instead of forcing the card wider (the full text is the tooltip)."""

    def __init__(self, role=None):
        super().__init__()
        self.setTextFormat(Qt.TextFormat.PlainText)
        self.setSizePolicy(QSizePolicy.Policy.Ignored, QSizePolicy.Policy.Preferred)
        if role:
            self.setProperty(role, True)
        self.full = ''

    def set_full(self, text):
        self.full = text
        self.setToolTip(text if len(text) > 12 else '')
        self.fit()

    def fit(self):
        # elidedText works in fractional widths, so its result can still be a pixel wider than the label.
        metrics, width = self.fontMetrics(), max(0, self.contentsRect().width())
        text = metrics.elidedText(self.full, Qt.TextElideMode.ElideRight, width)
        limit = width
        while text and limit > 0 and metrics.horizontalAdvance(text) > width:
            limit -= 1
            text = metrics.elidedText(self.full, Qt.TextElideMode.ElideRight, limit)
        self.setText(text)

    def resizeEvent(self, event):
        super().resizeEvent(event)
        self.fit()



class ComboBox(QComboBox):
    """The stylesheet removes Qt's arrow, so draw a chevron in the drop-down area."""

    def paintEvent(self, event):
        super().paintEvent(event)
        unit = max(1.0, self.height() / 36)
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        p.setPen(QPen(QColor(MUTED if self.isEnabled() else DIM), 2 * unit, Qt.PenStyle.SolidLine,
                      Qt.PenCapStyle.RoundCap, Qt.PenJoinStyle.RoundJoin))
        x, y = self.width() - 17 * unit, self.height() / 2
        p.drawPolyline([QPointF(x - 4.5 * unit, y - 2.5 * unit), QPointF(x, y + 2.5 * unit),
                        QPointF(x + 4.5 * unit, y - 2.5 * unit)])


class Tabs(QTabWidget):
    """A scroll area sizes its content to the larger of its minimum and its size hint. The console should
    take only what the dashboard leaves free, so its hint is its minimum."""

    def sizeHint(self):
        return self.minimumSizeHint()


class Pill(QFrame):
    """A rounded status chip: a coloured dot and a short text."""

    COLORS = {'ok': TEAL, 'warn': AMBER, 'bad': RED, 'idle': DIM}

    def __init__(self, text, state='idle', compact=False):
        super().__init__()
        self.setProperty('pill', True)
        self.compact = compact
        layout = QHBoxLayout(self)
        # A compact pill sits in a card title row without making that row taller than the title.
        layout.setContentsMargins(*((10, 2, 12, 2) if compact else (12, 5, 14, 5)))
        layout.setSpacing(8)
        self.dot, self.text = QLabel(), label(text, 'pilltext')
        layout.addWidget(self.dot)
        layout.addWidget(self.text)
        self.scale = 1.0
        self.set(text, state)

    def set(self, text, state):
        self.text.setText(text)
        self.state = state
        self.restyle()

    def restyle(self):
        size = max(6, round(10 * self.scale))
        # The stylesheet radius is 16 px: a pill shorter than that would not round properly.
        self.setMinimumHeight(round((26 if self.compact else 34) * self.scale))
        self.dot.setFixedSize(size, size)
        self.dot.setStyleSheet(f'background: {self.COLORS[self.state]}; border-radius: {size // 2}px;')
        if self.compact:
            # The theme's 16 px corner is more than half of a short pill and would square it off.
            self.setStyleSheet(f'QFrame[pill="true"] {{ border-radius: {int(13 * self.scale)}px; }}')


class Metric(QFrame):
    """A caption, a big number with its unit and (usually) a 60 s chart."""

    def __init__(self, name, maximum=None, target=False, big=True, embed_chart=True, tile=False, step=None, inline=False):
        super().__init__()
        self.setProperty('metric', True)
        self.big = self.default_big = big
        self.shown = ('—', '', None)
        self.value = RichLabel()
        self.value.tight = True
        self.chart = Chart(maximum, target, step) if maximum else None
        self.detail = label('', 'muted')
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        if tile:
            self.setProperty('tile', True)
            layout.setContentsMargins(14, 8, 14, 8)
        self.head = QHBoxLayout()
        self.head.setSpacing(10)
        self.head.addWidget(label(name, 'caption'))
        self.head.addStretch()
        self.head.addWidget(self.detail)
        layout.addLayout(self.head)
        layout.addWidget(self.value)
        self.inline = False
        if inline:
            self.set_inline(True)
        if self.chart and embed_chart:
            layout.addSpacing(6)
            layout.addWidget(self.chart, 1)
        self.show_text('—', '')

    def set_inline(self, inline):
        """Caption left, number right on one row (smaller type): the rows below get the height."""
        if inline == self.inline:
            return
        self.inline = inline
        if inline:
            self.layout().removeWidget(self.value)
            self.head.addWidget(self.value)
            self.big = False
        else:
            self.head.removeWidget(self.value)
            self.layout().insertWidget(1, self.value)
            self.big = self.default_big
        self.show_text(*self.shown)

    def show_text(self, text, unit, color=None):
        self.shown = (text, unit, color)
        color = color or (DIM if text == '—' else None)
        kind = 'big' if self.big else 'med'
        self.value.set_parts([(text, kind, color), ((' ' + unit) if unit else '', 'unit' if self.big else 'medunit')])

    def set(self, text, value, *extra, color=None, unit=''):
        self.show_text(text, unit, color)
        if self.chart:
            self.chart.append(value, *extra)


class SettingsDialog(QDialog):
    def __init__(self, settings, path, parent):
        super().__init__(parent)
        self.setWindowTitle('Demo settings')
        self.path = path
        self.source = settings.source
        self.settings = None
        layout = QVBoxLayout(self)
        form = QFormLayout()
        layout.addLayout(form)
        self.inputs = {}
        for key, caption in (('port', 'Serial port'), ('baud', 'Console baud'),
                             ('credentials', 'Wi-Fi credentials file'),
                             ('pack', 'RAM asset pack'), ('clip', 'RAM clip ID'), ('flash_clip', 'Flash clip ID'),
                             ('loops', 'Minimum loops'),
                             ('rate', 'Rate cap (KB/s)'), ('log_dir', 'Session folder')):
            edit = QLineEdit(str(getattr(settings, key)))
            form.addRow(caption, edit)
            self.inputs[key] = edit
        self.updates = QTableWidget(0, 3)
        self.updates.setHorizontalHeaderLabels(['Name', 'Update file', 'Tampered'])
        self.updates.horizontalHeader().setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)
        for item in settings.updates:
            self.add_row(item.name, item.path, item.tampered)
        layout.addWidget(self.updates)
        rows = QHBoxLayout()
        rows.addWidget(button('Add update', lambda: self.add_row()))
        rows.addWidget(button('Remove selected', self.remove_row))
        rows.addStretch()
        layout.addLayout(rows)
        actions = QDialogButtonBox(QDialogButtonBox.StandardButton.Save | QDialogButtonBox.StandardButton.Cancel)
        actions.accepted.connect(self.accept)
        actions.rejected.connect(self.reject)
        layout.addWidget(actions)
        self.resize(650, 430)

    def add_row(self, name='', path='', tampered=False):
        row = self.updates.rowCount()
        self.updates.insertRow(row)
        self.updates.setItem(row, 0, QTableWidgetItem(name))
        self.updates.setItem(row, 1, QTableWidgetItem(path))
        flag = QTableWidgetItem()
        flag.setFlags(Qt.ItemFlag.ItemIsEnabled | Qt.ItemFlag.ItemIsUserCheckable | Qt.ItemFlag.ItemIsSelectable)
        flag.setCheckState(Qt.CheckState.Checked if tampered else Qt.CheckState.Unchecked)
        self.updates.setItem(row, 2, flag)

    def remove_row(self):
        if self.updates.currentRow() >= 0:
            self.updates.removeRow(self.updates.currentRow())

    def accept(self):
        data = {key: edit.text() for key, edit in self.inputs.items()}
        data['source'] = self.source
        try:
            data.update(loops=int(data['loops']), rate=int(data['rate']), baud=int(data['baud']), updates=[
                dict(name=self.updates.item(row, 0).text(), path=self.updates.item(row, 1).text(),
                     tampered=self.updates.item(row, 2).checkState() == Qt.CheckState.Checked)
                for row in range(self.updates.rowCount())])
            self.settings = validate(data)
            save(self.path, self.settings)
        except (ValueError, OSError) as error:
            QMessageBox.warning(self, 'Settings', str(error))
            return
        super().accept()


class Events(QObject):
    received = Signal(str, object)


class Window(QMainWindow):
    # The central widget never gets smaller than this; a smaller window scrolls instead of clipping.
    MINIMUM = (1240, 680)

    def __init__(self, settings, settings_path, replay=None, *, start=True):
        super().__init__()
        self.setWindowTitle('CC35xx demo')
        font = QFont()
        font.setFamilies(list(FAMILIES))
        font.setPixelSize(14)
        QApplication.setFont(font)
        self.scale = 0.0
        self.settings, self.settings_path, self.replay = settings, settings_path, replay
        self.worker = None
        self.events = Events(self)
        self.events.received.connect(self.receive, Qt.ConnectionType.QueuedConnection)
        self.connection = {}
        self.busy = self.closing = self.restarting = False
        # Loop is running / an install was started during it. Install stays pressable while a loop plays.
        self.looping = self.live_busy = False
        self.playing = False
        self.spi_errors = self.play_spi_errors = 0
        self.console_lines = deque(maxlen=2000)
        self.last_stream_line = -float('inf')
        self.receives_http_stats = False
        self.last_drag = -float('inf')
        self.stop_requested = False
        self.record_blocked = False
        self.recording_since = None
        self.record_pending = ''
        self.last_log = None
        self.last_report = None
        self.saved_notice_timer = QTimer(self)
        self.saved_notice_timer.setSingleShot(True)
        self.saved_notice_timer.setTimerType(Qt.TimerType.PreciseTimer)
        self.net = {}
        # (link up-time in ms, when it was read): the card keeps counting while the console is busy playing.
        self.link_clock = None
        self.rpm_filter = RpmFilter()
        self.rpm_rows = deque(maxlen=40)
        self.free_text = ''
        self.last_threads = None
        self.thread_fit = QTimer(self)
        self.thread_fit.setSingleShot(True)
        self.thread_fit.setInterval(0)
        self.thread_fit.timeout.connect(self.fit_threads)
        self.build()
        self.apply_scale(1.0)
        self.refresh_controls()
        self.refresh_timer = QTimer(self)
        self.refresh_timer.setInterval(250)
        self.refresh_timer.timeout.connect(self.refresh)
        self.refresh_timer.start()
        self.fullscreen_shortcut = QShortcut(QKeySequence('F11'), self)
        self.fullscreen_shortcut.activated.connect(self.saved_notice_timer.stop)
        self.fullscreen_shortcut.activated.connect(self.fullscreen)
        if start:
            self.start_worker()

    def build(self):
        main = QWidget()
        main.setMinimumSize(*self.MINIMUM)
        outer = QVBoxLayout(main)
        outer.setContentsMargins(20, 6, 20, 6)
        outer.setSpacing(8)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.Shape.NoFrame)
        scroll.setWidget(main)
        self.setCentralWidget(scroll)

        header = QHBoxLayout()
        header.setSpacing(10)
        header.addWidget(label('CC35xx demo', 'title'))
        if self.replay:
            badge = QFrame()
            badge.setProperty('badge', True)
            QHBoxLayout(badge).setContentsMargins(9, 2, 9, 2)
            badge.layout().addWidget(label('REPLAY', 'badgetext'))
            header.addWidget(badge)
        # The RAM clip list comes from build/clips/clips.json. It lives in the header because the highlights
        # row has no spare width at 1280 px; with no list the selector is hidden and Settings decide.
        self.clip_choice = ComboBox()
        self.clip_choice.setToolTip('Clip to play from RAM (list: build/clips/clips.json)')
        self.clip_choice.setMaximumWidth(300)
        self.clip_choice.currentIndexChanged.connect(self.change_clip)
        header.addWidget(self.clip_choice)
        header.addStretch()
        self.board = Pill('Board offline', 'warn')
        self.wifi = Pill('Wi-Fi offline', 'warn')
        self.version = Pill('', 'idle')
        self.version.hide()
        for item in (self.board, self.wifi, self.version):
            header.addWidget(item)
        self.record = button('Record', self.record_clicked)
        self.record.setCheckable(True)
        self.record.setProperty('record', True)
        header.addWidget(self.record)
        self.log_folder = button('Logs', self.open_log_folder)
        self.log_folder.setToolTip('Open the folder with the saved sessions')
        header.addWidget(self.log_folder)
        self.report_button = button('Report', self.open_report)
        self.report_button.setToolTip('Open the last saved HTML report')
        self.report_button.setEnabled(False)
        header.addWidget(self.report_button)
        self.settings_button = button('Settings', self.open_settings)
        header.addWidget(self.settings_button)
        toggle = button('Engineering', self.toggle_engineering)
        toggle.setCheckable(True)
        header.addWidget(toggle)
        outer.addLayout(header)

        strip, box = panel('Highlights')
        highlights = QHBoxLayout()
        highlights.setSpacing(12)
        self.av = button('Video + audio + update', lambda: self.request('highlight', True), 'primary', 'hero')
        self.silent = button('Video + update', lambda: self.request('highlight', False), 'primary', 'hero')
        self.stop = button('Stop', self.stop_clicked, 'stop')
        for item in (self.av, self.silent, self.stop):
            highlights.addWidget(item)
        source_controls = QHBoxLayout()
        source_controls.setSpacing(4)
        # No caption: at 1280 px a "Clip from:" label pushes the result summary onto a second line.
        self.source_group = QButtonGroup(self)
        for source, caption in (('psram', 'RAM'), ('flash', 'Flash')):
            item = button(caption, lambda checked=False, source=source: self.change_source(source))
            item.setToolTip('Play the clip uploaded to PSRAM' if source == 'psram'
                            else 'Play the clip built into the firmware, read straight from main flash')
            item.setCheckable(True)
            self.source_group.addButton(item)
            item.setChecked(self.settings.source == source)
            source_controls.addWidget(item)
        highlights.addLayout(source_controls)
        highlights.addSpacing(14)
        self.summary = Summary()
        highlights.addWidget(self.summary, 1)
        box.addLayout(highlights)
        outer.addWidget(strip)

        cards = QHBoxLayout()
        cards.setSpacing(10)
        # Row 1 is what the board does (picture, display link, CPU); row 2 is what the presenter operates.
        cards.addWidget(self.display_card(), 42)
        cards.addWidget(self.link_card(), 24)
        cards.addWidget(self.chip_card(), 34)
        outer.addLayout(cards, 10)
        lower = QHBoxLayout()
        lower.setSpacing(10)
        lower.addWidget(self.update_card(), 38)
        lower.addWidget(self.fan_card(), 24)
        lower.addWidget(self.network_card(), 38)
        outer.addLayout(lower, 9)

        self.engineering = self.engineering_panel()
        self.engineering.hide()
        outer.addWidget(self.engineering, 3)
        self.status = label('Waiting for the board…', 'status')
        self.load_clip_list()
        self.status.setWordWrap(True)
        outer.addWidget(self.status)
        for item in main.findChildren(QPushButton):
            item.pressed.connect(self.saved_notice_timer.stop)
        for item in (self.updates, self.profile):
            item.activated.connect(self.saved_notice_timer.stop)
        self.slider.sliderPressed.connect(self.saved_notice_timer.stop)
        self.command.returnPressed.connect(self.saved_notice_timer.stop)

    def display_card(self):
        card, layout = panel('Display')
        # Two columns: the frame-rate number over its chart, and the two reading tiles stacked beside them.
        # The tiles are the smoothness and audio answers, so they get real type size instead of a strip of fine print.
        top = QHBoxLayout()
        top.setSpacing(10)
        self.fps = Metric('Frame rate', 36, embed_chart=False, step=15)
        timing, self.timing_caption, self.p99 = play_tile('Frame timing')
        self.frame_counts = label('—', 'tilesub')
        timing.layout().addWidget(self.frame_counts)
        audio, self.audio_caption, self.audio_state = play_tile('Audio')
        audio_row = QHBoxLayout()
        audio_row.setSpacing(10)
        self.underruns = label('—', 'tilesub')
        self.buffer_min = label('', 'tilesub')
        self.buffer_min.setToolTip('Fewest audio blocks left in the buffer during playback, out of its size')
        audio_row.addWidget(self.underruns)
        audio_row.addStretch(1)
        audio_row.addWidget(self.buffer_min)
        audio.layout().addLayout(audio_row)
        self.show_audio('Idle')
        self.show_p99(None)
        left = QVBoxLayout()
        left.setSpacing(6)
        left.addWidget(self.fps)
        left.addWidget(self.fps.chart, 1)
        right = QVBoxLayout()
        right.setSpacing(6)
        for tile in (timing, audio):
            right.addWidget(tile, 1)
        top.addLayout(left, 10)
        top.addLayout(right, 11)
        layout.addLayout(top, 1)
        actions = QHBoxLayout()
        self.fan_screen = button('Fan screen', lambda: self.request('fan_screen'))
        self.video = button('Video', lambda: self.request('video'))
        # Short label: the Display card is a third of the window wide and the row also holds the demo list.
        self.video_loop = button('Loop', lambda: self.request('video_loop'), 'compact')
        self.video_loop.setToolTip('Repeat the clip until Stop or a successful install, up to 1000 times')
        self.video_loop.setMinimumWidth(0)  # the theme's button minimum would widen the whole dashboard
        self.demo = ComboBox()
        self.demo.setPlaceholderText('LVGL demo')
        self.demo.activated.connect(lambda index: self.request('scene', self.demo.itemText(index)))
        for item in (self.fan_screen, self.video, self.video_loop, self.demo):
            actions.addWidget(item)
        actions.addStretch()
        layout.addLayout(actions)
        return card

    def link_card(self):
        """The SPI link to the panel: throughput against the maximum, how busy it is, and its history."""
        card, layout = panel('Display link')
        self.link_errors = label('', 'caption')
        self.link_errors.setStyleSheet(f'color: {RED}; font-weight: 600;')
        card.head.addWidget(self.link_errors)
        self.display_link = Metric('Throughput', 1, embed_chart=False)
        layout.addWidget(self.display_link)
        usage = QHBoxLayout()
        usage.setSpacing(10)
        self.link_bar = meter()
        self.link_bar.setProperty('thick', True)
        self.link_busy = label('', 'fact')
        usage.addWidget(self.link_bar, 1)
        usage.addWidget(self.link_busy)
        layout.addLayout(usage)
        layout.addSpacing(4)
        layout.addWidget(self.display_link.chart, 1)
        self.show_display_link(None)
        return card

    def chip_card(self):
        card, layout = panel('Chip')
        self.chip = card
        self.cpu_view = QButtonGroup(self)
        for index, caption in enumerate(('Groups', 'Threads')):
            toggle = QPushButton(caption)
            toggle.setProperty('compact', True)
            toggle.setCheckable(True)
            self.cpu_view.addButton(toggle, index)
            card.head.addWidget(toggle)
            toggle.setChecked(index == 0)
        self.cpu = Metric('CPU load', 100)
        layout.addWidget(self.cpu, 1)
        self.groups = {}
        self.group_view = QWidget()
        group_layout = QGridLayout(self.group_view)
        group_layout.setContentsMargins(0, 0, 0, 0)
        group_layout.setHorizontalSpacing(8)
        group_layout.setVerticalSpacing(1)
        # Two groups per row: three short rows leave the CPU chart more height than six.
        for i, group in enumerate((*CPU_GROUPS, 'Other')):
            row, column = i // 2, 4 * (i % 2)
            bar, result = meter(), label('—', 'group')
            result.setMinimumWidth(result.fontMetrics().horizontalAdvance('100%'))
            group_layout.addWidget(label(group, 'group'), row, column)
            group_layout.addWidget(bar, row, column + 1)
            group_layout.addWidget(result, row, column + 2, Qt.AlignmentFlag.AlignRight)
            self.groups[group] = bar, result
        group_layout.setColumnStretch(1, 1)
        group_layout.setColumnStretch(5, 1)
        group_layout.setColumnMinimumWidth(3, 12)
        layout.addWidget(self.group_view)

        # One full-width column, so the friendly names never need shortening. The CPU chart gives way to it
        # (see show_cpu_view): eight rows and the chart do not fit in the card at 1280x720.
        self.thread_view = QWidget()
        thread_layout = QGridLayout(self.thread_view)
        thread_layout.setContentsMargins(0, 0, 0, 0)
        thread_layout.setHorizontalSpacing(10)
        thread_layout.setVerticalSpacing(2)
        self.thread_grid = thread_layout
        self.thread_rows = []
        self.thread_limit = THREAD_LIMIT
        for i in range(THREAD_LIMIT + 1):
            name, bar, result = Elided('group'), meter(), label('0%', 'group')
            result.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
            for column, widget in enumerate((name, bar, result)):
                thread_layout.addWidget(widget, i, column)
            if i < THREAD_LIMIT:
                for widget in (name, bar, result):
                    widget.hide()
                self.thread_rows.append((name, bar, result))
            else:
                name.set_full('Other threads')
                self.other_threads = bar, result
        thread_layout.setColumnStretch(1, 1)
        # The idle share rides on the CPU header line, not on a row of its own, so it can never collide with a value.
        self.cpu_free = self.cpu.detail
        layout.addWidget(self.thread_view)
        self.thread_view.hide()
        self.cpu_view.idToggled.connect(self.show_cpu_view)
        return card

    def fan_card(self):
        card, layout = panel('Fan')
        self.rpm = Metric('Fan speed', 5200, target=True, big=False, inline=True)
        self.rpm.detail.setText('Target —')
        self.rpm.detail.setStyleSheet(f'color: {AMBER};')
        layout.addWidget(self.rpm, 1)
        presets = QHBoxLayout()
        self.presets = []
        for name, duty in (('Off', 0), ('Low', 33), ('Med', 66), ('High', 100)):
            item = button(name, lambda checked=False, pct=duty: self.set_fan(pct))
            item.setMinimumWidth(0)
            self.presets.append(item)
            presets.addWidget(item, 1)
        layout.addLayout(presets)
        self.slider = QSlider(Qt.Orientation.Horizontal)
        self.slider.setRange(0, 100)
        self.slider.setAccessibleName('Fan target percent')
        self.slider.sliderMoved.connect(self.drag_fan)
        self.slider.sliderReleased.connect(lambda: self.set_fan(self.slider.value()))
        self.slider.valueChanged.connect(self.keyboard_fan)
        layout.addWidget(self.slider)
        return card

    def update_card(self):
        card, layout = panel('Firmware update', 'AES-SIV')
        # Right of the title: what the image can do. What it is runs in the header pill, so `running` stays
        # hidden: this card is a third of the screen wide and has no room for both.
        self.running = label('', 'muted')
        self.running.hide()
        self.capability = Pill('', 'idle', compact=True)
        self.capability.hide()
        card.head.addWidget(self.running)
        card.head.addWidget(self.capability)
        self.updates = ComboBox()
        self.updates.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToContents)
        self.updates.currentIndexChanged.connect(self.refresh_controls)
        self.verify = button('Verify', lambda: self.send_update('verify'))
        self.tampered = button('Send tampered file', self.send_tampered)
        self.install = button('Install', lambda: self.send_update('install'), 'primary')
        # Erases the inactive slot now, so the install that follows has no 17 s freeze to sit through.
        self.pre_erase = button('Pre-erase', lambda: self.request('erase'), 'compact')
        self.pre_erase.setToolTip('Erase the inactive update slot ahead of an install. The screen may slow down while it runs '
                                  '(about 17 s on the 16 MB board); the install then starts writing at once.')
        self.pre_erase.setMinimumWidth(0)
        self.reboot = button('Reboot', lambda: self.request('reboot'))
        self.accept = button('Accept', lambda: self.request('accept'))
        self.rollback = button('Rollback', lambda: self.request('rollback'))
        # Two rows: the card is narrow. Choose and send on the first, the trial steps and the tampered file on the second.
        controls = QHBoxLayout()
        controls.setSpacing(8)
        controls.addWidget(self.updates, 1)
        # Pre-erase sits between Verify and Install, the order of use. This row has spare width; the trial row below does not.
        for item in (self.verify, self.pre_erase, self.install):
            controls.addWidget(item)
        layout.addLayout(controls)
        trial = QHBoxLayout()
        trial.setSpacing(8)
        trial.addWidget(self.tampered)
        trial.addStretch(1)
        # The trial controls follow the install on the step strip below: reboot, trial, accepted.
        for item in (self.reboot, self.accept, self.rollback):
            trial.addWidget(item)
        layout.addLayout(trial)
        self.steps = Stepper(VERIFY_STEPS)
        layout.addWidget(self.steps)
        self.progress = meter()
        self.progress.setProperty('thick', True)
        layout.addWidget(self.progress)
        layout.addStretch(1)
        self.update_message = label('Ready to verify', 'result')
        self.update_message.setWordWrap(True)
        layout.addWidget(self.update_message)
        self.update_facts = RichLabel()
        self.update_facts.setWordWrap(True)
        self.update_facts.setToolTip('Average board receive rate and Wi-Fi + Update CPU during the transfer')
        self.update_facts.hide()
        layout.addWidget(self.update_facts)
        layout.addStretch(1)
        return card

    def network_card(self):
        card, layout = panel('Network')
        self.link = Pill('Offline', 'idle')
        card.head.addWidget(self.link)
        self.profile = ComboBox()
        self.profile.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        self.profile.setMinimumContentsLength(8)
        self.profile.setAccessibleName('Saved Wi-Fi network')
        self.profile.hide()
        self.reconnect = button('Reconnect', self.reconnect_clicked)
        card.head.addWidget(self.profile)
        card.head.addWidget(self.reconnect)

        # Two columns of "caption  value" rows: compact, and every field stays readable from across a room.
        facts = QGridLayout()
        facts.setHorizontalSpacing(10)
        facts.setVerticalSpacing(2)
        self.ssid, self.ip = Elided('fact'), Elided('fact')
        self.channel, self.link_up, self.sent = (Elided('fact') for _ in range(3))
        self.rssi = Elided('fact')
        self.bars = SignalBars()
        signal = QHBoxLayout()
        signal.setSpacing(6)
        signal.addWidget(self.bars)
        signal.addWidget(self.rssi, 1)
        rows = ((('Network', self.ssid), ('Signal', signal)),
                (('IP address', self.ip), ('Channel', self.channel)),
                (('Link up', self.link_up), ('Received', self.sent)))
        for row, pair in enumerate(rows):
            for column, (caption, value) in enumerate(pair):
                facts.addWidget(label(caption, 'caption'), row, 3 * column)
                if isinstance(value, QHBoxLayout):
                    facts.addLayout(value, row, 3 * column + 1)
                else:
                    facts.addWidget(value, row, 3 * column + 1)
        facts.setColumnStretch(1, 5)
        facts.setColumnStretch(4, 4)
        facts.setColumnMinimumWidth(2, 14)
        layout.addLayout(facts)
        self.speed = Metric('Board receive rate', max(300, self.settings.rate * 1.2), big=False, inline=True)
        self.speed.show_text('—', 'KB/s')
        # The card is at its minimum height on a 1280x720 screen; keep the chart readable there.
        self.speed.chart.setMinimumHeight(64)
        layout.addWidget(self.speed, 1)
        return card

    def engineering_panel(self):
        frame, layout = panel('Engineering')
        tabs = Tabs()
        self.raw, self.cpu_text, self.bench, self.result_text, self.fan_text = (QPlainTextEdit() for _ in range(5))
        self.raw.setMaximumBlockCount(2000)
        cpu_tab = QWidget()
        cpu_box = QHBoxLayout(cpu_tab)
        cpu_box.setContentsMargins(0, 0, 0, 0)
        self.cpu_report = QPlainTextEdit()
        for text in (self.cpu_text, self.cpu_report):
            text.setReadOnly(True)
            text.setMinimumHeight(64)
            cpu_box.addWidget(text, 1)
        self.cpu_text.setPlaceholderText('Waiting for thread load…')
        self.cpu_report.setPlaceholderText('Cumulative board report')
        self.cpu_report.hide()
        self.read_cpu = button('Read SYS CPU', lambda: self.request('read_cpu'))
        cpu_box.addWidget(self.read_cpu, 0, Qt.AlignmentFlag.AlignTop)
        for widget, name in ((self.raw, 'Console'), (cpu_tab, 'SYS CPU'), (self.fan_text, 'Fan raw'),
                             (self.bench, 'BENCH INFO'), (self.result_text, 'Last result JSON')):
            if widget is not cpu_tab:
                widget.setReadOnly(True)
                widget.setMinimumHeight(64)
            tabs.addTab(widget, name)
        layout.addWidget(tabs, 1)
        commands = QHBoxLayout()
        self.command = QLineEdit()
        self.command.setPlaceholderText('Console command')
        self.command.setMaxLength(240)
        self.command.returnPressed.connect(self.send_raw)
        self.command.textChanged.connect(self.mask_command)
        commands.addWidget(self.command, 1)
        commands.addWidget(button('Send', self.send_raw))
        self.show_stream = QCheckBox('Show stream')
        self.show_stream.toggled.connect(self.toggle_stream)
        commands.addWidget(self.show_stream)
        commands.addWidget(button('Copy log', lambda: QApplication.clipboard().setText(self.raw.toPlainText())))
        layout.addLayout(commands)
        return frame

    def apply_scale(self, scale):
        """Everything is sized for 1280x720 and grows with the window, so text stays readable across a room."""
        if scale == self.scale:
            return
        self.scale = scale
        self.setStyleSheet(theme(scale))
        for chart in self.findChildren(Chart):
            chart.set_scale(scale)
        for rich in self.findChildren(RichLabel):
            rich.scale = scale
            rich.render_parts()
        for pill in self.findChildren(Pill):
            pill.scale = scale
            pill.restyle()
        self.bars.set_scale(scale)
        self.steps.set_scale(scale)
        self.slider.setMinimumHeight(round(26 * scale))
        self.progress.setFixedHeight(max(8, round(12 * scale)))
        for bar, _ in (*self.groups.values(), *(row[1:] for row in self.thread_rows), self.other_threads):
            bar.setFixedHeight(max(6, round(8 * scale)))
        self.link_bar.setFixedHeight(max(8, round(14 * scale)))
        # Thread rows: a name column as wide as the longest friendly name, and a percent column for "100%".
        sample = self.thread_rows[0][0]
        sample.ensurePolished()
        names = {*THREAD_NAMES.values(), 'Other threads'}
        self.thread_grid.setColumnMinimumWidth(0, max(sample.fontMetrics().horizontalAdvance(n) for n in names) + 4)
        self.thread_grid.setColumnMinimumWidth(2, sample.fontMetrics().horizontalAdvance('100%') + 2)
        for text in self.findChildren(Elided):
            text.fit()

    def fit_scale(self):
        # The engineering panel needs room too, so the dashboard shrinks a little while it is open.
        height = BASE_HEIGHT + (ENGINEERING_HEIGHT if self.engineering.isVisible() else 0)
        scale = min(self.width() / BASE_WIDTH, self.height() / height)
        self.apply_scale(round(min(1.6, max(1.0, scale)) * 20) / 20)

    def resizeEvent(self, event):
        super().resizeEvent(event)
        self.fit_scale()
        self.thread_fit.start()

    def start_worker(self):
        self.worker = BoardWorker(self.settings, self.events.received.emit, self.replay)
        self.worker.start()

    def update_labels(self):
        """Each update shows its version, read from the SIV container header (blank if the file is not there yet)."""
        labels = []
        for item in self.settings.updates:
            try:
                version = update_version(file_path(item.path))
            except ValueError:
                version = ''
            labels.append(f'{item.name} · {version}' if version else item.name)
        return labels

    def ota_mode(self):
        """'install' or 'verify'. Prefer the board's own BENCH INFO ota= claim; older firmware is judged by
        whether it answers with a running slot."""
        ota = self.connection.get('ota', {})
        return self.connection.get('ota_mode') or ('install' if running_slot(ota) or ota.get('supported') else 'verify')

    def refresh_controls(self, *_):
        labels = self.update_labels()
        if [self.updates.itemText(i) for i in range(self.updates.count())] != labels:
            with QSignalBlocker(self.updates):
                current = self.updates.currentIndex()
                self.updates.clear()
                self.updates.addItems(labels)
                self.updates.setCurrentIndex(max(0, current))
        connected, ready = self.connection.get('board'), not (self.busy or self.closing or self.restarting)
        ip, product = self.connection.get('ip'), self.connection.get('product')
        if self.net.get('state') in ('lost', 'connecting'):
            # The address is stale until the board is back on the network: nothing that needs Wi-Fi can start.
            ip = ''
        ota = self.connection.get('ota', {})
        capable = self.ota_mode() == 'install'
        self.steps.set_names(INSTALL_STEPS if capable else VERIFY_STEPS)
        trial = bool(ota.get('trial'))
        staged = bool(ota.get('reboot_pending'))
        noaudio = self.connection.get('noaudio', True)
        self.av.setEnabled(bool(product and ip and ready))
        self.silent.setEnabled(bool(product and ip and ready and noaudio))
        self.silent.setToolTip('' if noaudio else 'The running image rejected ASSET PLAY noaudio. Use DEMO1 firmware.')
        self.stop.setEnabled(bool(self.busy and self.stop_requested))
        for item in (self.fan_screen, self.video, self.demo):
            item.setEnabled(bool(product and ready))
        # Stop reaches the board over Wi-Fi, so a loop that could not be stopped is never offered.
        self.video_loop.setEnabled(bool(product and ip and ready))
        for item in (*self.presets, self.slider):
            item.setEnabled(bool(product and not self.closing and not self.playing))
            item.setToolTip('The board takes fan commands only between plays.' if self.playing else '')
        self.demo.setVisible(bool(self.connection.get('demos')))
        self.verify.setEnabled(bool(ip and ready))
        self.tampered.setVisible(any(item.tampered for item in self.settings.updates))
        self.tampered.setEnabled(bool(ip and ready))
        for item in (self.install, self.reboot, self.accept, self.rollback):
            item.setVisible(capable)
        # Only the 16 MB product has the erase route; the lite image erases as part of its install.
        self.pre_erase.setVisible(capable and self.connection.get('flash_mb', 0) >= 16)
        selected = self.settings.updates[self.updates.currentIndex()]
        live = self.looping and self.playing and self.stop_requested and not self.live_busy and not self.closing
        self.install.setEnabled(bool(ip and (ready or live) and not selected.tampered and not trial and not staged))
        # In a trial the inactive slot is the rollback image, and a staged image is waiting for its reboot.
        self.pre_erase.setEnabled(bool(ip and ready and not trial and not staged))
        self.reboot.setEnabled(bool(ip and ready and staged))
        self.accept.setEnabled(bool(ip and ready and trial and ota.get('accept') and not staged))
        self.rollback.setEnabled(bool(ip and ready and trial and not staged))
        self.settings_button.setEnabled(ready)
        for item in self.source_group.buttons():
            item.setEnabled(ready)
        self.clip_choice.setEnabled(ready)
        self.reconnect.setEnabled(bool(connected and ready and self.net.get('profiles')))
        self.profile.setEnabled(bool(ready))
        self.command.setEnabled(bool(connected))
        self.read_cpu.setEnabled(bool(product and ready and not self.playing))
        self.refresh_record()

    def set_fan(self, value):
        self.saved_notice_timer.stop()
        with QSignalBlocker(self.slider):
            self.slider.setValue(value)
        self.show_fan_target(value)
        if self.worker:
            self.worker.fan(value)

    def show_fan_target(self, duty):
        paused = self.playing and not self.connection.get('tasklog')
        self.rpm.detail.setText(f'Target {duty}%' + (' · paused' if paused else ''))

    def drag_fan(self, value):
        now = time.monotonic()
        if now - self.last_drag >= 0.25:
            self.last_drag = now
            self.set_fan(value)

    def keyboard_fan(self, value):
        if not self.slider.isSliderDown():
            self.set_fan(value)

    def load_clip_list(self):
        """Fill the clip selector from clips.json; hide it when there is no list or it cannot be read."""
        self.clips, problem = (), ''
        try:
            self.clips = load_clips(CLIP_LIST)
        except (ValueError, OSError) as error:
            problem = str(error)
        with QSignalBlocker(self.clip_choice):
            self.clip_choice.clear()
            for item in self.clips:
                self.clip_choice.addItem(item.name if item.available else f'{item.name} (file missing)')
                self.clip_choice.setItemData(self.clip_choice.count() - 1, item.note, Qt.ItemDataRole.ToolTipRole)
            current = next((i for i, item in enumerate(self.clips)
                            if (item.pack, item.clip) == (self.settings.pack, self.settings.clip)), -1)
            self.clip_choice.setCurrentIndex(current)
            if current < 0 and self.clips:
                # The saved pack is not in the list: show it as the current choice without losing it.
                self.clip_choice.addItem(f'{self.settings.clip} (settings)')
                self.clip_choice.setCurrentIndex(self.clip_choice.count() - 1)
        self.clip_choice.setVisible(bool(self.clips))
        if problem:
            self.status.setText(f'Clip list ignored: {problem}')

    def change_clip(self, index):
        if not 0 <= index < len(self.clips):
            return
        item = self.clips[index]
        if not item.available:
            self.status.setText(f'{item.pack} is missing. Build it or remove it from the clip list.')
            return
        if (item.pack, item.clip) != (self.settings.pack, self.settings.clip):
            self.settings = replace(self.settings, pack=item.pack, clip=item.clip)
            if self.worker:
                self.worker.settings = self.settings
            try:
                save(self.settings_path, self.settings)
            except (OSError, ValueError) as error:
                self.status.setText(f'Clip selected for this session. Could not save settings: {error}')

    def change_source(self, source):
        if source != self.settings.source:
            self.settings = replace(self.settings, source=source)
            try:
                save(self.settings_path, self.settings)
            except (OSError, ValueError) as error:
                self.status.setText(f'Clip source selected for this session. Could not save settings: {error}')

    def request(self, action, value=None):
        if self.worker and not self.busy:
            self.busy = True
            self.looping = action == 'video_loop'
            self.stop_requested = action in ('highlight', 'video', 'video_loop', 'verify', 'install')
            self.record_blocked = self.stop_requested
            if action in ('highlight', 'video', 'video_loop'):
                self.summary.clear()
                self.status.setText('Preparing the clip…')
            self.refresh_controls()
            self.worker.submit(action, value, source=self.settings.source)

    def stop_clicked(self):
        self.worker.stop_transfer()
        self.stop_requested = False
        self.refresh_controls()
        # The board's own answer follows: "Stopping…" if it ends the play at once, or
        # "Stopping after this loop…" on firmware without POST /asset/stop.
        self.status.setText('Stopping…')

    def reconnect_clicked(self):
        ssid = self.profile.currentText() if self.profile.isVisible() else None
        self.request('reconnect', ssid)
        self.status.setText('Reconnecting Wi-Fi…')

    def send_update(self, action):
        update = self.settings.updates[self.updates.currentIndex()]
        if action == 'install' and self.looping and self.playing and self.worker:
            # The worker is inside the play and does not read its queue: hand the install to it directly.
            if not self.live_busy and self.worker.request_live_install(update):
                self.live_busy = True
                self.status.setText('Installing while the video loops…')
                self.refresh_controls()
            else:
                self.status.setText('The video is still starting. Try Install again in a moment.')
            return
        self.request(action, update)

    def send_tampered(self):
        index = self.updates.currentIndex()
        if not self.settings.updates[index].tampered:
            index = next(i for i, item in enumerate(self.settings.updates) if item.tampered)
        self.updates.setCurrentIndex(index)
        self.send_update('verify')

    def send_raw(self):
        value = self.command.text().strip()
        self.command.clear()
        if not value:
            return
        if WIFI_CREDENTIAL_COMMAND.match(value):
            self.append_console('Use the Wi-Fi credentials file to join a network.')
        elif not value.isascii() or not value.isprintable():
            self.append_console('Enter a single ASCII command.')
        elif self.worker:
            self.worker.submit('raw', value)

    def mask_command(self, value):
        sensitive = WIFI_CREDENTIAL_COMMAND.match(value)
        self.command.setEchoMode(QLineEdit.EchoMode.Password if sensitive else QLineEdit.EchoMode.Normal)

    def refresh_record(self):
        recording = self.recording_since is not None
        can = bool(self.connection.get('board') and self.connection.get('product') and not self.closing
                   and not self.restarting)
        blocked = self.record_blocked or self.playing
        self.record.setEnabled(not self.record_pending and not self.restarting and (recording or (can and not blocked)))
        with QSignalBlocker(self.record):
            self.record.setChecked(recording or self.record_pending == 'start')
        if self.record_pending:
            self.record.setText({'start': 'Starting…', 'stop': 'Stopping…', 'build': 'Building…'}[self.record_pending])
        elif recording:
            seconds = int(time.monotonic() - self.recording_since)
            self.record.setText(f'● Stop · {seconds // 60:02d}:{seconds % 60:02d}')
            rows = self.worker.recorder.rows if self.worker else 0
            self.record.setToolTip(f'Recording a session · {rows:,} journal entries. Click to stop and save.')
        elif blocked:
            self.record.setText('Record')
            self.record.setToolTip('Recording can start when the video ends.')
        else:
            self.record.setText('Record')
            self.record.setToolTip('Record board telemetry and build a workbook and report.' if can else
                                   'Connect the board to record.')

    def record_clicked(self, checked):
        if not self.worker:
            return
        self.record_pending = 'start' if checked else 'stop'
        self.worker.submit('record_start' if checked else 'record_stop')
        self.refresh_record()

    def finish_recording(self, done=None, error=''):
        starting = self.record_pending == 'start'
        self.record_pending = ''
        self.recording_since = None
        if done:
            self.last_log = done.folder
            self.last_report = done.html
            self.report_button.setEnabled(True)
            self.status.setToolTip(str(done.folder) if done.workbook else done.workbook_error)
            if done.workbook:
                self.status.setText(f'Saved {done.folder.name}: workbook and report')
            else:
                self.status.setText(f'Saved {done.folder.name}: report and journal. '
                                    f'Workbook unavailable. Rebuild with {rebuild_command(done.folder)}')
            self.saved_notice_timer.start(15000)
        elif error:
            message = 'Could not start recording' if starting else 'Recording stopped'
            self.status.setText(f'{message}: {error}')
        self.refresh_record()

    def open_log_folder(self):
        folder = self.worker.recorder.log_dir if self.worker else file_path(self.settings.log_dir)
        QDesktopServices.openUrl(QUrl.fromLocalFile(str(folder)))

    def open_report(self):
        if self.last_report:
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(self.last_report)))

    def toggle_engineering(self, visible):
        self.engineering.setVisible(visible)
        self.fit_scale()

    def light(self, index, error=False, complete=False):
        """Steps before `index` are done; `index` is current, failed or (if complete) done."""
        last = 'error' if error else 'done' if complete else 'current'
        self.steps.set_states('done' if i < index else last if i == index else 'pending'
                              for i in range(len(self.steps.names)))

    def set_message(self, message, failed=False, ok=False):
        if self.progress.property('failed') != failed:
            self.progress.setProperty('failed', failed)
            self.progress.style().unpolish(self.progress)
            self.progress.style().polish(self.progress)
        self.update_message.setText(message)
        color = RED if failed else TEAL if ok else TEXT
        self.update_message.setStyleSheet(f'color: {color};')

    def append_console(self, text, stream=False):
        if stream:
            now = time.monotonic()
            if not self.show_stream.isChecked() or now - self.last_stream_line < 1:
                return
            self.last_stream_line = now
        self.console_lines.append((text, stream))
        self.raw.appendPlainText(text)

    def toggle_stream(self, show):
        if not show:
            self.console_lines = deque((row for row in self.console_lines if not row[1]), maxlen=2000)
            self.raw.setPlainText('\n'.join(text for text, _ in self.console_lines))

    @Slot(str, object)
    def receive(self, event, value):
        if event in ('connection', 'summary', 'net', 'result'):
            # These change what is on screen (buttons, a wrapped summary), so how many thread rows fit.
            self.thread_fit.start()
        if event == 'connection':
            self.connection = value
            self.board.set('Board online' if value['board'] else 'Board offline', 'ok' if value['board'] else 'warn')
            slot = running_slot(value['ota'])
            name = {1: 'A', 2: 'B'}.get(slot.get('slot'))
            version = slot.get('version') or value['version']
            known = [*([version if version.lower().startswith('v') else f'v{version}'] if version else []),
                     *([f'Slot {name}'] if name else [])]
            self.version.set(' · '.join(known), 'idle')
            self.version.setVisible(bool(known))
            running = [*([f'Running {version.removeprefix("v")}'] if version else []), *([f'slot {name}'] if name else [])]
            self.running.setText(' · '.join(running))
            self.show_capability(value.get('flash_mb', 0))
            with QSignalBlocker(self.demo):
                self.demo.clear()
                self.demo.addItems(value['demos'])
                self.demo.setCurrentIndex(-1)
            if not value['board']:
                self.show_net(dict(self.net, state='offline', ip='', rssi=None, channel=None, uptime_ms=None))
                self.spi_errors = self.play_spi_errors = 0
                self.display_link.chart.samples.clear()
                self.show_display_link(None)
                self.speed.chart.samples.clear()
                self.show_receive_rate(None, False)
                self.speed.show_text('—', 'KB/s')
                self.cpu_report.clear()
                self.cpu_report.hide()
            spi_hz = value.get('spi_hz')
            self.display_link.chart.minimum_max = spi_hz / 8_000_000 if spi_hz else 1
            self.show_link()
            self.refresh_controls()
        elif event == 'net':
            self.show_net(value)
        elif event == 'metrics':
            self.show_metrics(*value)
        elif event == 'play_stats':
            self.show_play_stats(value)
        elif event == 'receive_rate':
            self.show_receive_rate(*value)
        elif event == 'display_link':
            self.show_display_link(value)
        elif event in ('fan', 'fan_stream'):
            raw, duty = value[:2]
            if not self.slider.isSliderDown():
                with QSignalBlocker(self.slider):
                    self.slider.setValue(duty)
            self.show_fan_target(duty)
            # A single bad tach sample (twice the real speed) must not spike the chart: show the median of three.
            rpm = value[2] if event == 'fan_stream' else self.rpm_filter.push(raw)
            self.rpm.set(f'{rpm:,}', rpm, duty * 49, unit='RPM')
            self.rpm_rows.append(f'raw {raw:>6,} RPM   shown {rpm:>6,} RPM   duty {duty}%')
            self.fan_text.setPlainText('\n'.join(reversed(self.rpm_rows)))
        elif event == 'play':
            playing, _ = value
            if playing != self.playing:
                self.playing = playing
                self.refresh_controls()
                self.rpm_filter.clear()
                if playing:
                    self.play_spi_errors = 0
                self.show_fan_target(self.slider.value())
                self.show_spi_errors()
        elif event == 'cpu':
            totals, raw = value
            if raw != self.cpu_text.toPlainText():
                scroll = self.cpu_text.verticalScrollBar()
                position = scroll.value()
                self.cpu_text.setPlainText(raw)
                scroll.setValue(position)
            for group, (bar, result) in self.groups.items():
                self.show_cpu_bar(bar, result, totals[group])
        elif event == 'threads':
            self.show_threads(*value)
        elif event == 'cpu_report':
            self.cpu_report.setPlainText(value)
            self.cpu_report.show()
        elif event == 'busy':
            self.busy = value
            if not self.busy:
                self.record_blocked = False
                self.looping = self.live_busy = False
            self.refresh_controls()
        elif event == 'status':
            if self.record_pending != 'build' and not self.saved_notice_timer.isActive():
                self.status.setText(value)
        elif event == 'record_started':
            path, self.recording_since, note = value
            self.record_pending = ''
            self.rpm_filter.clear()
            self.status.setText(f'Recording to {path.name}' + (f' · {note}' if note else ''))
            self.refresh_record()
        elif event == 'record_building':
            self.record_pending = 'build'
            self.recording_since = None
            self.status.setText('Building report…')
            self.refresh_record()
        elif event == 'record_saved':
            self.finish_recording(done=value)
        elif event == 'record_error':
            self.finish_recording(error=value)
        elif event == 'summary':
            self.summary.setText(value)
        elif event == 'log':
            self.append_console(value)
        elif event == 'stream_line':
            self.append_console(value, stream=True)
        elif event == 'bench':
            self.bench.setPlainText(value)
        elif event == 'pack':
            self.light(-1)
            self.show_upload(value, pack=True)
        elif event == 'update_start':
            self.light(0)
            self.progress.setValue(0)
            self.update_message.setToolTip('')
            self.progress.setToolTip('')
            self.update_facts.hide()
            self.set_message('Starting installation…' if value else 'Starting verification…')
        elif event == 'erase':
            state, text = value
            self.update_message.setToolTip('')
            self.update_facts.hide()
            if state == 'start':
                self.progress.setValue(0)
            self.set_message(text, failed=state == 'failed', ok=state == 'done')
        elif event == 'progress':
            self.light(1 if value.sent == value.total else 0)
            self.show_upload(value)
        elif event == 'transfer_done':
            rate, pack_ok = value
            self.update_message.setToolTip('')
            self.progress.setToolTip('')
            if rate is not None:
                self.speed.detail.setText(f'last transfer {rate:,.0f} KB/s')
            if not self.receives_http_stats:
                self.speed.show_text('—', 'KB/s')
            if pack_ok:
                self.progress.setValue(1000)
                self.set_message('Demo clip received', ok=True)
        elif event == 'update_facts':
            self.show_update_facts(value)
            self.thread_fit.start()
        elif event == 'result':
            self.show_result(value)
            if self.live_busy:
                self.live_busy = False
                if value.get('ok') and value.get('staged'):
                    self.stop_requested = False
                self.refresh_controls()
        elif event == 'reboot':
            # A finished rollback leaves no update in flight, so the stepper returns to its start.
            rolled_back = value.startswith('Rolled back')
            self.light(-1 if rolled_back else 5 if value == 'Accepted' else 4 if value.startswith('Trial') else 3,
                       complete=value == 'Accepted')
            self.set_message(value, ok=value == 'Accepted' or rolled_back)

    def show_update_facts(self, facts):
        """The result line under the verdict. A fact never splits across lines: spaces inside one are
        non-breaking and a slash gets a word joiner (Qt would break after it), so a long install line
        wraps only at the dots between facts. text() stays the plain line."""
        parts = []
        for index, fact in enumerate(filter(None, (piece.strip() for piece in facts.split(' · ')))):
            if index:
                parts.append((' · ', 'factsep'))
            parts.append((fact.replace(' ', '\u00a0').replace('/', '/\u2060'), 'facts'))
        self.update_facts.set_parts(parts, facts)
        self.update_facts.setVisible(bool(parts))

    def show_receive_rate(self, rate, supported):
        lost_counter = self.receives_http_stats and not supported
        self.receives_http_stats = supported
        self.speed.setToolTip('Board HTTP bytes per stream interval' if supported else
                              'This image lacks the board count. Transfer progress comes from the PC send queue.')
        if rate is not None:
            self.speed.set(f'{rate:,.0f}', rate, unit='KB/s')
        elif lost_counter:
            self.speed.show_text('—', 'KB/s')

    def show_upload(self, reading, pack=False):
        sent, total, rate = reading.sent, reading.total, reading.kb_s
        self.progress.setValue(min(999, round(1000 * sent / total)) if sent < total else 1000)
        tip = '' if reading.board else 'Progress, rate and ETA use bytes queued by the PC.'
        self.update_message.setToolTip(tip)
        self.progress.setToolTip(tip)
        if not reading.board:
            self.speed.set(f'{rate:,.0f}', rate, unit='KB/s')
        if sent == total:
            self.set_message('Waiting for board verdict…')
            return
        eta = round((total - sent) / (rate * 1000)) if rate else None
        percent = min(99, int(100 * sent / total))
        prefix = 'Loading demo clip · ' if pack else ''
        self.set_message(f'{prefix}{percent}% · {rate:,.0f} KB/s' + (f' · ETA {eta} s' if eta is not None else ''))

    def show_capability(self, flash_mb):
        """The chip next to the title: what the running image can do with an update."""
        mode = self.ota_mode() if self.connection.get('board') else ''
        text = {'install': 'Install enabled', 'verify': 'Verify only'}.get(mode, '')
        if text and flash_mb:
            text += f' · {flash_mb} MB flash'
        self.capability.set(text, 'ok' if mode == 'install' else 'idle')
        self.capability.setVisible(bool(text))

    def show_link(self):
        """Header pill: the board's Wi-Fi state, with the address when it is up."""
        state, ip = self.net.get('state', 'offline'), self.connection.get('ip')
        if state in ('lost', 'connecting'):
            self.wifi.set(f'Wi-Fi {LINK_STATES[state][0].lower()}', LINK_STATES[state][1])
        else:
            self.wifi.set(f'Wi-Fi {ip}' if ip else 'Wi-Fi offline', 'ok' if ip else 'warn')

    def show_net(self, net):
        changed = (net.get('state'), net.get('profiles')) != (self.net.get('state'), self.net.get('profiles'))
        self.net = net
        state = net.get('state', 'offline')
        self.link.set(*LINK_STATES[state])
        up = state == 'connected'
        dash = '—'
        self.ssid.set_full(net.get('ssid') or dash)
        self.ip.set_full(net.get('ip') or dash if up else dash)
        rssi = net.get('rssi') if up else None
        self.rssi.set_full(f'{rssi} dBm' if rssi is not None else dash)
        self.bars.set_bars(signal_bars(rssi))
        self.channel.set_full(str(net['channel']) if up and net.get('channel') else dash)
        self.link_clock = (net['uptime_ms'], time.monotonic()) if up and net.get('uptime_ms') is not None else None
        self.show_uptime()
        self.sent.set_full(bytes_text(net.get('session_bytes', 0)))
        profiles = tuple(net.get('profiles', ()))
        if profiles != tuple(self.profile.itemText(i) for i in range(self.profile.count())):
            with QSignalBlocker(self.profile):
                chosen = self.profile.currentText()
                self.profile.clear()
                self.profile.addItems(profiles)
                self.profile.setCurrentIndex(max(0, self.profile.findText(chosen or net.get('ssid', ''))))
        self.profile.setVisible(len(profiles) > 1)
        self.show_link()
        if changed:
            self.refresh_controls()

    def show_uptime(self, now=None):
        if self.link_clock is None:
            self.link_up.set_full('—')
        else:
            ms, read_at = self.link_clock
            self.link_up.set_full(uptime_text(ms + ((now or time.monotonic()) - read_at) * 1000))

    def show_metrics(self, sample, playing):
        fps = sample.fps(playing)
        self.fps.set(f'{fps:.1f}', fps, unit='fps')
        self.cpu.set(f'{sample.cpu:.0f}', sample.cpu, unit='%')

    def show_play_stats(self, stats):
        suffix = '' if stats['playing'] else ' · last play'
        self.timing_caption.setText('Frame timing' + suffix)
        self.audio_caption.setText('Audio' + suffix)
        p99 = stats['p99_us']
        self.show_p99(p99)
        late, dropped = stats['late'], stats['dropped']
        still, worst = stats.get('still_ms', 0), stats.get('worst_gap_ms', 0)
        text = f'late {late} · dropped {dropped}'
        # A picture that stands still (a slot erase, a stalled decoder) shows in no frame-time figure.
        if still >= STILL_MS:
            text += f' · STILL {still / 1000:.1f} s'
        elif worst >= STILL_MS:
            text += f' · longest still {worst / 1000:.1f} s'
        self.frame_counts.setText(text)
        self.frame_counts.setStyleSheet(f'color: {AMBER};' if late or dropped or worst >= STILL_MS else '')
        fmt = stats['audio_format']
        if fmt:
            hz, channels = fmt
            channel_text = {1: 'mono', 2: 'stereo'}.get(channels, f'{channels} ch')
            fmt = f'{hz / 1000:g} kHz {channel_text}'
        if stats['audio']:
            audio = f'Playing {fmt}' if fmt else 'Playing'
        elif stats['playing']:
            audio = 'Starting…' if fmt else 'No audio'
        else:
            # Between plays the tile keeps the last play's figures, so the state names that play too.
            audio = f'Played {fmt}' if fmt else 'No audio'
        self.show_audio(audio)
        underruns = stats['underruns']
        self.underruns.setText(f'{underruns} underrun' + ('s' if underruns != 1 else ''))
        self.underruns.setStyleSheet(f'color: {RED}; font-weight: 700;' if underruns else '')
        low, ring = stats['min_ring'], stats['ring']
        self.buffer_min.setText(f'buffer min {low}/{ring}' if low is not None and ring else '')

    def show_p99(self, p99):
        """The frame-time reading: the number big, the 33.3 ms budget (30 fps) as context. Amber past the budget."""
        if p99 is None:
            self.p99.set_parts([('p99 ', 'tunit'), ('—', 'tnum', DIM)])
        else:
            ms = p99 / 1000
            self.p99.set_parts([('p99 ', 'tunit'), (f'{ms:.1f}', 'tnum', AMBER if ms > 33.3 else None),
                                (' ms of 33.3', 'tunit')])

    def show_audio(self, text):
        """The audio state word big (teal while playing), its format in the smaller type."""
        word, _, detail = text.partition(' ')
        if word in ('Playing', 'Played'):
            self.audio_state.set_parts([(word, 'tnum', TEAL if word == 'Playing' else MUTED),
                                        (' ' + detail if detail else '', 'tunit')], text)
        else:
            self.audio_state.set_parts([(text, 'tnum', DIM)])

    def show_display_link(self, reading):
        """Display link card. Without counters (older image, or no board) it stays in place but greyed."""
        supported = reading is not None
        sample, errors = reading if supported else (None, 0)
        if errors:
            self.spi_errors += errors
            if self.playing:
                self.play_spi_errors += errors
        self.show_spi_errors()
        spi_hz = self.connection.get('spi_hz')
        maximum = spi_hz / 8_000_000 if spi_hz else 0
        if not supported:
            hint = 'Not reported by this image' if self.connection.get('board') else ''
            self.display_link.detail.setText(hint)
        else:
            self.display_link.detail.setText(f'of {maximum:.1f} MB/s' if maximum else '')
        if sample is not None and sample.spi_kb_s is None and getattr(self, 'link_has_reading', False):
            # The interval right after a SYS RESET (every play now starts with one) has no delta. Keep the
            # last reading rather than flashing a dash at the start of each play.
            return
        if sample is None or sample.spi_kb_s is None:
            self.display_link.show_text('—', 'MB/s')
            self.link_bar.setValue(0)
            self.link_busy.setText('—' if supported else '')
            self.link_has_reading = False
            return
        self.link_has_reading = True
        rate = sample.spi_kb_s / 1000
        self.display_link.set(f'{rate:.2f}', rate, unit='MB/s')
        self.link_bar.setValue(round(1000 * min(1.0, rate / maximum)) if maximum else 0)
        self.link_busy.setText(f'{sample.spi_busy_pct:.0f} % busy')

    def show_spi_errors(self):
        errors = self.play_spi_errors if self.playing else self.spi_errors
        unit = 'error' if errors == 1 else 'errors'
        self.link_errors.setText(f'{errors} SPI {unit}' if errors else '')

    def show_cpu_view(self, index, checked):
        if not checked:
            return
        threads = index == 1
        self.group_view.setVisible(not threads)
        self.thread_view.setVisible(threads)
        # Threads view: the number moves up beside the caption and the chart makes room for the rows.
        self.cpu.set_inline(threads)
        self.cpu.chart.setVisible(not threads)
        self.thread_fit.start()
        if not threads:
            self.cpu_free.setText('')
        elif self.free_text:
            self.cpu_free.setText(self.free_text)

    @staticmethod
    def show_cpu_bar(bar, result, pct):
        bar.setValue(max(0, min(1000, round(pct * 10))))
        result.setText(f'{pct:.0f}%')

    def fit_threads(self):
        """Show as many thread rows as the screen holds without scrolling: all 8 where there is room, fewer
        (the rest folded into Other) at 1280x720. Names are never elided to make room."""
        if self.cpu_view.checkedId() != 1:
            return
        scroll = self.centralWidget()
        main = scroll.widget().layout()
        for limit in range(THREAD_LIMIT, 0, -1):
            self.thread_limit = limit
            if self.last_threads:
                self.show_threads(*self.last_threads)
            # Layout caches only drop when the geometry change is propagated and the layout request delivered.
            self.thread_view.updateGeometry()
            QApplication.sendPostedEvents(None, QEvent.Type.LayoutRequest)
            # Wrapped text (the summary, the update verdict) needs more height at a narrow width.
            needed = max(main.minimumSize().height(), main.minimumHeightForWidth(scroll.viewport().width()))
            if needed <= scroll.viewport().height():
                break
        else:
            # Nothing fits (Engineering open on a small screen): the page scrolls anyway, so keep a useful list.
            self.thread_limit = 4
            if self.last_threads:
                self.show_threads(*self.last_threads)

    def show_threads(self, rows, other, free):
        """The busiest threads; rows past `thread_limit` are folded into Other so the bars still add up."""
        self.last_threads = (rows, other, free)
        shown = rows[:self.thread_limit]
        other += sum(pct for _, pct in rows[self.thread_limit:])
        for i, widgets in enumerate(self.thread_rows):
            visible = i < len(shown)
            for widget in widgets:
                widget.setVisible(visible)
            if visible:
                name, pct = shown[i]
                caption, bar, result = widgets
                caption.set_full(THREAD_NAMES.get(name, name))
                # The board's own task name is the tooltip; set_full only adds one for long texts.
                caption.setToolTip(name)
                self.show_cpu_bar(bar, result, pct)
        self.show_cpu_bar(*self.other_threads, other)
        self.free_text = f'{free:.0f}% free'
        if self.cpu_view.checkedId() == 1:
            self.cpu_free.setText(self.free_text)

    def show_result(self, result):
        self.result_text.setPlainText(json.dumps(result, indent=2))
        reason = result.get('reason', 'unknown')
        if result.get('ok'):
            staged = result.get('staged')
            self.light(2 if staged else 1, complete=True)
            self.progress.setValue(1000)
            self.set_message('Written · ready to reboot' if staged else 'Authentication passed', ok=True)
        elif reason == 'tag':
            self.light(1, True)
            self.set_message('Rejected: authentication failed (tag)', True)
        elif reason == 'cancelled':
            self.set_message('Upload stopped')
            if not self.playing and not self.saved_notice_timer.isActive():
                self.status.setText('Upload stopped.')
        else:
            self.light(1, True)
            self.set_message(f'Update failed ({reason})', True)

    def open_settings(self):
        self.saved_notice_timer.stop()
        dialog = SettingsDialog(self.settings, self.settings_path, self)
        if dialog.exec():
            self.settings = dialog.settings
            with QSignalBlocker(self.updates):
                self.updates.clear()
            self.connection = {}
            self.speed.chart.minimum_max = max(300, self.settings.rate * 1.2)
            if self.worker:
                self.restarting = True
                self.worker.close()
            else:
                self.start_worker()
            self.refresh_controls()

    def fullscreen(self):
        self.showNormal() if self.isFullScreen() else self.showFullScreen()

    def refresh(self):
        now = time.monotonic()
        for metric in (self.fps, self.display_link, self.cpu, self.rpm, self.speed):
            metric.chart.refresh(now)
        self.show_uptime(now)
        if self.recording_since is not None:
            self.refresh_record()
        if self.worker and not self.worker.is_alive():
            self.worker = None
            if self.closing:
                self.close()
            elif self.restarting:
                self.restarting = False
                self.record_pending = ''
                self.start_worker()

    def closeEvent(self, event):
        if self.worker and self.worker.is_alive():
            self.worker.close()
            self.closing = True
            self.status.setText('Closing after the board finishes…')
            self.refresh_controls()
            event.ignore()
        else:
            super().closeEvent(event)
