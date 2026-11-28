/* Station/DHCP subset of doom_cc35/wifi.c; no AP, persistence or UDP services. */
#include "wifi.h"
#include "wifi_join.h"
#include "wifi_hif.h"
#include "bringup.h"
#include "web.h"
#include "wlan_if.h"
#include "lwip/tcpip.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/stats.h"
#include "lwip/priv/memp_priv.h"
#include <mbedtls/threading.h>
#include <threading_alt.h>
#include <FreeRTOS.h>
#include <task.h>
#include <semphr.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

extern int wpa_debug_level, wpa_debug_show_keys;
static struct netif wifi_netif;
static struct dhcp wifi_dhcp;
static TaskHandle_t wifi_worker;
static SemaphoreHandle_t wifi_done, wifi_tcpip_done, wifi_snapshot_lock;
static wifi_join_t wifi_credentials;
static unsigned wifi_request;
static int wifi_started, wifi_role, wifi_ready;
static _Atomic int wifi_connected, wifi_reason;
#if CC35_SIV_OTA
int wifi_joined(void) { return atomic_load(&wifi_connected); }
#endif
#if CC35_HSM_I2S_TEST
/* Wlan start/stop requests complete on the same console that calls this. */
int wifi_radio_active(void) { return wifi_started || atomic_load(&wifi_connected); }
#endif
#if CC35_FLASH_RADIO_TEST
static _Atomic unsigned wifi_disconnects;
void wifi_health(uint32_t *associated, uint32_t *disconnects)
{
    *associated = (uint32_t)atomic_load(&wifi_connected);
    *disconnects = atomic_load(&wifi_disconnects);
}
#endif
static _Atomic unsigned wifi_channel, wifi_rx_packets, wifi_rx_bytes, wifi_rx_failed;
static char wifi_snapshot[512];
static uint8_t wifi_tx_frame[1536] __attribute__((section(".internalRAM.bss.wifi"), aligned(32)));

