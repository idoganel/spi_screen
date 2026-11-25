"""Check the actual TI map, signed GPE, and generated programming policy."""

import json
import re
import struct
import sys
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def settings_items(node):
    if isinstance(node, dict):
        for key, value in node.items():
            yield key, value
            yield from settings_items(value)
    elif isinstance(node, list):
        for value in node:
            yield from settings_items(value)


def audit_policy(build, version):
    cfg = build / 'syscfg'
    entries = [tuple(piece.strip() for piece in line.split('=', 1))
               for line in (cfg / 'action_request_extra.txt').read_text().splitlines() if '=' in line]
    values = dict(entries)
    off = ('fuse_programming_instruction_update', 'flash_factory_reset', 'protected_storage',
           'tbl_image_rollback_enabled', 'wsoc_image_rollback_enabled', 'vendor_image_rollback_enabled',
           'vendor_bl3_rollback_enabled')
    require(all(values.get(key) == 'false' for key in off), 'unexpected fuse/rollback/protected storage settings')
    require(all(flag == 'false' for key, flag in entries if key.endswith('_rollback_enabled')),
            'unexpected ActionReq rollback flag')
    require(values['activation_type'] == 'sdk_example_key' and values['signing_mode'] == 'classic_rot' and
            values['primary_vendor_image_version'] == version, 'unexpected activation, signing or version')
    actions = json.loads((cfg / 'action_params.json').read_text())
    prog = actions['programming']['payload_param']['payload']['prog_req_content']
    debug = actions['debug']['payload_param']['payload']['vendor_debug_bypass']
    require(all(prog[key] is False for key in off[:3]), 'unexpected programming actions')
    require(all(flag is False for key, flag in settings_items(actions) if key.endswith('_rollback_enabled')),
            'unexpected rollback action')
    require({key for key, flag in debug.items() if flag} == {'full_open_vendors_all_ns_debug'},
            'unexpected debug policy')
    settings = json.loads((build / 'toolbox/tool_settings.json').read_text())
    components = settings['programming_debug_and_ota_signed_components']
    # Toolbox 4.3.23 omits rollback_protection in prebuilt programming mode.
    # The example-key default is off and no fuse-update container may be supplied.
    require(components['tbl_container_programming'] is None and not components['protected_storage'],
            'unexpected Toolbox programming components')
    require(all(flag is False or flag in ('off', 'no') for key, flag in settings_items(settings)
                if key == 'rollback_protection'), 'Toolbox rollback_protection must be off')


