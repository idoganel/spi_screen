"""Fail a firmware build if DMA placement/configuration differs from board #2X."""
import argparse
from pathlib import Path
import json
import os
import re
import subprocess

import mb16_layout
from memmap import allocations, parse_map

ROOT = Path(__file__).resolve().parents[1]


def boot_records(text):
    tables = text.split('LINKER GENERATED COPY TABLES', 1)[1].split('LINKER GENERATED HANDLER TABLE', 1)[0]
    records = re.findall(r'^\s+(\S+): load addr=[0-9a-f]+, load size=[0-9a-f]+(?: bytes)?, run addr=([0-9a-f]{8}), run size=([0-9a-f]{8})', tables, re.M)
    assert records, 'Missing boot init records'
    return [(name, int(run, 16), int(size, 16)) for name, run, size in records]


def audit_psram(text, *, lite=False):
    report = parse_map(text, 'psram-audit')
    region = next(r for r in report['regions'] if r['name'] == 'PSRAM')
    begin = region['origin']
    end = begin + region['size']
    assert (begin, region['size']) == (0x60000000, 8 * 1024 * 1024), 'Unexpected PSRAM region'
    entries = sorted((section for section, _ in allocations(report, 'PSRAM')), key=lambda s: s['origin'])
    trace = bool(re.search(r'\bsys_timeline_event\b', text))
    if lite:
        assert not entries and not region['used'] and not trace, 'Lite must omit benchmark/asset PSRAM'
        return {}

    xflash = bool(re.search(r'\bxflash\.obj\b', text))
    wifi = any(s['name'] == '.wifi_ram' for s in report['sections'])
    expected = ['.psram_boot_scratch', '.asset_psram_hdr', '.asset_psram', '.bench_psram']
    if xflash:
        expected.append('.asset_ring')
    if wifi:
        expected.append('.externalRAM.rtos_heap')
    assert [s['name'] for s in entries] == expected, 'Unexpected PSRAM sections or order'
    sections = {}
    cursor = begin
    for section in entries:
        name, address, size = (section[k] for k in ('name', 'origin', 'size'))
        assert section['run_origin'] == address == cursor and address % 32 == 0 and address + size <= end, \
            f'{name} overlaps another reservation, leaves a gap or escapes PSRAM'
        sections[name] = (address, size)
        cursor += size
    assert cursor == end and region['used'] == region['size'], 'PSRAM reservations must cover the region'
    assert sections['.psram_boot_scratch'][1] == 4096, 'Boot scratch size changed'
    assert sections['.asset_psram_hdr'][1] == 64, 'Retained header size changed'
    assert sections['.bench_psram'][1] == 1088 + (512 * 1024 if trace else 0), 'Benchmark PSRAM size differs from linked trace capability'
    if xflash:
        assert sections['.asset_ring'][1] == 8 * 128 * 1024, 'X2 stream ring size changed'
    if wifi:
        assert sections['.externalRAM.rtos_heap'][1] == 327680, 'Shared Wi-Fi heap size changed'
    owners = {'.asset_psram_hdr': 'asset_player.obj', '.asset_psram': 'asset_player.obj',
              '.bench_psram': 'sys_stats.obj', '.asset_ring': 'asset_xflash.obj'}
    for section in entries:
        name = section['name']
        if name not in owners:
            continue
        assert section['attributes'].split()[0] in ('UNINITIALIZED', 'NOLOAD'), f'{name} has a load image'
        # asset_player's .asset_psram input is the array declared with ASSET_PSRAM_CAPACITY.
        assert [(i['owner'], i['section'], i['origin'], i['size']) for i in section['inputs']] == [
            (owners[name], name, *sections[name])], f'{name} reservation differs from the compiled array'
    retained_start = sections['.asset_psram_hdr'][0]
    heap_start = sections['.externalRAM.rtos_heap'][0] if wifi else end
    for name, run, size in boot_records(text):
        assert run + size <= retained_start or run >= heap_start, f'Boot init record {name} overlaps retained PSRAM'
    return sections


