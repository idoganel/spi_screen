"""Fail a firmware build if DMA placement/configuration differs from board #2X."""
from pathlib import Path
import json
import re

ROOT = Path(__file__).resolve().parents[1]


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
    assert not re.search(r'(lwip|wifi_stack|wifi_host_driver|hostap|nimble|doom\w*|audio\w*)\.(?:a|obj)', text, re.I), 'Unwanted application objects'
    # TI map's output section header may span a newline and contain a * marker.
    allocation = text.split('SECTION ALLOCATION MAP', 1)[1].split('GLOBAL SYMBOLS', 1)[0]
    sections = {}
    for name in ('.dtcm_dma', '.internalRAM.bss', '.asset_flash', '.asset_psram'):
        match = re.search(re.escape(name) + r'\s+\*?\s*0\s+([0-9a-f]{8})\s+([0-9a-f]{8})', allocation)
        assert match, f'Missing section {name}'
        sections[name] = (int(match[1], 16), int(match[2], 16))
    dtcm = regions['TCM_DRAM_NON_SECURE']
    dmem = regions['DRAM']
    for name, region in (('.dtcm_dma', dtcm), ('.internalRAM.bss', dmem)):
        address, size = sections[name]
        assert region['origin'] <= address and address + size <= region['origin'] + region['size'], f'{name} misplaced'
    assert sections['.dtcm_dma'][1] == 32640, 'DTCM ping-pong size changed'
    assert sections['.asset_psram'] == (0x60001000, 8 * 1024 * 1024 - 4096), 'PSRAM pack bounds'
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
    placements = {}
    for obj, section, expected, region in (
            ('lcd_buffers', '.dtcm_dma', 32640, dtcm),
            ('lcd_buffers', '.internalRAM.bss.bands', 32640, dmem),
            ('lvgl_stdlib_builtin_lv_mem_core_builtin', '.internalRAM.bss.lvgl', 65536, dmem),
            ('lvport', '.internalRAM.bss.lvstack', 12288, dmem),
            ('asset_player', '.internalRAM.bss.assets', None, dmem),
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
    assert sorted(channels) == [0, 1, 2, 3], f'Unexpected DMA channels {channels}'
    external = json.loads((build / 'syscfg/external_memory_configurator.json').read_text())
    assert external['flash_type']['flash_device_type'] == 'IS25WJ032F', 'Wrong flash'
    assert external['psram_type'] == 'STACKED_PSRAM_AP_8M', 'Wrong ET image configuration'
    assert external['internal']['memory_mode'] == 0 and external['internal']['dtcm'] == 64, 'Wrong DTCM memory mode'
    assert external['internal']['itcm'] == 32, 'Wrong CRAM size'
    rtos = (build / 'syscfg/FreeRTOSConfig.h').read_text()
    heap = re.search(r'#define\s+configTOTAL_HEAP_SIZE\s+\(\(size_t\)\((0x[0-9a-fA-F]+|\d+)\)\)', rtos)
    assert heap and int(heap[1], 0) == 16384, 'Unexpected FreeRTOS heap reservation'
    swap = re.search(r'\b([0-9a-f]{8})\s+st7789_swap_inplace\b', text)
    assert swap and int(swap[1], 16) < 0x8000, 'Swap loop must run from CRAM'
    # Generated linker slot is authoritative for the fixed, OTA-disabled layout.
    linker = (build / 'syscfg/ti_build_linker.cmd.toolbox').read_text()
    slot_match = re.search(r'#define\s+build_linker_toolbox_FLASH_SIZE\s+(0x[0-9a-fA-F]+|\d+)', linker)
    assert slot_match, 'Missing generated app slot size'
    # FLASH_SIZE includes the 8 KiB prefix reserved ahead of the MCUboot image.
    slot = external['inputs']['vendor_app_slot1_size'] * 1024
    assert int(slot_match[1], 0) == slot + 8192, 'Linker/physical app slot disagree'
    image_size = (build / 'toolbox/primary_vendor_image.sign.bin').stat().st_size
    assert image_size <= slot, f'SIGNED IMAGE DOES NOT FIT: {image_size} > {slot}'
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
              'asset_pack_bytes': pack_bytes,
              'asset_psram_capacity': 8 * 1024 * 1024 - 4096,
              'signed_image_bytes': (build / 'toolbox/primary_vendor_image.sign.bin').stat().st_size,
              'lvgl_flash_bytes': sum(code + ro for name, (code, ro, rw) in modules.items() if name.startswith('lvgl_')),
              'font_flash_bytes': fonts,
              'ui_flash_bytes': sum(code + ro for name, (code, ro, rw) in modules.items() if name.startswith('ui_')),
              'lvgl_pool_bytes': 65536, 'lvgl_stack_bytes': 12288, 'console_stack_bytes': 4096,
              'freertos_heap_bytes': int(heap[1], 0)}
    (build / 'memory.json').write_text(json.dumps(report, indent=2) + '\n')
    print('A2 audit passed: flash blob, PSRAM pack bounds, shared DMA pairs, DMEM assets/pool/stack, image fits')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    audit()
