/*
 * Copyright (c) 2024, Texas Instruments Incorporated
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * *  Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *
 * *  Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * *  Neither the name of Texas Instruments Incorporated nor the names of
 *    its contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 * OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE,
 * EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
/* Read-only subset of SDK network_terminal/adaptation/osi_filesystem.c.
 * No NV interface is linked: profile handles expose absent records and discard writes. */
#include "osi_kernel.h"
#include <ti/drivers/xmem/XMEMWFF3.h>
#include "ti_flash_map_config.h"
#define GPE_MANIFEST_IMAGE_START_OFFSET 0xFFC
#define GPE_PROTECTED_TLV_MAGIC_NUM 0x6908
#define GPE_MANIFEST_TLV_TYPE 0x00A0
#define CONF_BIN_TLV_TYPE 0x00B2
static uint32_t wifi_files_conf_offset;
typedef struct
{
    uint32_t ihMagic;
    uint32_t ihLoadAddr;
    uint16_t ihHdrSize;
    uint16_t ihProtectTlvSize;
    uint32_t ihImgSize;
    uint32_t ihFlags;
} gpeManifestHeader_t;

typedef struct
{
    uint16_t itMagic;
    uint16_t itTlvTot;
} gpeTlvInfo_t;

typedef struct
{
    uint16_t itType;
    uint16_t itLen;
} gpeTlvManifestHeader_t;

typedef struct
{
    uint16_t itType;
    uint16_t reserved;
    uint32_t tlvTablePointerShift;
} gpeTlvManifestTableLine_t;

typedef struct
{
    uint16_t itType;
    uint16_t itLen;
} gpeTlvHeader_t;


static int32_t wifi_files_manifest(XMEM_Handle flashHandle,
                                   gpeTlvManifestHeader_t *tlvManifestHdr,
                                   uint32_t *hdrOffset)
{
    int32_t ret = 0;
    uint32_t offset = 0;
    gpeTlvInfo_t tlvInfo = {0};
    gpeManifestHeader_t gpeManifestHdr = {0};

    offset = GPE_MANIFEST_IMAGE_START_OFFSET;

    ret = XMEMWFF3_read(flashHandle, offset, &gpeManifestHdr,
                        sizeof(gpeManifestHeader_t), 0);
    if (ret < 0)
    {
        Report("\n\rERROR: Failed reading GPE manifest header");
        return -1;
    }

    offset += gpeManifestHdr.ihHdrSize + gpeManifestHdr.ihImgSize;

    ret = XMEMWFF3_read(flashHandle, offset, &tlvInfo,
                        sizeof(gpeTlvInfo_t), 0);
    if (ret < 0)
    {
        Report("\n\rERROR: Failed reading GPE protected tlv info");
        return -1;
    }

    if (tlvInfo.itMagic != GPE_PROTECTED_TLV_MAGIC_NUM)
    {
        Report("\n\rERROR: TLV info magic number is wrong");
        return -1;
    }

    offset += sizeof(gpeTlvInfo_t);

    ret = XMEMWFF3_read(flashHandle, offset, tlvManifestHdr,
                        sizeof(gpeTlvManifestHeader_t), 0);
    if (ret < 0)
    {
        Report("\n\rERROR: Failed reading GPE tlv manifest header");
        return -1;
    }

    if (tlvManifestHdr->itType != GPE_MANIFEST_TLV_TYPE)
    {
        Report("\n\rERROR: Wrong GPE manifest header tlv type");
        return -1;
    }

    *hdrOffset = offset;

    return 0;
}

static int32_t wifi_files_find(XMEM_Handle flashHandle,
                                uint32_t tlvManifestHdrOffset,
                                gpeTlvManifestHeader_t *tlvManifestHdr,
                                uint16_t requestedTlvType,
                                uint32_t *requestedTlvOffset)
{
    int32_t ret = 0;
    uint16_t i = 0;
    uint16_t protectedTlvCount = 0;
    uint32_t tlvStartOffset = 0, tableOffset = 0;
    gpeTlvManifestTableLine_t manifestTableLine = {0};

    tableOffset = tlvManifestHdrOffset + sizeof(gpeTlvManifestHeader_t);

    protectedTlvCount = tlvManifestHdr->itLen / sizeof(gpeTlvManifestTableLine_t);

    tlvStartOffset = tableOffset + tlvManifestHdr->itLen;

    for (i = 0; i < protectedTlvCount; i++)
    {
        ret = XMEMWFF3_read(flashHandle, tableOffset, &manifestTableLine,
                            sizeof(gpeTlvManifestTableLine_t), 0);
        if (ret < 0)
        {
            Report("\n\rERROR: Failed reading GPE tlv manifest table line");
            return -1;
        }

        if (manifestTableLine.itType == requestedTlvType)
        {
            
            *requestedTlvOffset = tlvStartOffset +
                                  manifestTableLine.tlvTablePointerShift;
            return 0;
        }

        tableOffset += sizeof(gpeTlvManifestTableLine_t);
    }

    Report("\n\rConf binary wasn't find in vendor image");

    return -1;
}

