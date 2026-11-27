"""Audit the generated 4 MiB lite layout, signed image and RAM placement."""

import json
import re
import struct
import sys
from pathlib import Path

from memmap import REGION, block
from toolbox_settings import image_paths

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'firmware/siv_demo'))
from audit_build import audit_policy, require

SECTOR = 4096
SIV_RESERVE = 30 * 1024
MIN_HEADROOM = 64 * 1024
SLOT_PREFIX = SECTOR - 20
SLOTS = {
    'bl2_1': (0x002000, 0x02A000),
    'bl2_2': (0x02C000, 0x02A000),
    'wsoc_1': (0x056000, 0x042000),
    'wsoc_2': (0x098000, 0x042000),
    'profile': (0x0DB000, 0x002000),
    'nvocmp': (0x0DD000, 0x020000),
    'keys': (0x0FD000, 0x00A000),
    'vendor_1': (0x107000, 0x17C000),
    'vendor_2': (0x283000, 0x17C000),
    'bl3_1': (0x283000, 0),
    'bl3_2': (0x3FF000, 0),
}


def audit_layout(build):
    cfg = build / 'syscfg'
    config = json.loads((cfg / 'external_memory_configurator.json').read_text())
    flash, inputs = config['flash_type'], config['inputs']
    require(flash == {'flash_device_type': 'IS25WJ032F', 'flash_device_size': 4,
                      'flash_page_size': 256, 'flash_sector_size': SECTOR}, 'unexpected flash geometry')
    require(config['internal']['ota'] is True, 'OTA is disabled')
    require(inputs == {'boot_sector_size': 8, 'ti_btl2_slot1_size': 160, 'vendor_app_slot1_size': 1512,
                       'vendor_bl3_size': 0, 'nvs_data_max_size': 128, 'key_storage_data_max_size': 40,
                       'vendor_specific_max_size': 8, 'wsoc_code_slot1_size': 256, 'wsoc_bl2_cont_max_size': 0,
                       'psram_data': 8192, 'ti_fw_in_vendor_image': False}, 'unexpected Mem_cfg inputs')
    source = (cfg / 'ti_flash_map_config.c').read_text()
    c = {key: int(value, 16) for key, value in re.findall(r'uint32_t (\w+) = (0x[0-9a-fA-F]+);', source)}
    for name, stem in (('bl2', 'bl2'), ('wsoc', 'wifi_connectivity'),
                       ('vendor', 'vendor_image'), ('bl3', 'vendor_bl3')):
        for i in (1, 2):
            start, size = SLOTS[f'{name}_{i}']
            require((c[f'{stem}_physical_slot_{i}_address'], c[f'{stem}_slot_{i}_region_size']) ==
                    (start, size), f'{stem} slot {i} differs from intended map')
            logical = (0x14000000 if i == 1 else 0xA4000000)
            logical = (logical + SLOTS[f'vendor_{i}'][1] if name == 'bl3' else logical)
            require(c[f'{stem}_logical_slot_{i}_address'] == (logical if name in ('vendor', 'bl3')
                    else 0xA0000000 + start), f'{stem} logical window {i} differs')
    for name, stem in (('profile', 'vendor_specific'), ('nvocmp', 'nvocmp'), ('keys', 'key_storage')):
        start, size = SLOTS[name]
        require((c[f'{stem}_physical_slot_address'], c[f'{stem}_region_size'],
                 c[f'{stem}_logical_slot_address']) == (start, size, 0xA0000000 + start),
                f'{stem} differs from intended map')
    profile, profile_bytes = SLOTS['profile']
    for name in ('vendor_1', 'vendor_2'):
        start, size = SLOTS[name]
        require(profile + profile_bytes <= start or start + size <= profile, 'FWU can erase saved Wi-Fi')

    toolbox = build / 'toolbox'
    discovery = json.loads((toolbox / 'flash_discovery_configuration.json').read_text())
    xspi = discovery['xspi_header']
    require((xspi['flash_name'], xspi['flash_device_size'], xspi['flash_sector_size'], xspi['ram_name']) ==
            ('IS25WJ032F', 4, SECTOR, 'STACKED_PSRAM_AP_8M'), 'unexpected Toolbox xSPI configuration')
    ext = discovery['otfde_external_memory_map']
    require(all(ext[key] is True for key in ('vendor_alternate_image', 'ti_bl_alternate_image',
                                             'ti_wsoc_alternate_image', 'nvs_enable')),
            'alternate slots or NVS disabled in Toolbox discovery')
    boot = (toolbox / 'boot_sector_image.bin').read_bytes()
    require(boot[:16] == b'DPSF' * 4 and len(boot) <= 2 * SECTOR, 'unexpected Toolbox boot sector')
    # TI writes container starts at GPE base + 0xffc in both the FSDP prefix
    # and the protected external-memory-map TLV.
    for name, field, key, prefix, tlv in (
        ('bl2_1', 'boot_region_conf', 'boot_region_primary_ti_bl_start_phy_address', 0x10, 0x13C),
        ('bl2_2', 'boot_region_conf', 'boot_region_sec_ti_bl_start_phy_address', 0x14, 0x148),
        ('wsoc_1', 'nvs_code_region_conf', 'nvs_region_primary_wsoc_start_phy_address', 0x28, 0x18C),
        ('wsoc_2', 'nvs_code_region_conf', 'nvs_region_sec_wsoc_start_phy_address', 0x2C, 0x198),
        ('vendor_1', 'main_code_region_conf', 'main_code_region_vendor_image_start_phy_address', 0x20, 0x154),
        ('vendor_2', 'alt_code_region_conf', 'alt_code_region_vendor_image_start_phy_address', 0x24, 0x16C),
    ):
        expected = SLOTS[name][0] + 0xFFC
        require(ext[field][key] == struct.unpack_from('<I', boot, prefix)[0] ==
                struct.unpack_from('<I', boot, tlv)[0] == expected, f'{name} Toolbox placement differs')
    for i, (start, end) in enumerate(((0x107000, 0x282FFF), (0, 0x106FFF), (0x283000, 0x3FEFFF))):
        keys = f'mem_region_{i}_start_phy_address', f'mem_region_{i}_end_phy_address'
        require(tuple(ext[f'region_{i}'][key] for key in keys) == (start, end) ==
                struct.unpack_from('<II', boot, 0x104 + 12 * i), f'Toolbox region {i} differs')
        region = discovery['regions_settings'][f'region_{i}_protection']
        # The remap registers use inclusive 4 KiB logical page indices.
        logical = (0x14000000, 0xA0000000, 0xA4000000)[i]
        require(region[f'mem_region_{i}_physical_offset'] * SECTOR == start and
                region[f'mem_region_{i}_start_address'] * SECTOR == logical and
                (region[f'mem_region_{i}_end_address'] + 1) * SECTOR - logical == end + 1 - start,
                f'OTFDE region {i} differs')
    nvs = ext['nvs_code_region_conf']
    require(struct.unpack_from('<I', boot, 0x38)[0] == nvs['nvs_start_phy_address'] == 0x0DA000 and
            struct.unpack_from('<II', boot, 0x184) == (0x0DA000, nvs['nvs_region_size']) and
            nvs['nvs_region_size'] == 0x02D000, 'Toolbox NVS aggregate differs')
    require(struct.unpack_from('<II', boot, 0x18) == (0xFFFFFFFF, 0xFFFFFFFF),
            'unexpected vendor BL3 in boot directory')

    for file, slot, payload in (('primary_tbl_image.bin', 'bl2_1', 160 * 1024),
                                ('primary_ti_wireless_fw_image.bin', 'wsoc_1', 256 * 1024)):
        size = (toolbox / file).stat().st_size
        require(0 < size <= payload and size + SECTOR < SLOTS[slot][1], f'{file} does not fit')
    return SLOTS['vendor_1'][1]


