# Task EXP1: export a clean public copy of the repository

**Starting point:** latest commit. Read first: `AGENTS.md`, `README.md`, `docs/build-here.md`, `.gitignore`, `scripts/check.ps1`, `CMakeLists.txt`, `firmware/cc35xx/makefile` (`ASSET_PACK` default), `tools/demo_gui/settings.py` (defaults).

**Boundaries:** no git writes, no COM ports, no network, never open or read `secrets/` (the script must not read it either). Do not change the behaviour of anything in this repo: the only source edits allowed outside the new export files are comments and docs. Write exports only under `build/` while testing.

## Goal

The owner will publish this project as a **new GitHub repository with fresh history**. This repo's history and internal notes stay private. Write a repeatable export: one command builds a clean folder from the current commit, ready for `git init`. It must be rerunnable whenever the code changes, and it must refuse to finish if anything private is left.

## Deliverables

1. **`tools/export_public.py`** (plus a rules file, e.g. `tools/export_public_rules.json`; both private, never exported):
   - `python -B tools/export_public.py --dest <folder> --copyright "<holder>"`. The holder is required (no default): it goes into `LICENSE`.
   - Source: only files tracked by git at `HEAD` (`git ls-files`, contents from `git show HEAD:<path>` or the clean working tree; refuse if tracked files have uncommitted changes, unless `--allow-dirty`). Untracked and ignored files are never exported.
   - Destination: refuse the repo root or any tracked folder. If it exists, it must be empty or contain the marker file the script writes; `--clean` then empties it.
   - Copy an **allowlist** of paths, then apply rewrite rules, then run the leak check. Print a summary: files copied, files rewritten, rules applied per file.
2. **Allowlist** (directories and files):
   - Code: `ui/`, `sim/`, `platform/`, `firmware/`, `common/`, `assets/`, `config/`, `scripts/`, `tools/` (minus the export files), `tests/`, `CMakeLists.txt`, `.gitignore`.
   - `third_party/lvgl/` complete, including its licence file.
   - Docs: `docs/build-here.md`, `firmware.md`, `assets.md`, `audio.md`, `siv-ota.md`, `pinout.md`, `hardware.md`, `demo-gui.md`, `demo-qa.md`, `memory-map.md`, `led-poc.md` (or `led.md` if it has been renamed), and images those docs reference.
   - Leave out a tool, script or test only when it exists purely for internal work (for example Codex launchers, board-handoff helpers) or depends on an excluded file. List each one you leave out, with the reason.
3. **Never exported**, even if the allowlist is changed later (hard-coded deny list): `secrets/`, `claude-memory/`, `.claude/`, `.mcp.json`, `.theia/`, `.codex*`, `AGENTS.md`, `CLAUDE.md`, `docs/tasks/`, `docs/ido-project_maps/`, `docs/ROADMAP.md`, `docs/TODO.md`, `docs/chip-limits.md`, `docs/software-limitations.md`, every `docs/handoff*`, every board-result and debugging log (`board-day1-results.md`, `x1-board-results.md`, `x2-board-results.md`, `m1b-dma-timeout.md`, `m1c-dma-abort.md`, `flash-radio.md`, `erase-audio.md`, `benchmark-experiments.md`, `F3-implementation.md`, `doom-reuse.md`), `architecture-plan.md`, `benchmark-spec.md`, `spi_nor_flash_comparison.md`, `3d_case/`, `media/`, `build/`, every video and pack file (`*.mp4`, `*.mov`, `*.bin`, `*.siv`), keys and certificates (`*.pem`, `*.key`, `*.der`).
4. **Rewrite rules** (applied to exported text files only, never to this repo):
   - Links to files that are not exported: keep the link text, drop the link. Sentences or table rows whose only content is a pointer to an internal document are removed. Code comments that cite an internal entry (`chip-limits #14`, `software-limitations #24`, handoff or task files) keep their explanation and lose the citation.
   - Personal and lab identifiers, rewritten to neutral values: the owner's home folder (`C:/Users/ido42/...` → a relative path or a placeholder), COM port numbers (→ `COMx`, or a neutral default where a value is needed), the board name `#2X` and the probe serial `LS420DOM` (→ "the board"/removed), the Wi-Fi network name `Tira` and the credentials file name `wifi-tira.json` (→ `wifi.json`), every mention of `doom_cc35` and its path (→ "an earlier project" or removed).
   - Workflow mentions: Codex, Claude, Astra, Bitdefender and the antivirus notes are removed or neutralised.
   - Defaults that point at files the public repo does not have (for example `ASSET_PACK`, panel settings defaults) must work in a fresh clone: point them at something the build or a documented command creates, and say how in the README.
5. **Public `README.md`**, written from a template kept in the private repo (for example `tools/export_public/README.md`): what the project is (LVGL 9.6 on a TI CC35xx with a 240×240 ST7789: video with audio, LZ4 assets, Wi-Fi updates with AES-SIV, WS2812B LEDs, a PC demo panel, a Windows simulator); hardware; prerequisites (TI SDK 10.20.00.39, TI Clang, SysConfig, CMake/MSVC, Python packages); build and test commands; what is not included (TI SDK, signing keys, media: bring your own video, `tools/demo_clips.py` makes synthetic test clips); licences (MIT for our code, LVGL's MIT, TI SDK parts patched at build time from the user's own install under TI's licence). Written for engineers who find the repo, not for the owner.
6. **`LICENSE`**: MIT with the given holder and the current year.
7. **Leak check** (in the script, also runnable alone with `--check <folder>`): fail with file and line for any banned pattern from the rules file. At least: `ido42`, `C:/Users`, `C:\\Users`, `Tira`, `wifi-tira`, `LS420DOM`, `#2X`, `doom_cc35`, `secrets/`, `chip-limits`, `software-limitations`, `handoff`, `docs/tasks`, `codex`, `claude`, `astra`, `Bitdefender`, `COM` followed by digits, an email address pattern, any private IPv4 address. Also fail on any denied path or file type in the destination. A documented, per-file allowance list in the rules file handles real false positives (for example a third-party file); keep it short.
8. **Docs:** a short private `docs/public-export.md`: how to run it, what is excluded and why, how to add an allowance, and the manual checks before pushing (read the README, look at the file list, search for the owner's name). The `EXP1` row in `docs/ROADMAP.md` (status and result only; do not add rows).

## Tests

`tests/test_export_public.py` (add it to CTest): export into a temp folder under `build/`, then assert that denied paths are absent, links to non-exported docs are gone, the leak check passes on the export and fails on a seeded file, the destination guards work, and `--copyright` is required.

## Acceptance

- [ ] `scripts/check.ps1` passes in this repo.
- [ ] A real export to `build/public-export/` passes its own leak check.
- [ ] In the export: a host configure and build (`cmake -A Win32`) and the CTest suite pass. Say which suites were skipped or removed and why.
- [ ] In the export: try `scripts/build-fw.ps1` with default variables. If it fails because of a missing git-ignored input, fix the default or document the step; report what you did.

## Final message

1. Files added and changed. 2. Exported file count, and the list of tracked paths left out beyond the deny list, with reasons. 3. Rewrite rule hits per rule. 4. Test, build and leak-check results, and what was not run. 5. Anything private you are unsure about, file by file. 6. Risks.
