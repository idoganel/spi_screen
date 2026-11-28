"""16 MB layout (O1c): the Mem_cfg derivation and the audit that compares it with generated files."""

import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import mb16_layout
from fw_audit import audit_mb16_layout


def rejected(action, expected):
    try:
        action()
    except AssertionError as error:
        assert expected in str(error), error
    else:
        raise AssertionError('unsafe 16 MB fixture passed')


def write_build(root, layout, mutate=None):
    cfg = root / 'syscfg'
    cfg.mkdir(parents=True)
    config = {
        'flash_type': {'flash_device_type': 'W25Q12PW', 'flash_device_size': 16,
                       'flash_page_size': 256, 'flash_sector_size': 4096},
        'internal': {'ota': True},
        'inputs': {'boot_sector_size': 8, 'ti_btl2_slot1_size': 400, 'vendor_app_slot1_size': layout['app_slot_kb'],
                   'vendor_bl3_size': 0, 'nvs_data_max_size': 128, 'key_storage_data_max_size': 40,
                   'vendor_specific_max_size': 1280, 'wsoc_code_slot1_size': 450, 'wsoc_bl2_cont_max_size': 0,
                   'psram_data': 8192, 'ti_fw_in_vendor_image': False},
    }
    symbols = mb16_layout.symbols(layout)
    if mutate:
        mutate(config, symbols)
    (cfg / 'external_memory_configurator.json').write_text(json.dumps(config))
    (cfg / 'ti_flash_map_config.c').write_text(
        ''.join(f'uint32_t {name} = 0x{value:08X};\n' for name, value in symbols.items()))


def main():
    layout = mb16_layout.derive(**mb16_layout.DEFAULTS)
    s = layout['slots']
    # Hand-checked against the Toolbox 4.3.23 generated map (SysConfig run, 2026-11-28).
    assert layout['app_slot_kb'] == 6588 and layout['slot_bytes'] == 0x671000
    assert s['vendor_1'] == (0x31D000, 0x671000) and s['vendor_2'] == (0x98E000, 0x671000)
    assert s['store'] == (0x1B3000, 0x140000) and s['nvocmp'][0] == 0x2F3000 and s['keys'][0] == 0x313000
    assert layout['unallocated'] == 4096 and layout['psa_budget'] == 6_750_228
    # 8 MB cap per slot (Mem_cfg CACHEABLE_CODE) even when more flash would be left.
    assert mb16_layout.derive(flash_mb=32)['app_slot_kb'] == 8192
    # Defaults of TI's 16 MB OTA map (NVS 1020 KB, no asset store) give 6,784 KB, the SIV2 spec's "about 6.7 MB".
    assert mb16_layout.derive(store_kb=0, nvs_kb=1020)['app_slot_kb'] == 6784

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        write_build(root / 'good', layout)
        assert audit_mb16_layout(root / 'good', '0.3.0.0')['slot_bytes'] == 0x671000
        rejected(lambda: (write_build(root / 'size', layout, lambda c, y: y.update(
            vendor_image_slot_2_region_size=0x671000 - 4096)), audit_mb16_layout(root / 'size', '0.3.0.0')),
            'differs from the Mem_cfg rules')
        rejected(lambda: (write_build(root / 'flash', layout, lambda c, y: c['flash_type'].update(
            flash_device_type='IS25WJ032F')), audit_mb16_layout(root / 'flash', '0.3.0.0')), 'Wrong 16 MB flash type')
        rejected(lambda: (write_build(root / 'ota', layout, lambda c, y: c['internal'].update(ota=False)),
                          audit_mb16_layout(root / 'ota', '0.3.0.0')), 'OTA map disabled')
        rejected(lambda: (write_build(root / 'inputs', layout, lambda c, y: c['inputs'].update(nvs_data_max_size=1020)),
                          audit_mb16_layout(root / 'inputs', '0.3.0.0')), 'Unexpected Mem_cfg inputs')
        # The asset store must stay in front of both vendor slots: moving it into slot 1 fails.
        rejected(lambda: (write_build(root / 'store', layout, lambda c, y: y.update(
            vendor_specific_physical_slot_address=0x400000, vendor_specific_logical_slot_address=0xA0400000)),
            audit_mb16_layout(root / 'store', '0.3.0.0')), 'differs from the Mem_cfg rules')
    print('16 MB layout checks passed')


if __name__ == '__main__':
    main()
