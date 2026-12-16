#include "siv_app.h"
#include "ti_flash_map_config.h"

#include <stdio.h>
#include <string.h>
#include <ti/utils/FWU/psa_fwu.h>

#define SIV_GPE_MAGIC 0x690c47c2u
#define SIV_SLOT_METADATA (4096u - TI_FWU_MANIFEST_INTEGRITY_SIZE - TI_FWU_MAGIC_NUMBER_SIZE)
#if CC35_OTA_INSTALL
#define SIV_VERSION CC35_IMAGE_VERSION
#define CC35_SIV_STRICT_VERSION 1
#else
#define CC35_SIV_STRICT_VERSION 0
#endif

static int siv_fwu_reboot_pending;

static int siv_fwu_query(psa_fwu_component_t slot, psa_fwu_component_info_t *info)
{
    return (slot == Vendor_Image_Slot_1 || slot == Vendor_Image_Slot_2) &&
           psa_fwu_query(slot, info) == PSA_SUCCESS;
}

static int siv_fwu_writable(psa_fwu_component_t slot, psa_fwu_component_info_t *info)
{
    return siv_fwu_query(slot, info) && !info->impl.Primary && !info->impl.running_status;
}

static uint32_t siv_fwu_slot_size(psa_fwu_component_t slot)
{
    return slot == Vendor_Image_Slot_1 ? vendor_image_slot_1_region_size : vendor_image_slot_2_region_size;
}

static void siv_fwu_version(char out[32], psa_fwu_image_version_t v)
{
    (void)snprintf(out, 32, "%u.%u.%u.%lu", (unsigned)v.major, (unsigned)v.minor,
                   (unsigned)v.patch, (unsigned long)v.build);
}

static int siv_fwu_read_slots(psa_fwu_component_info_t slots[2])
{
    psa_fwu_init();
    return siv_fwu_query(Vendor_Image_Slot_1, &slots[0]) && siv_fwu_query(Vendor_Image_Slot_2, &slots[1]);
}

static const char *siv_fwu_running(const psa_fwu_component_info_t slots[2], unsigned *running)
{
    if (slots[0].impl.running_status == slots[1].impl.running_status) {
        return "running_slot";
    }
    *running = slots[0].impl.running_status ? 0u : 1u;
    char version[32];
    siv_fwu_version(version, slots[*running].version);
    return strcmp(version, SIV_VERSION) || slots[*running].error != PSA_SUCCESS ? "running_version" : NULL;
}

static const char *siv_fwu_preflight(void *state, const siv_container *c)
{
    siv_fwu_target *target = state;
#if CC35_OTA_INSTALL
    uint32_t limit = siv_fwu_slot_size(target->inactive);
    if (limit <= SIV_SLOT_METADATA || c->plaintext_len > limit - SIV_SLOT_METADATA) {
        return "manifest_size";
    }
    if (c->version.major != target->running_version.major) { return "otp_major"; }
    if (siv_container_version_cmp(c->version, target->running_version) <= 0) { return "downgrade"; }
#endif
    psa_fwu_component_info_t slots[2];
    unsigned running;
    if (!siv_fwu_read_slots(slots)) {
        return "slot_query";
    }
    const char *reason = siv_fwu_running(slots, &running);
    if (reason) {
        return reason;
    }
    unsigned other = running ^ 1u;
    if (siv_fwu_reboot_pending || slots[running].state != PSA_FWU_UPDATED ||
        !slots[running].impl.Primary || slots[other].impl.Primary) {
        return "slot_state";
    }
#if CC35_OTA_INSTALL
    if (target->inactive != Vendor_Image_Slot_1 + other) { return "slot_state"; }
#else
    target->inactive = Vendor_Image_Slot_1 + other;
#endif
    uint32_t slot_size = siv_fwu_slot_size(target->inactive);
    if (slot_size <= SIV_SLOT_METADATA || c->plaintext_len > slot_size - SIV_SLOT_METADATA) {
        return "manifest_size";
    }
    psa_fwu_image_version_t v = slots[running].version;
    if (c->version.major != v.major) {
        return "otp_major";
    }
    return siv_container_version_cmp(c->version, (siv_version){v.major, v.minor, v.patch, v.build}) < CC35_SIV_STRICT_VERSION ?
           "downgrade" : NULL;
}