def audit_signed(build, version, slot_bytes, siv):
    path = build / 'toolbox/primary_vendor_image.sign.bin'
    size = path.stat().st_size
    with path.open('rb') as image:
        header = image.read(48)
        require(len(header) == 48 and header[16:20] == header[44:48] == b'\xc2G\x0ci',
                'invalid signed manifest')
        require('.'.join(map(str, struct.unpack_from('<BBHI', header, 36))) == version and header[36] == 0,
                'unexpected signed version or major')
        header_bytes, protected_bytes, image_bytes = struct.unpack_from('<HHI', header, 24)
        tlv = 16 + header_bytes + image_bytes
        require(header_bytes == 32 and protected_bytes >= 4 and tlv + protected_bytes + 4 <= size,
                'invalid signed image lengths')
        image.seek(tlv)
        require(struct.unpack('<HH', image.read(4)) == (0x6908, protected_bytes), 'invalid protected TLV')
        image.seek(tlv + protected_bytes)
        require(struct.unpack('<HH', image.read(4)) == (0x6907, size - tlv - protected_bytes),
                'invalid signed TLV')
    headroom = slot_bytes - SLOT_PREFIX - size
    reserve = 0 if siv else SIV_RESERVE
    require(headroom >= MIN_HEADROOM + reserve, 'less than 64 KiB of unreserved headroom')
    settings = json.loads((build / 'toolbox/tool_settings.json').read_text())
    components = settings['programming_debug_and_ota_signed_components']
    image_paths(components)
    for name, artifact in (('primary_vendor_image', path.name), ('boot_sector', 'boot_sector_image.bin'),
                           ('primary_tbl', 'primary_tbl_image.bin'),
                           ('primary_ti_wsoc', 'primary_ti_wireless_fw_image.bin'),
                           ('programming_instructions', 'programming_instructions_image.sign.bin')):
        require(Path(components[name]).resolve() == (build / 'toolbox' / artifact).resolve(),
                f'programmer references a different {name}')
    for name in ('programming', 'debug'):
        require(Path(components['actions_req_paths'][name]).resolve() ==
                (build / 'toolbox' / f'{name}_action_request.sign.bin').resolve(), f'unexpected {name} action')
    require(all(not components[name] for name in ('secondary_vendor_image', 'secondary_tbl',
                                                   'secondary_ti_wsoc', 'primary_vendor_sbl',
                                                   'secondary_vendor_sbl')), 'unexpected additional image')
    return size, headroom


