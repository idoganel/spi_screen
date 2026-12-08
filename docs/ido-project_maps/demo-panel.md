# How the Windows demo panel drives the board

[Project overview](README.md) · [Wi-Fi, OTA and flash](wifi-ota-and-flash.md) · [Telemetry and benchmarks](telemetry-and-benchmarks.md)

The demo panel is a Python and PySide6 desktop application. It uses the board's UART console for playback and display commands and its HTTP service for transfers and update controls. The CC35xx renders the picture on the physical ST7789. The desktop app shows the status and measurements returned by the board, while the [Windows LVGL simulator](lvgl-and-display.md) runs the shared UI itself. [Panel launcher](../../tools/demo_gui.py) · [Board worker](../../tools/demo_gui/workers.py)

## Who owns each connection

| Part | What it does |
| --- | --- |
| Qt window | Handles clicks, stores the selected source, and shows status, charts, and controls. A click queues an action with the selected source. Worker events reach the window through a queued Qt signal, so widget updates run on the UI thread. |
| Board worker | Owns the serial port, sends console commands, and reads replies and unsolicited `SYS t=` telemetry from the same byte stream. The protocol parser routes asynchronous rows to their consumers while waiting for a command reply. |
| Network worker | Runs one queued HTTP operation at a time. The board worker can keep reading serial and updating the screen while this worker sends a file or waits for an HTTP reply. |

