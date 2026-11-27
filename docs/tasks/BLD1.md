# Task BLD1: Incremental, parallel firmware build (drop FORCE, keep every rebuild correct)

**Starting point:** latest commit. You run in a git worktree and you're the only agent editing it. Read first:

- `AGENTS.md` (all rules, especially 5, 6 and 9)
- `firmware/cc35xx/makefile` (whole file), `scripts/build-fw.ps1`, `scripts/check.ps1`
- `tools/lvgl_sources.py`, `firmware/cc35xx/prepare-siv-ota.py`, `firmware/cc35xx/prepare-hsm-i2s.py`, `firmware/cc35xx/prepare_build.py`, `tools/embed_assets.py`, `firmware/cc35xx/stage-toolbox.ps1`
- `docs/build-here.md` (states "A full build recompiles every object (FORCE rules)")

## Why

Every firmware build recompiles every object: each C rule and `asset_blob.obj` depend on `FORCE` (`makefile:293-297`), and `build-fw.ps1` runs make with no `-j`. A product build takes about 3.6 min on this PC, and about 25 min on the other PC. The owner now builds one variant per experiment (`CC35_HSM_BLOCKING`, `CC35_MEDIA_PRIO`, `CC35_SIV_OTA`, ...), so most of that time is wasted. The owner wants the speed-up **without** ever building stale code. FORCE was probably added because make had no header-dependency tracking: an edit to `lv_conf.h`, an LVGL header, a `ui/` or `common/` header, or a generated SysConfig header would otherwise be missed. Keep that guarantee and remove the cost. A fix attempted on another PC is not trusted; build it here from first principles.

## Facts you need

- Compiler: TI Arm Clang 4.0.4 (`tiarmclang`, clang-based). It supports `-MMD -MP -MF`. Verify that on the real compiler before relying on it, including paths with spaces and the `@file.opt` options from SysConfig.
- make: CCS gmake (`C:/ti/ccs2100/ccs/utils/bin/gmake.exe`). Check its version and whether `-j` / `-O` (output sync) work on Windows.
- The build is recursive: `all: configure`, then `$(MAKE) compile` and `$(MAKE) images` (`makefile:275-279`).
- `configure` runs on every build. It stages the Toolbox, runs SysConfig into `build/fw/syscfg/`, runs the SIV and HSM SDK prepare scripts (they copy and patch SDK sources into the build dir) and regenerates `lvgl_sources.mk` and `lvgl_link.cmd`. If those steps rewrite files with new timestamps every time, dependency tracking will still rebuild everything. Outputs must only change on disk when their content changes (write to a temp file, replace only if different), or the step must run only when its inputs change.
- Variant flags reach the compiler as `-D` options in `CFLAGS` (for example `-DCC35_HSM_BLOCKING=`, `-DCC35_MEDIA_PRIO=`, `-DCC35_SIV_OTA=`, `-DCC35_WIFI=`, `OTA_LITE` defines, `-DCC35_BUILD_ID=` from the git SHA). Changing any of them must recompile the objects that see them. A flags stamp file (CFLAGS plus per-file extra flags, rewritten only when they differ) that the objects depend on is one way. `CC35_BUILD_ID` changes on every commit; handle it so that a new commit doesn't force a full rebuild (for example compile it only into one small translation unit), but the image still reports the right build ID.
- `asset_blob.obj` embeds `ASSET_PACK` (`tools/embed_assets.py`). Rebuild it when the pack file or the selected pack path changes, not on every build.
- Per-file extra flags exist (`HSM_I2S_SDK_CFLAGS`, `SIV_CMAC_CFLAGS`, LVGL `-w $(LVGL_OPT)`, `hif.c` defines, `ti_drivers_config.c -fno-common`). They are part of what an object depends on.
- `build-fw.ps1` counts warnings by scanning `build.log` for `:<line>:<col>: warning:` and fails on any in our files (AGENTS rule 8). With incremental builds an unchanged object isn't recompiled, so its warnings would vanish from the log. The count must stay complete: for example keep each object's compiler diagnostics in a side file (`<obj>.diag`) next to it and have the script aggregate all side files for the current object list. With `-j`, diagnostics in the log must not interleave mid-line (output sync or per-object files).
- Builds live in `build/fw` (product variants), `build/ota-lite/<version>/<variant>/` (lite) and other dirs `build-fw.ps1` chooses. Several variants share `build/fw` today. Switching variants in the same dir must rebuild exactly what changed. Don't add per-variant dirs unless you justify it; if you do, every script and doc that reads `build/fw/toolbox/...` must keep working.
- `-Clean` must still give a from-scratch build.