def audit_ram(build, slot_bytes, variant, siv):
    image_map = (build / 'spi_screen.map').read_text()
    regions = {}
    for line in block(image_map, 'MEMORY CONFIGURATION', 'SEGMENT ALLOCATION MAP').splitlines():
        match = REGION.fullmatch(line)
        if match:
            name, origin, size, used, _, _ = match.groups()
            regions[name] = tuple(int(value, 16) for value in (origin, size, used))
    require(regions['FLASH_INT_VEC'][1] + regions['FLASH'][1] == slot_bytes, 'linker span differs from GPE slot')
    require(regions['PSRAM'] == (0x60000000, 0x800000, 0), 'lite firmware allocates PSRAM')
    require(regions['LITE_PROFILE_HANDOFF'] == (0x2807FF80, 128, 124), 'profile handoff misplaced')
    alloc = block(image_map, 'SECTION ALLOCATION MAP', 'GLOBAL SYMBOLS: SORTED ALPHABETICALLY BY Name')
    require(re.search(r'\.lite_profile_request\s+\*?\s*0\s+2807ff80\s+0000007c\s+UNINITIALIZED', alloc),
            'profile handoff must survive reset')
    heap = re.search(r'([0-9a-f]{8})\s+00048000\s+ti_freertos_config\.obj \(\.bss\.ucHeap\)', alloc)
    require(heap and 0x28000DB0 <= int(heap[1], 16) <= 0x2807FF80 - 294912, 'RTOS heap must be in DMEM')
    require(not re.search(r'\b(?:asset_(?!http\.obj)\w+|lvport|lcd_test|av_player|hsm_i2s_test|flash_stress|demo_app|ui_\w+)\.obj',
                          alloc), 'product or test modules linked')
    require(not re.search(r'\bHSMXXF3_provisionHUK\b', image_map), 'HUK provisioning is linked')
    require(('lvgl_' in alloc) == (variant == 'B'), 'unexpected LVGL linkage')
    if variant == 'B':
        require('lvgl_widgets_bar_lv_bar.obj' in alloc and 'lvgl_font_lv_font_montserrat_14.obj' in alloc and
                not re.search(r'lvgl_font_lv_font_montserrat_(?:20|48)\.obj', alloc), 'unexpected lite screen assets')
    result = {name: regions[key][2] for name, key in (('dmem', 'DRAM'), ('dtcm', 'TCM_DRAM_NON_SECURE'),
                                                      ('cram', 'CRAM'), ('psram', 'PSRAM'))}
    result['dmem_free'] = regions['DRAM'][1] - regions['DRAM'][2]
    if siv:
        require(not re.search(r'\bFWU\.a\b', image_map), 'stock FWU archive linked')
        require(all(re.search(r'\b' + obj + r'\.obj\b', alloc)
                    for obj in ('psa_fwu', 'siv_fwu', 'ota_verify', 'asset_http')), 'install objects missing')
        origin, length, _ = regions['DRAM']
        for name in ('.internalRAM.siv_hsm', '.internalRAM.bss.ota_verify', '.internalRAM.bss.ota_http',
                     '.bss.AESCTRXXF3_objects', '.bss.AESCMACXXF3_objects', '.bss.operation'):
            match = re.search(r'^[ \t]+([0-9a-f]{8})\s+([0-9a-f]{8})\s+'
                              r'(?:\S+\.a\s*:\s*)?\S+\.obj\s+\(' + re.escape(name) + r'\)',
                              alloc, re.M)
            require(match, f'missing {name}')
            address, size = (int(n, 16) for n in match.groups())
            require(address % 4 == 0 and origin <= address < address + size <= origin + length, f'{name} outside DMEM')
    return result