static const char *siv_fwu_validate(void *state, const siv_container *c, const uint8_t *manifest)
{
    (void)state;
    PSA_FWU_GPESlot_t image;
    memcpy(&image, manifest, sizeof(image));
    const PSA_FWU_GPEHeader_t *header = &image.Manifest.GPE_Header;
    if (header->ih_magic.Magic_Number != SIV_GPE_MAGIC || image.Manifest.GPE_Magic.Magic_Number != SIV_GPE_MAGIC ||
        header->ih_hdr_size != sizeof(image.Manifest) || !header->ih_img_size || header->ih_protect_tlv_size < 4 ||
        c->plaintext_len - sizeof(image) < (uint64_t)header->ih_img_size + header->ih_protect_tlv_size + 4u) {
        return "manifest_size";
    }
    uint8_t integrity = 0;
    for (size_t i = 0; i < TI_FWU_MANIFEST_INTEGRITY_SIZE; ++i) {
        integrity |= (uint8_t)~manifest[i];
    }
    if (!integrity) {
        return "manifest_integrity";
    }
    const PSA_FWU_GPEVersion_t *v = &image.Manifest.GPE_Version;
    return siv_container_version_cmp(c->version, (siv_version){v->iv_major, v->iv_minor,
                                     v->iv_revision, v->iv_build_num}) ? "ad_version" : NULL;
}

static psa_status_t siv_fwu_prepare_slot(psa_fwu_component_t inactive)
{
    psa_fwu_component_info_t slot;
    if (!siv_fwu_writable(inactive, &slot)) {
        return PSA_ERROR_NOT_PERMITTED;
    }
    if (slot.state == PSA_FWU_WRITING || slot.state == PSA_FWU_CANDIDATE) {
        psa_status_t rc = psa_fwu_cancel(inactive);
        if (rc != PSA_SUCCESS) {
            return rc;
        }
        slot.state = PSA_FWU_FAILED;
    }
    if (slot.state == PSA_FWU_FAILED || slot.state == PSA_FWU_UPDATED) {
        return psa_fwu_clean(inactive);
    }
    return slot.state == PSA_FWU_READY ? PSA_SUCCESS : PSA_ERROR_BAD_STATE;
}

static int siv_fwu_start(void *state, const uint8_t *manifest, size_t n)
{
    siv_fwu_target *target = state;
#if CC35_OTA_INSTALL
    if (siv_app_flash_pause()) { return SIV_ERROR; }
#endif
    uint32_t begin = siv_app_time_us();
    psa_status_t rc = siv_fwu_prepare_slot(target->inactive);
    if (rc == PSA_SUCCESS) {
        rc = psa_fwu_start(target->inactive, manifest, n);
    }
    target->start_us = siv_app_time_us() - begin;
    target->flash_us += target->start_us;
#if CC35_OTA_INSTALL
    siv_app_flash_resume();
    if (rc == PSA_SUCCESS) {
        target->transport_error = target->peer_error(target->peer);
        if (target->transport_error) { return SIV_ERROR; }
    }
#endif
    return rc != PSA_SUCCESS;
}

static int siv_fwu_write(void *state, size_t offset, const uint8_t *data, size_t n)
{
    siv_fwu_target *target = state;
    uint32_t begin = siv_app_time_us();
    psa_status_t rc = psa_fwu_write(target->inactive, offset, data, n);
    uint32_t elapsed = siv_app_time_us() - begin;
    target->flash_us += elapsed;
#if CC35_OTA_INSTALL
    if (elapsed > target->slowest_write_us) { target->slowest_write_us = elapsed; }
#endif
    return rc != PSA_SUCCESS;
}

static int siv_fwu_finish(void *state)
{
    siv_fwu_target *target = state;
    uint32_t begin = siv_app_time_us();
    psa_status_t rc = psa_fwu_finish(target->inactive);
    target->flash_us += siv_app_time_us() - begin;
    return rc != PSA_SUCCESS;
}

