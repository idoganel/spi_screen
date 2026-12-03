# Task GUI4c: upload progress must count bytes the board received, not bytes Windows buffered

**Starting point:** latest commit. Read first: `AGENTS.md`, `tools/siv_push.py` (`push`), `tools/packpush.py` (`push`), `tools/demo_gui/workers.py` (`Http.update`, `Http.pack`, `BoardWorker.meter`, `transfer`, `start_update`), `tools/demo_gui/session.py` (`on_progress`, `on_pack`, `on_result`), `tools/demo_gui/window.py` (events `progress`, `pack`, `show_speed`), `tests/test_demo_gui*.py`, and any `tests/test_siv_push*`/`test_packpush*` that exist. `docs/demo-gui.md` (Network card, Update card, CSV section).

## Why (board #2X, 2026-12-03)

A panel highlight recorded on the board (verify-only update of `build/mb16/update-0.6.0.0.siv`, 4,768,800 B, rate cap 250 KB/s, Wi-Fi, PC on Windows 11):

- The board received the file over **26.5 s** (its own `http_bytes`: 4,768,951 B; result `kb_s=178`). The new CSV column `http_kb_s` shows 207–246 KB/s per 250 ms.
- The panel's progress callback reported `sent == total` within the first row. The speed meter, and the CSV's `xfer_kb_s`, showed **129,501 KB/s**; `ota_state` was `authenticating` and the progress bar said "Waiting for board verdict…" for the whole 26 s transfer.

Cause: `siv_push.push` and `packpush.push` count a chunk as sent when `connection.send()` returns. Windows send-buffer auto-tuning accepts the whole multi-MB file at once, so "sent" means "copied into the PC's socket buffer", not "received by the board". The board-side rate cap then paces the real transfer. The speed meter is shown to the audience, so this is a demo-visible bug, older than GUI4.

## Goal

Progress and rate (Update card, Network card session bytes, pack upload, CSV `xfer_*` columns, `siv_push.py`/`packpush.py` command-line progress) follow the bytes the board has actually taken, to within about a quarter of a second at the demo rates (125–1,000 KB/s). The transfer itself must not get slower.

## Deliverables

1. **Bounded send buffer.** In both uploaders, open the connection explicitly and set `SO_SNDBUF` on the socket to a small fixed size before sending (start with 64 KiB, a named constant in one shared place). On Windows a fixed `SO_SNDBUF` turns off auto-tuning for that socket, so `send()` blocks once 64 KiB is queued. Explain the choice of size in a comment: at 250 KB/s and a Wi-Fi round trip of a few ms, the bandwidth-delay product is a few KB, so 64 KiB cannot throttle the transfer, and it bounds the progress error to about 0.25 s at 250 KB/s.
   - Keep `socket_context` (the cancel watcher) working, and the existing early-reply handling (`select` on the socket, `getresponse` after a send error).
   - Don't use `sendall` on the whole file or anything else that hides progress.
2. **Panel.** No change to the meter maths unless a test shows it is needed. Check that `on_progress` now moves `ota_state` from `downloading` to `authenticating` only near the end, and that `session_bytes` grows with real progress.
3. **Tests (host, no hardware).** A local TCP server on `127.0.0.1` that reads slowly, with a small `SO_RCVBUF`, for example 2 MB at about 2 MB/s, and answers like the board (the JSON shape `siv_push` and `packpush` expect). Assert:
   - the first progress callback is well below the total;
   - at every callback, `sent` ≤ bytes the server has read + 64 KiB + the server's receive buffer + one chunk;
   - the upload still completes and returns the result.

   Cover both uploaders. Keep each test under about 3 s.
4. **Docs:** one short paragraph in `docs/demo-gui.md` (Update card / CSV `xfer_*`): the rate is the board's receive rate; `http_kb_s` is the board's own count for cross-checking.

## Boundaries

AGENTS.md rules: one task, no git writes, no hardware, COM ports, flashing or network (the loopback test server is fine). Never open `secrets/` or Wi-Fi credential files. No firmware change. `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit `docs/ROADMAP.md`, other task files, or `.theia/`.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes. List every **skipped** test in your report (your sandbox has no PySide6, so name the GUI suites that did not run).
- [ ] The new tests pass 5 times in a row.
- [ ] `py -3.14 -m unittest test_demo_gui test_demo_gui_recorder` from `tests/` passes.

## Board steps for the reviewer

1. Recorded highlight with verify-only update, as on 2026-12-03 (`update-0.6.0.0.siv`, cap 250). Expect:
   - the speed meter about 180–250 KB/s for the whole transfer;
   - the progress bar moving steadily, and "Waiting for board verdict…" only at the end;
   - CSV `xfer_kb_s` close to `http_kb_s` row by row;
   - `ota_state` `downloading` until the last second.
2. The transfer time and the result `kb_s` are unchanged (26.5 s and 178 KB/s on 2026-12-03, ±10 %).
3. A RAM pack upload (`POST /pack`) shows the same gradual progress.

## Final message format

1. Files changed
2. Buffer size chosen and why
3. Commands run, with results and skipped tests
4. Board steps and what to expect
5. Risks
