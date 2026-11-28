"""Expected 16 MB W25Q12PW OTA flash map, derived from the Toolbox Mem_cfg rules (O1c).

The rules are those of C:/ti/simplelink_wifi_toolbox_win_4_3_23/source/ti/memoryconfig/.meta/
MemoryConfigurator/Mem_cfg.syscfg.js (calculateVendorTotalSlotSizeKb, calcGPESize and friends). The audits
compare this independent derivation with the files SysConfig and the Toolbox generated, so a rule change in a
Toolbox update, or a wrong input, fails the build instead of reaching the board.
"""

SECTOR = 4096
KIB = 1024
MIB = 1024 * KIB
BOOT_SECTOR = 8 * KIB
GPE_MANIFEST = 32
CODE_LIMIT_KB = 8192  # Mem_cfg CACHEABLE_CODE: at most 8 MB of code per vendor slot

# Product inputs. BL2 and WSOC keep TI's defaults (400 / 450 KB); the 1,280 KB asset store (P2) stays
# in vendor_specific; NVS stays at the 4 MB value (nothing links NVOCMP); key storage is TI's default.
DEFAULTS = dict(flash_mb=16, bl2_kb=400, wsoc_kb=450, store_kb=1280, nvs_kb=128, keys_kb=40)


def _align(value):
    return -(-value // SECTOR) * SECTOR


def _gpe(kb):
    return _align(kb * KIB + GPE_MANIFEST + SECTOR)


def derive(flash_mb=16, bl2_kb=400, wsoc_kb=450, store_kb=1280, nvs_kb=128, keys_kb=40):
    """Return the Mem_cfg map as the symbols of ti_flash_map_config.c plus the derived sizes."""
    bl2, wsoc = _gpe(bl2_kb), _gpe(wsoc_kb)
    storage = SECTOR + _align(store_kb * KIB) + _align(nvs_kb * KIB) + _align(keys_kb * KIB)
    boot_region = BOOT_SECTOR + 2 * bl2 + 2 * wsoc
    base = flash_mb * MIB - boot_region - storage
    total_kb = min((base // 2 - 2 * SECTOR) // SECTOR * SECTOR // KIB, CODE_LIMIT_KB)
    slot = total_kb * KIB + 2 * SECTOR
    s = {}
    cursor = BOOT_SECTOR
    for name, size in (('bl2_1', bl2), ('bl2_2', bl2), ('wsoc_1', wsoc), ('wsoc_2', wsoc)):
        s[name] = (cursor, size)
        cursor += size
    cursor += SECTOR  # storage manifest sector
    for name, size in (('store', _align(store_kb * KIB)), ('nvocmp', _align(nvs_kb * KIB)),
                       ('keys', _align(keys_kb * KIB)), ('vendor_1', slot), ('vendor_2', slot)):
        s[name] = (cursor, size)
        cursor += size
    return {'slots': s, 'app_slot_kb': total_kb, 'slot_bytes': slot, 'end': cursor,
            'unallocated': flash_mb * MIB - cursor, 'psa_budget': slot - SECTOR + 20}


def symbols(layout):
    """The ti_flash_map_config.c values this layout must produce."""
    s = layout['slots']
    out = {}
    for stem, a, b in (('bl2', 'bl2_1', 'bl2_2'), ('wifi_connectivity', 'wsoc_1', 'wsoc_2')):
        for i, key in ((1, a), (2, b)):
            start, size = s[key]
            out[f'{stem}_physical_slot_{i}_address'] = start
            out[f'{stem}_logical_slot_{i}_address'] = 0xA0000000 + start
            out[f'{stem}_slot_{i}_region_size'] = size
    out['vendor_specific_physical_slot_address'] = s['store'][0]
    out['vendor_specific_logical_slot_address'] = 0xA0000000 + s['store'][0]
    out['vendor_specific_region_size'] = s['store'][1]
    out['nvocmp_physical_slot_address'] = s['nvocmp'][0]
    out['nvocmp_logical_slot_address'] = 0xA0000000 + s['nvocmp'][0]
    out['nvocmp_region_size'] = s['nvocmp'][1]
    out['key_storage_physical_slot_address'] = s['keys'][0]
    out['key_storage_logical_slot_address'] = 0xA0000000 + s['keys'][0]
    out['key_storage_region_size'] = s['keys'][1]
    for i, key, logical in ((1, 'vendor_1', 0x14000000), (2, 'vendor_2', 0xA4000000)):
        start, size = s[key]
        out[f'vendor_image_physical_slot_{i}_address'] = start
        out[f'vendor_image_logical_slot_{i}_address'] = logical
        out[f'vendor_image_slot_{i}_region_size'] = size
        out[f'vendor_bl3_physical_slot_{i}_address'] = start + size
        out[f'vendor_bl3_logical_slot_{i}_address'] = logical + size
        out[f'vendor_bl3_slot_{i}_region_size'] = 0
    return out


if __name__ == '__main__':
    layout = derive(**DEFAULTS)
    print(f"{'region':<12}{'offset':>10}{'bytes':>12}")
    print(f"{'boot sector':<12}{0:>#10x}{BOOT_SECTOR:>12,}")
    for name, (start, size) in layout['slots'].items():
        print(f'{name:<12}{start:>#10x}{size:>12,}')
    print(f"vendor app slot {layout['app_slot_kb']} KB, signed budget {layout['psa_budget']:,} B, "
          f"unallocated tail {layout['unallocated']:,} B")
