"""Private EXP1 policy. Core path denials live in export_public.py."""

import re


DIRECTORIES = ('ui/', 'sim/', 'platform/', 'firmware/', 'common/', 'assets/', 'config/',
               'scripts/', 'tools/', 'tests/', 'third_party/lvgl/')
DOCS = {f'docs/{name}.md' for name in (
    'build-here', 'firmware', 'assets', 'audio', 'siv-ota', 'pinout', 'hardware',
    'demo-gui', 'demo-qa', 'memory-map', 'led-poc', 'led')}
FILES = DOCS | {'CMakeLists.txt', '.gitignore'}

# Lower-case literals or compiled patterns. A new ban does not imply a rewrite.
BANNED = {term: term for term in (
    'ido42', 'ganel', 'idoganel', 'tira', 'wifi-tira', 'ls420dom', 'ls4205do', '#2x', 'doom_cc35',
    'chip-limits', 'software-limitations', 'handoff', 'codex', 'claude', 'astra',
    'bitdefender', 'antivirus', 'ido-project_maps', 'begin private key',
    'begin rsa private key', 'begin ec private key')}
BANNED.update({
    'home': re.compile(r'c:[/\\]+users', re.I),
    'credentials directory': re.compile(r'secrets[/\\]', re.I),
    'task directory': re.compile(r'docs[/\\]+tasks', re.I),
    'port': re.compile(r'com[0-9]+', re.I),
    'email': re.compile(r'(?<![a-z0-9._%+-])[a-z0-9._%+-]{1,64}@[a-z0-9.-]+\.[a-z]{2,}', re.I),
    'private IPv4': re.compile(r'(?<!\d)(?:10\.\d{1,3}|172\.(?:1[6-9]|2\d|3[01])|192\.168)'
                               r'\.\d{1,3}\.\d{1,3}(?!\d)'),
})
REQUIRED = {
    'email': ('@',), 'home': ('c:',), 'port': ('com',), 'task directory': ('docs',),
    'credentials directory': ('secrets',), 'private IPv4': ('10.', '172.', '192.168.'),
}

# Random byte sequences in compressed LVGL assets resemble addresses or IDs.
# Only these exact upstream bytes qualify. Modified files are always scanned.
BINARY_HASHES = {
    'third_party/lvgl/demos/music/screenshot1.gif':
        '5809def87ec9fe592b9487ad9d090254a064224be270fa1826485f75d653ed0d',
    'third_party/lvgl/env_support/cmsis-pack/LVGL.lvgl.9.6.0.pack':
        'f4f0a768093a3923db833832a6bfc015c8729f73942d91599e3f53c6025f3f2b',
    'third_party/lvgl/examples/libs/gltf/webp_diffuse_transmission_plant.glb':
        'a0d59e1adea99aa90852118d745b1ae619fb40cab3612363986a1fb967953965',
    'third_party/lvgl/scripts/generators/built_in_font/DejaVuSans.ttf':
        '3fdf69cabf06049ea70a00b5919340e2ce1e6d02b0cc3c4b44fb6801bd1e0d22',
    'third_party/lvgl/scripts/generators/built_in_font/SourceHanSansSC-Normal.otf':
        '1ee89e1669362dee13851129c0a8a791a87521eb4148e5efbf5d26596738e25b',
}

