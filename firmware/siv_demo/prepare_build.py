"""Prepare versioned SysConfig and two narrowly adapted SDK sources."""

import re
import sys
from pathlib import Path


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"SDK changed, recheck adaptation near {old[:100]!r}")
    return source.replace(old, new)


def fwu(source):
    source = replace(source, '#include "osi_kernel.h"\n#include "PowerWFF3.h"',
                     '#include <string.h>\n#include "PowerWFF3.h"\n'
                     '#define os_memcpy memcpy\n#define os_memset memset\n#define os_memcmp memcmp\n'
                     'typedef uint8_t uint8;\ntypedef uint32_t uint32;')
    source = replace(source, 'for (component = 0; component < MAX_COMPONENT_ID; component+=2 )',
                     'for (component = Vendor_Image_Slot_1; component <= Vendor_Image_Slot_1; component+=2 )')
    vendor = 'component == Vendor_Image_Slot_1 || component == Vendor_Image_Slot_2'
    for kind in ('multiple_state', 'state'):
        arg = 'states' if kind == 'multiple_state' else 'state'
        signature = f'psa_status_t write_component_{kind}_in_flash(psa_fwu_component_t component, uint8_t {arg})\n{{'
        source = replace(source, signature, signature + f'\n    if (!({vendor}))\n'
                         '        return PSA_ERROR_NOT_PERMITTED;\n'
                         '    if (IS_COMPONENT_ID_PRIMARY(component))\n'
                         '        return PSA_SUCCESS; /* Keep primary bookkeeping in RAM. */')
    # The prior active image can still have an erased state word because this
    # demo keeps primary metadata in RAM. Do not mistake it for a candidate.
    old = '        gImageStore[component].ComponentInfo.impl.GPE_state = GPE_STAGED;\n        state ='
    source = replace(source, old,
                     '        if (readReportStatus != READ_STATUS_NO_OTA)\n'
                     '        {\n'
                     '            if (flow_check(component ^ 1, PSA_FWU_TRIAL))\n'
                     '                gImageStore[component].ComponentInfo.state = PSA_FWU_UPDATED;\n'
                     '            else\n'
                     '                update_ComponentInfo(component, PSA_FWU_FAILED, PSA_SUCCESS);\n'
                     '            return;\n'
                     '        }\n' + old)
    # A freshly booted application can be in TRIAL with the other slot still
    # designated primary. Changing component state via the scalar PSA API
    # is only supported on an inactive, non-primary vendor slot.
    source = replace(source, '    if (IS_COMPONENT_ID_PRIMARY(component))\n    {\n        UPDATE_COMPONENT_INFO_AND_RETURN_ERROR(state',
                     f'    if (!({vendor}) || IS_COMPONENT_ID_PRIMARY(component) || IS_COMPONENT_ID_ACTIVE(component))\n'
                     '    {\n        UPDATE_COMPONENT_INFO_AND_RETURN_ERROR(state')
    # A vendor-only init means these other states remain zero (READY). Limit
    # every search and reboot write to the initialized pair as well.
    scan = 'component = 0; component < MAX_COMPONENT_ID;'
    if source.count(scan) != 5:
        raise ValueError('SDK changed, recheck all FWU component scans')
    source = source.replace(scan, 'component = Vendor_Image_Slot_1; component <= Vendor_Image_Slot_2;')
    # This local is unused in the installed SDK. Do not carry an indeterminate
    # reset-state value out of its flash reader when no reset bit is set.
    source = replace(source, '    uint8_t magic_exists = MAGIC_MISSING;\n\n    if (!isInitialized)',
                     '    if (!isInitialized)')
    source = replace(source, '    uint32_t flow_state;\n', '    uint32_t flow_state;\n    *reset_state = 0;\n')
    source = replace(source, '            Create_component_XMEMHandle(loaded_component, readStatus);',
                     '            Create_component_XMEMHandle(loaded_component, readStatus);\n'
                     '            if (!gImageStore[active_component].XMEMhandle ||\n'
                     '                !gImageStore[loaded_component].XMEMhandle)\n'
                     '                continue;')
    source = replace(source, '    os_memcpy(info, &(gImageStore[component].ComponentInfo),',
                     f'    if (!({vendor}) || !gImageStore[component].XMEMhandle)\n'
                     '        return PSA_ERROR_NOT_PERMITTED;\n'
                     '    os_memcpy(info, &(gImageStore[component].ComponentInfo),')
    source = replace(source, '    PSA_FWU_SCRATCHPAD_FOR_TYPES  scratchpad = {0};',
                     '    PSA_FWU_SCRATCHPAD_FOR_TYPES  scratchpad = {0};\n'
                     '    if (Request_type[Vendor_Image] & (OTA_COMMIT_BIT | OTA_COMMIT_AND_PROTECT_BIT))\n'
                     '        return PSA_ERROR_NOT_PERMITTED;')
    source = replace(source, '                write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_VALIDATE);',
                     '                psa_status_t rc = write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_VALIDATE);\n'
                     '                if (rc != PSA_SUCCESS)\n'
                     '                    return rc;')
    source = replace(source, '    Power_reset();',
                     '    extern void siv_app_rebooting(void);\n    siv_app_rebooting();\n    Power_reset();')
    return source


