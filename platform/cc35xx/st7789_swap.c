#include "st7789.h"
#ifdef SPI_TARGET_CC35
#include <ti/devices/cc35xx/cmsis/core/cmsis_compiler.h>
typedef uint32_t st7789_alias_word_t __attribute__((may_alias));
#define ST7789_FAST __attribute__((section(".TI.ramfunc"), noinline))
#else
#define ST7789_FAST
#endif

ST7789_FAST void st7789_swap_inplace(uint16_t *px, size_t n)
{
    if (n && ((uintptr_t)px & 2u)) {
        *px = (uint16_t)((*px << 8) | (*px >> 8));
        ++px;
        --n;
    }
    while (n >= 2) {
#ifdef SPI_TARGET_CC35
        st7789_alias_word_t *pair = (st7789_alias_word_t *)px;
        *pair = __REV16(*pair);
#else
        /* Host reference avoids aliasing and checks the exact pair operation. */
        uint32_t pair = (uint32_t)px[0] | ((uint32_t)px[1] << 16);
        pair = st7789_swap_pair(pair);
        px[0] = (uint16_t)pair;
        px[1] = (uint16_t)(pair >> 16);
#endif
        px += 2;
        n -= 2;
    }
    if (n) { *px = (uint16_t)((*px << 8) | (*px >> 8)); }
}