# Literal contexts, scoped to a single file. These are protocol fields, linker
# regions, negative input fixtures, or upstream public credits and sample paths.
ALLOWANCES = {
    # The owner publishes under their GitHub username: only as the MIT holder,
    # at the end of the generated copyright line ('ganel' also matches inside it).
    'LICENSE': ['idoganel\n', 'ganel\n'],
    # TI SDK version, including a zero-padded third component.
    'README.md': ['10.20.00.39, TI Arm'],
    'docs/audio.md': ['10.20.00.39,'],
    'docs/demo-qa.md': ['10.20.00.39)'],
    'docs/firmware.md': ['10.20.00.39 evidence'],
    'platform/cc35xx/st7789.c': ['10.20.00.39: object'],
    'assets/asset_playback.c': ['HANDOFF]'],
    'assets/asset_playback.h': ['HANDOFF,'],
    'platform/cc35xx/av_player.c': ['HANDOFF]'],
    'platform/cc35xx/video_profile.c': ['handoff"'],
    'tools/benchrun.py': ["handoff'"],
    'tests/fw/test_benchrun.py': ['handoff_us_avg=', 'handoff_us_max='],
    'common/flash_stress_core.c': ['handoff_pending"'],
    'platform/cc35xx/flash_stress.c': ['handoff_pending\\r'],
    'tests/test_flash_stress.c': ['handoff_pending"'],
    'firmware/cc35xx/cc35xx_freertos.cmd': ['HANDOFF (RW)', 'HANDOFF, type'],
    'tools/ota_lite_audit.py': ["HANDOFF']"],
    'docs/memory-map.md': ['HANDOFF`', 'HANDOFF |', 'HANDOFF\n'],
    'tests/test_demo_gui.py': ['secrets/never-open.bin', 'SeCrEtS/never-open.json', "COM0'", "com9'", "COM9'"],
    'tests/test_demo_gui_clips.py': ['secrets/x.bin'],
    'tests/test_radioload.py': ['secrets/nope', 'SECRETS/nope'],
}
for address, files in {
    'security@lvgl.io': 'SECURITY.md',
    'lvgl@lvgl.io': 'demos/music/lv_demo_music.c',
    'elena@smith.com': 'demos/widgets/lv_demo_widgets_profile.c',
    'embedded_zhuoran@hotmail.com': 'env_support/cmsis-pack/LVGL.lvgl.pdsc env_support/cmsis-pack/lv_cmsis_pack.txt',
    'andre@lvgl.io': 'env_support/debian/changelog env_support/debian/control',
    'vanfosst@gmail.com': 'env_support/esp/rlottie/0001-changes-to-compile-with-esp-idf.patch',
    'erik.tagirov@edgemtech.ch': ('examples/others/gestures/lv_example_gestures.c '
                                'examples/others/gestures/lv_example_gestures.h '
                                'include/lvgl/indev/lv_indev_gesture.h scripts/generate_cmake_variables.py'),
    'david.truan@edgemtech.ch': 'scripts/generate_cmake_variables.py',
    'memon@inside.org': ('sbom/lvgl.spdx.json sbom/third_party.json src/libs/nanovg/LICENSE.txt '
                         'src/libs/nanovg/nanovg.c src/libs/nanovg/nanovg.h src/libs/nanovg/nanovg_gl.h '
                         'src/libs/nanovg/nanovg_gl_utils.h'),
    'team@latofonts.com': 'scripts/generators/built_in_font/font_license/Lato/OFL.txt',
    'freetype@nongnu.org': 'src/libs/freetype/freetype-LICENSE.txt src/libs/thorvg/tvgSwRle.cpp',
    'freetype-devel@nongnu.org': 'src/libs/freetype/freetype-LICENSE.txt src/libs/thorvg/tvgSwRle.cpp',
    'steven.f.chu@gmail.com': 'src/libs/freetype/ftoption.h',
    'bitbank@pobox.com': 'src/libs/gif/AnimatedGIF.h src/libs/gif/gif.c',
    'guilherme.ronaldo.lampert@gmail.com': 'src/libs/thorvg/tvgCompressor.cpp',
    'info@paland.com': 'src/stdlib/builtin/lv_sprintf_builtin.c',
    'm.jasperse@gmail.com': 'src/stdlib/builtin/lv_sprintf_builtin.c',
    'C:/Users/Public': ('examples/others/file_explorer/lv_example_file_explorer_1.c '
                        'examples/others/file_explorer/lv_example_file_explorer_2.c '
                        'examples/others/file_explorer/lv_example_file_explorer_3.c '
                        'examples/widgets/table/lv_example_table_file_browser.c'),
    'aStraight': 'src/draw/nxp/pxp/lv_draw_pxp_fill.c src/draw/nxp/pxp/lv_draw_pxp_img.c',
    'asTransparency': 'src/libs/gif/AnimatedGIF.h src/libs/gif/gif.c src/widgets/gif/lv_gif.c',
}.items():
    for file in files.split():
        ALLOWANCES.setdefault('third_party/lvgl/' + file, []).append(address)


# Ordered substitutions. Remove entire pointer sentences before stripping
# individual citations so substantive links can retain their display text.
REWRITES = []


def rule(label, pattern, replacement=''):
    REWRITES.append((label, re.compile(pattern, re.M), replacement))


