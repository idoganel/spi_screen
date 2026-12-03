"""Turns the panel's events into CSV log rows (see recorder.py). No Qt."""

from threading import RLock

from .protocol import RpmFilter, running_slot
from .recorder import group_column, task_column

PLAY_KINDS = {None: 'video', True: 'highlight', False: 'highlight_noaudio'}
NO_TRANSFER = dict(xfer_kind=None, xfer_sent_bytes=None, xfer_pc_sent_bytes=None,
                   xfer_total_bytes=None, xfer_kb_s=None)


class SessionLog:
    """Sits between the board worker and the Recorder. `observe` sees every event the worker emits.

    Always-current values (play kind, transfer, OTA state) go in as state. Readings that arrive on their own
    schedule (fan, per-task CPU, Wi-Fi) are held with an age. Tracking continues while no log is open, so a
    recording that starts mid-session begins with the right context.
    """

    def __init__(self, recorder, stopped=lambda: False):
        self.recorder, self.stopped = recorder, stopped
        # The board thread and the HTTP thread both emit events.
        self.lock = RLock()
        self.rpm_filter = RpmFilter()
        self.board_up = self.wifi_state = None
        self.playing = False
        self.connection = {}
        self.net = {}
        self.ota_state = 'idle'
        self.source = None

    def observe(self, kind, value):
        handler = getattr(self, 'on_' + kind, None)
        if handler:
            try:
                with self.lock:
                    handler(value)
            except (KeyError, TypeError, ValueError, AttributeError) as error:
                # A logging fault must never take the panel down: close the log and say so.
                self.recorder.abort(f'Log stopped by an internal error ({type(error).__name__}: {error}).')

    def begin(self):
        """The log was just opened: write the context that no event will repeat."""
        self.recorder.set_state(ota_state=self.ota_state, play_kind=None, **NO_TRANSFER)
        self.apply_connection()
        if self.net:
            self.hold_wifi(self.net)
            self.recorder.set_state(session_bytes=self.net.get('session_bytes'))
        # The first row: record_start with everything known at this moment, before any stream sample.
        self.recorder.snapshot()

    def apply_connection(self):
        value = self.connection
        if not value.get('board'):
            return
        ota = value.get('ota') or {}
        slot = running_slot(ota)
        self.recorder.set_state(fw_version=slot.get('version') or value.get('version') or None,
                                ota_mode=value.get('ota_mode') or None,
                                ota_running_slot=slot.get('slot'),
                                ota_trial=bool(ota.get('trial')) if ota else None)

    def on_connection(self, value):
        self.connection = value
        up, was = bool(value['board']), self.board_up
        self.board_up = up
        self.apply_connection()
        if was is None or up == was:
            return
        if up:
            self.recorder.event('board_connected')
        else:
            for group in ('cpu', 'fan', 'wifi'):
                self.recorder.clear(group)
            self.recorder.mark('board_disconnected')

    def on_net(self, value):
        # Fired by every transfer progress tick too, so only the byte counter and state changes are taken here.
        self.recorder.set_state(session_bytes=value.get('session_bytes'))
        state = value.get('state')
        if self.wifi_state is not None and state != self.wifi_state:
            if state == 'connected':
                self.recorder.event('wifi_up')
            elif state == 'lost':
                self.recorder.event('wifi_lost')
            self.hold_wifi(value)
        self.wifi_state = state
        self.net = dict(value)

    def on_wifi_read(self, value):
        """The board was asked for its link status just now: the only moment the held reading is fresh."""
        self.hold_wifi(value)

    def hold_wifi(self, net):
        self.recorder.hold('wifi', wifi_state=net.get('state'), wifi_ssid=net.get('ssid') or None,
                           wifi_rssi_dbm=net.get('rssi'), wifi_channel=net.get('channel'),
                           wifi_link_uptime_ms=net.get('uptime_ms'))

    def on_cpu_load(self, value):
        """Supply the task interval for the current stream row."""
        if value is None:
            self.recorder.clear('cpu')
            return
        groups, tasks, window_ms = value
        values = {group_column(group): share for group, share in groups.items()}
        for name, share in tasks.items():
            column = task_column(name)
            values[column] = values.get(column, 0.0) + share
        self.recorder.hold('cpu', cpu_window_ms=window_ms, **values)

    def stream_fan(self, value):
        raw, duty = value
        rpm = self.rpm_filter.push(raw)
        self.recorder.hold('fan', fan_rpm_raw=raw, fan_rpm=rpm, fan_duty_pct=duty)
        return raw, duty, rpm

    def on_play(self, value):
        active, highlight = value
        if active == self.playing:
            return
        self.playing = active
        self.rpm_filter.clear()
        if active:
            self.recorder.event('play_start')
            self.recorder.set_state(play_kind=PLAY_KINDS[highlight], source=self.source)
        else:
            self.recorder.event('play_stopped' if self.stopped() else 'play_end')
            self.recorder.set_state(play_kind=None, source=None)

    def on_pack(self, value):
        self.recorder.set_state(xfer_kind='pack', xfer_sent_bytes=value.sent, xfer_pc_sent_bytes=value.pc_sent,
                                xfer_total_bytes=value.total, xfer_kb_s=value.kb_s)

    def on_transfer_done(self, value):
        rate, _ = value
        self.recorder.set_state(**NO_TRANSFER)
        if type(rate) in (int, float):
            self.recorder.set_state(xfer_last_kb_s=rate)

    def on_update_start(self, install):
        self.recorder.event('update_start')
        self.set_ota('downloading', xfer_kind='install' if install else 'verify', xfer_sent_bytes=0,
                     xfer_pc_sent_bytes=0, xfer_total_bytes=None, xfer_kb_s=None)

    def on_progress(self, value):
        self.set_ota('authenticating' if value.sent == value.total else 'downloading', xfer_sent_bytes=value.sent,
                     xfer_pc_sent_bytes=value.pc_sent, xfer_total_bytes=value.total, xfer_kb_s=value.kb_s)

    def on_result(self, result):
        ok, reason = bool(result.get('ok')), str(result.get('reason', 'unknown'))
        self.recorder.event('update_result:ok' if ok else 'update_result:' + reason)
        state = ('staged' if result.get('staged') else 'verified') if ok else \
            'cancelled' if reason == 'cancelled' else 'failed'
        self.set_ota(state, **NO_TRANSFER)

    def on_reboot(self, text):
        if text == 'Rebooting…':
            self.recorder.event('reboot')
            self.set_ota('rebooting')
        elif text == 'Accepted':
            self.set_ota('accepted')
        elif text.startswith('Trial'):
            self.set_ota('trial')
        elif text.startswith('Rolled back'):
            self.set_ota('rolled_back')
        else:
            self.set_ota('idle')

    def set_ota(self, state, **values):
        self.ota_state = state
        self.recorder.set_state(ota_state=state, **values)