static int32_t wifi_files_offset(XMEM_Handle gpeFlashHandle,
                              uint32_t *requestedTlvOffset,
                              uint16_t requestedTlvType)
{
    int32_t ret = 0;
    uint32_t tlvManifestHdrOffset = 0;
    gpeTlvManifestHeader_t tlvManifestHdr = {0};

    ret = wifi_files_manifest(gpeFlashHandle, &tlvManifestHdr,
                                     &tlvManifestHdrOffset);
    if (ret < 0)
    {
        return ret;
    }

    ret = wifi_files_find(gpeFlashHandle,
                                  tlvManifestHdrOffset,
                                  &tlvManifestHdr,
                                  requestedTlvType,
                                  requestedTlvOffset);
    if (ret < 0)
    {
        return ret;
    }

    return 0;
}

static int32_t wifi_files_conf(XMEM_Handle flashHandle)
{
    int32_t ret = 0;
    uint32_t confTlvOffset = 0;

    ret = wifi_files_offset(flashHandle,
                                &confTlvOffset,
                                CONF_BIN_TLV_TYPE);
    if (ret < 0)
    {
        return ret;
    }

    confTlvOffset += sizeof(gpeTlvHeader_t);

    wifi_files_conf_offset = confTlvOffset;

    return ret;
}


typedef struct {
    XMEM_Handle handle;
    uint32_t offset;
} wifi_files_t;
static wifi_files_t wifi_files_fw, wifi_files_config;
static unsigned wifi_files_absent;

FILE *osi_fopen(const char *name, const char *mode)
{
    XMEM_Params params = {0};
    wifi_files_t *file;
    /* The SDK asserts on NULL profile opens, but handles fread==0 as a
     * missing record and selects auto-connect/fast-persistence OFF defaults. */
    if ((strcmp(mode, "r") == 0 || strcmp(mode, "rb") == 0 || strcmp(mode, "wb") == 0) &&
        (strcmp(name, "conn_p") == 0 || strcmp(name, "profiles") == 0 || strcmp(name, ".fast") == 0)) {
        return (FILE *)&wifi_files_absent;
    }
    if (strcmp(mode, "r") != 0 && strcmp(mode, "rb") != 0) return NULL;
    if (strcmp(name, "fw") == 0) {
        file = &wifi_files_fw;
        params.regionBase = wifi_connectivity_physical_slot_1_address;
        params.regionStartAddr = wifi_connectivity_logical_slot_1_address;
        params.regionSize = wifi_connectivity_slot_1_region_size;
        file->offset = 0x101c;
    } else if (strcmp(name, "cc35xx-conf") == 0) {
        file = &wifi_files_config;
        params.regionBase = vendor_image_physical_slot_1_address;
        params.regionStartAddr = vendor_image_logical_slot_1_address;
        params.regionSize = vendor_image_slot_1_region_size;
    } else return NULL;
    if (file->handle != NULL) return NULL;
    file->handle = XMEMWFF3_open(&params);
    if (file->handle == NULL) return NULL;
    if (file == &wifi_files_config) {
        if (wifi_files_conf(file->handle) != 0) {
            XMEMWFF3_close(file->handle);
            file->handle = NULL;
            return NULL;
        }
        file->offset = wifi_files_conf_offset;
    }
    return (FILE *)file;
}

size_t osi_fread(void *out, size_t len, size_t offset, FILE *stream)
{
    wifi_files_t *file = (wifi_files_t *)stream;
    if ((file != &wifi_files_fw && file != &wifi_files_config) || file->handle == NULL ||
        offset > UINT32_MAX - file->offset || len > UINT32_MAX - file->offset - offset) return 0;
    return XMEMWFF3_read(file->handle, file->offset + offset, out, len, 0) < 0 ? 0 : len;
}

int osi_fclose(FILE *stream)
{
    wifi_files_t *file = (wifi_files_t *)stream;
    if (stream == (FILE *)&wifi_files_absent) return 0;
    if (file != &wifi_files_fw && file != &wifi_files_config) return -1;
    if (file->handle != NULL) XMEMWFF3_close(file->handle);
    file->handle = NULL;
    return 0;
}

size_t osi_fwrite(const void *data, size_t size, size_t count, FILE *stream)
{
    (void)data; (void)size; (void)count; (void)stream;
    return 0;
}
int osi_fremove(FILE *stream) { (void)stream; return -1; }
size_t osi_filelength(const char *name) { (void)name; return 0; }
int osi_fset(osiFileSetType type, void *params) { (void)type; (void)params; return -1; }
int osi_fget(osiFileGetType type, void *params)
{
    if (type != OSI_FILESYSTEM_GET_CONNECTIVITY_FW_CONTAINER || params == NULL) return -1;
    *(osiFlashFwSlot_e *)params = OSI_FLASH_CONNECTIVITY_FW_SLOT_1;
    return 0;
}