rule('private-test', r'^# EXP1 private test\r?\nadd_test\(NAME export_public .*\n')
rule('ignore', r'^secrets/$', 'secrets')
rule('ignore', r'^\.claude/settings\.local\.json$', '/.public-export\n*.bin\n*.siv\n*.mov\n*.pem\n*.der\n*.key')
rule('workflow', r' \(Defender/OneDrive\)| \(AV blocks copies\)| \(same approach as doom_cc35.s sandbox mode\)')
rule('workflow', r' \(Codex.s sandbox could not link\)|; Codex.s sandbox (?:again )?could not read [^\n]*\nignored asset inputs, so it could not link')
rule('workflow', r' \(reviewer run; Codex.s sandbox could not read\n`build/assets-short\.bin`\)')
rule('workflow', r'^- `git diff --check` passes\. No (?:board|hardware).*\n  .*worktree were used\.\n')
rule('workflow', r' for Claude|Claude/owner only, | \(not run by the implementation agent\)|; not run by the implementation agent')
rule('workflow', r'\*\*Signed builds on master .*?6eef309`\):', '**Signed build timings (2026-11-27):')
rule('workflow', r' The normal signed build invokes.*\n.*\n.*build times\.', ' Signing adds a separate Toolbox step.')
rule('workflow', r'For a checkout under a path with spaces such as .*?,\n', 'For a checkout under a path with spaces,\n')
rule('workflow', r'^Working command \(python3.*\n\n```\n\$env:PATH = .*\n', 'Put Python 3 and ffmpeg on PATH first.\n\n```\n')
rule('workflow', r'(?i:\b(?:codex|claude|astra|bitdefender|antivirus)\b)', 'development tool')
rule('workflow', r'(?i:Reviewer-only |REVIEWER ONLY: )')
rule('workflow', r'; this task did not access hardware, network or secrets')
rule('workflow', r' Signing was disabled in this worktree\nbecause the build scripts execute a staged Toolbox copy\.')
rule('media', r'^We compared our copy with the official v9\.6\.0 release\..*$',
     'The vendored LVGL sources come from v9.6.0. The sample FFmpeg video is omitted.')
rule('workflow', r"(?i:\bowner's (?:local )?|owner (?=media)|, owner 2026-11-27| \(owner decision 2026-11-27\))")
rule('history', r'^Commit: `[0-9a-f]{7}`.*\n|, built from master `66bf57d`| built from\n`f0b4d5d`| `5855be4`')
rule('history', r' built from\n`359e541` plus the working-tree changes,', ',')
rule('history', r' at commit\n`140ea9d`| at `697e8b2`')
rule('history', r' starting commit\n`40576b4`', ' baseline')
rule('history', r'`5088212`', 'the baseline')
rule('history', r'build=eef099c', 'build=replay')
rule('media', r'video_From31s_to\.mp4|new_vid\.mp4', 'clip.mp4')

rule('pointer', r'^Sources: read-only \[doom_cc35[\s\S]*?sibling reference repo\.\n')
rule('pointer', r'^Sources: \[video-brakeout.*\n|^\[FE1 design.*\n|^\[Pin routing\].*\n')
rule('pointer', r' The full log, with the reason.*software-limitations.*$')
rule('pointer', r'Full logs: \[x1-board-results\.md\].*?\.md\)\. ')
rule('pointer', r'^Board results \(wire rate,.*\n.*\n\[flash-radio\.md\]\(flash-radio\.md\)\. ')
rule('pointer', r' See \[M1c mechanism.*\n.*\n.*interpretation limits\.')
rule('pointer', r' See\n\[M1b evidence.*\n.*\n.*?expected output\.')
rule('pointer', r' See \[flash-radio\.md\].*\nbuild blockers .*?matrix; no', ' No')
rule('pointer', r' See\n\[hardware-profile\.md\].*\n.*?reviewer steps\.')
rule('pointer', r' See \[the benchmark timeline\].*\nfor the wire format\.')
rule('pointer', r' See \[flash-radio\.md\].*limits\.|^See \[flash-radio\.md\].*limits\.\n')
rule('pointer', r' See\n\[benchmarks\.md\].*\.| Memory/overhead/results are in `docs/benchmarks\.md`\.')
rule('pointer', r'; see \[hardware-profile\.md\]\(hardware-profile\.md\)|, see\n`docs/benchmarks\.md`')
rule('pointer', r'^See \[wifi\.md\].*\nHTTP .*?board commands\. ')
rule('pointer', r';\nsee \[wifi\.md\].*\nprocedure\.', '.')
rule('pointer', r' Follow the shunt-removal instructions in\n\[doom hardware-mods\].*?\.md\)\.')
rule('pointer', r' The\n\[VP1 board handoff\].*\nand playback checks\.')
rule('pointer', r' See the\s+\[.*?board handoff\]\(tasks/[^)]+\)\.')
rule('pointer', r' Follow the \[SIV2 board handoff\].*?before programming\.')
rule('pointer', r' See the ordered board test\n.*O1a board handoff.*$| \[O1b2 board handoff\].*$')
rule('pointer', r' and board handoff for the stack measurement| as specified in the handoff')
rule('pointer', r'^See \[the O1c board handoff\].*?: erase', 'Test in sequence. Erase')
rule('pointer', r' Measured speeds, CPU\n.*\nequal-priority worker\) are in\n\[benchmark experiments\].*',
     ' Polling HSM drivers and an equal-priority worker slow video during verification.')
