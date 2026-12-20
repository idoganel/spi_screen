#include "siv_hsm.h"
#include "ti_drivers_config.h"

#include <string.h>
#include <ti/drivers/AESCMAC.h>
#include <ti/drivers/AESCTR.h>
#include <ti/drivers/cryptoutils/cryptokey/CryptoKeyPlaintext.h>
#include <ti/drivers/cryptoutils/hsm/HSMXXF3.h>

typedef struct {
    AESCMAC_Handle mac;
    AESCTR_Handle ctr;
    CryptoKey mac_key, ctr_key;
    _Alignas(4) uint8_t k1[16], k2[16], iv[16], tag[16], stream[16];
    _Alignas(4) uint8_t input[SIV_HSM_CHUNK], output[SIV_HSM_CHUNK];
    size_t used;
    int mac_active, ctr_active;
    const char *error;
} siv_hsm_state;

static siv_hsm_state siv_hsm __attribute__((section(".internalRAM.siv_hsm"), aligned(4)));

static int siv_hsm_internal(const uint8_t *p, size_t n)
{
    uintptr_t addr = (uintptr_t)p;
    return !(addr & 3u) && addr >= 0x28000db0u && addr < 0x28080000u && n <= 0x28080000u - addr;
}

static int siv_hsm_cmac_start(void *state, const uint8_t *key)
{
    siv_hsm_state *s = state;
    if (s->error) {
        return SIV_ERROR;
    }
    memcpy(s->k1, key, 16);
    return CryptoKeyPlaintextHSM_initKey(&s->mac_key, s->k1, sizeof(s->k1)) == 0 ? SIV_OK : SIV_ERROR;
}

static int siv_hsm_cmac_setup(siv_hsm_state *s)
{
    if (!s->mac_active) {
        s->mac_active = 1;
        return AESCMAC_setupSign(s->mac, &s->mac_key) == AESCMAC_STATUS_SUCCESS ? SIV_OK : SIV_ERROR;
    }
    return SIV_OK;
}

static int siv_hsm_cmac_update(void *state, const uint8_t *in, size_t len)
{
    siv_hsm_state *s = state;
    if (siv_hsm_cmac_setup(s)) {
        return SIV_ERROR;
    }
    while (len) {
        size_t n = len < sizeof(s->input) ? len : sizeof(s->input);
        AESCMAC_Operation op;
        AESCMAC_Operation_init(&op);
        if (siv_hsm_internal(in, n)) {
            op.input = (uint8_t *)in;
        } else {
            memcpy(s->input, in, n);
            op.input = s->input;
        }
        op.inputLength = n;
        int_fast16_t rc = AESCMAC_addData(s->mac, &op);
        if (op.input == s->input) {
            siv_wipe(s->input, n);
        }
        if (rc != AESCMAC_STATUS_SUCCESS) {
            return SIV_ERROR;
        }
        in += n;
        len -= n;
    }
    return SIV_OK;
}

static int siv_hsm_cmac_final(void *state, const uint8_t *in, size_t len, uint8_t *tag)
{
    siv_hsm_state *s = state;
    if (len > 16) {
        if (siv_hsm_cmac_update(s, in, 16)) {
            return SIV_ERROR;
        }
        in += 16;
        len -= 16;
    }
    AESCMAC_Operation op;
    AESCMAC_Operation_init(&op);
    op.input = s->input;
    op.inputLength = len;
    op.mac = s->tag;
    op.macLength = sizeof(s->tag);
    int_fast16_t rc;
    if (!len) {
        /* Segmented finalize rejects empty input. The one-step CMAC ABI
         * accepts it, and there can be no prefix for an empty AD string. */
        if (s->mac_active) {
            return SIV_ERROR;
        }
        s->mac_active = 1;
        rc = AESCMAC_oneStepSign(s->mac, &op, &s->mac_key);
    } else {
        if (siv_hsm_cmac_setup(s)) {
            return SIV_ERROR;
        }
        memcpy(s->input, in, len);
        rc = AESCMAC_finalize(s->mac, &op);
    }
    if (rc == AESCMAC_STATUS_SUCCESS) {
        memcpy(tag, s->tag, sizeof(s->tag));
        s->mac_active = 0;
    }
    siv_wipe(s->input, 16);
    siv_wipe(s->tag, sizeof(s->tag));
    siv_wipe(s->k1, sizeof(s->k1));
    return rc == AESCMAC_STATUS_SUCCESS ? SIV_OK : SIV_ERROR;
}

