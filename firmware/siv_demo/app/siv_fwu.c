#include "siv_app.h"
#include "siv_hsm.h"
#include "siv_install.h"
#include "ti_flash_map_config.h"

#include <stdio.h>
#include <string.h>
#include <ti/utils/FWU/psa_fwu.h>

#define SIV_GPE_MAGIC 0x690c47c2u
#define SIV_SLOT_METADATA (4096u - TI_FWU_MANIFEST_INTEGRITY_SIZE - TI_FWU_MAGIC_NUMBER_SIZE)

typedef struct {
    psa_fwu_component_t inactive;
    psa_fwu_image_version_t running;
} siv_fwu_target;

static int siv_fwu_reboot_pending;
static _Alignas(4) PSA_FWU_GPESlot_t siv_fwu_manifest;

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

static int siv_fwu_older(psa_fwu_image_version_t a, psa_fwu_image_version_t b)
{
    if (a.major != b.major) { return a.major < b.major; }
    if (a.minor != b.minor) { return a.minor < b.minor; }
    if (a.patch != b.patch) { return a.patch < b.patch; }
    return a.build < b.build;
}

static const char *siv_fwu_validate(void *state, const siv_container *c, const uint8_t *manifest)
{
    PSA_FWU_GPESlot_t image;
    memcpy(&image, manifest, sizeof(image));
    const PSA_FWU_GPEHeader_t *header = &image.Manifest.GPE_Header;
    if (header->ih_magic.Magic_Number != SIV_GPE_MAGIC || image.Manifest.GPE_Magic.Magic_Number != SIV_GPE_MAGIC ||
        header->ih_hdr_size != sizeof(image.Manifest) || !header->ih_img_size || header->ih_protect_tlv_size < 4 ||
        c->plaintext_len - sizeof(image) < (uint64_t)header->ih_img_size + header->ih_protect_tlv_size + 4u) {
        return "manifest_size";
    }
    const PSA_FWU_GPEVersion_t *v = &image.Manifest.GPE_Version;
    psa_fwu_image_version_t version = {v->iv_major, v->iv_minor, v->iv_revision, v->iv_build_num};
    char text[32];
    siv_fwu_version(text, version);
    if (!siv_container_version(c, text)) {
        return "ad_version";
    }
    siv_fwu_target *target = state;
    psa_fwu_init();
    psa_fwu_component_info_t slots[2];
    if (!siv_fwu_query(Vendor_Image_Slot_1, &slots[0]) || !siv_fwu_query(Vendor_Image_Slot_2, &slots[1]) ||
        slots[0].impl.running_status == slots[1].impl.running_status) {
        return "running_slot";
    }
    unsigned running = slots[0].impl.running_status ? 0u : 1u;
    unsigned other = running ^ 1u;
    if (siv_fwu_reboot_pending || slots[running].state != PSA_FWU_UPDATED || slots[running].error != PSA_SUCCESS ||
        !slots[running].impl.Primary || slots[other].impl.Primary) {
        return "slot_state";
    }
    siv_fwu_version(text, slots[running].version);
    if (strcmp(text, SIV_VERSION)) {
        return "running_version";
    }
    target->inactive = Vendor_Image_Slot_1 + other;
    target->running = slots[running].version;
    uint32_t slot_size = siv_fwu_slot_size(target->inactive);
    if (slot_size <= SIV_SLOT_METADATA || c->plaintext_len > slot_size - SIV_SLOT_METADATA) {
        return "manifest_size";
    }
    if (siv_fwu_older(version, target->running)) {
        return "downgrade";
    }
    if (version.major != target->running.major) {
        return "otp_major";
    }
    return NULL;
}

static int siv_fwu_start(void *state, const uint8_t *manifest, size_t n)
{
    const siv_fwu_target *target = state;
    psa_fwu_component_info_t slot;
    if (!siv_fwu_writable(target->inactive, &slot)) {
        return SIV_ERROR;
    }
    if (slot.state == PSA_FWU_WRITING || slot.state == PSA_FWU_CANDIDATE) {
        if (psa_fwu_cancel(target->inactive) != PSA_SUCCESS || !siv_fwu_query(target->inactive, &slot)) {
            return SIV_ERROR;
        }
    }
    if (slot.state == PSA_FWU_FAILED || slot.state == PSA_FWU_UPDATED) {
        if (psa_fwu_clean(target->inactive) != PSA_SUCCESS) {
            return SIV_ERROR;
        }
    } else if (slot.state != PSA_FWU_READY) {
        return SIV_ERROR;
    }
    siv_app_print("SIV DATA writing_slot=%lu\r\n", (unsigned long)target->inactive);
    return psa_fwu_start(target->inactive, manifest, n) == PSA_SUCCESS ? SIV_OK : SIV_ERROR;
}