def audit_siv_ota(text, allocation, dmem, install=False):
    match = re.search(r'^\.ota_ram\s+0\s+([0-9a-f]{8})\s+([0-9a-f]{8})', allocation, re.M)
    linked = bool(re.search(r'\bota_verify\.obj\b', allocation))
    assert bool(match) == linked, 'SIV OTA state and code must be enabled together'
    if not linked:
        assert not install, 'The 16 MB image must link the OTA installer'
        assert not re.search(r'\bsiv_(?:hsm|ota|update|container)\.obj\b', allocation), 'SIV OTA leaked into default build'
        return {}
    if install:
        # O1c: the same adapter as the lite image: generated psa_fwu.c plus siv_fwu.c, never the stock archive.
        assert not re.search(r'\bFWU\.a\b|\bsiv_(?:soft|link)\.obj\b|\bHSMXXF3_provisionHUK\b', text, re.I), \
            'Install image links the stock FWU archive, HUK provisioning or demo-only code'
        assert all(re.search(r'\b' + obj + r'\.obj\b', allocation) for obj in ('psa_fwu', 'siv_fwu')), \
            'Install image lacks the FWU adapter'
    else:
        assert not re.search(r'psa_fwu|\bFWU\.a\b|\bsiv_(?:soft|link|fwu)\.obj\b|\bHSMXXF3_provisionHUK\b',
                             text, re.I), 'Verify image links FWU, HUK provisioning or demo-only code'
    assert 'AESCMACXXF3.obj' in allocation and 'AESCMACXXF3.c.obj' not in allocation, 'Expected the shared CMAC adaptation'
    address, size = (int(value, 16) for value in match.groups())
    end = address + size
    assert address % 8 == 0 and dmem['origin'] <= address < end <= dmem['origin'] + dmem['size'], 'SIV OTA DMEM placement'
    assert size <= 20_000, 'SIV OTA DMEM budget exceeds 20 KB'
    assert re.search(r'^\s*' + f'{size:08x}' + r'\s+ota_dmem_bytes\b', text, re.M), 'OTA STATUS size differs from map'
    for section in ('.internalRAM.siv_hsm', '.internalRAM.bss.ota_verify', '.internalRAM.bss.ota_http',
                    '.bss.AESCMACXXF3_objects', '.bss.AESCTRXXF3_objects', '.bss.operation'):
        inputs = re.findall(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+.*\('
                            + re.escape(section) + r'\)', allocation, re.M)
        assert len(inputs) == 1, f'Expected one SIV OTA input for {section}'
        run, length = (int(value, 16) for value in inputs[0])
        assert run % 4 == 0 and address <= run < run + length <= end, f'{section} must be aligned OTA DMEM'
    return {'.ota_ram': {'address': address, 'bytes': size}}


def audit_mb16_layout(build, version):
    """O1c: the generated 16 MB map must equal the independent Mem_cfg derivation (tools/mb16_layout.py)."""
    layout = mb16_layout.derive(**mb16_layout.DEFAULTS)
    cfg = build / 'syscfg'
    config = json.loads((cfg / 'external_memory_configurator.json').read_text())
    assert config['flash_type'] == {'flash_device_type': 'W25Q12PW', 'flash_device_size': 16,
                                    'flash_page_size': 256, 'flash_sector_size': 4096}, 'Wrong 16 MB flash type'
    assert config['internal']['ota'] is True, 'OTA map disabled'
    assert config['inputs'] == {'boot_sector_size': 8, 'ti_btl2_slot1_size': 400, 'vendor_app_slot1_size': layout['app_slot_kb'],
                                'vendor_bl3_size': 0, 'nvs_data_max_size': 128, 'key_storage_data_max_size': 40,
                                'vendor_specific_max_size': 1280, 'wsoc_code_slot1_size': 450, 'wsoc_bl2_cont_max_size': 0,
                                'psram_data': 8192, 'ti_fw_in_vendor_image': False}, 'Unexpected Mem_cfg inputs'
    flash_map = (cfg / 'ti_flash_map_config.c').read_text()
    generated = {name: int(value, 16) for name, value in re.findall(r'uint32_t (\w+) = (0x[0-9A-Fa-f]+);', flash_map)}
    for name, value in mb16_layout.symbols(layout).items():
        assert generated.get(name) == value, f'Generated 16 MB map differs from the Mem_cfg rules: {name}'
    slots = layout['slots']
    assert layout['app_slot_kb'] <= mb16_layout.CODE_LIMIT_KB, 'More than 8 MB of code per slot'
    assert slots['vendor_1'][1] == slots['vendor_2'][1] == layout['slot_bytes'], 'Vendor slots differ'
    assert slots['vendor_1'][0] + layout['slot_bytes'] <= slots['vendor_2'][0], 'Vendor slots overlap'
    # No vendor slot erase (psa_fwu_start/clean) may reach the asset store, NVS, key storage or the TI images.
    store = slots['store']
    for name in ('vendor_1', 'vendor_2'):
        start, size = slots[name]
        for other in ('bl2_1', 'bl2_2', 'wsoc_1', 'wsoc_2', 'store', 'nvocmp', 'keys'):
            o_start, o_size = slots[other]
            assert o_start + o_size <= start or start + size <= o_start, f'{name} overlaps {other}'
    assert store[1] == 0x140000 and layout['end'] + layout['unallocated'] == 16 * 1024 * 1024, 'Map does not span the flash'
    return layout


def audit_mb16_toolbox(build, layout):
    """The Toolbox's own discovery data and boot sector must place every slot where Mem_cfg put it."""
    import struct
    toolbox = build / 'toolbox'
    s = layout['slots']
    discovery = json.loads((toolbox / 'flash_discovery_configuration.json').read_text())
    xspi = discovery['xspi_header']
    assert (xspi['flash_name'], xspi['flash_device_size'], xspi['flash_sector_size'], xspi['ram_name']) == \
        ('W25Q12PW', 16, 4096, 'STACKED_PSRAM_AP_8M'), 'Unexpected Toolbox xSPI configuration'
    ext = discovery['otfde_external_memory_map']
    assert all(ext[key] is True for key in ('vendor_alternate_image', 'ti_bl_alternate_image',
                                            'ti_wsoc_alternate_image', 'nvs_enable')), 'Alternate slots or NVS disabled'
    boot = (toolbox / 'boot_sector_image.bin').read_bytes()
    assert boot[:16] == b'DPSF' * 4, 'Unexpected Toolbox boot sector'
    # Container starts sit at the GPE base + 0xffc, both in the boot-sector prefix and in its TLV copy.
    for name, field, key, prefix, tlv in (
            ('bl2_1', 'boot_region_conf', 'boot_region_primary_ti_bl_start_phy_address', 0x10, 0x13C),
            ('bl2_2', 'boot_region_conf', 'boot_region_sec_ti_bl_start_phy_address', 0x14, 0x148),
            ('wsoc_1', 'nvs_code_region_conf', 'nvs_region_primary_wsoc_start_phy_address', 0x28, 0x18C),
            ('wsoc_2', 'nvs_code_region_conf', 'nvs_region_sec_wsoc_start_phy_address', 0x2C, 0x198),
            ('vendor_1', 'main_code_region_conf', 'main_code_region_vendor_image_start_phy_address', 0x20, 0x154),
            ('vendor_2', 'alt_code_region_conf', 'alt_code_region_vendor_image_start_phy_address', 0x24, 0x16C)):
        expected = s[name][0] + 0xFFC
        assert ext[field][key] == struct.unpack_from('<I', boot, prefix)[0] == \
            struct.unpack_from('<I', boot, tlv)[0] == expected, f'{name} Toolbox placement differs'
    v1, v2 = s['vendor_1'], s['vendor_2']
    for i, (start, end) in enumerate(((v1[0], v1[0] + v1[1] - 1), (0, v1[0] - 1),
                                      (v2[0], layout['end'] + layout['unallocated'] - 4096 - 1))):
        pair = (ext[f'region_{i}'][f'mem_region_{i}_start_phy_address'], ext[f'region_{i}'][f'mem_region_{i}_end_phy_address'])
        assert pair == (start, end) == struct.unpack_from('<II', boot, 0x104 + 12 * i), f'Toolbox region {i} differs'
    manifest = s['bl2_1'][0] + 2 * s['bl2_1'][1] + 2 * s['wsoc_1'][1]
    nvs = ext['nvs_code_region_conf']
    aggregate = s['keys'][0] + s['keys'][1] - manifest
    assert struct.unpack_from('<I', boot, 0x38)[0] == nvs['nvs_start_phy_address'] == manifest and \
        struct.unpack_from('<II', boot, 0x184) == (manifest, nvs['nvs_region_size']) and \
        nvs['nvs_region_size'] == aggregate, 'Toolbox NVS aggregate differs'
    for file, slot in (('primary_tbl_image.bin', 'bl2_1'), ('primary_ti_wireless_fw_image.bin', 'wsoc_1')):
        size = (toolbox / file).stat().st_size
        assert 0 < size and size + 4096 < s[slot][1], f'{file} does not fit its slot'


def audit_erase_audio(text, build, expected=None):
    """The erase-time I2S vector must be a leaf with only internal data and MMIO."""
    generated = bool(re.search(r'\bXMEMWFF3\.obj\b', text))
    irq = re.search(r'^\s*([0-9a-f]{8})\s+audio_erase_irq\b', text, re.M)
    mode = 2 if irq else int(generated)
    assert expected is None or mode == expected, f'Expected erase-audio mode {expected}, linked {mode}'
    if generated:
        assert 'XMEMWFF3.c.obj' not in text and 'audio_i2s_sector_restored' in text, 'Missing or duplicate FE1 XMEM hooks'
    if not irq:
        return mode, {}
    assert generated and 'audio_erase_sector' in text, 'Missing FE1 sector wrapper'
    report = parse_map(text, 'erase-audio')
    sections = {s['name']: s for s in report['sections']}
    regions = {r['name']: r for r in report['regions']}
    dmem = regions['DRAM']

    def in_dmem(address, size):
        return dmem['origin'] <= address < address + size <= dmem['origin'] + dmem['size']

    def address_of(name):
        match = re.search(r'^\s*([0-9a-f]{8})\s+' + name + r'\b', text, re.M)
        assert match, f'Missing FE1 symbol {name}'
        return int(match[1], 16)

    vector = sections['.ramVecs']
    assert vector['origin'] % 512 == 0 and vector['origin'] + vector['size'] <= 0x8000 and \
        vector['size'] >= 69 * 4, 'I2S vector table must be aligned in CRAM'
    ramfunc = sections['.TI.ramfunc']
    code, = [i for i in ramfunc['inputs'] if i['owner'] == 'audio_erase.obj']
    run = ramfunc['run_origin'] + code['origin'] - ramfunc['origin']
    assert 0 <= run == (int(irq[1], 16) & ~1) < run + code['size'] <= 0x8000, \
        'I2S ISR and literals must run in CRAM'
    assert address_of('FlashSectorErase') < 0x8000, 'FE1 must retain the SDK CRAM erase routine'
    buffers, = [i for i in sections['.internalRAM.bss']['inputs']
                if i['owner'] == 'audio_erase.obj' and i['section'] == '.internalRAM.bss.audio_erase']
    start, size = buffers['origin'], buffers['size']
    pcm, state = (address_of(name) for name in ('audio_erase_pcm', 'audio_erase_state'))
    pcm_bytes = (state if state > pcm else start + size) - pcm
    assert in_dmem(start, size) and start == min(pcm, state) and pcm % 32 == 0 and pcm_bytes % 1024 == 0 and \
        pcm_bytes >= 3 * 1024 and state + 52 <= start + size, 'FE1 metadata and reserve must be in DMEM'
    stack = sections['.stack']
    assert in_dmem(stack['origin'], stack['size']), 'Exception MSP must be in DMEM'
    for name in ('FlashWFF3_flashTempStackBuf', 'FlashWFF3_flashTempMspStackBuf'):
        assert in_dmem(address_of(name), 1024), f'{name} must keep the exception frame in DMEM'

    compiler = Path(os.environ.get('TICLANG_ARMCOMPILER', 'C:/ti/ti_cgt_arm_llvm_4.0.4.LTS'))
    dump = subprocess.check_output([compiler / 'bin/tiarmobjdump.exe', '-d', '--section=.TI.ramfunc',
                                    f'--start-address={run:#x}', f'--stop-address={run + code["size"]:#x}',
                                    build / 'spi_screen.out'], text=True)
    labels = re.findall(r'^\w+ <([^>]+)>:', dump, re.M)
    assert labels == ['audio_erase_irq'], 'Expected exactly one function in the FE1 RAM input'
    # Fail closed on a compiler change. These instructions cover the straight
    # line handler, local branches and the exception return. Only literal
    # addresses below, and base/index operations on those values, reach memory.
    opcodes = ('push', 'pop', 'ldr', 'str', 'strhi', 'strlo', 'and', 'and.w', 'ands', 'cmp', 'subs',
               'adds', 'lsls', 'lsrs', 'mov', 'movs', 'it', 'nop', 'udiv', 'mls', 'rsb', 'sub.w',
               'add.w', 'ldr.w', 'str.w')
    instructions = re.findall(r'^[ \t]*([0-9a-f]+):[ \t]+((?:[0-9a-f]{2,4}[ \t]+)+)([.\w]+)[ \t]*([^\n]*)', dump, re.M)
    assert instructions, 'Missing FE1 disassembly'
    local = {int(offset, 16) for offset, _, op, _ in instructions if op != '.word'}
    literals = {}
    cursor = run
    for offset, encoding, op, operands in instructions:
        addr = int(offset, 16)
        assert addr == cursor, 'FE1 disassembly skipped code or data'
        cursor += len(''.join(encoding.split())) // 2
        if op == '.word':
            literals[addr] = int(operands.strip(), 16)
        elif re.fullmatch(r'b(?:eq|ne|mi|pl|hi|ls|lo|hs|gt|ge|lt|le)?|cbn?z', op):
            target = re.search(r'0x([0-9a-f]+)\s+<audio_erase_irq', operands)
            assert target and int(target[1], 16) in local, f'FE1 nonlocal branch: {op} {operands}'
        elif op == 'bx':
            assert operands == 'lr', f'FE1 nonlocal branch: {op} {operands}'
        else:
            assert op in opcodes, f'FE1 unexpected instruction: {op} {operands}'
            assert not re.match(r'pc\b', operands) and (op != 'pop' or operands.endswith('pc}')), \
                f'FE1 unexpected control transfer: {op} {operands}'
    assert cursor == run + code['size'], 'FE1 disassembly stopped early'
    assert {pcm, state} <= set(literals.values()), 'Missing FE1 data addresses'
    assert all(value in (pcm, state, 0x41108014) or 0x41270000 <= value < 0x41271000
               for value in literals.values()), 'FE1 literal points outside internal data or I2S/RTC MMIO'
    print(f'FE1 RAM audit passed: I2S vector and call-free ISR in CRAM, {pcm_bytes:,} B PCM in DMEM')
    return mode, {'audio_erase:.internalRAM.bss.audio_erase': {'address': start, 'bytes': size}}


def audit(build=None, mb16_version=None, write_report=True, erase_audio=None):
    mb16 = mb16_version is not None
    build = Path(build) if build else ROOT / 'build/fw'
    layout = audit_mb16_layout(build, mb16_version) if mb16 else None
    text = (build / 'spi_screen.map').read_text()
    regions = {}
    memory = text.split('MEMORY CONFIGURATION', 1)[1].split('SEGMENT ALLOCATION MAP', 1)[0]
    for match in re.finditer(r'^\s*(\w+)\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})', memory, re.M):
        regions[match[1]] = dict(zip(('origin', 'size', 'used', 'free'), (int(match[i], 16) for i in range(2, 6))))
    assert regions['TCM_DRAM_NON_SECURE']['size'] == 0xffff, 'Unexpected ET DTCM size'
    sections = audit_psram(text)
    wifi = bool(re.search(r'^\s*\.wifi_ram\s', text, re.M))
    header_base, header_bytes = sections['.asset_psram_hdr']
    pack_base, capacity = sections['.asset_psram']
    bench_base, bench_bytes = sections['.bench_psram']
    xflash = bool(re.search(r'\bxflash\.obj\b', text))
    ring = '.asset_ring' in sections
    ring_base, ring_bytes = sections.get('.asset_ring', (bench_base + bench_bytes, 0))
    x2_objects = re.findall(r'\b(asset_xflash|asset_xpack|asset_xstore|asset_stream)\.obj\b', text)
    assert bool(x2_objects) == xflash and (not xflash or set(x2_objects) == {'asset_xflash', 'asset_xpack', 'asset_xstore', 'asset_stream'}), \
        'X2 code must be linked completely with CC35_XFLASH=1 and absent with CC35_XFLASH=0'
    assert not re.search(r'(doom\w*|mixer|sfx_queue)\.(?:a|obj)', text, re.I), 'Unwanted game/mixer objects'
    if not wifi:
        assert not re.search(r'(lwip|wifi_stack|wifi_host_driver|hostap|nimble)\.a', text, re.I), 'Wi-Fi in disabled build'
    # TI map's output section header may span a newline and contain a * marker.
    allocation = text.split('SECTION ALLOCATION MAP', 1)[1].split('GLOBAL SYMBOLS', 1)[0]
    erase_mode, erase_placements = audit_erase_audio(text, build, erase_audio)
    for name in ('.dtcm_dma', '.internalRAM.bss', '.asset_flash', '.asset_save_request') + (
            ('.wifi_ram',) if wifi else ()):
        match = re.search(re.escape(name) + r'\s+\*?\s*0\s+([0-9a-f]{8})\s+([0-9a-f]{8})', allocation)
        assert match, f'Missing section {name}'
        sections[name] = (int(match[1], 16), int(match[2], 16))
    dtcm = regions['TCM_DRAM_NON_SECURE']
    dmem = regions['DRAM']
    for name, region in (('.dtcm_dma', dtcm), ('.internalRAM.bss', dmem)):
        address, size = sections[name]
        assert region['origin'] <= address and address + size <= region['origin'] + region['size'], f'{name} misplaced'
    assert sections['.dtcm_dma'][1] == 32640, 'DTCM ping-pong size changed'
    assert sections['.asset_save_request'] == (0x2807ffe0, 32), 'Save request must be high-DRAM NOINIT'
    assert dmem['origin'] + dmem['size'] == 0x2807ffe0, 'Ordinary DRAM must exclude handoff'
    pending = re.search(r'\.asset_save_request\s+\*?\s*0\s+[0-9a-f]{8}\s+[0-9a-f]{8}\s+(\S+)', allocation)
    assert pending and pending[1] in ('UNINITIALIZED', 'NOLOAD'), 'Save request has a load image'
    assert re.search(r'asset_flash_store\.obj\s+\(\.asset_save_request\)', allocation), 'Missing request owner'
    for name, run, size in boot_records(text):
        assert run + size <= 0x2807ffe0 or run >= 0x28080000, f'Boot init record {name} overlaps save handoff'
    wifi_placements = {}
    if wifi:
        wifi_address, wifi_size = sections['.wifi_ram']
        assert dmem['origin'] <= wifi_address and wifi_address + wifi_size <= dmem['origin'] + dmem['size'], 'Wi-Fi state must stay internal'
        for symbol, minimum, pattern in (
                ('ram_heap', 80095, r'\(\.common:ram_heap\)'),
                ('g_hif_staging_buffer', 16384, r'hif\.obj\s+\(\.internalRAM\)')):
            match = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+.*' + pattern, allocation, re.M)
            assert match, f'Missing {symbol} memory evidence'
            address, size = int(match[1], 16), int(match[2], 16)
            assert size >= minimum and dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], f'{symbol} must be DMEM'
            wifi_placements[symbol] = {'address': address, 'bytes': size}
        assert 'TI_POSIX_FREERTOS_MEMORY_ENABLEADV' in (build / 'syscfg/ti_freertos_config.c').read_text(), 'malloc must share RTOS heap'
        assert not re.search(r'\b(NVOCMP|NVS_init|HOSTwrite|HOSTgetenv)\b|C\$\$IO\$\$', text), 'Persistence/CIO unexpectedly linked'
        assert 'wifi_hif_read' in text and 'wifi_xmem_read' in text and 'wifi_xmem_write' in text, 'CPU HIF bounce adapters missing'
        assert regions['DRAM']['free'] >= 16384, 'Insufficient DMEM static margin'
    address, size = sections['.asset_flash']
    assert address % 32 == 0 and 0x14002400 <= address and address + size <= 0x14002400 + regions['FLASH']['size'], 'Flash pack placement'
    blob = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+asset_blob\.obj\s+\(\.asset_flash\)', allocation, re.M)
    assert blob and int(blob[1], 16) == address, 'Missing flash blob input'
    pack_bytes = int(blob[2], 16)
    assert sections['.internalRAM.bss'][1] >= 32640 + 32768, 'DMEM bands/staging missing'
    # All explicitly named internalRAM inputs must occur in the DMEM section.
    for match in re.finditer(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+.*\(\.internalRAM(?:\.[^)]*)?\)', allocation, re.M):
        address, size = int(match[1], 16), int(match[2], 16)
        assert dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], 'DMEM input escaped to DTCM'
    placements = audit_siv_ota(text, allocation, dmem, install=mb16)
    placements.update(erase_placements)
    stress = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+flash_stress\.obj\s+\(\.internalRAM.bss.flash_stress\)', allocation, re.M)
    if stress:
        address, size = int(stress[1], 16), int(stress[2], 16)
        assert wifi and dmem['free'] >= 16384, 'Flash stress requires Wi-Fi and >=16 KiB free DMEM'
        assert 4096 <= size <= 5120, 'Stress TCB/buffer/health budget changed'
        assert dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], 'Stress buffer must stay in DMEM'
        placements['flash_stress:.internalRAM.bss.flash_stress'] = {'address': address, 'bytes': size}
        scratch = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+flash_stress\.obj\s+\(\.bss.flash_stress\)', allocation, re.M)
        assert scratch, 'Missing stress stack/report DTCM input'
        address, size = int(scratch[1], 16), int(scratch[2], 16)
        assert 10240 <= size <= 11264 and dtcm['origin'] <= address <= address + size <= dtcm['origin'] + dtcm['size'], \
            'Stress stack/report must fit in DTCM'
        placements['flash_stress:.bss.flash_stress'] = {'address': address, 'bytes': size}
    for obj, section, expected, region in (
            ('lcd_buffers', '.dtcm_dma', 32640, dtcm),
            ('lcd_buffers', '.internalRAM.bss.bands', 32640, dmem),
            ('lvgl_stdlib_builtin_lv_mem_core_builtin', '.internalRAM.bss.lvgl', 65536, dmem),
            ('lvport', '.internalRAM.bss.lvstack', 12288, dmem),
            ('asset_player', '.internalRAM.bss.assets', None, dmem),
            ('audio_i2s', '.internalRAM.bss.audio', None, dmem),
            ('st7789', '.internalRAM.bss.lcd', None, dmem)):
        # Static C symbols are omitted by the linker map; audit their dedicated
        # object input section, which includes the complete arrays/state.
        match = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+' + obj +
                          r'\.obj\s+\(' + re.escape(section) + r'\)', allocation, re.M)
        assert match, f'Missing DMA input {obj}:{section}'
        address, size = int(match[1], 16), int(match[2], 16)
        assert region['origin'] <= address and address + size <= region['origin'] + region['size'], f'{obj}:{section} misplaced'
        assert expected is None or size == expected, f'{obj}:{section} size changed'
        placements[f'{obj}:{section}'] = {'address': address, 'bytes': size}
    generated = (build / 'syscfg/ti_drivers_config.c').read_text()
    channels = [int(value) for value in re.findall(r'\.(?:tx|rx)DmaChannel\s*=\s*(\d+)', generated)]
    assert sorted(channels) == [0, 1, 2, 3, 4, 5], f'Unexpected DMA channels {channels}'
    assert re.search(r'\.baseAddr = SPI0_BASE,[\s\S]*?\.rxDmaChannel = 5,[\s\S]*?\.txDmaChannel = 4,[\s\S]*?\.csnPin\s*= GPIO_INVALID_INDEX', generated), 'X1 SPI0 must use software CS and DMA 4/5'
    assert not re.search(r'xflash\.obj\s+\(\.dtcm_dma\)', allocation), 'X1 must not use the LCD DTCM DMA section'
    xflash_dma = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+xflash\.obj\s+\(\.internalRAM\.bss\.xflash\)', allocation, re.M)
    if xflash_dma:
        address, size = int(xflash_dma[1], 16), int(xflash_dma[2], 16)
        assert size == 4096 and dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], 'X1 bounce buffer must be 4 KiB DMEM'
        placements['xflash:.internalRAM.bss.xflash'] = {'address': address, 'bytes': size}
    # X2: producer stack, TCB, semaphores and stream state live in DMEM; nothing of it may
    # land in DTCM, which the LCD bands and LVGL need.
    xstream = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+asset_xflash\.obj\s+\(\.internalRAM\.bss\.xstream\)', allocation, re.M)
    if ring:
        assert xstream, 'X2 state must be in .internalRAM.bss.xstream'
        address, size = int(xstream[1], 16), int(xstream[2], 16)
        assert dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], 'X2 state must be DMEM'
        assert 3072 <= size <= 8192, 'X2 DMEM budget is 8 KiB including the 3 KiB producer stack'
        placements['asset_xflash:.internalRAM.bss.xstream'] = {'address': address, 'bytes': size}
    leaked = re.findall(r'^\s+[0-9a-f]{8}\s+[0-9a-f]{8}\s+(?:asset_xflash|asset_xpack|asset_xstore|asset_stream)\.obj\s+\((\.(?:bss|data|common)[^)]*)\)', allocation, re.M)
    assert not leaked, f'X2 must add nothing to DTCM: {leaked}'
    assert 'I2SWFF3_objects' in generated and 'CONFIG_I2S_AUDIO' in generated, 'I2S configuration missing'
    pins = (build / 'syscfg/ti_drivers_config.h').read_text()
    for name, gpio in (('CONFIG_GPIO_XFLASH_CS', 26), ('CONFIG_GPIO_SPI_XFLASH_SCLK', 27),
                      ('CONFIG_GPIO_SPI_XFLASH_POCI', 28), ('CONFIG_GPIO_SPI_XFLASH_PICO', 29)):
        assert re.search(r'#define\s+' + name + r'\s+' + str(gpio) + r'\b', pins), f'Wrong X1 pin {name}'
    for pin, gpio in (('SD1', 17), ('SCK', 19), ('WS', 16)):
        assert re.search(r'#define\s+CONFIG_GPIO_I2S_AUDIO_' + pin + r'\s+' + str(gpio) + r'\b', pins), f'I2S {pin} pin changed'
    assert re.search(r'\.sd0Pin\s*=\s*GPIO_INVALID_INDEX', generated), 'I2S SD0 must be disabled'
    hsmi2s = 'hsm_i2s_test.obj' in text
    i2s_driver = r'I2SWFF3\.obj' if hsmi2s else r'I2SWFF3\.c\.obj'
    assert re.search(i2s_driver, text), 'I2SWFF3 driver missing'
    i2s_object = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+.*\(\.bss.I2SWFF3_objects\)', allocation, re.M)
    assert i2s_object and dmem['origin'] <= int(i2s_object[1], 16) and int(i2s_object[1], 16) + int(i2s_object[2], 16) <= dmem['origin'] + dmem['size'], 'I2S SDK DMA state must be DMEM'
    audio_bytes = placements['audio_i2s:.internalRAM.bss.audio']['bytes']
    if erase_mode == 2:
        assert 3072 <= audio_bytes <= 4096, 'FE1 audio task stack/control budget changed'
    elif erase_mode == 1:
        assert audio_bytes in (3992 + n * 4 * 4 for n in (256, 512, 1024, 2048)), 'FE1 software ring budget changed'
    else:
        assert 4096 + 3072 <= audio_bytes <= 8192, 'I2S ring/stack budget changed'
    for match in re.finditer(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+.*' + i2s_driver + r'\s+\((\.(?:bss|data)[^)]*)\)', allocation, re.M):
        address, size = int(match[1], 16), int(match[2], 16)
        assert dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], 'I2S driver state escaped DMEM'
    if hsmi2s:
        assert 'HSMXXF3.obj' in allocation and 'HSMXXF3.c.obj' not in allocation, 'Expected one instrumented HSM backend'
        assert 'I2SWFF3.c.obj' not in allocation, 'Expected one instrumented I2S backend'
        state_bytes = 0
        for section in ('.internalRAM.bss.hsmi2s', '.bss.AESCMACXXF3_objects',
                        '.bss.AESCTRXXF3_objects', '.bss.SHA2XXF3HSM_objects', '.bss.RNGXXF3HSM_objects'):
            match = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+.*\(' + re.escape(section) + r'\)', allocation, re.M)
            assert match, f'I2S/HSM placement missing for {section}'
            address, size = int(match[1], 16), int(match[2], 16)
            assert (address % 4 == 0 and dmem['origin'] <= address and
                    address + size <= dmem['origin'] + dmem['size']), f'{section} must be aligned in DMEM'
            placements[section] = {'address': address, 'bytes': size}
            state_bytes += size
        mailbox = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+HSMXXF3\.obj \(\.bss\.operation\)', allocation, re.M)
        assert mailbox, 'Missing HSM mailbox buffers'
        address, size = int(mailbox[1], 16), int(mailbox[2], 16)
        assert address % 4 == 0 and dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], \
            'HSM mailbox buffers must be aligned in DMEM'
        placements['HSMXXF3:.bss.operation'] = {'address': address, 'bytes': size}
        assert 3072 <= state_bytes <= 8192, 'I2S/HSM stack and instance budget exceeded'
        assert 'RNGXXF3HSM_returnBehavior = RNG_RETURN_BEHAVIOR_POLLING' in generated
    external = json.loads((build / 'syscfg/external_memory_configurator.json').read_text())
    assert external['flash_type']['flash_device_type'] == ('W25Q12PW' if mb16 else 'IS25WJ032F'), 'Wrong flash'
    assert external['psram_type'] == 'STACKED_PSRAM_AP_8M', 'Wrong ET image configuration'
    assert external['internal']['memory_mode'] == 0 and external['internal']['dtcm'] == 64, 'Wrong DTCM memory mode'
    assert external['internal']['itcm'] == 32, 'Wrong CRAM size'
    rtos = (build / 'syscfg/FreeRTOSConfig.h').read_text()
    heap = re.search(r'#define\s+configTOTAL_HEAP_SIZE\s+\(\(size_t\)\((0x[0-9a-fA-F]+|\d+)\)\)', rtos)
    assert heap and int(heap[1], 0) == (327680 if wifi else 16384), 'Unexpected FreeRTOS heap reservation'
    swap = re.search(r'\b([0-9a-f]{8})\s+st7789_swap_inplace\b', text)
    assert swap and int(swap[1], 16) < 0x8000, 'Swap loop must run from CRAM'
    # Generated linker slot is authoritative for the fixed, OTA-disabled layout.
    linker = (build / 'syscfg/ti_build_linker.cmd.toolbox').read_text()
    slot_match = re.search(r'#define\s+build_linker_toolbox_FLASH_SIZE\s+(0x[0-9a-fA-F]+|\d+)', linker)
    assert slot_match, 'Missing generated app slot size'
    # FLASH_SIZE includes the 8 KiB prefix reserved ahead of the MCUboot image.
    slot = external['inputs']['vendor_app_slot1_size'] * 1024
    # Toolbox 4.3.23's FLASH_SIZE retains the old size after a vendor-region
    # reservation (doom #8); our linker explicitly constrains the real slot.
    assert int(slot_match[1], 0) >= slot + 8192, 'Invalid generated linker size'
    expected_slot = layout['slot_bytes'] if mb16 else 0x1bb000
    assert regions['FLASH']['size'] + regions['FLASH_INT_VEC']['size'] == slot + 8192 == expected_slot, 'Linker/physical slot disagree'
    assert external['inputs']['vendor_specific_max_size'] == 1280 and external['internal']['ota'] == mb16, 'Store reservation/OTA changed'
    flash_map = (build / 'syscfg/ti_flash_map_config.c').read_text()
    flash_symbols = {name: int(value, 16) for name, value in re.findall(r'uint32_t (\w+) = (0x[0-9A-Fa-f]+);', flash_map)}
    store = (0xdb000, 0xa00db000, 0x140000)
    if mb16:
        # audit_mb16_layout compared every symbol with the Mem_cfg derivation; the firmware's own
        # layout check (asset_flash_store.c) hard-codes these values, so tie both to the same numbers.
        s = layout['slots']
        store = (s['store'][0], 0xa0000000 + s['store'][0], s['store'][1])
        for name, value in dict(nvocmp_physical_slot_address=0x2f3000, key_storage_physical_slot_address=0x313000,
                                vendor_image_physical_slot_1_address=0x31d000,
                                vendor_image_slot_1_region_size=0x671000).items():
            assert flash_symbols.get(name) == value, f'Firmware layout check constants differ from the map: {name}'
    for name, value in dict(vendor_specific_physical_slot_address=store[0],
                            vendor_specific_logical_slot_address=store[1],
                            vendor_specific_region_size=store[2],
                            nvocmp_physical_slot_address=0x2f3000 if mb16 else 0x21b000,
                            key_storage_physical_slot_address=0x313000 if mb16 else 0x23b000,
                            vendor_image_physical_slot_1_address=0x31d000 if mb16 else 0x245000,
                            vendor_image_slot_1_region_size=expected_slot).items():
        assert flash_symbols.get(name) == value, f'Unexpected flash layout: {name}'
    actions = json.loads((build / 'syscfg/action_params.json').read_text())['programming']['payload_param']['payload']['prog_req_content']
    for name in ('protected_storage', 'flash_factory_reset', 'fuse_programming_instruction_update'):
        assert not actions[name], f'Programming must preserve store: {name}'
    manifest = json.loads((build / 'toolbox/tool_settings.json').read_text())['programming_debug_and_ota_signed_components']
    assert not manifest['protected_storage'], 'Programmer includes protected storage'
    assert 'FlashWFF3' in allocation and re.search(r'\b0000[0-7][0-9a-f]{3}\s+Flash(?:Program|SectorErase)', text), 'SDK flash critical code must run from CRAM'
    image_size = (build / 'toolbox/primary_vendor_image.sign.bin').stat().st_size
    if mb16:
        # PSA keeps the first 4 KiB of the slot (minus 20 header bytes) out of the file budget.
        slot = layout['psa_budget']
    assert image_size <= slot, f'SIGNED IMAGE DOES NOT FIT: {image_size} > {slot}'
    # Only the 4 MB demo image (LVGL demos linked in) may run the slot full (DEMO1). The 16 MB slot has
    # room, so the 64 KiB floor holds for every image there.
    demos = bool(re.search(r'^\s*[0-9a-f]{8}\s+ui_lvdemos_create\b', text, re.M))
    headroom_floor = 0 if demos and not mb16 else 65536
    assert slot - image_size >= headroom_floor, 'Signed app headroom below 64 KiB'
    if mb16:
        # Same signed-GPE, rollback/fuse policy, commit-request and programmer-path checks as the lite image.
        from ota_lite_audit import audit_lite_policy, audit_signed
        audit_mb16_toolbox(build, layout)
        audit_lite_policy(build, mb16_version, True)
        audit_signed(build, mb16_version, layout['slot_bytes'], True)
        assert not re.search(r'\bFWU\.a\b', text), 'Stock FWU archive linked'
    modules = {}
    summary = text.split('MODULE SUMMARY', 1)[1].split('GLOBAL SYMBOLS', 1)[0]
    for match in re.finditer(r'^\s+((?:lvgl_|ui_)\w+\.obj)\s+(\d+)\s+(\d+)\s+(\d+)\s*$', summary, re.M):
        modules[match[1]] = tuple(int(match[i]) for i in (2, 3, 4))
    assert modules, 'Missing LVGL module size evidence'
    fonts = {name: code + ro for name, (code, ro, rw) in modules.items()
             if re.fullmatch(r'lvgl_font_lv_font_montserrat_(14|20|48)\.obj', name)}
    assert len(fonts) == 3, 'Unexpected linked font set'
    report = {'regions': regions, 'dma_sections': sections, 'dma_channels': channels,
              'placements': placements,
              'app_slot_bytes': slot,
              'app_slot_headroom': slot - image_size,
              'app_slot_headroom_floor': headroom_floor,
              'store': {'physical': store[0], 'logical': store[1], 'region_bytes': store[2],
                        'capacity': store[2] - 64, 'request_address': 0x2807ffe0, 'request_bytes': 32},
              'flash_mb': 16 if mb16 else 4,
              'vendor_slot_bytes': layout['slot_bytes'] if mb16 else None,
              'asset_pack_bytes': pack_bytes,
              'wifi': wifi, 'wifi_placements': wifi_placements,
              'asset_psram_capacity': capacity,
              'stream_ring': {'address': ring_base, 'bytes': ring_bytes, 'slots': 8 if ring else 0},
              'bench_psram': {'address': bench_base, 'bytes': bench_bytes},
              'retained_header': {'address': header_base, 'bytes': header_bytes, 'pack_address': pack_base},
              'signed_image_bytes': (build / 'toolbox/primary_vendor_image.sign.bin').stat().st_size,
              'lvgl_flash_bytes': sum(code + ro for name, (code, ro, rw) in modules.items() if name.startswith('lvgl_')),
              'font_flash_bytes': fonts,
              'ui_flash_bytes': sum(code + ro for name, (code, ro, rw) in modules.items() if name.startswith('ui_')),
              'lvgl_pool_bytes': 65536, 'lvgl_stack_bytes': 12288, 'console_stack_bytes': 4096,
              'freertos_heap_bytes': int(heap[1], 0)}
    if write_report:
        (build / 'memory.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'P2+A5+X2 audit passed: store region, NOINIT request/retained pack, X2 stream ring, '
          f'CRAM flash routines, internal I2S DMA/SDK state, DMA channels, pool/stacks, '
          f'signed slot + {headroom_floor:,} B required headroom')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--psram-only', type=Path, metavar='MAP', help='audit PSRAM without a signed bundle')
    parser.add_argument('--lite', action='store_true', help='expect the lite PSRAM layout')
    parser.add_argument('--mb16', nargs=2, metavar=('BUILD_DIR', 'VERSION'),
                        help='audit a CC35_FLASH_MB=16 bundle (build/mb16/<VERSION>)')
    parser.add_argument('--verify-only', action='store_true', help='with --mb16: do not write memory.json')
    parser.add_argument('--erase-audio', type=int, choices=(0, 1, 2), help='require this FE1 build mode')
    args = parser.parse_args()
    if args.mb16:
        directory = Path(args.mb16[0])
        try:
            audit(directory, args.mb16[1], not args.verify_only, args.erase_audio)
        except (AssertionError, ValueError, OSError, KeyError) as error:
            raise SystemExit(f'16 MB audit failed: {error}')
    elif args.psram_only:
        text = args.psram_only.read_text()
        sections = audit_psram(text, lite=args.lite)
        audit_erase_audio(text, args.psram_only.parent, args.erase_audio)
        print('PSRAM placement audit passed' + (f': {sections[".asset_psram"][1]:,} B pack, '
              f'{sections[".bench_psram"][1]:,} B benchmark metrics' if sections else ': no lite reservations'))
    else:
        audit(erase_audio=args.erase_audio)