def cmac(source):
    start = source.index('static int_fast16_t AESCMACXXF3HSM_freeAllAssets(AESCMAC_Handle handle)\n{')
    end = source.index('/*\n *  ======== AESCMACXXF3HSM_FreeAssetPostProcessing', start)
    cleanup = source[start:end]
    cleanup = replace(cleanup, '    object->common.cryptoResourceLocked = true;\n\n', '')
    cleanup = replace(cleanup,
                      '    if ((object->operationType == AESCMAC_OP_TYPE_SEGMENTED_SIGN) ||\n'
                      '        (object->operationType == AESCMAC_OP_TYPE_SEGMENTED_VERIFY))',
                      '    if (object->segmentedOperationInProgress &&\n'
                      '        ((object->operationType == AESCMAC_OP_TYPE_SEGMENTED_SIGN) ||\n'
                      '         (object->operationType == AESCMAC_OP_TYPE_SEGMENTED_VERIFY)))')
    cleanup = replace(cleanup, '    #endif\n    }', '    #endif\n        if (status == AESCMAC_STATUS_SUCCESS)\n'
                      '            object->keyAssetID = 0;\n    }')
    cleanup = replace(cleanup, '        if (status == AESCMAC_STATUS_SUCCESS)\n        {\n'
                      '            object->keyAssetID = 0;\n        }\n', '')
    cleanup = replace(cleanup, '        status = AESCMACXXF3HSM_freeAssetID(handle, object->tempAssetID);\n'
                      '        if (status == AESCMAC_STATUS_SUCCESS)',
                      '        int_fast16_t tempStatus = AESCMACXXF3HSM_freeAssetID(handle, object->tempAssetID);\n'
                      '        if (status == AESCMAC_STATUS_SUCCESS)\n            status = tempStatus;\n'
                      '        if (tempStatus == AESCMAC_STATUS_SUCCESS)')
    cleanup = replace(cleanup, '    object->common.cryptoResourceLocked = false;\n\n', '')
    source = source[:start] + cleanup + source[end:]
    # Preserve the segmented marker after successful addData. Cancel takes the
    # HSM lock explicitly after the synchronous token has settled.
    source = replace(source, '    object->segmentedOperationInProgress = false;\n'
                     '    object->common.returnStatus          = finalStatus;',
                     '    if (object->operationType != AESCMAC_OP_TYPE_SEGMENTED_SIGN &&\n'
                     '        object->operationType != AESCMAC_OP_TYPE_SEGMENTED_VERIFY)\n'
                     '        object->segmentedOperationInProgress = false;\n'
                     '    object->common.returnStatus = finalStatus;')
    source = replace(source, '        /* Attempt to free all the assets the driver created. Whether or not this is successful,\n'
                     '         * we should continue on to attempt cancellation of the operation.\n'
                     '         */\n        (void)AESCMACXXF3HSM_freeAllAssets(handle);',
                     '        if (object->keyAssetID || object->tempAssetID)\n'
                     '        {\n'
                     '            if (!HSMXXF3_acquireLock(object->common.semaphoreTimeout, (uintptr_t)handle))\n'
                     '                return AESCMAC_STATUS_RESOURCE_UNAVAILABLE;\n'
                     '            int_fast16_t cleanup = AESCMACXXF3HSM_freeAllAssets(handle);\n'
                     '            HSMXXF3_releaseLock();\n'
                     '            if (cleanup != AESCMAC_STATUS_SUCCESS)\n'
                     '                return cleanup;\n'
                     '        }')
    start = source.index('static int_fast16_t AESCMACXXF3HSM_freeAssetID(AESCMAC_Handle handle, uint32_t AssetID)\n{')
    sub = replace(source[start:], 'int_fast16_t status        = AESCMAC_STATUS_SUCCESS;',
                  'int_fast16_t status        = AESCMAC_STATUS_ERROR;')
    source = source[:start] + sub
    start = source.index('static int_fast16_t AESCMACXXF3HSM_createAndLoadKeyAssetID(AESCMAC_Handle handle)\n{')
    end = source.index('/*\n *  ======== AESCMACXXF3HSM_CreateKeyAssetPostProcessing', start)
    create = source[start:end]
    create = replace(create, '            object->driverCreatedKeyAsset = true;\n\n', '')
    create = replace(create, '            /* Due to errata SYS_211,',
                     '            object->driverCreatedKeyAsset = true;\n\n            /* Due to errata SYS_211,')
    create = replace(create, '                HSMXXF3_releaseLock();\n\n', '')
    source = source[:start] + create + source[end:]
    return source


def main():
    firmware, build, version, sdk = sys.argv[1:]
    firmware, build, sdk = map(Path, (firmware, build, sdk))
    if not re.fullmatch(r'(0|[1-9][0-9]{0,9})(\.(0|[1-9][0-9]{0,9})){3}', version) or any(
            int(n) > limit for n, limit in zip(version.split('.'), (255, 255, 65535, 4294967295))):
        raise ValueError('Invalid image version')
    (build / 'siv_demo.syscfg').write_text(
        replace((firmware / 'siv_demo.syscfg').read_text(), '@SIV_VERSION@', version), encoding='utf-8')
    (build / 'sdk').mkdir(exist_ok=True)
    for path, adapt in (('ti/utils/FWU/psa_fwu.c', fwu),
                        ('ti/drivers/aescmac/AESCMACXXF3.c', cmac)):
        (build / 'sdk' / Path(path).name).write_text(adapt((sdk / path).read_text(encoding='utf-8')),
                                                    encoding='utf-8')


if __name__ == '__main__':
    main()