static int siv_fwu_stage(void *state)
{
    siv_fwu_target *target = state;
    uint32_t begin = siv_app_time_us();
    psa_status_t rc = psa_fwu_install();
    target->flash_us += siv_app_time_us() - begin;
    if (rc != PSA_SUCCESS_REBOOT) {
        return SIV_ERROR;
    }
    siv_fwu_reboot_pending = 1;
    return SIV_OK;
}

static int siv_fwu_cancel(void *state)
{
    siv_fwu_target *target = state;
    psa_fwu_component_info_t slot;
    if (!siv_fwu_writable(target->inactive, &slot)) {
        return SIV_ERROR;
    }
    if (slot.state == PSA_FWU_WRITING || slot.state == PSA_FWU_CANDIDATE) {
        uint32_t begin = siv_app_time_us();
        psa_status_t rc = psa_fwu_cancel(target->inactive);
        target->flash_us += siv_app_time_us() - begin;
        return rc != PSA_SUCCESS;
    }
    return slot.state != PSA_FWU_READY && slot.state != PSA_FWU_FAILED;
}

static int siv_fwu_clean(void *state)
{
    siv_fwu_target *target = state;
    psa_fwu_component_info_t slot;
    if (!siv_fwu_writable(target->inactive, &slot)) {
        return SIV_ERROR;
    }
    if (slot.state == PSA_FWU_READY) {
        return SIV_OK;
    }
#if CC35_OTA_INSTALL
    if (siv_app_flash_pause()) { return SIV_ERROR; }
#endif
    uint32_t begin = siv_app_time_us();
    psa_status_t rc = psa_fwu_clean(target->inactive);
    target->flash_us += siv_app_time_us() - begin;
#if CC35_OTA_INSTALL
    siv_app_flash_resume();
#endif
    return rc != PSA_SUCCESS;
}

#if CC35_OTA_INSTALL && !CC35_OTA_LITE
/* Pre-erase (16 MB product): the install's own slot preparation, run ahead of time so the install that
 * follows starts writing with ms_start=0. A slot that is already READY costs nothing. The erase pauses
 * audio exactly like an install does (O1b2); only the caller decides when the picture may freeze. */
const char *siv_app_erase_inactive(siv_fwu_target *target)
{
    if (siv_app_flash_pause()) { return "audio"; }
    uint32_t begin = siv_app_time_us();
    psa_status_t rc = siv_fwu_prepare_slot(target->inactive);
    target->start_us = siv_app_time_us() - begin;
    target->flash_us += target->start_us;
    siv_app_flash_resume();
    return rc == PSA_SUCCESS ? NULL : "erase";
}
#endif

siv_fwu siv_app_updater(siv_fwu_target *target)
{
    return (siv_fwu){target, TI_FWU_MANIFEST_SIZE, siv_fwu_preflight, siv_fwu_validate,
                     siv_fwu_start, siv_fwu_write, siv_fwu_finish, siv_fwu_stage, siv_fwu_cancel, siv_fwu_clean};
}

static const char *siv_fwu_accept_reason(const psa_fwu_component_info_t slots[2])
{
    unsigned running;
    const char *reason = siv_fwu_running(slots, &running);
    if (reason) {
        return reason;
    }
    const psa_fwu_component_info_t *trial = &slots[running];
    const psa_fwu_component_info_t *primary = &slots[running ^ 1u];
    int valid_trial = trial->state == PSA_FWU_TRIAL && !trial->impl.Primary &&
                      primary->impl.Primary && primary->state == PSA_FWU_UPDATED && primary->error == PSA_SUCCESS;
    return siv_update_accept_guard(valid_trial, siv_fwu_reboot_pending, trial->version.major, primary->version.major);
}

