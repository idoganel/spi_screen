"""Prepare versioned SysConfig and two narrowly adapted SDK sources."""

import os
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
                     'typedef uint8_t uint8;\ntypedef uint32_t uint32;\n'
                     'static bool siv_fwu_reconciling;')
    source = replace(source, 'for (component = 0; component < MAX_COMPONENT_ID; component+=2 )',
                     'for (component = Vendor_Image_Slot_1; component <= Vendor_Image_Slot_1; component+=2 )')
    vendor = 'component == Vendor_Image_Slot_1 || component == Vendor_Image_Slot_2'
    for kind in ('multiple_state', 'state'):
        arg = 'states' if kind == 'multiple_state' else 'state'
        signature = f'psa_status_t write_component_{kind}_in_flash(psa_fwu_component_t component, uint8_t {arg})\n{{'
        active = (' && state != COMPONENT_FLOW_STATE_RESET_COMMIT' if kind == 'state' else '')
        source = replace(source, signature, signature + f'\n    if (!({vendor}))\n'
                         '        return PSA_ERROR_NOT_PERMITTED;\n'
                         '    if (siv_fwu_reconciling || IS_COMPONENT_ID_PRIMARY(component) ||\n'
                         f'        (IS_COMPONENT_ID_ACTIVE(component){active}))\n'
                         '        return PSA_SUCCESS; /* Reconcile and reject a trial in RAM. */')
    # Keep the stock trailer at commit time. Until then, even TRIAL is RAM-only.
    source = replace(source, '    uint32_t flow_state = (0xFFFFFFFF & ~(1 << state));',
                     '    uint32_t flow_state = (0xFFFFFFFF & ~(1 << state));\n'
                     '    if (state == COMPONENT_FLOW_STATE_RESET_COMMIT)\n'
                     '        flow_state &= ~(1u << PSA_FWU_TRIAL);')
    # A later ordinary boot can still read TRIAL, since primary bookkeeping
    # skips writing UPDATED. Use both the boot report and the commit marker.
    source = replace(source, '        if (readStateRetVal == COMPONENT_READ_STATUS_EMPTY)\n        {',
                     '        if (readStateRetVal == COMPONENT_READ_STATUS_OK &&\n'
                     '            reset_state == COMPONENT_FLOW_STATE_RESET_COMMIT &&\n'
                     '            magic_exists == MAGIC_EXISTS && info->error == PSA_SUCCESS &&\n'
                     '            (flash_state == PSA_FWU_TRIAL || flash_state == PSA_FWU_UPDATED))\n'
                     '            update_ComponentInfo(component, PSA_FWU_UPDATED, PSA_SUCCESS);\n'
                     '        if (readStateRetVal == COMPONENT_READ_STATUS_EMPTY)\n        {')
    # The active boot-report entry was already read. Only a valid trial can
    # confer primary status on the other slot. On commit/normal boot, that
    # same old image (including one with an erased trailer) is cleanable.
    start = source.index('void update_component_loaded_state(psa_fwu_component_t component, uint32_t readReportStatus)\n{')
    end = source.index('\n}', start) + 2
    source = source[:start] + '''void update_component_loaded_state(psa_fwu_component_t component, uint32_t readReportStatus)
{
    psa_fwu_component_info_t *info = &gImageStore[component].ComponentInfo;
    int8_t flash_state, reset_state;
    uint8_t magic = Magic_validation_and_coping_version(component);
    uint32_t read = read_component_state_from_flash(component, &flash_state, &reset_state);
    info->impl.running_status = LOADED;
    info->impl.Primary = NOT_PRIMARY;
    if (readReportStatus == READ_STATUS_SUCCESS && flow_check(component ^ 1, PSA_FWU_TRIAL) &&
        magic == MAGIC_EXISTS &&
        (read == COMPONENT_READ_STATUS_EMPTY ||
         (read == COMPONENT_READ_STATUS_OK &&
          (flash_state == PSA_FWU_UPDATED ||
           (flash_state == PSA_FWU_TRIAL && reset_state == COMPONENT_FLOW_STATE_RESET_COMMIT)))))
    {
        info->impl.Primary = PRIMARY;
        update_ComponentInfo(component, PSA_FWU_UPDATED, PSA_SUCCESS);
    }
    else
    {
        update_ComponentInfo(component,
            read == COMPONENT_READ_STATUS_OK && flash_state == PSA_FWU_READY && magic == MAGIC_MISSING ?
            PSA_FWU_READY : PSA_FWU_FAILED, PSA_SUCCESS);
    }
}''' + source[end:]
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
    source = replace(source, '( componentID < MAX_COMPONENT_ID )',
                     '( (componentID) == Vendor_Image_Slot_1 || (componentID) == Vendor_Image_Slot_2 )')
    source = replace(source, '        UPDATE_COMPONENT_INFO_AND_RETURN_ERROR(state ,PSA_ERROR_DOES_NOT_EXIST)',
                     '        return PSA_ERROR_DOES_NOT_EXIST;')
    scalar_call = 'validation_check(component, gImageStore[component].ComponentInfo.state)'
    if source.count(scalar_call) != 3:
        raise ValueError('SDK changed, recheck scalar FWU validation')
    source = source.replace(scalar_call, 'validation_check(component, PSA_FWU_READY)')
    source = replace(source, '        UPDATE_COMPONENT_INFO_AND_RETURN_ERROR(PSA_FWU_READY ,retVal)\n'
                     '    }\n\n    /* Check that this function is called after',
                     '        return retVal;\n    }\n\n    /* Check that this function is called after')
    # This local is unused in the installed SDK. Do not carry an indeterminate
    # reset-state value out of its flash reader when no reset bit is set.
    source = replace(source, '    uint8_t magic_exists = MAGIC_MISSING;\n\n    if (!isInitialized)',
                     '    if (!isInitialized)')
    source = replace(source, '    uint32_t flow_state;\n', '    uint32_t flow_state;\n    *reset_state = 0;\n')
    source = replace(source, '        isInitialized = (bool)true;',
                     '        isInitialized = (bool)true;\n        siv_fwu_reconciling = true;')
    source = replace(source, '            update_component_loaded_state(loaded_component, readReportStatus);\n        }',
                     '            update_component_loaded_state(loaded_component, readReportStatus);\n        }\n'
                     '        siv_fwu_reconciling = false;')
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
                     '    if (Request_type[BL2] || Request_type[WSOC_OR_RFTool] || Request_type[Vendor_BL3] ||\n'
                     '        (Request_type[Vendor_Image] && Request_type[Vendor_Image] != OTA_VALIDATE_BIT &&\n'
                     '         Request_type[Vendor_Image] != OTA_COMMIT_AND_PROTECT_BIT))\n'
                     '        return PSA_ERROR_NOT_PERMITTED;')
    for field, kind in (('BL2', 'BL2'), ('WSOC_OR_RFTOOL', 'WSOC_OR_RFTool'), ('VENDOR_BL3', 'Vendor_BL3')):
        source = replace(source, f'    scratchpad.FIELD.{field} = Request_type[{kind}];\n', '')
    source = replace(source, '                write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_VALIDATE);',
                     '                if (IS_COMPONENT_ID_ACTIVE(component) || !flow_check(component, PSA_FWU_STAGED))\n'
                     '                    continue;\n'
                     '                psa_status_t rc = write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_VALIDATE);\n'
                     '                if (rc != PSA_SUCCESS)\n'
                     '                    return rc;')
    source = replace(source, '                write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_COMMIT);',
                     '                if (!IS_COMPONENT_ID_ACTIVE(component) || !flow_check(component, PSA_FWU_TRIAL))\n'
                     '                    continue;\n'
                     '                psa_status_t rc = write_component_state_in_flash(component, COMPONENT_FLOW_STATE_RESET_COMMIT);\n'
                     '                if (rc != PSA_SUCCESS)\n'
                     '                    return rc;')
    source = replace(source, '            if (flow_check(component, PSA_FWU_TRIAL))\n            {\n                Request_type',
                     '            if (IS_COMPONENT_ID_ACTIVE(component) && flow_check(component, PSA_FWU_TRIAL))\n'
                     '            {\n                Request_type')
    # Check SDK trailer writes before returning success. In particular, a
    # partial start must remain cleanable, and a failed stage cannot reboot.
    source = replace(source, 'void         update_ComponentInfo(', 'psa_status_t update_ComponentInfo(')
    source = replace(source, 'void update_ComponentInfo(', 'psa_status_t update_ComponentInfo(')
    source = replace(source, 'update_ComponentInfo(component, state, error); \\\n'
                     '                                                                    return error;',
                     'return update_ComponentInfo(component, state, error);')
    source = replace(source, '        gImageStore[component].ComponentInfo.state = state;\n'
                     '        write_component_state_in_flash(component, state);',
                     '        error = write_component_state_in_flash(component, state);\n'
                     '        if (error != PSA_SUCCESS)\n'
                     '        {\n'
                     '            gImageStore[component].ComponentInfo.error = error;\n'
                     '            return error;\n'
                     '        }\n'
                     '        gImageStore[component].ComponentInfo.state = state;')
    source = replace(source, '        update_ComponentGPEState(component, state);\n    }\n    return;',
                     '        update_ComponentGPEState(component, state);\n    }\n    return error;')
    source = replace(source, '    write_component_state_in_flash(component, PSA_FWU_WRITING);\n    for (Index',
                     '    gImageStore[component].ComponentInfo.state = PSA_FWU_WRITING;\n'
                     '    retVal = update_ComponentInfo(component, PSA_FWU_WRITING, PSA_SUCCESS);\n'
                     '    if (retVal != PSA_SUCCESS)\n        return retVal;\n'
                     '    for (Index')
    source = replace(source, '                update_ComponentInfo(component, PSA_FWU_STAGED, PSA_SUCCESS);',
                     '                psa_status_t rc = update_ComponentInfo(component, PSA_FWU_STAGED, PSA_SUCCESS);\n'
                     '                if (rc != PSA_SUCCESS)\n                    return rc;')
    source = replace(source, '    /* Previous state must be REJECTED or FAILED before cleaning */\n'
                     '    if ( (!flow_check(component, PSA_FWU_UPDATED)) && \n'
                     '         (!flow_check(component, PSA_FWU_FAILED)) )',
                     '    /* Also erase if cancel failed after a partial write. */\n'
                     '    if (!flow_check(component, PSA_FWU_UPDATED) && !flow_check(component, PSA_FWU_FAILED) &&\n'
                     '        !flow_check(component, PSA_FWU_WRITING) && !flow_check(component, PSA_FWU_CANDIDATE))')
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
    syscfg = replace((firmware / 'siv_demo.syscfg').read_text(), '@SIV_VERSION@', version)
    if os.environ.get('SIV_DEBUG_NO_OTA') == '1':
        # Boot bisect only: the product's flash map, so FWU slot 2 does not exist.
        syscfg = replace(syscfg, 'memory.ota = true;',
                         'memory.ota = false;\nmemory.vendor_specific_max_size_kb = 1280;')
    (build / 'siv_demo.syscfg').write_text(syscfg, encoding='utf-8')
    (build / 'sdk').mkdir(exist_ok=True)
    for path, adapt in (('ti/utils/FWU/psa_fwu.c', fwu),
                        ('ti/drivers/aescmac/AESCMACXXF3.c', cmac)):
        (build / 'sdk' / Path(path).name).write_text(adapt((sdk / path).read_text(encoding='utf-8')),
                                                    encoding='utf-8')


if __name__ == '__main__':
    main()