static int siv_hsm_ctr_start(void *state, const uint8_t *key, const uint8_t *iv)
{
    siv_hsm_state *s = state;
    if (s->error) {
        return SIV_ERROR;
    }
    memcpy(s->k2, key, 16);
    memcpy(s->iv, iv, 16);
    s->used = 16;
    if (CryptoKeyPlaintextHSM_initKey(&s->ctr_key, s->k2, sizeof(s->k2)) != 0) {
        return SIV_ERROR;
    }
    s->ctr_active = 1;
    return AESCTR_setupEncrypt(s->ctr, &s->ctr_key, s->iv) == AESCTR_STATUS_SUCCESS ? SIV_OK : SIV_ERROR;
}

static int siv_hsm_ctr_blocks(siv_hsm_state *s, const uint8_t *in, uint8_t *out, size_t len)
{
    AESCTR_SegmentedOperation op;
    AESCTR_SegmentedOperation_init(&op);
    op.input = in;
    op.output = out;
    op.inputLength = len;
    return AESCTR_addData(s->ctr, &op) == AESCTR_STATUS_SUCCESS ? SIV_OK : SIV_ERROR;
}

static int siv_hsm_ctr_update(void *state, const uint8_t *in, uint8_t *out, size_t len)
{
    siv_hsm_state *s = state;
    while (len && s->used < 16) {
        *out++ = *in++ ^ s->stream[s->used++];
        --len;
    }
    while (len >= 16) {
        size_t n = len & ~(size_t)15;
        if (n > sizeof(s->input)) {
            n = sizeof(s->input);
        }
        const uint8_t *src = in;
        uint8_t *dst = out;
        if (!siv_hsm_internal(in, n)) {
            memcpy(s->input, in, n);
            src = s->input;
        }
        if (in == out || !siv_hsm_internal(out, n)) {
            dst = s->output;
        }
        if (siv_hsm_ctr_blocks(s, src, dst, n)) {
            return SIV_ERROR;
        }
        if (dst != out) {
            memcpy(out, dst, n);
            siv_wipe(dst, n);
        }
        if (src != in) {
            siv_wipe(s->input, n);
        }
        in += n;
        out += n;
        len -= n;
    }
    if (len) {
        /* CTR accepts only whole blocks via addData. Cache unused keystream
         * so callers may supply arbitrary chunk sizes without adding padding. */
        memset(s->input, 0, 16);
        if (siv_hsm_ctr_blocks(s, s->input, s->stream, 16)) {
            return SIV_ERROR;
        }
        for (size_t i = 0; i < len; ++i) {
            out[i] = in[i] ^ s->stream[i];
        }
        s->used = len;
    }
    return SIV_OK;
}

static int siv_hsm_clear_token(siv_hsm_state *s)
{
    /* The SDK copies the raw CTR key into its command token. Acquiring
     * the resource clears both token buffers without submitting a token. */
    if (!HSMXXF3_acquireLock(SemaphoreP_NO_WAIT, (uintptr_t)s->ctr)) {
        s->error = "hsm_token_cleanup";
        return SIV_ERROR;
    }
    HSMXXF3_releaseLock();
    return SIV_OK;
}

