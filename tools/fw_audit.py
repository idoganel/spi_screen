"""Fail a firmware build if DMA placement/configuration differs from board #2X."""
from pathlib import Path
import json
import re

ROOT = Path(__file__).resolve().parents[1]


def audit_siv_ota(text, allocation, dmem):
    match = re.search(r'^\.ota_ram\s+0\s+([0-9a-f]{8})\s+([0-9a-f]{8})', allocation, re.M)
    linked = bool(re.search(r'\bota_verify\.obj\b', allocation))
    assert bool(match) == linked, 'SIV OTA state and code must be enabled together'
    if not linked:
        assert not re.search(r'\bsiv_(?:hsm|ota|update|container)\.obj\b', allocation), 'SIV OTA leaked into default build'
        return {}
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


def audit():
    build = ROOT / 'build/fw'
    text = (build / 'spi_screen.map').read_text()
    regions = {}
    memory = text.split('MEMORY CONFIGURATION', 1)[1].split('SEGMENT ALLOCATION MAP', 1)[0]
    for match in re.finditer(r'^\s*(\w+)\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})', memory, re.M):
        regions[match[1]] = dict(zip(('origin', 'size', 'used', 'free'), (int(match[i], 16) for i in range(2, 6))))
    assert regions['TCM_DRAM_NON_SECURE']['size'] == 0xffff, 'Unexpected ET DTCM size'
    assert regions['PSRAM']['size'] == 8 * 1024 * 1024, 'Unexpected PSRAM size'
    assert regions['PSRAM']['used'] == 8 * 1024 * 1024, 'Asset reservation changed'
    wifi = bool(re.search(r'^\s*\.wifi_ram\s', text, re.M))
    header_bytes = 64  # retained-pack header (asset_retain.h), first object of the PSRAM pack region
    pack_base = 0x60001000 + header_bytes
    # X2 adds eight streaming slots. D9b keeps its CPU-only metrics below them.
    xflash = bool(re.search(r'\bxflash\.obj\b', text))
    ring = bool(re.search(r'^\s*\.asset_ring\s', text, re.M))
    assert ring == xflash, 'The X2 stream ring must exist exactly when the xflash code is linked'
    x2_objects = re.findall(r'\b(asset_xflash|asset_xpack|asset_xstore|asset_stream)\.obj\b', text)
    assert bool(x2_objects) == xflash and (not xflash or set(x2_objects) == {'asset_xflash', 'asset_xpack', 'asset_xstore', 'asset_stream'}), \
        'X2 code must be linked completely with CC35_XFLASH=1 and absent with CC35_XFLASH=0'
    ring_bytes = 8 * 128 * 1024 if ring else 0
    bench_bytes = 512 * 1024 + 2048
    capacity = 8 * 1024 * 1024 - 4096 - header_bytes - (327680 if wifi else 0) - ring_bytes - bench_bytes
    pack_top = 0x607b0000 if wifi else 0x60800000
    assert not re.search(r'(doom\w*|mixer|sfx_queue)\.(?:a|obj)', text, re.I), 'Unwanted game/mixer objects'
    if not wifi:
        assert not re.search(r'(lwip|wifi_stack|wifi_host_driver|hostap|nimble)\.a', text, re.I), 'Wi-Fi in disabled build'
    # TI map's output section header may span a newline and contain a * marker.
    allocation = text.split('SECTION ALLOCATION MAP', 1)[1].split('GLOBAL SYMBOLS', 1)[0]
    sections = {}
    for name in ('.dtcm_dma', '.internalRAM.bss', '.asset_flash', '.asset_psram_hdr', '.asset_psram',
                 '.bench_psram', '.asset_save_request') + (('.asset_ring',) if ring else ()) + (
                 ('.wifi_ram', '.externalRAM.rtos_heap') if wifi else ()):
        match = re.search(re.escape(name) + r'\s+\*?\s*0\s+([0-9a-f]{8})\s+([0-9a-f]{8})', allocation)
        assert match, f'Missing section {name}'
        sections[name] = (int(match[1], 16), int(match[2], 16))
    dtcm = regions['TCM_DRAM_NON_SECURE']
    dmem = regions['DRAM']
    for name, region in (('.dtcm_dma', dtcm), ('.internalRAM.bss', dmem)):
        address, size = sections[name]
        assert region['origin'] <= address and address + size <= region['origin'] + region['size'], f'{name} misplaced'
    assert sections['.dtcm_dma'][1] == 32640, 'DTCM ping-pong size changed'
    assert sections['.asset_psram_hdr'] == (0x60001000, header_bytes), 'Retained header bounds'
    assert sections['.asset_psram'] == (pack_base, capacity), 'PSRAM pack bounds'
    bench_base = pack_base + capacity
    assert sections['.bench_psram'] == (bench_base, bench_bytes), 'D9b PSRAM bounds'
    assert bench_base + bench_bytes + ring_bytes == pack_top, 'PSRAM pack/trace/ring boundary'
    if ring:
        assert sections['.asset_ring'] == (bench_base + bench_bytes, ring_bytes), 'X2 stream ring bounds'
    assert sections['.asset_save_request'] == (0x2807ffe0, 32), 'Save request must be high-DRAM NOINIT'
    assert dmem['origin'] + dmem['size'] == 0x2807ffe0, 'Ordinary DRAM must exclude handoff'
    pending = re.search(r'\.asset_save_request\s+\*?\s*0\s+[0-9a-f]{8}\s+[0-9a-f]{8}\s+(\S+)', allocation)
    assert pending and pending[1] in ('UNINITIALIZED', 'NOLOAD'), 'Save request has a load image'
    assert re.search(r'asset_flash_store\.obj\s+\(\.asset_save_request\)', allocation), 'Missing request owner'
    # P1: the header and the pack must survive a soft reset, so nothing at boot may
    # zero or copy into them. The map marks NOINIT/NOLOAD sections UNINITIALIZED/NOLOAD
    # (no load image) and the authoritative boot-time list is the linker-generated
    # copy/zero-init tables: no record may touch the retained range.
    retained_end = pack_top
    for name, owner in (('.asset_psram_hdr', 'asset_player.obj'), ('.asset_psram', 'asset_player.obj'),
                        ('.bench_psram', 'sys_stats.obj')) + (
            (('.asset_ring', 'asset_xflash.obj'),) if ring else ()):
        state = re.search(re.escape(name) + r'\s+\*?\s*0\s+[0-9a-f]{8}\s+[0-9a-f]{8}\s+(\S+)', allocation)
        assert state and state[1] in ('UNINITIALIZED', 'NOLOAD'), f'{name} must be NOINIT (no load image)'
        inputs = re.findall(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+(\S+)\s+\(' + re.escape(name) + r'\)', allocation, re.M)
        assert len(inputs) == 1 and inputs[0][2] == owner, f'{name} must hold only the {owner} object'
    tables = text.split('LINKER GENERATED COPY TABLES', 1)[1].split('LINKER GENERATED HANDLER TABLE', 1)[0]
    records = re.findall(r'^\s+(\S+): load addr=[0-9a-f]+, load size=[0-9a-f]+(?: bytes)?, run addr=([0-9a-f]{8}), run size=([0-9a-f]{8})', tables, re.M)
    assert records, 'Missing boot init records'
    for name, run, size in records:
        run, size = int(run, 16), int(size, 16)
        assert name not in ('.asset_psram', '.asset_psram_hdr', '.asset_ring', '.bench_psram'), f'{name} is initialised at boot'
        assert run + size <= 0x60001000 or run >= retained_end, f'Boot init record {name} overlaps the retained PSRAM region'
        assert run + size <= 0x2807ffe0 or run >= 0x28080000, f'Boot init record {name} overlaps save handoff'
    wifi_placements = {}
    if wifi:
        assert sections['.externalRAM.rtos_heap'] == (0x607b0000, 327680), 'Shared Wi-Fi heap overlaps pack'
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
    placements = audit_siv_ota(text, allocation, dmem)
    stress = re.search(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+flash_stress\.obj\s+\(\.internalRAM.bss.flash_stress\)', allocation, re.M)
    if stress:
        address, size = int(stress[1], 16), int(stress[2], 16)
        assert wifi and dmem['free'] >= 16384, 'Flash stress requires Wi-Fi and >=16 KiB free DMEM'
        assert 8192 <= size <= 16384, 'Stress stack/TCB/buffer/statistics budget changed'
        assert dmem['origin'] <= address and address + size <= dmem['origin'] + dmem['size'], 'Stress task must stay in DMEM'
        placements['flash_stress:.internalRAM.bss.flash_stress'] = {'address': address, 'bytes': size}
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
    assert 4096 + 3072 <= placements['audio_i2s:.internalRAM.bss.audio']['bytes'] <= 8192, 'I2S ring/stack budget changed'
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
    assert external['flash_type']['flash_device_type'] == 'IS25WJ032F', 'Wrong flash'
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
    assert regions['FLASH']['size'] + regions['FLASH_INT_VEC']['size'] == slot + 8192 == 0x1bb000, 'Linker/physical slot disagree'
    assert external['inputs']['vendor_specific_max_size'] == 1280 and not external['internal']['ota'], 'Store reservation/OTA changed'
    flash_map = (build / 'syscfg/ti_flash_map_config.c').read_text()
    flash_symbols = {name: int(value, 16) for name, value in re.findall(r'uint32_t (\w+) = (0x[0-9A-Fa-f]+);', flash_map)}
    for name, value in dict(vendor_specific_physical_slot_address=0xdb000,
                            vendor_specific_logical_slot_address=0xa00db000,
                            vendor_specific_region_size=0x140000,
                            nvocmp_physical_slot_address=0x21b000,
                            key_storage_physical_slot_address=0x23b000,
                            vendor_image_physical_slot_1_address=0x245000,
                            vendor_image_slot_1_region_size=0x1bb000).items():
        assert flash_symbols.get(name) == value, f'Unexpected flash layout: {name}'
    actions = json.loads((build / 'syscfg/action_params.json').read_text())['programming']['payload_param']['payload']['prog_req_content']
    for name in ('protected_storage', 'flash_factory_reset', 'fuse_programming_instruction_update'):
        assert not actions[name], f'Programming must preserve store: {name}'
    manifest = json.loads((build / 'toolbox/tool_settings.json').read_text())['programming_debug_and_ota_signed_components']
    assert not manifest['protected_storage'], 'Programmer includes protected storage'
    assert 'FlashWFF3' in allocation and re.search(r'\b0000[0-7][0-9a-f]{3}\s+Flash(?:Program|SectorErase)', text), 'SDK flash critical code must run from CRAM'
    image_size = (build / 'toolbox/primary_vendor_image.sign.bin').stat().st_size
    assert image_size <= slot, f'SIGNED IMAGE DOES NOT FIT: {image_size} > {slot}'
    assert slot - image_size >= 65536, 'Signed app headroom below 64 KiB'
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
              'store': {'physical': 0xdb000, 'logical': 0xa00db000, 'region_bytes': 0x140000,
                        'capacity': 0x140000 - 64, 'request_address': 0x2807ffe0, 'request_bytes': 32},
              'asset_pack_bytes': pack_bytes,
              'wifi': wifi, 'wifi_placements': wifi_placements,
              'asset_psram_capacity': capacity,
              'stream_ring': {'address': bench_base + bench_bytes, 'bytes': ring_bytes, 'slots': 8 if ring else 0},
              'bench_psram': {'address': bench_base, 'bytes': bench_bytes},
              'retained_header': {'address': 0x60001000, 'bytes': header_bytes, 'pack_address': pack_base},
              'signed_image_bytes': (build / 'toolbox/primary_vendor_image.sign.bin').stat().st_size,
              'lvgl_flash_bytes': sum(code + ro for name, (code, ro, rw) in modules.items() if name.startswith('lvgl_')),
              'font_flash_bytes': fonts,
              'ui_flash_bytes': sum(code + ro for name, (code, ro, rw) in modules.items() if name.startswith('ui_')),
              'lvgl_pool_bytes': 65536, 'lvgl_stack_bytes': 12288, 'console_stack_bytes': 4096,
              'freertos_heap_bytes': int(heap[1], 0)}
    (build / 'memory.json').write_text(json.dumps(report, indent=2) + '\n')
    print('P2+A5+X2 audit passed: store region, NOINIT request/retained pack, X2 stream ring (present only with xflash), CRAM flash routines, internal I2S DMA/SDK state, SPI/UART channels 0..3 + X1 SPI0 4/5 (11 reserved), pool/stacks, signed slot + 64 KiB headroom')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    audit()