static int siv_fwu_write(void *state, size_t offset, const uint8_t *data, size_t n)
{
    const siv_fwu_target *target = state;
    return psa_fwu_write(target->inactive, offset, data, n) == PSA_SUCCESS ? SIV_OK : SIV_ERROR;
}

static int siv_fwu_finish(void *state)
{
    const siv_fwu_target *target = state;
    return psa_fwu_finish(target->inactive) == PSA_SUCCESS ? SIV_OK : SIV_ERROR;
}

static int siv_fwu_stage(void *state)
{
    (void)state;
    if (psa_fwu_install() != PSA_SUCCESS_REBOOT) {
        return SIV_ERROR;
    }
    siv_fwu_reboot_pending = 1;
    return SIV_OK;
}

static int siv_fwu_cancel(void *state)
{
    const siv_fwu_target *target = state;
    psa_fwu_component_info_t slot;
    if (!siv_fwu_writable(target->inactive, &slot)) {
        return SIV_ERROR;
    }
    if (slot.state == PSA_FWU_WRITING || slot.state == PSA_FWU_CANDIDATE) {
        return psa_fwu_cancel(target->inactive) == PSA_SUCCESS ? SIV_OK : SIV_ERROR;
    }
    return slot.state == PSA_FWU_READY || slot.state == PSA_FWU_FAILED ? SIV_OK : SIV_ERROR;
}

static int siv_fwu_clean(void *state)
{
    const siv_fwu_target *target = state;
    psa_fwu_component_info_t slot;
    if (!siv_fwu_writable(target->inactive, &slot)) {
        return SIV_ERROR;
    }
    if (slot.state == PSA_FWU_READY) {
        return SIV_OK;
    }
    return psa_fwu_clean(target->inactive) == PSA_SUCCESS ? SIV_OK : SIV_ERROR;
}

const char *siv_app_fwu(const char *command, const siv_container *container)
{
    if (!strcmp(command, "INSTALL")) {
        siv_fwu_target target;
        siv_fwu fwu = {&target, sizeof(siv_fwu_manifest), siv_fwu_validate, siv_fwu_start, siv_fwu_write,
                       siv_fwu_finish, siv_fwu_stage, siv_fwu_cancel, siv_fwu_clean};
        return siv_install(container, siv_hsm_backend(), siv_demo_key, siv_app_work, SIV_WORK_CHUNK,
                           (uint8_t *)&siv_fwu_manifest, &fwu);
    }
    if (!strcmp(command, "INFO")) {
        siv_app_print("SIV DATA slot1=%08lx bytes1=%lu slot2=%08lx bytes2=%lu\r\n",
                      (unsigned long)vendor_image_physical_slot_1_address,
                      (unsigned long)vendor_image_slot_1_region_size,
                      (unsigned long)vendor_image_physical_slot_2_address,
                      (unsigned long)vendor_image_slot_2_region_size);
        return NULL;
    }
    if (strcmp(command, "STATUS") && strcmp(command, "REBOOT") &&
        strcmp(command, "ACCEPT") && strcmp(command, "REJECT")) {
        return "command";
    }
    psa_fwu_init();
    psa_fwu_component_info_t slots[2];
    if (!siv_fwu_query(Vendor_Image_Slot_1, &slots[0]) || !siv_fwu_query(Vendor_Image_Slot_2, &slots[1])) {
        return "slot_query";
    }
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
        return NULL;
    }
    if (!strcmp(command, "REBOOT")) {
        if (!siv_fwu_reboot_pending) {
            return "no_reboot_pending";
        }
        (void)psa_fwu_request_reboot();
        return "reboot";
    }
    if (slots[0].impl.running_status == slots[1].impl.running_status) {
        return "running_slot";
    }
    unsigned running = slots[0].impl.running_status ? 0u : 1u;
    char version[32];
    siv_fwu_version(version, slots[running].version);
    if (strcmp(version, SIV_VERSION) || slots[running].error != PSA_SUCCESS) {
        return "running_version";
    }
    if (siv_fwu_reboot_pending || slots[running].state != PSA_FWU_TRIAL || slots[running].impl.Primary) {
        return "no_trial";
    }
    if (!strcmp(command, "ACCEPT")) {
        /* Stock accept schedules COMMIT_AND_PROTECT in opaque BL2. The
         * no-fuse demo cannot prove that request safe on this board. */
        return "otp_policy";
    }
    if (psa_fwu_reject(PSA_ERROR_NOT_PERMITTED) != PSA_SUCCESS_REBOOT) {
        return "trial_state";
    }
    siv_fwu_reboot_pending = 1;
    return NULL;
}