[Window and signal](../../tools/demo_gui/window.py#L707-L731) · [Serial protocol](../../tools/demo_gui/protocol.py#L29-L100) · [Network queue](../../tools/demo_gui/workers.py#L99-L150)

## From launch to a ready panel

1. Start from the repository root with `python -B tools/demo_gui.py`. **Settings** stores the COM port, baud, credentials file path, clip and pack choices, update list, rate cap, and session output path. The checked-in defaults include COM17, 4,000,000 baud (subject to `CC35_BAUD` when unspecified), and a 250 KB/s rate cap. An existing settings file or `--settings PATH` can change those values. [Setting defaults and validation](../../tools/demo_gui/settings.py) · [Operating guide](../demo-gui.md#settings)
2. The board worker opens UART and probes the configured baud, with a 115,200 fallback for legacy images. It asks `BENCH INFO` for the firmware version, build capabilities, and OTA mode. A lite image without that command answers `SYS VERSION`. The product worker asks for `SYS LOG 500 tasks` and falls back to the basic stream if the firmware rejects the task stream. [Baud detection](../../tools/serial_config.py#L31-L54) · [Board discovery](../../tools/demo_gui/workers.py#L522-L585)
3. `WIFI STATUS` gives the panel the board's address if it is already joined. The worker can join with the saved profile over UART, then use the returned IP for HTTP. It calls `GET /ota/status` to learn the running slot, trial state, and reboot eligibility on installing images. The header reports serial and Wi-Fi state independently, so a board can be connected while Wi-Fi is offline. [Link check and OTA discovery](../../tools/demo_gui/workers.py#L456-L521) · [Network card](../demo-gui.md#network-card)

`BENCH INFO` values `ota=verify` and `ota=install` are the primary capability signals. For older images the panel infers install support from a running-slot status or a recognized lite SIV build. Trial actions depend on a current status response. Both highlights require the product and Wi-Fi. Plain video can use a clip that is already on the board even when Wi-Fi is offline. [Capability fallback and button gating](../../tools/demo_gui/window.py#L1221-L1273) · [Firmware build variants](wifi-ota-and-flash.md#the-running-image-determines-what-can-be-updated)

## What the controls send

| Control | What happens |
| --- | --- |
| **RAM** | Selects the uploaded pack in PSRAM at play time with `ASSET SRC psram`. `ASSET LIST` checks the clip and required audio track. When the firmware reports the pack size and there is a local file, the worker also compares byte counts. If the pack or required entries are unavailable, it uploads the configured pack with `POST /pack` and checks again. |
| **Flash** | Sends `ASSET SRC flash` at play time and finds `flash_clip` with `ASSET LIST`, where this source is called `builtin`. An absent clip or required audio track is reported as an error. Choosing Flash leaves the PSRAM upload available for later. |
| **Video** | Plays one loop with `ASSET PLAY <clip> 1`. Playback uses the matching audio track if the selected clip has one. |
| **Video + audio + update** | Plays the selected clip with audio and starts `POST /ota/verify` once playback is underway. |
| **Video + update** | Uses `ASSET PLAY <clip> <loops> noaudio` and the same verify route. If the board rejects the silent option as unsupported or starts A/V anyway, the panel disables this highlight for the current connection. |
| **Fan screen**, **LVGL demo**, fan presets and slider | **Fan screen** sends `LV RESUME`, `LV SCENE fan`, and `LV DEMO live`. The demo menu sends `LV SCENE <name>` for a scene advertised by the build. Presets and slider queue the latest duty request, which the board worker sends as `FAN <duty>` when it is back in its idle command loop. |
| **Verify**, **Send tampered file**, **Install** | Verify uses the selected file on `POST /ota/verify`. The negative-test control selects a configured file flagged as tampered and sends it through Verify. A `tag` result appears as an authentication failure. Install uses `POST /ota/install` and is available for installing builds with Wi-Fi ready, a suitable file selected, and no trial or pending reboot. |
| **Reboot**, **Accept**, **Rollback** | **Reboot** sends `POST /ota/reboot` for a staged action. Accept and Rollback send `POST /ota/accept` or `POST /ota/reject`, then request the reboot. The worker reconnects over UART and Wi-Fi and reads the running slot to confirm the outcome. |
| **Reconnect** | Runs the UART Wi-Fi helper with `WIFI LEAVE` and `WIFI JOIN`, using the selected saved network profile first. |

[Play selection and command dispatch](../../tools/demo_gui/workers.py#L750-L852) · [Controls and click handlers](../../tools/demo_gui/window.py#L1221-L1376) · [Reboot coordinator](../../tools/demo_gui/workers.py#L1142-L1195) · [Wi-Fi helper](../../tools/wifi.py#L69-L80)

## One highlight from click to completion

Consider **Video + audio + update** with a RAM clip. There are two parallel activities after the clip starts, playback driven over UART and a package verify driven over HTTP.

```mermaid
sequenceDiagram
    participant Q as Qt window
    participant S as Board worker over UART
    participant H as Network worker over HTTP
    participant B as CC35xx
    Q->>S: Queue A/V highlight and selected source
    S->>B: Select PSRAM and list clip
    opt The pack needs loading
        S->>H: Queue pack upload
        H->>B: POST /pack
        S->>B: Select PSRAM again and check clip
    end
    S->>B: Reset counters, set log period, pause LVGL
    S->>B: ASSET PLAY clip loops
    B-->>S: SYS samples report video frames
    S->>H: Queue verification after overlap delay
    H->>B: POST /ota/verify
    par Verification finishes
        B-->>H: Update verdict
    and Playback finishes
        B-->>S: Final playback result
        S->>B: Resume LVGL
    end
    S-->>Q: Highlight summary
```

1. The worker uses the **first untampered** entry in the settings update list for both highlights. The update card's current picker selection applies to standalone Verify and Install. The worker estimates the time needed from file size and rate cap, adds headroom, and raises the loop count if needed. For example, a 4.75 MB package at 250 KB/s estimates 19 s of transfer. With a five-second clip, the current formula requests at least seven loops (35 s) to leave time for overlap. The estimate sizes the playback window. The board controls actual throughput. [Update selection](../../tools/demo_gui/settings.py#L24-L41) · [Overlap and loop sizing](../../tools/demo_gui/workers.py#L987-L1024)
2. The worker sends `SYS RESET`, reapplies the live or recording stream period, and sends `LV PAUSE`. Pausing LVGL drains its display work and releases the shared draw buffers before direct video takes over. A recorded play on firmware advertising `trace=1` also resets and enables the board trace. The board worker waits for the `ASSET PLAY` reply while it still reads the stream. [Playback setup](../../tools/demo_gui/workers.py#L1025-L1057) · [Display ownership](lvgl-and-display.md)
3. About one second after the first telemetry sample showing video frames, the board worker queues verify. Progress uses the board-received byte counter when available, with PC-send progress as a fallback. The HTTP reply normally supplies the result. If the connection fails before the response arrives, the worker also checks for the OTA verdict on UART. [Transfer and progress handling](../../tools/demo_gui/workers.py#L854-L938) · [Frame-based trigger](../../tools/demo_gui/workers.py#L1005-L1018)
4. When playback returns, the worker sends `LV RESUME`, collects any recorded trace, and joins the playback and verify results for the summary. It resumes the existing LVGL scene. If playback times out before the console can safely accept another command, the worker retains a pending resume for reconnection. The HTTP verdict and final playback reply can arrive in either order. [Play results and cleanup](../../tools/demo_gui/workers.py#L1057-L1135) · [Reconnect recovery](../../tools/demo_gui/workers.py#L561-L576)

## Stop and recording have separate controls

**Stop** in the Highlights strip sets a cancellation request. During an update, the worker closes the active transfer socket. During playback it queues `POST /asset/stop` behind that transfer on the HTTP worker, and retries briefly if the board has yet to enter playback. The firmware checks the stop flag in the playback loop and fades the audio if it is playing. The normal finish path resumes LVGL. If the route is missing or unreachable, the panel reports **Stopping after this loop…** and waits for the running play command to return. [Stop coordinator](../../tools/demo_gui/workers.py#L314-L352) · [HTTP stop handler](../../platform/cc35xx/web.c#L295-L303) · [A/V fade](../../platform/cc35xx/av_player.c#L265-L283)

**Record** is a checkable button in the header. Start it before the play to capture the full run. It requests `SYS LOG 250 tasks` where supported, opens a session directory, and writes `journal.jsonl` line by line. Stop recording after the play returns to capture the final result and trace. A stop during playback can close the journal before those records arrive. The report worker generates `report.html` and, when workbook creation succeeds, `session.xlsx`. **Report** opens the saved HTML, and **Logs** opens the session root. The source of each chart and the differences between processing time, presentation gaps, and true skipped frames are described in the companion. [Recording and report guide](../demo-gui.md#session-recording) · [Recorder](../../tools/demo_gui/recorder.py) · [Telemetry and benchmarks](telemetry-and-benchmarks.md)

## Rehearse with the repository replay

```powershell
python -B tools/demo_gui.py --replay tests/fixtures/demo_gui/showcase.log
```

Replay substitutes a synthetic serial port and HTTP adapter inside the ordinary desktop app. Use it to see the highlight sequence, the progress and verdict updates, and the dashboard layout without a connected board. Its timings and counters come from the replay model. For performance numbers use the board experiments, and for reports from captured runs use the committed GUI7 fixtures. [Replay adapter](../../tools/demo_gui/replay.py) · [Interactive replay guide](../demo-gui.md#replay) · [GUI7 fixture coverage](../tasks/GUI7.md#acceptance-criteria)