def audit(build, version):
    audit_policy(build, version)
    cfg = build / 'syscfg'

    generated = (cfg / 'ti_flash_map_config.c').read_text()
    slots = [int(value, 16) for value in re.findall(r'\bvendor_image_slot_[12]_region_size\s*=\s*0x(\w+)', generated)]
    physical = [int(value, 16) for value in re.findall(r'\bvendor_image_physical_slot_[12]_address\s*=\s*0x(\w+)', generated)]
    require(slots == [0x111000, 0x111000] and physical == [0x1dd000, 0x2ee000], 'unexpected #2X OTA flash map')
    signed_path = build / 'toolbox/primary_vendor_image.sign.bin'
    signed_size = signed_path.stat().st_size
    with signed_path.open('rb') as image_file:
        signed = image_file.read(48)
        require(len(signed) == 48, 'short signed manifest')
        hdr, protected, image = struct.unpack_from('<HHI', signed, 24)
        tlv = 16 + hdr + image
        require(hdr == 32 and protected >= 4 and tlv + protected + 4 <= signed_size, 'invalid signed image lengths')
        image_file.seek(tlv)
        require(struct.unpack('<HH', image_file.read(4)) == (0x6908, protected), 'invalid protected TLV extent')
        image_file.seek(tlv + protected)
        require(struct.unpack('<HH', image_file.read(4)) == (0x6907, signed_size - tlv - protected),
                'invalid signed TLV extent')
    require(len(signed) >= 48 and signed[16:20] == signed[44:48] == b'\xc2G\x0ci', 'invalid signed manifest')
    require('.'.join(map(str, struct.unpack_from('<BBHI', signed, 36))) == version, 'signed image version mismatch')
    overhead = 4096 - 20  # PSA maps file offset 20 to physical offset 4096.
    require(all(signed_size + overhead <= slot for slot in slots), 'signed image exceeds OTA slot')

    map_text = (build / 'siv_demo.map').read_text()
    regions = {name: tuple(int(n, 16) for n in values)
               for name, *values in re.findall(r'^\s*(\w+)\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})',
                                              map_text.split('SEGMENT ALLOCATION MAP', 1)[0], re.M)}
    require(regions['FLASH_INT_VEC'][1] + regions['FLASH'][1] == min(slots), 'linker flash span differs from physical OTA slot')
    require(not re.search(r'(?:lwip|wifi_stack|wifi_host_driver|wifi_platform_cc35xx|hostap|nimble|FWU)\.a|'
                          r'\bHSMXXF3_provisionHUK\b', map_text, re.I),
            'unexpected archive or HUK provisioning')
    sections = {}
    for name, region in (('.internalRAM.siv_hsm', 'DRAM'), ('.internalRAM.siv_work', 'DRAM'),
                         ('.internalRAM.siv_update', 'DRAM'),
                         ('.internalRAM.bss', 'DRAM'), ('.bss', 'DRAM'), ('.siv_psram', 'PSRAM')):
        match = re.search(r'^' + re.escape(name) + r'\s+\*?\s*0\s+([0-9a-f]{8})\s+([0-9a-f]{8})([^\n]*)', map_text, re.M)
        require(match, f'missing section {name}')
        address, size = (int(match[i], 16) for i in (1, 2))
        origin, length, _, _ = regions[region]
        require(origin <= address and address + size <= origin + length and address % 4 == 0, f'{name} misplaced')
        if name == '.siv_psram':
            require(address == 0x60001000 and size == regions['PSRAM'][2] == 16384 and
                    ('UNINITIALIZED' in match[3] or 'NOLOAD' in match[3]) and
                    re.findall(r'(\S+\.obj) \(\.siv_psram\)', map_text) == ['siv_bench.obj'],
                    'PSRAM must hold only the benchmark source')
        if name == '.internalRAM.siv_update':
            require(size == 16384 + 1036, 'unexpected update chunk or frame allocation')
        sections[name] = {'address': f'0x{address:08x}', 'bytes': size, 'region': region}
    drivers = (cfg / 'ti_drivers_config.c').read_text()
    require(all(re.search(r'HSMXXF3_' + name + r'Bounce\s*=\s*\{\s*\.size\s*=\s*0U', drivers)
                for name in ('input', 'output', 'aux')), 'unexpected SysConfig HSM bounce buffers')
    require(regions['DTCM'][2] == 0, 'unexpected DTCM allocation')
    numbers = {'version': version, 'signed_bytes': signed_size, 'slot_bytes': slots,
               'image_limit': min(slots) - overhead, 'slot_headroom': min(slots) - overhead - signed_size,
               'flash_linked_bytes_including_reserved': regions['FLASH_INT_VEC'][2] + regions['FLASH'][2],
               'dram_bytes': regions['DRAM'][2], 'cram_bytes': regions['CRAM'][2], 'dtcm_bytes': regions['DTCM'][2],
               'psram_bytes': regions['PSRAM'][2], 'sections': sections}
    report = json.dumps(numbers, indent=2)
    (build / 'memory.json').write_text(report + '\n', encoding='utf-8')
    print(report)


if __name__ == '__main__':
    try:
        if sys.argv[3:] == ['--policy-only']:
            audit_policy(Path(sys.argv[1]), sys.argv[2])
        else:
            audit(Path(sys.argv[1]), sys.argv[2])
    except (IndexError, KeyError, OSError, ValueError, struct.error) as exc:
        sys.exit(f'SIV audit failed: {exc}')
