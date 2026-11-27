"""Adapt the installed SDK in build/fw only. Fail on unmatched SDK changes."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from fw_build_files import write_if_changed


def replace(source, old, new, count=1):
    if source.count(old) != count:
        raise ValueError(f"SDK changed near {old!r}")
    return source.replace(old, new)


def hsm(source):
    # Boot holds the SDK IRQ mask, so a task watchdog alone cannot bound it.
    # The same direct-mailbox helper is used in sleep/wake and RNG recovery.
    source = replace(source, "static void HSMXXF3_writeToken", "static bool HSMXXF3_writeToken", 2)
    source = replace(source, "    /* Wait for mbx1_in_full to be false */\n    while (",
                     "    uint32_t remaining = 100000U;\n    while (")
    source = replace(source, "HSMCRYPTO_MBSTA_MB1IN_FULL) {}", """HSMCRYPTO_MBSTA_MB1IN_FULL)
    {
        if (--remaining == 0U) { hsm_i2s_token_result(-1); return false; }
    }""")
    source = replace(source, "    /* Mark mbx1 in as full*/\n    HWREG(HSMCRYPTO_BASE + HSMCRYPTO_O_MBCTL) = HSMCRYPTO_MBCTL_MB1IN_FULL;",
                     "    HWREG(HSMCRYPTO_BASE + HSMCRYPTO_O_MBCTL) = HSMCRYPTO_MBCTL_MB1IN_FULL;\n    return true;")
    send = "HSMXXF3_writeToken(token, sizeof(token) / sizeof(uint32_t));"
    out = "(HWREG(HSMCRYPTO_BASE + HSMCRYPTO_O_MBSTA) & HSMCRYPTO_MBSTA_MB1OUT_M) != HSMCRYPTO_MBSTA_MB1OUT_FULL"
    boot_out = "(HWREG(HSMCRYPTO_BASE + HSM_O_MBXSTA) & HSM_MBXSTA_OUTFULL1) != HSM_MBXSTA_OUTFULL1"
    source = replace(source, f"{send}\n\n            /* Wait for result in mbx1_out */\n            while ({boot_out}) {{}}",
                     f"if (!{send[:-1]}) {{ return HSMXXF3_STATUS_TIMEOUT; }}\n"
                     f"            HSM_I2S_WAIT({boot_out}, return HSMXXF3_STATUS_TIMEOUT);")
    source = replace(source, f"{send}\n\n        /* Wait for result in mbx1_out */\n        while ({out}) {{}}",
                     f"if (!{send[:-1]}) {{ return HSMXXF3_STATUS_TIMEOUT; }}\n"
                     f"        HSM_I2S_WAIT({out}, return HSMXXF3_STATUS_TIMEOUT);", 2)
    source = replace(source, f"{send}\n\n    /* Poll for result */\n    while ({out}) {{}}",
                     f"if (!{send[:-1]}) {{ return UINT32_MAX; }}\n"
                     f"    HSM_I2S_WAIT({out}, return UINT32_MAX);")
    source = replace(source, "HSMXXF3_writeToken(inputToken, sizeof(inputToken) / sizeof(uint32_t));"
                     f"\n\n    /* Wait for result in mbx1_out */\n    while ({out}) {{}}",
                     "if (!HSMXXF3_writeToken(inputToken, sizeof(inputToken) / sizeof(uint32_t)))\n"
                     "    {\n        HSMXXF3_releaseLock();\n        return HSMXXF3_STATUS_TIMEOUT;\n    }\n"
                     f"    HSM_I2S_WAIT({out}, {{ HSMXXF3_releaseLock(); return HSMXXF3_STATUS_TIMEOUT; }});")
    source = replace(source, "            if (hsmsalStatus == HSMSAL_RESPONSE_TIMEOUT)\n            {\n                result = HSMXXF3_STATUS_TIMEOUT;\n            }",
                     """            if (hsmsalStatus == HSMSAL_RESPONSE_TIMEOUT)
            {
                hsm_i2s_token_result(-1);
                result = HSMXXF3_STATUS_TIMEOUT;
            }
            else if (hsmsalStatus == HSMSAL_SUCCESS)
            {
                hsm_i2s_token_result((HSMXXF3_getResultCode() & HSMXXF3_RETVAL_MASK) != 0);
            }""")
    macro = """
#include "hsm_i2s_test.h"
#define HSM_I2S_WAIT(condition, on_timeout) do { \\
    uint32_t remaining = 100000U; \\
    while (condition) { \\
        if (--remaining == 0U) { hsm_i2s_token_result(-1); on_timeout; } \\
    } \\
} while (0)
"""
    declaration = "static bool HSMXXF3_writeToken(const uint32_t *token, uint32_t len);"
    return replace(source, declaration, macro + "\n" + declaration)


def i2s(source):
    source = replace(source, "#include <ti/drivers/I2S.h>",
                     '#include <ti/drivers/I2S.h>\n#include "hsm_i2s_test.h"')
    read = "    uint32_t interruptStatus = I2SIntStatus(I2S_BASE, true);"
    return replace(source, read, read + "\n    hsm_i2s_irq_seen(I2SIntStatus(I2S_BASE, false));")


def main():
    sdk, build = map(Path, sys.argv[1:])
    build.mkdir(exist_ok=True)
    for path, adapt in (("cryptoutils/hsm/HSMXXF3.c", hsm), ("i2s/I2SWFF3.c", i2s)):
        original = sdk / path
        write_if_changed(build / original.name, adapt(original.read_text(encoding="utf-8")).encode("utf-8"))


if __name__ == "__main__":
    main()
