#include "wifi_hif.h"
#include "hif.h"
#include <ti/drivers/dpl/ClockP.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(inc/hw_types.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_host_xip.h)
#include DeviceFamily_constructPath(inc/hw_soc_aon.h)
#include DeviceFamily_constructPath(inc/hw_systim.h)

/* The public SDK hif.c is compiled unchanged with just its two PSRAM bounce
 * calls and these entry points renamed. Host DMA ownership remains in SDK. */
int32_t wifi_hif_read(uint32_t channel, uint32_t address, uint8_t *dest,
                      uint16_t length, uint32_t *actual);
int32_t wifi_hif_write(uint32_t channel, uint8_t *source, uint16_t length);

void wifi_hif_init(void) { (void)ClockP_getSystemTicks(); }
uint32_t wifi_hif_time_us(void) { return HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U); }
int wifi_hif_ns_active(void)
{
    if (!(HWREG(SOC_AON_BASE + SOC_AON_O_FWXIPUDMANS) & SOC_AON_FWXIPUDMANS_M33NS)) { return 0; }
    return (HWREG(HOST_XIP_REGS_BASE + HOST_XIP_O_UDNSSTA) &
            (HOST_XIP_UDNSSTA_JSTA_M | HOST_XIP_UDNSSTA_JINPROG_M)) != 0;
}
int32_t HIFRead(uint32_t channel, uint32_t address, uint8_t *dest,
                uint16_t length, uint32_t *actual)
{
    wifi_hif_enter(0);
    int32_t result = wifi_hif_read(channel, address, dest, length, actual);
    wifi_hif_leave(result);
    return result;
}
int32_t HIFWrite(uint32_t channel, uint8_t *source, uint16_t length)
{
    wifi_hif_enter(1);
    int32_t result = wifi_hif_write(channel, source, length);
    wifi_hif_leave(result);
    return result;
}
