"""Check lite policy mutations and Toolbox paths without the SDK."""

import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from ota_lite_audit import audit_lite_policy
from toolbox_settings import COMPONENTS, image_paths, normalize


def rejected(action, expected):
    try:
        action()
    except ValueError as error:
        assert expected in str(error), error
    else:
        raise AssertionError('unsafe fixture passed')


VENDOR_LOOPS = '''
    for (component = Vendor_Image_Slot_1; component <= Vendor_Image_Slot_2;) {
        for (slotIndex = 0; slotIndex < 2; component++, slotIndex++) {
            BODY
        }
    }
'''
SOURCE = '''
    uint16_t Request_type[MAX_COMPONENT_TYPES] = {0};
    void install(void) {
        Request_type[component>>1] = 0;
        Request_type[component>>1] |= OTA_VALIDATE_BIT;
    }
    psa_status_t psa_fwu_request_reboot(void) {
        if (Request_type[BL2] || Request_type[WSOC_OR_RFTool] || Request_type[Vendor_BL3] ||
            (Request_type[Vendor_Image] && Request_type[Vendor_Image] != OTA_VALIDATE_BIT &&
             Request_type[Vendor_Image] != OTA_COMMIT_AND_PROTECT_BIT))
            return PSA_ERROR_NOT_PERMITTED;
        REBOOT
        scratchpad.FIELD.VENDOR_IMAGE = Request_type[Vendor_Image];
    }
    void psa_fwu_init(void) { Request_type[component>>1] = 0; }
    psa_status_t psa_fwu_accept(void) { ACCEPT }
'''.replace('REBOOT', VENDOR_LOOPS.replace('BODY', '''
    if (!IS_COMPONENT_ID_ACTIVE(component) || !flow_check(component, PSA_FWU_TRIAL))
        continue;
    psa_status_t rc = write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_COMMIT);
''')).replace('ACCEPT', VENDOR_LOOPS.replace('BODY', '''
    if (IS_COMPONENT_ID_ACTIVE(component) && flow_check(component, PSA_FWU_TRIAL)) {
        Request_type[component>>1] = OTA_COMMIT_AND_PROTECT_BIT;
    }
'''))


def run(build):
    for name in ('syscfg', 'toolbox', 'ota_sdk'):
        (build / name).mkdir()
    flags = dict.fromkeys(('fuse_programming_instruction_update', 'flash_factory_reset', 'protected_storage'), False)
    action = build / 'syscfg/action_request_extra.txt'
    safe = ('activation_type=sdk_example_key\nsigning_mode=classic_rot\nprimary_vendor_image_version=0.1.0.0\n'
            + ''.join(f'{key}=false\n' for key in (*flags, 'tbl_image_rollback_enabled',
                                                  'wsoc_image_rollback_enabled', 'vendor_image_rollback_enabled',
                                                  'vendor_bl3_rollback_enabled')))
    action.write_text(safe)
    (build / 'syscfg/action_params.json').write_text(json.dumps({
        'programming': {'payload_param': {'payload': {'prog_req_content': flags}}},
        'debug': {'payload_param': {'payload': {'vendor_debug_bypass': {'full_open_vendors_all_ns_debug': True}}}},
    }))
    settings = build / 'toolbox/tool_settings.json'
    components = {'tbl_container_programming': None, 'protected_storage': '',
                  'actions_req_paths': {'programming': str(build / 'toolbox/action.bin')}}
    (build / 'toolbox/action.bin').write_bytes(b'fixture')
    components['actions_req_paths']['programming'] = str((build / 'toolbox/action.bin').resolve().relative_to(Path.cwd()))
    settings.write_text(json.dumps({COMPONENTS: components}))

    rejected(lambda: image_paths(components), 'existing absolute image path')
    normalize(settings)
    normalized = json.loads(settings.read_text())[COMPONENTS]
    image_paths(normalized)
    assert Path(normalized['actions_req_paths']['programming']).is_absolute()
    assert normalized['tbl_container_programming'] is None and normalized['protected_storage'] == ''

    fwu = build / 'ota_sdk/psa_fwu.c'
    fwu.write_text(SOURCE)
    check = lambda: audit_lite_policy(build, '0.1.0.0', True)
    check()
    action.write_text(safe.replace('vendor_image_rollback_enabled=false', 'vendor_image_rollback_enabled=true'))
    rejected(check, 'fuse/rollback/protected storage')
    action.write_text(safe)
    fwu.write_text(SOURCE.replace('Request_type[component>>1] = OTA_COMMIT', 'Request_type[BL2] = OTA_COMMIT'))
    rejected(check, 'commit request assignment')
    fwu.write_text(SOURCE.replace('scratchpad.FIELD.VENDOR_IMAGE', 'scratchpad.FIELD.WSOC_OR_RFTOOL'))
    rejected(check, 'non-vendor FWU scratchpad')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(dir=sys.argv[1]) as path:
        run(Path(path))