static uint32_t wifi_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
static err_t wifi_send(struct netif *netif, struct pbuf *packet)
{
    (void)netif;
    if (packet->tot_len > sizeof(wifi_tx_frame) ||
        pbuf_copy_partial(packet, wifi_tx_frame, packet->tot_len, 0) != packet->tot_len) { return ERR_BUF; }
    return Wlan_EtherPacketSend(WLAN_ROLE_STA, wifi_tx_frame, packet->tot_len, 0) == 0 ? ERR_OK : ERR_IF;
}
static void wifi_recv(WlanRole_e role, uint8_t *data, uint32_t size)
{
    if (role != WLAN_ROLE_STA || size > 1536) { return; }
    atomic_fetch_add(&wifi_rx_packets, 1); atomic_fetch_add(&wifi_rx_bytes, size);
    struct pbuf *packet = pbuf_alloc(PBUF_RAW, (u16_t)size, PBUF_POOL);
    if (!packet) { atomic_fetch_add(&wifi_rx_failed, 1); return; }
    if (pbuf_take(packet, data, (u16_t)size) != ERR_OK || tcpip_input(packet, &wifi_netif) != ERR_OK) {
        atomic_fetch_add(&wifi_rx_failed, 1); pbuf_free(packet);
    }
}
static err_t wifi_netif_init(struct netif *netif)
{
    netif->name[0] = 's'; netif->name[1] = 't'; netif->mtu = 1500; netif->hwaddr_len = 6;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
    netif->output = etharp_output; netif->linkoutput = wifi_send;
    dhcp_set_struct(netif, &wifi_dhcp);
    return ERR_OK;
}
static void wifi_down(void)
{
    wifi_connected = 0;
    LOCK_TCPIP_CORE();
    Wlan_EtherPacketRecvRegisterCallback(WLAN_ROLE_STA, NULL);
    dhcp_stop(&wifi_netif); netif_set_link_down(&wifi_netif); netif_set_down(&wifi_netif);
    netif_set_addr(&wifi_netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4);
    UNLOCK_TCPIP_CORE();
}
static void wifi_event(WlanEvent_t *event)
{
    if (!event) { return; }
    if (event->Id == WLAN_EVENT_CONNECT && event->Data.Connect.Status >= 0) {
        wifi_channel = event->Data.Connect.Channel;
        LOCK_TCPIP_CORE();
        netif_set_up(&wifi_netif); netif_set_link_up(&wifi_netif);
        Wlan_EtherPacketRecvRegisterCallback(WLAN_ROLE_STA, wifi_recv);
        wifi_reason = dhcp_start(&wifi_netif);
        UNLOCK_TCPIP_CORE();
        wifi_connected = wifi_reason == 0;
    } else if (event->Id == WLAN_EVENT_DISCONNECT || event->Id == WLAN_EVENT_CONNECT) {
#if CC35_FLASH_RADIO_TEST
        if (event->Id == WLAN_EVENT_DISCONNECT) { atomic_fetch_add(&wifi_disconnects, 1); }
#endif
        wifi_reason = event->Id == WLAN_EVENT_DISCONNECT ? event->Data.Disconnect.ReasonCode : event->Data.Connect.Status;
        wifi_down();
    } else if (event->Id == WLAN_EVENT_AUTHENTICATION_REJECTED || event->Id == WLAN_EVENT_ASSOCIATION_REJECTED ||
               event->Id == WLAN_EVENT_COMMAND_TIMEOUT || event->Id == WLAN_EVENT_FW_CRASH ||
               event->Id == WLAN_EVENT_GENERAL_ERROR || event->Id == WLAN_EVENT_ERROR) {
        wifi_reason = -(1000 + (int)event->Id);
    }
}
static void wifi_tcpip_ready(void *arg) { xSemaphoreGive((SemaphoreHandle_t)arg); }
static int wifi_start(void)
{
    if (!wifi_ready) {
        tcpip_init(wifi_tcpip_ready, wifi_tcpip_done);
        xSemaphoreTake(wifi_tcpip_done, portMAX_DELAY);
        LOCK_TCPIP_CORE();
        struct netif *added = netif_add(&wifi_netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4,
            NULL, wifi_netif_init, tcpip_input);
        if (added) { netif_set_default(&wifi_netif); }
        UNLOCK_TCPIP_CORE();
        if (!added) { return -101; }
        wifi_ready = 1;
    }
    if (web_init()) { return -102; }
    if (!wifi_started) {
        wpa_debug_level = 100; wpa_debug_show_keys = 0;
        mbedtls_threading_set_alt(threading_mutex_init_pthread, threading_mutex_free_pthread,
            threading_mutex_lock_pthread, threading_mutex_unlock_pthread);
        int result = Wlan_Start(wifi_event);
        if (result) { return result; }
        wifi_started = 1;
        uint8_t band = BAND_SEL_BOTH;
        result = Wlan_Set(WLAN_SET_STA_WIFI_BAND, &band);
        if (result) { return result; }
    }
    if (!wifi_role) {
        RoleUpStaCmd_t params = {0}; WlanMacAddress_t mac = {0};
        params.wpsDisabled = TRUE;
        memcpy(params.countryDomain, "EUI", 3);
        int result = Wlan_RoleUp(WLAN_ROLE_STA, &params, 10000);
        if (result) { return result; }
        wifi_role = 1; mac.roleType = WLAN_ROLE_STA;
        result = Wlan_Get(WLAN_GET_MACADDRESS, &mac);
        if (result) { return result; }
        LOCK_TCPIP_CORE(); memcpy(wifi_netif.hwaddr, mac.pMacAddress, 6); UNLOCK_TCPIP_CORE();
    }
    return 0;
}
static int wifi_ip(char *address)
{
    int up = 0;
    strcpy(address, "0.0.0.0");
    if (wifi_ready) {
        LOCK_TCPIP_CORE();
        if (wifi_connected && !ip4_addr_isany_val(*netif_ip4_addr(&wifi_netif))) {
            up = ip4addr_ntoa_r(netif_ip4_addr(&wifi_netif), address, 16) != NULL;
        }
        UNLOCK_TCPIP_CORE();
    }
    return up;
}
#if CC35_OTA_INSTALL && CC35_SIV_OTA
int wifi_lite_ip(char address[16]) { return wifi_ip(address); }
#endif
static void wifi_status(int report)
{
    char ip[16], line[512]; WlanBeaconRssi_t rssi = {0};
    int up = wifi_ip(ip);
    if (up) { (void)Wlan_Get(WLAN_GET_RSSI, &rssi); }
    unsigned mem_free = 80000, mem_min = 80000, pbuf_used = 0, pbuf_max = 0, pbuf_avail = 0;
    if (wifi_ready) {
        extern const struct memp_desc memp_PBUF_POOL;
        LOCK_TCPIP_CORE();
        mem_free = lwip_stats.mem.avail - lwip_stats.mem.used;
        mem_min = lwip_stats.mem.avail - lwip_stats.mem.max;
        pbuf_used = memp_PBUF_POOL.stats->used; pbuf_max = memp_PBUF_POOL.stats->max;
        pbuf_avail = memp_PBUF_POOL.stats->avail;
        UNLOCK_TCPIP_CORE();
    }
    xSemaphoreTake(wifi_snapshot_lock, portMAX_DELAY);
    snprintf(wifi_snapshot, sizeof(wifi_snapshot),
        "{\"up\":%s,\"ip\":\"%s\",\"rssi\":%d,\"channel\":%u,\"uptime_ms\":%lu,\"heap_free\":%u,\"heap_min\":%u,"
        "\"rx_packets\":%u,\"rx_bytes\":%u,\"rx_failed\":%u,\"lwip_free\":%u,\"lwip_min\":%u,"
        "\"pbuf_used\":%u,\"pbuf_max\":%u,\"pbuf_avail\":%u}",
        up ? "true" : "false", ip, up ? rssi.rssi_beacon : 0, atomic_load(&wifi_channel),
        (unsigned long)wifi_ms(), (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize(),
        atomic_load(&wifi_rx_packets), atomic_load(&wifi_rx_bytes), atomic_load(&wifi_rx_failed),
        mem_free, mem_min, pbuf_used, pbuf_max, pbuf_avail);
    snprintf(line, sizeof(line), "WIFI %s ip=%s rssi=%d channel=%u uptime_ms=%lu heap_free=%u heap_min=%u reason=%d\r\n",
        up ? "UP" : "DOWN", ip, up ? rssi.rssi_beacon : 0, atomic_load(&wifi_channel),
        (unsigned long)wifi_ms(), (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize(), atomic_load(&wifi_reason));
    xSemaphoreGive(wifi_snapshot_lock);
    if (report) {
        cc35_console_write(line);
        TaskStatus_t status;
        vTaskGetInfo(NULL, &status, pdTRUE, eInvalid);
        snprintf(line, sizeof(line), "WIFI STACK wifi_free_min=%lu/8192 http_free_min=%lu/8192\r\n",
            (unsigned long)(status.usStackHighWaterMark * sizeof(StackType_t)), (unsigned long)web_stack_free());
        cc35_console_write(line);
        wifi_hif_stats_t h;
        wifi_hif_snapshot(&h);
        snprintf(line, sizeof(line), "WIFI HIF bounce_cpu=%d secure_calls=%lu reads=%lu writes=%lu errors=%lu max_us=%lu\r\n",
            CC35_WIFI_BOUNCE_CPU, (unsigned long)h.secure_calls, (unsigned long)h.hif_reads, (unsigned long)h.hif_writes,
            (unsigned long)h.hif_errors, (unsigned long)h.hif_max_us);
        cc35_console_write(line);
        snprintf(line, sizeof(line), "WIFI STATS rx_packets=%u rx_bytes=%u rx_failed=%u lwip_free=%u lwip_min=%u pbuf_used=%u pbuf_max=%u pbuf_avail=%u\r\n",
            atomic_load(&wifi_rx_packets), atomic_load(&wifi_rx_bytes), atomic_load(&wifi_rx_failed),
            mem_free, mem_min, pbuf_used, pbuf_max, pbuf_avail);
        cc35_console_write(line);
    }
}
size_t wifi_json(char *out, size_t capacity)
{
    xSemaphoreTake(wifi_snapshot_lock, portMAX_DELAY);
    int n = snprintf(out, capacity, "%s", wifi_snapshot[0] ? wifi_snapshot : "{\"up\":false}");
    xSemaphoreGive(wifi_snapshot_lock);
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}
static int wifi_stop(void)
{
    int result = wifi_started ? Wlan_Stop(0) : 0;
    if (!result) {
        wifi_started = wifi_role = 0;
        if (wifi_ready) { wifi_down(); }
    }
    return result;
}
static void wifi_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000))) {
            int result = 0;
            if (wifi_request == 1) {
                static const char security[] = {WLAN_SEC_TYPE_OPEN, WLAN_SEC_TYPE_WPA_WPA2, WLAN_SEC_TYPE_WPA3};
                result = wifi_stop();
                if (!result) { result = wifi_start(); }
                wifi_reason = 0;
                if (!result) {
                    result = Wlan_Connect((const signed char *)wifi_credentials.ssid, (int)wifi_credentials.ssid_len,
                        NULL, security[wifi_credentials.security], (const char *)wifi_credentials.password,
                        (char)wifi_credentials.password_len, 0);
                }
                wifi_join_zero(&wifi_credentials, sizeof(wifi_credentials));
                char address[16]; uint32_t start = wifi_ms();
                while (!result && !wifi_ip(address) && !wifi_reason && wifi_ms() - start < 45000) { cc35_delay_ms(20); }
                if (!result && !wifi_ip(address)) { result = wifi_reason ? wifi_reason : -103; }
                if (!result) {
                    WlanPowerSave_e mode = WLAN_STATION_ACTIVE_MODE;
                    result = Wlan_Set(WLAN_SET_POWER_SAVE, &mode);
                }
                if (result && wifi_role) { (void)Wlan_Disconnect(WLAN_ROLE_STA, NULL); }
            } else if (wifi_request == 3) { result = wifi_stop(); }
            if (result) {
                char line[64]; snprintf(line, sizeof(line), "WIFI FAIL reason=%d\r\n", result); cc35_console_write(line);
            } else if (wifi_request == 3) { cc35_console_write("WIFI LEFT\r\n"); }
            else { wifi_status(1); }
            xSemaphoreGive(wifi_done);
        }
        wifi_status(0);
    }
}
int wifi_init(void)
{
    wifi_hif_init();
    wifi_done = xSemaphoreCreateBinary(); wifi_tcpip_done = xSemaphoreCreateBinary();
    wifi_snapshot_lock = xSemaphoreCreateMutex();
    if (!wifi_done || !wifi_tcpip_done || !wifi_snapshot_lock) { return -1; }
    return xTaskCreate(wifi_task, "wifi", 2048, NULL, 1, &wifi_worker) == pdPASS ? 0 : -1;
}
int wifi_command(char *line)
{
    if (strncmp(line, "WIFI", 4)) { return 0; }
    if (!wifi_worker) { wifi_join_zero(line, strlen(line)); cc35_console_write("WIFI FAIL unavailable\r\n"); return 1; }
    if (!strncmp(line, "WIFI JOIN ", 10)) {
        if (!wifi_join_parse(line, &wifi_credentials)) { cc35_console_write("WIFI FAIL invalid join\r\n"); return 1; }
        wifi_request = 1;
    } else if (!strcmp(line, "WIFI STATUS") || !strcmp(line, "WIFI STATS")) { wifi_request = 2; }
    else if (!strcmp(line, "WIFI LEAVE")) { wifi_request = 3; }
    else { wifi_join_zero(line, strlen(line)); cc35_console_write("WIFI FAIL invalid command\r\n"); return 1; }
    xTaskNotifyGive(wifi_worker); xSemaphoreTake(wifi_done, portMAX_DELAY);
    return 1;
}