#if CC35_OTA_INSTALL
void siv_app_slots(siv_fwu_status *status)
{
    static const char *const names[] = {"READY", "WRITING", "CANDIDATE", "STAGED",
                                       "FAILED", "TRIAL", "REJECTED", "UPDATED"};
    psa_fwu_component_info_t slots[2];
    *status = (siv_fwu_status){.pending = siv_fwu_reboot_pending, .accept_reason = "slot_query",
                               .slot = {{.state = "UNKNOWN"}, {.state = "UNKNOWN"}}};
    if (!siv_fwu_read_slots(slots)) { return; }
    for (unsigned i = 0; i < 2; ++i) {
        psa_fwu_image_version_t v = slots[i].version;
        status->slot[i].version = (siv_version){v.major, v.minor, v.patch, v.build};
        status->slot[i].state = slots[i].state < 8 ? names[slots[i].state] : "UNKNOWN";
        status->slot[i].primary = slots[i].impl.Primary != 0;
        status->slot[i].running = slots[i].impl.running_status != 0;
        if (status->slot[i].running) {
            status->running = i + 1;
            status->trial = slots[i].state == PSA_FWU_TRIAL;
        }
    }
    status->accept_reason = siv_fwu_accept_reason(slots);
}

void siv_app_destination(siv_fwu_target *target, const siv_fwu_status *status)
{
    unsigned running = status->running - 1u;
    target->inactive = Vendor_Image_Slot_1 + (running ^ 1u);
    target->running_version = status->slot[running].version;
}
#endif

const char *siv_app_fwu(const char *command)
{
#if !CC35_OTA_INSTALL
    if (!strcmp(command, "INFO")) {
        siv_app_print("SIV DATA slot1=%08lx bytes1=%lu slot2=%08lx bytes2=%lu\r\n",
                      (unsigned long)vendor_image_physical_slot_1_address,
                      (unsigned long)vendor_image_slot_1_region_size,
                      (unsigned long)vendor_image_physical_slot_2_address,
                      (unsigned long)vendor_image_slot_2_region_size);
        return NULL;
    }
#endif
    if (strcmp(command, "STATUS") && strcmp(command, "REBOOT") &&
        strcmp(command, "ACCEPT") && strcmp(command, "REJECT")) {
        return "command";
    }
    psa_fwu_component_info_t slots[2];
    if (!siv_fwu_read_slots(slots)) {
        return "slot_query";
    }
#if !CC35_OTA_INSTALL
    if (!strcmp(command, "STATUS")) {
        for (unsigned i = 0; i < 2; ++i) {
            static const char *const names[] = {"READY", "WRITING", "CANDIDATE", "STAGED",
                                               "FAILED", "TRIAL", "REJECTED", "UPDATED"};
            char version[32];
            siv_fwu_version(version, slots[i].version);
            siv_app_print("SIV DATA slot=%u state=%s primary=%u running=%u version=%s error=%ld\r\n",
                          4 + i, slots[i].state < 8 ? names[slots[i].state] : "UNKNOWN",
                          (unsigned)slots[i].impl.Primary, (unsigned)slots[i].impl.running_status,
                          version, (long)slots[i].error);
        }
        const char *reason = siv_fwu_accept_reason(slots);
        siv_app_print("SIV DATA accept=%s reason=%s\r\n", reason ? "no" : "yes", reason ? reason : "ready");
        return NULL;
    }
#endif
    if (!strcmp(command, "REBOOT")) {
        if (!siv_fwu_reboot_pending) {
            return "no_reboot_pending";
        }
        (void)psa_fwu_request_reboot();
        return "reboot";
    }
    if (!strcmp(command, "ACCEPT")) {
        const char *reason = siv_fwu_accept_reason(slots);
        if (reason) {
            return reason;
        }
        if (psa_fwu_accept() != PSA_SUCCESS_REBOOT) {
            return "trial_state";
        }
    } else {
        unsigned running;
        const char *reason = siv_fwu_running(slots, &running);
        if (reason) {
            return reason;
        }
        if (siv_fwu_reboot_pending || slots[running].state != PSA_FWU_TRIAL || slots[running].impl.Primary) {
            return "no_trial";
        }
        if (psa_fwu_reject(PSA_ERROR_NOT_PERMITTED) != PSA_SUCCESS_REBOOT) {
            return "trial_state";
        }
    }
    siv_fwu_reboot_pending = 1;
    return NULL;
}