## Boundaries

- No git writes, no hardware, COM ports, flashing, probe or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9: no inline PowerShell bursts, never copy-and-run executables.
- Don't change firmware C sources, `ui/`, `sim/`, `config/`, `docs/ROADMAP.md`, or the two plan files at the repo root, except a single small translation unit for the build ID if you choose that route (say so).
- The signed image must be byte-identical to a FORCE build of the same sources and flags, apart from the build ID if it is the same commit. Show this.

## Deliverables

1. **Makefile:** remove `FORCE` from object rules. Add compiler-generated header dependencies (`-MMD -MP`, `.d` files included with `-include`). Add a flags stamp so a changed `-D` or per-file flag rebuilds the affected objects. Make `configure` outputs content-stable (or input-driven) so an unchanged build regenerates nothing that objects depend on. Keep the link and `images` steps correct: relink when any object, linker command file or library input changes; re-sign when the `.out` changes.
2. **Parallel build:** `build-fw.ps1` passes `-j<N>` (default: logical CPU count, override with a parameter or `MAKE_JOBS`) to the compile step. Keep SysConfig, prepare scripts and Toolbox steps serial if they aren't safe in parallel. Output sync or per-object diagnostic files so logs stay readable.
3. **Warnings:** the warning count in `build-fw.ps1` covers every object in the current link, including objects not rebuilt this time.
4. **Measured timings on this PC** (record in `docs/build-here.md`, replacing the "25 minutes" line with per-PC numbers and the method):
   - cold `-Clean` build, product `CC35_SIV_OTA=1`, before (FORCE, serial) and after (incremental, `-j`)
   - no-change rebuild
   - touch one `platform/cc35xx/*.c`
   - touch `config/lv_conf.h` (must rebuild all LVGL objects and our LVGL users)
   - touch one `common/*.h` header
   - flip `CC35_HSM_BLOCKING=0/1` (must rebuild exactly the files that see it, through the flag stamp)
   - switch product to lite (`CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B VERSION=0.1.0.0`) and back
5. **Correctness proof:** for the product `CC35_SIV_OTA=1` build, compare the signed image from a cold FORCE-equivalent build with an incremental build reached by edits and reverts; they must be byte-identical (same commit). Also prove a header-only edit changes the image when it should (for example a constant in a header that one `.c` uses).
6. **Docs:** `docs/build-here.md` (how incremental builds work, what triggers a rebuild, when to use `-Clean`), and a line in `docs/firmware.md` if it describes the build.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes
- [ ] `scripts/build-fw.ps1 -MakeVariables CC35_SIV_OTA=1` builds with 0 warnings in our files (the existing audit stops on the accepted 64 KiB headroom exception for this image; that's expected), default product builds and passes its audit, lite `CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B VERSION=0.1.0.0` builds and passes its audit
- [ ] No-change rebuild recompiles 0 objects. Each touch case in deliverable 4 rebuilds exactly what it should; list the object counts
- [ ] Byte-identical signed image (deliverable 5)
- [ ] Warning count still complete after a no-change rebuild (show it reports the same as a cold build)

## Final message format

1. Files changed
2. Design: dependency tracking, flag stamp, configure stability, build ID handling, asset blob, `-j` and log handling, anything you kept serial and why
3. Timing table (deliverable 4) with object counts
4. Correctness evidence (deliverable 5) with hashes
5. Commands run with results
6. Risks, not verified, follow-ups