rule('pointer', r' See chip-limits entries 5 and 6\.| See docs/(?:demo-assets|m1c-dma-abort|PLAN)\.md\.')
rule('pointer', r'^# Ported from doom_cc35 .*\n')
rule('pointer', r' in `docs/(?:board-day1-results|m1b-dma-timeout)\.md`|docs/board-day1-results.md, ')
rule('pointer', r' in \[spi-pinmux\.md\]\(spi-pinmux\.md\)|, \[memory-layout.md\]\([^)]+\)')
rule('pointer', r', the bring-up notes\nthere, and \[spi-pinmux\.md\].*', '.')
rule('pointer', r'\s*; see\n\[software-limitations #6\].*', '.')
rule('citation', r'\s+\(\[(?:software-limitations|chip-limits|reference chip-limit|O1c-board-handoff|TODO|erase-audio|SYS fields)[^\]]*\]\([^)]+\)\)')
rule('citation', r' \(AV2, \[benchmark-experiments\].*?\)\)| \(documented in\n +m1c-dma-abort\.md\)')
rule('citation', r' \((?:docs/)?(?:tasks/[^)]+|benchmark-experiments\.md|benchmarks\.md|spi-pinmux\.md|(?:chip-limits|software-limitations|doom|(?:already documented in )?reference chip-limit)(?:\.md)?(?: |\n \* )#\d+(?:, #\d+)?)\)')
rule('citation', r' \(`docs/benchmarks\.md`\)|, docs/benchmark-experiments\.md| \(doom docs/udma\.md\)')
rule('prior-project', r'It is\nwhat doom_cc35 used and measured \(chip-limits #13: only PSRAM page 0 differed\nafter it\)\.',
     'Only PSRAM page 0 changed after this reset in earlier tests.')
rule('prior-project', r'The doom_cc35 M1\.3|doom_cc35/SDK', lambda m: 'Earlier' if m[0].startswith('The') else 'the SDK')
rule('prior-project', r"doom_cc35(?:[/ ](?:tools/)?[\w-]+\.(?:ps1|py|c))?|\bdoom(?='s)", 'an earlier project')
rule('prior-project', r'Follow an earlier project: avoid', 'Avoid')
rule('prior-project', r"adapted from an earlier project's bounded", 'adapted from an earlier project with a bounded')
rule('prior-project', r'an earlier project always run it', 'earlier implementations always run it')
rule('prior-project', r'\bdoom_engine\b', 'engine')

rule('credentials', r'(?:secrets/wifi|build/wifi-tira)\.json', 'build/wifi.json')
rule('credentials', r'\[Wi-Fi tool format\]\(wifi\.md\)', '[Wi-Fi tool format](../README.md#demo-panel)')
rule('ssid', r'(?i:\btira\b)', 'Example')
rule('address', r'\b10\.(?:1\.2|100\.102)\.(\d+)\b', r'192.0.2.\1')
rule('home', r'(?i:c:[/\\]+users[/\\]+ido42(?:[/\\]+documents[/\\]+repos[/\\]+spi_screen)?)', '$HOME')
rule('probe', r', probe `LS420DOM` on COM25| \(COM25 on LS420DOM\)|LS420DOM, | `LS420DOM`| \*\*LS4205DO\*\*')
rule('probe', r'LS4205DO|LS420DOM', 'PROBESERIAL')
rule('board', r'board=#2X', 'board=LP-EM-CC35X1ET')
rule('board', r'The old non-ET board previously called #1 used the same serial; its NO_PSRAM', 'The older non-ET board’s NO_PSRAM')
rule('board', r'([Bb])oard (?:\*\*)?#2X(?:\*\*)?', r'\1oard')
rule('board', r' \(#2X\)|#2X ', lambda m: '' if m[0].startswith(' ') else 'the board ')
rule('port', r"'COM17'", "'COM' + str(1)")
rule('port', r'\| Port \| COM17 \|', '| Port | First serial port. Set your own port before connecting |')
rule('port', r"(?<!')COM\d+", 'COMx')
rule('panel', r'build/demo-real-av\.bin', 'build/demo-av.bin')
rule('panel', r'build/o1b2-2\.siv', 'build/mb16/update-0.4.0.0.siv')
rule('panel', r'build/o1b2-3-bad\.siv', 'build/mb16/update-0.4.0.0-tampered.siv')
rule('panel', r'update 0\.2 · 0\.2\.0\.0|update 0\.2', lambda m: m[0].replace('0.2', '0.4'))
rule('transfer', r'Tests and A2 handoff', 'Tests and playback integration')
rule('transfer', r'\bHandoff\b', 'Transfer')
rule('transfer', r"""\bhandoff(s?)\b(?!['"])|(?<=reset )handoff|(?<=exclude )handoff|(?<=save )handoff""", r'transfer\1')