static int siv_hsm_ctr_final(void *state)
{
    siv_hsm_state *s = state;
    AESCTR_SegmentedOperation op;
    AESCTR_SegmentedOperation_init(&op);
    op.input = s->input;
    /* Zero-input finalize must leave the candidate record untouched. */
    op.output = s->stream;
    if (AESCTR_finalize(s->ctr, &op) != AESCTR_STATUS_SUCCESS) {
        return SIV_ERROR;
    }
    s->ctr_active = 0;
    siv_wipe(s->k2, sizeof(s->k2));
    siv_wipe(s->iv, sizeof(s->iv));
    siv_wipe(s->stream, sizeof(s->stream));
    return siv_hsm_clear_token(s);
}

static void siv_hsm_abort(void *state)
{
    siv_hsm_state *s = state;
    if (s->mac_active && AESCMAC_cancelOperation(s->mac) != AESCMAC_STATUS_SUCCESS) {
        s->error = "cmac_cleanup";
    }
    if (s->ctr_active) {
        if (AESCTR_cancelOperation(s->ctr) != AESCTR_STATUS_SUCCESS) {
            s->error = "ctr_cleanup";
        }
        (void)siv_hsm_clear_token(s);
    }
    if (s->mac_active || s->ctr_active) {
        siv_wipe(s->input, sizeof(s->input));
        siv_wipe(s->output, sizeof(s->output));
    }
    s->mac_active = 0;
    s->ctr_active = 0;
    s->used = 0;
    siv_wipe(&s->mac_key, sizeof(s->mac_key));
    siv_wipe(&s->ctr_key, sizeof(s->ctr_key));
    siv_wipe(s->k1, sizeof(s->k1));
    siv_wipe(s->k2, sizeof(s->k2));
    siv_wipe(s->iv, sizeof(s->iv));
    siv_wipe(s->tag, sizeof(s->tag));
    siv_wipe(s->stream, sizeof(s->stream));
}

const char *siv_hsm_open(void)
{
    AESCTR_Params ctr;
    AESCMAC_Params mac;
    AESCTR_init();
    AESCMAC_init();
    /* The CC35xx constructors can return a handle while caching boot failure. */
    if (HSMXXF3_init() != HSMXXF3_STATUS_SUCCESS) {
        return siv_hsm.error = "hsm_init";
    }
    AESCTR_Params_init(&ctr);
    AESCMAC_Params_init(&mac);
#if defined(CC35_HSM_BLOCKING) && CC35_HSM_BLOCKING
    /* Benchmark experiment: the calling task sleeps on the driver semaphore and the HSM
     * interrupt wakes it (HSMXXF3.c, BLOCKING), so other tasks run during each operation
     * instead of the caller spinning on the HSM status. */
    ctr.returnBehavior = AESCTR_RETURN_BEHAVIOR_BLOCKING;
    mac.returnBehavior = AESCMAC_RETURN_BEHAVIOR_BLOCKING;
#else
    ctr.returnBehavior = AESCTR_RETURN_BEHAVIOR_POLLING;
    mac.returnBehavior = AESCMAC_RETURN_BEHAVIOR_POLLING;
#endif
    siv_hsm.ctr = AESCTR_open(CONFIG_SIV_CTR, &ctr);
    if (!siv_hsm.ctr) {
        return siv_hsm.error = "aesctr_open";
    }
    siv_hsm.mac = AESCMAC_open(CONFIG_SIV_CMAC, &mac);
    if (!siv_hsm.mac) {
        AESCTR_close(siv_hsm.ctr);
        siv_hsm.ctr = NULL;
        return siv_hsm.error = "aescmac_open";
    }
    return NULL;
}

const char *siv_hsm_error(void)
{
    return siv_hsm.error;
}

void siv_hsm_addresses(const void **input, const void **output)
{
    *input = siv_hsm.input;
    *output = siv_hsm.output;
}

const siv_backend *siv_hsm_backend(void)
{
    static const siv_ops ops = {siv_hsm_cmac_start, siv_hsm_cmac_update, siv_hsm_cmac_final,
                                siv_hsm_ctr_start, siv_hsm_ctr_update, siv_hsm_ctr_final, siv_hsm_abort};
    static const siv_backend backend = {&ops, &siv_hsm, siv_hsm.output, sizeof(siv_hsm.output)};
    return &backend;
}