def audit_commit(source):
    # Check the generated source independently of the FWU transformation.
    compact = re.sub(r'\s+', '', re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S))
    assignments = re.findall(r'Request_type\[([^\]]+)\]([|&^+\-]?=)(?![=])([^;]+);', compact)
    require(assignments == [('MAX_COMPONENT_TYPES', '=', '{0}'),
                            ('component>>1', '=', '0'), ('component>>1', '|=', 'OTA_VALIDATE_BIT'),
                            ('component>>1', '=', '0'), ('component>>1', '=', 'OTA_COMMIT_AND_PROTECT_BIT')],
            'unexpected FWU commit request assignment')
    require(re.findall(r'scratchpad\.(FIELD\.\w+|ALL)=(.*?);', compact) ==
            [('FIELD.VENDOR_IMAGE', 'Request_type[Vendor_Image]')], 'non-vendor FWU scratchpad write')
    reboot = compact.split('psa_fwu_request_reboot(void){', 1)[-1].split('}voidpsa_fwu_init(', 1)[0]
    accept = compact.split('psa_fwu_accept(void){', 1)[-1]
    vendor_loop = ('for(component=Vendor_Image_Slot_1;component<=Vendor_Image_Slot_2;)'
                   '{for(slotIndex=0;slotIndex<2;component++,slotIndex++)')
    require(vendor_loop in reboot and vendor_loop in accept, 'FWU reboot or accept leaves vendor slots')
    require('if(Request_type[BL2]||Request_type[WSOC_OR_RFTool]||Request_type[Vendor_BL3]||'
            '(Request_type[Vendor_Image]&&Request_type[Vendor_Image]!=OTA_VALIDATE_BIT&&'
            'Request_type[Vendor_Image]!=OTA_COMMIT_AND_PROTECT_BIT))returnPSA_ERROR_NOT_PERMITTED;' in reboot,
            'missing FWU reboot request guard')
    require('if(IS_COMPONENT_ID_ACTIVE(component)&&flow_check(component,PSA_FWU_TRIAL))'
            '{Request_type[component>>1]=OTA_COMMIT_AND_PROTECT_BIT;' in accept and
            'if(!IS_COMPONENT_ID_ACTIVE(component)||!flow_check(component,PSA_FWU_TRIAL))continue;'
            'psa_status_trc=write_component_state_in_flash(component,COMPONENT_FLOW_STATE_RESET_COMMIT);' in reboot,
            'FWU commit must apply to the running vendor trial')


def audit_lite_policy(build, version, siv):
    require(version.startswith('0.'), 'lite vendor major must be zero')
    audit_policy(build, version)
    if siv:
        audit_commit((build / 'ota_sdk/psa_fwu.c').read_text())


def audit(build, version, variant, siv=None):
    require(version.startswith('0.') and variant in ('A', 'B'), 'invalid lite audit version/variant')
    linked = bool(re.search(r'\bpsa_fwu\.obj\b', (build / 'spi_screen.map').read_text()))
    require(siv is None or siv == linked, 'requested and linked FWU modes differ')
    siv = linked
    audit_lite_policy(build, version, siv)
    slot = audit_layout(build)
    size, headroom = audit_signed(build, version, slot, siv)
    ram = audit_ram(build, slot, variant, siv)
    return dict(version=version, variant=variant, siv=siv, signed_bytes=size, slot_bytes=slot,
                signed_limit=slot - SLOT_PREFIX, slot_headroom=headroom,
                headroom_after_siv_reserve=headroom - (0 if siv else SIV_RESERVE), **ram)


if __name__ == '__main__':
    try:
        build_path, version_arg, variant_arg, *flags = sys.argv[1:]
        require(set(flags) <= {'--verify-only', '--siv'}, 'unexpected audit arguments')
        directory = Path(build_path)
        report = json.dumps(audit(directory, version_arg, variant_arg,
                                  siv=True if '--siv' in flags else None), indent=2)
        if '--verify-only' not in flags:
            (directory / 'ota-lite-audit.json').write_text(report + '\n', encoding='utf-8')
        print(report)
    except (OSError, KeyError, ValueError, struct.error) as exc:
        sys.exit(f'OTA lite audit failed: {exc}')
