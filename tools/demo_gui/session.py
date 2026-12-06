"""Select report-safe values from the board worker and journal them."""

from .protocol import RpmFilter, counter_delta, running_slot


PLAY_KINDS = {None: 'video', True: 'highlight', False: 'highlight_noaudio'}
BOARD_COUNTERS = ('late', 'dropped', 'missed', 'spi_errors', 'over33', 'periods', 'http_bytes', 'erase_ms')


class SessionLog:
    def __init__(self, recorder):
        self.recorder = recorder
        self.rpm_filter = RpmFilter()
        self.wifi = {}
        self.wifi_at = None
        self.ota_state = 'idle'
        self.play_id = self.update_id = 0
        self.play = self.update = None
        self.fan = {}
        self.ui = {}
        self.ui_at = None

    def start(self, facts):
        self.play_id = self.update_id = 0
        self.ui, self.ui_at = {}, None
        path = self.recorder.start(facts)
        if self.wifi:
            self.recorder.append('held', group='wifi', values=self.wifi)
        return path

    def stream_fan(self, reading):
        raw, duty = reading
        rpm = self.rpm_filter.push(raw)
        self.fan = dict(fan_rpm_raw=raw, fan_rpm=rpm, fan_duty_pct=duty)
        return raw, duty, rpm

    def task_sample(self, sample, load):
        groups, tasks, ms = load
        self.recorder.append('tasks', board_t_ms=sample.t, window_ms=ms,
                             groups=groups, values=tasks, susp_us=sample.susp_us, susp_max_us=sample.susp_max_us)

    def sample(self, row, previous, sample, groups, discarded, playing):
        if discarded:
            self.recorder.event('counters_reset')
        values = dict(self.fan, ota_state=self.ota_state, heap_min_bytes=row.get('heap_min'),
                      audio_on=row.get('i2s_running'), video_age_ms=row.get('video_age_ms'),
                      groups=groups, wifi_rssi_dbm=self.wifi.get('wifi_rssi_dbm'))
        self.fan = {}
        if self.wifi_at is not None:
            values['wifi_age_ms'] = round((self.recorder.clock() - self.wifi_at) * 1000)
        if self.ui_at is not None:
            values.update(self.ui, ui_age_ms=round((self.recorder.clock() - self.ui_at) * 1000))
        if 'vgap_max_us' in row:
            values['frame_gap_max_ms'] = row['vgap_max_us'] / 1000
        if sample is not None:
            values.update(interval_s=sample.seconds, fps=sample.fps(playing),
                          frames=sample.video if playing else sample.frames, gaps_over50=sample.dropped,
                          late=counter_delta(previous, row, 'late'), dropped=counter_delta(previous, row, 'dropped'),
                          underruns=sample.underruns, cpu_total_pct=sample.cpu, receive_kb_s=sample.http_kb_s,
                          receive_bytes=sample.http_bytes, spi_kb_s=sample.spi_kb_s, spi_busy_pct=sample.spi_busy_pct,
                          erase_ms=counter_delta(previous, row, 'erase_ms'))
        self.recorder.append('sample', values=values, board=row, play=self.play)

    def play_start(self, highlight, clip, source, command, traced):
        self.play_id += 1
        self.play = self.play_id
        self.rpm_filter.clear()
        self.recorder.event('play_start', command, play=self.play, kind=PLAY_KINDS[highlight], clip=clip,
                            source=source, traced=traced)

    def play_end(self, stopped):
        if self.play is not None:
            self.recorder.event('play_stopped' if stopped else 'play_end', play=self.play)
            self.play = None
            self.rpm_filter.clear()

    def update_start(self, kind, file):
        self.update_id += 1
        self.update = self.update_id
        self.ota_state = 'downloading'
        self.recorder.event('update_start', file, update=self.update, kind=kind, file=file, play=self.play)

    def update_result(self, result, size, elapsed, cpu):
        ok, reason = result.get('ok'), result.get('reason', 'unknown')
        self.ota_state = ('staged' if result.get('staged') else 'verified') if ok else (
            'cancelled' if reason == 'cancelled' else 'failed')
        self.recorder.event('update_result', 'ok' if ok else reason, update=self.update,
                            values=result, size_bytes=size or None, elapsed_s=elapsed, transfer_cpu_pct=cpu)
        self.update = None

    def connection(self, value, info):
        if value['board']:
            slot = running_slot(value['ota'])
            self.recorder.facts(firmware=slot.get('version') or value['version'], slot=slot.get('slot'),
                                bench_info=info, task_stream=value['tasklog'])

    def hold_wifi(self, net):
        self.wifi = dict(wifi_state=net.get('state'), wifi_rssi_dbm=net.get('rssi'),
                         wifi_channel=net.get('channel'), wifi_link_uptime_ms=net.get('uptime_ms'))
        self.wifi_at = self.recorder.clock()
        self.recorder.append('held', group='wifi', values=self.wifi)

    def hold_ui(self, reading):
        """The display task's own report (scene, fan demo profile, frames it pushed), held for the samples."""
        self.ui = dict(reading)
        self.ui_at = self.recorder.clock()
        self.recorder.append('ui', values=self.ui)

    def disconnect(self):
        self.wifi, self.fan, self.ui = {}, {}, {}
        self.wifi_at = self.ui_at = None
        self.recorder.event('board_disconnected')
