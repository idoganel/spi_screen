"""Shared field names, units and provenance for the report writers."""

from .analysis import GROUPS, cpu_column


START = (('time_s', 'Start (s)'), ('clock', 'Local start (ISO 8601)'), ('kind', 'Kind'))
PLAY = (*START, ('play', 'Play (#)'), ('clip', 'Clip'), ('source', 'Source'),
        ('duration_s', 'Duration (s)'), ('frames', 'Frames (count)'), ('fps', 'FPS (frames/s)'),
        ('gap_p50_ms', 'Gap p50 (ms)'), ('gap_p99_ms', 'Gap p99 (ms)'), ('gap_max_ms', 'Worst gap (ms)'),
        ('still_s', 'Still picture (s)'), ('gaps_over50', 'Gaps >50 ms (count)'),
        ('gaps_over100', 'Gaps >100 ms (count)'), ('late', 'Late (count)'), ('dropped', 'Dropped (count)'),
        ('underruns', 'Underruns (count)'), ('cpu_pct', 'Avg board CPU (%)'))
UPDATE = (*START, ('file', 'Update file'), ('size_bytes', 'File size (bytes)'), ('result', 'Result'),
          ('duration_s', 'Duration (s)'), ('erase_ms', 'Erase/start (ms)'), ('longest_write_ms', 'Longest write (ms)'),
          ('stalls', 'Stalls (count)'), ('data_kb_s', 'Data rate (KB/s)'), ('cpu_pct', 'Avg board CPU (%)'),
          ('transfer_cpu_pct', 'Wi-Fi + update CPU (%)'))
SUMMARY = tuple(dict((*PLAY, *UPDATE)).items())
PHASE_TABLE = (
    ('play', 'Play (#)'), ('phase', 'Phase'), ('start_s', 'Play start (s)'), ('end_s', 'Play end (s)'),
    ('duration_s', 'Duration (s)'), ('fps', 'FPS (frames/s)'), ('gap_p50_ms', 'Gap p50 (ms)'),
    ('gap_p99_ms', 'Gap p99 (ms)'), ('gap_max_ms', 'Worst gap (ms)'), ('still_s', 'Still picture (s)'),
    ('late', 'Late (count)'), ('underruns', 'Underruns (count)'), ('receive_kb_s', 'Board receive (KB/s)'),
    ('cpu_pct', 'Avg board CPU (%)'))
TIMELINE = tuple((key.split()[0], key) for key in (
    'time_s', 'clock (ISO 8601)', 'phase', 'fps (frames/s)', 'frames (count)', 'frame_gap_max_ms',
    'gaps_over50 (count)', 'late (count)', 'dropped (count)', 'underruns (count)', 'audio_on (0/1)',
    'cpu_total_pct', *(cpu_column(group) for group in GROUPS), 'receive_kb_s', 'spi_kb_s', 'spi_busy_pct',
    'fan_rpm', 'fan_duty_pct', 'wifi_rssi_dbm', 'heap_min_bytes', 'ota_state', 'erase_ms', 'video_age_ms',
    'ui_scene', 'ui_demo', 'ui_fps (frames/s)', 'ui_busy_pct', 'ui_age_ms'))
FRAMES = (('play', 'Play (#)'), ('t_play_s', 't_play_s'), ('time_s', 'time_s'), ('gap_ms', 'gap_ms'),
          ('late', 'late (0/1)'), ('capped', 'capped (0/1)'), ('phase', 'Phase'))
TIME = (('time_s', 'time_s'), ('clock', 'clock (ISO 8601)'))
EVENTS = (*TIME, ('event', 'Event'), ('detail', 'Detail'), ('play', 'Play (#)'), ('update', 'Update (#)'))
SESSION = (('key', 'Fact'), ('value', 'Value'))

SUMMARY_COMMENTS = {
    'time_s': 'Panel monotonic clock, seconds since Record. Local clock is captured at the same event.',
    'duration_s': 'Board play_t_ms, elapsed_us or ms_total when present. Otherwise panel elapsed time.',
    'frames': 'Board play result, else trace frame count or the sum of recorded stream counts.',
    'fps': 'Board achieved_fps when present. Otherwise frames divided by duration.',
    'gap_p50_ms': 'Board gap_us_p50 when present, otherwise the panel percentile from trace gaps.',
    'gap_p99_ms': 'Board gap_us_p99 when present, otherwise the panel percentile from trace gaps.',
    'gap_max_ms': 'Board gap_us_max when present. A longer legacy trace hold overrides the board maximum.',
    'still_s': 'Board held_ms when present. Otherwise the panel sums trace gaps longer than 100 ms.',
    'gaps_over50': 'Board over50 when present. Otherwise the panel counts trace gaps longer than 50 ms.',
    'gaps_over100': 'Board over100 when present. Otherwise the panel counts trace gaps longer than 100 ms.',
    'late': 'Board play result when present. Otherwise the panel sums interval counts.',
    'dropped': 'Board play result when present. Otherwise the panel sums interval counts.',
    'underruns': 'Board play result when present. Otherwise the panel sums interval counts.',
    'cpu_pct': '100 minus board idle_pct when present. Otherwise a duration-weighted stream average.',
    'size_bytes': 'Size of the selected update file, falling back to the byte count from the board.',
    'erase_ms': 'Board ms_start includes slot preparation. Otherwise the panel sums stream erase_ms deltas.',
    'transfer_cpu_pct': 'Panel duration-weighted mean of the Wi-Fi and Update task groups during transfer.',
}
REPORT_NOTE = ('Trace and session clocks are aligned to about ±0.25 s. Phases use board trace events where '
               'available. Stream averages use the observed intervals. An empty cell means unavailable.')


def missing_frames(data):
    if data.facts.get('trace_supported') is False:
        return 'This firmware does not report a board trace.'
    return 'No complete frame trace was recorded.'


def missing_tasks(data):
    if data.facts.get('task_stream') is False:
        return 'This firmware has no per-task stream.'
    return 'No per-task snapshots were recorded.'
