/* Execute the production HTTP socket/stream adapter with a fake byte stream.
 * No socket, FreeRTOS thread, LVGL or hardware is opened by this test. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#include "../platform/cc35xx/web.c"
static uint8_t test_input[4096], test_psram[128];
static size_t test_size, test_offset, test_segment;
static char test_output[65536];
static size_t test_sent;
static unsigned test_begins, test_finishes, test_cancels, test_plays, test_stops;
static int test_valid, test_busy, test_send_blocked;
static uint32_t test_clock, test_us;
uint32_t xTaskGetTickCount(void) { return test_clock++; }
void sys_stats_http(uint32_t bytes) { (void)bytes; }
uint32_t sys_stats_now_us(void) { test_us += 125; return test_us; }
void cc35_delay_ms(uint32_t ms) { test_clock += ms; }
void cc35_console_write(const char *text) { (void)text; }
void vTaskDelete(void *task) { (void)task; }
void vTaskGetInfo(TaskHandle_t task,TaskStatus_t *status,int scan,int state)
{ (void)task;(void)scan;(void)state;status->usStackHighWaterMark=1024; }
int xTaskCreate(void (*entry)(void *), const char *name, unsigned words, void *arg, unsigned priority, TaskHandle_t *handle)
{ (void)entry; (void)name; (void)words; (void)arg; (void)priority; *handle = (void *)1; return pdPASS; }
int lwip_socket(int af,int type,int protocol) { (void)af;(void)type;(void)protocol;return 1; }
int lwip_bind(int socket,const struct sockaddr *addr,size_t size) { (void)socket;(void)addr;(void)size;return 0; }
int lwip_listen(int socket,int backlog) { (void)socket;(void)backlog;return 0; }
int lwip_accept(int socket,void *addr,void *size) { (void)socket;(void)addr;(void)size;return -1; }
int lwip_setsockopt(int socket,int level,int option,const void *value,size_t size)
{ (void)socket;(void)level;(void)option;(void)value;(void)size;return 0; }
int lwip_close(int socket) { (void)socket;return 0; }
int lwip_recv(int socket,void *data,size_t size,int flags)
{
    (void)socket;(void)flags;
    if (size > test_segment) { size = test_segment; }
    if (size > test_size - test_offset) { size = test_size - test_offset; }
    memcpy(data,test_input+test_offset,size);test_offset+=size;return (int)size;
}
int lwip_send(int socket,const void *data,size_t size,int flags)
{
    (void)socket;(void)flags;
    if (test_send_blocked) { errno = EWOULDBLOCK; return -1; }
    if (size > 7) { size = 7; }
    CHECK(test_sent+size < sizeof(test_output));
    memcpy(test_output+test_sent,data,size);test_sent+=size;test_output[test_sent]=0;return (int)size;
}
size_t wifi_json(char *out,size_t capacity) { return (size_t)snprintf(out,capacity,"{\"up\":true}"); }
size_t asset_service_json(char *out,size_t capacity)
{ return (size_t)snprintf(out,capacity,"{\"source\":\"flash\",\"psram_valid\":false,\"entries\":[]}"); }
int asset_service_upload_pending(void) { return test_busy; }
int asset_service_save(const char **reason)
{ *reason = test_busy ? "upload/reset busy" : test_valid ? NULL : "no valid retained PSRAM pack"; return *reason ? 409 : 202; }
void *asset_service_begin(void) { ++test_begins;test_valid=0;memset(test_psram,0xa5,sizeof(test_psram));return test_psram+1; }
void asset_service_finish(asset_service_upload_t *upload, int cancel)
{
    ++test_finishes; test_cancels+=(unsigned)cancel;
    CHECK(test_psram[0] == 0xa5 && test_psram[127] == 0xa5);
    CHECK(upload->cursor.data == test_psram + 1);
    asset_pack_t pack = {0};
    upload->result = cancel ? ASSET_ERR_BOUNDS : asset_http_finish(&upload->cursor, &pack);
    upload->entries = pack.count;
    upload->finish_us = 3004;
    test_valid = !upload->result;
}
static int test_playing;
int asset_service_stop(void) { ++test_stops; return test_playing; }
int asset_service_play(const char *id,uint32_t loops)
{ ++test_plays;CHECK(loops==2);return test_busy ? 409 : !strcmp(id,"demo") ? 202 : 404; }
static void run(const char *header,const uint8_t *body,size_t bytes,size_t segment)
{
    test_size=strlen(header);memcpy(test_input,header,test_size);memcpy(test_input+test_size,body,bytes);test_size+=bytes;
    test_offset=test_sent=0;test_output[0]=0;test_segment=segment;test_clock=0;
    test_us = UINT32_MAX - 200; /* Wrap between the first two RTC reads. */
    test_begins=test_finishes=test_cancels=test_plays=test_stops=0;
    web_client(1);
}
int main(void)
{
    uint8_t pack[126]={0};memcpy(pack,"SPASSET1",8);
    const uint32_t header[]={1,126,1,80,32,0};memcpy(pack+8,header,sizeof(header));memcpy(pack+32,"fixture",7);
    const uint32_t fields[]={3,1,1,1,30,1,2,0,112,14,0,1};memcpy(pack+64,fields,sizeof(fields));
    const uint32_t block[]={2,2,12};memcpy(pack+112,block,sizeof(block));pack[125]=0xf8;
    asset_write_u32(pack+104,asset_crc32(pack+112,14));asset_write_u32(pack+28,asset_crc32(pack,sizeof(pack)));
    for(size_t segment=1;segment<200;++segment) {
        run("POST /pack HTTP/1.1\r\nContent-Length: 126\r\n\r\n",pack,126,segment);
        CHECK(strstr(test_output,"200 OK") && strstr(test_output,"\"ok\":true") && test_valid);
        CHECK(test_begins==1 && test_finishes==1 && !test_cancels);
        CHECK(strstr(test_output, "\"entries\":1,") && strstr(test_output, "\"finish_ms\":3.004,"));
        if (segment == 1) { CHECK(strstr(test_output, "\"crc_ms\":15.750}")); }
        if (segment > test_size) { CHECK(strstr(test_output, "\"crc_ms\":0.125}")); }
    }
    run("POST /pack HTTP/1.1\r\nContent-Length: 126\r\n\r\n",pack,125,3);
    CHECK(strstr(test_output,"400 Error") && test_cancels==1 && !test_valid);
    CHECK(strstr(test_output, "\"finish_ms\":3.004,\"crc_ms\":"));
    pack[125]^=1;
    run("POST /pack HTTP/1.1\r\nContent-Length: 126\r\n\r\n",pack,126,25);
    CHECK(strstr(test_output,"422 Error") && !test_cancels && !test_valid);
    CHECK(strstr(test_output, "\"reason\":\"crc\",\"finish_ms\":3.004,\"crc_ms\":"));
    run("POST /pack HTTP/1.1\r\nContent-Length: 9000000\r\n\r\n",pack,0,1);
    CHECK(strstr(test_output,"413 Error") && !test_begins);
    run("POST /pack HTTP/1.1\r\n\r\n",pack,0,1);CHECK(strstr(test_output,"411 Error") && !test_begins);
    run("GET /status HTTP/1.1\r\n\r\n",pack,0,1);
    CHECK(strstr(test_output,"{\"wifi\":{\"up\":true},\"pack\":{") && strstr(test_output,"\"last_upload\":{") && !test_begins);
    CHECK(strstr(test_output, "\"finish_ms\":3.004,\"crc_ms\":"));
    run("POST /play?id=demo&loops=2 HTTP/1.1\r\nContent-Length: 0\r\n\r\n",pack,0,1);
    CHECK(strstr(test_output,"202 Accepted") && test_plays==1);
    test_busy=1;
    run("POST /play?id=demo&loops=2 HTTP/1.1\r\n\r\n",pack,0,1);CHECK(strstr(test_output,"409 Error"));test_busy=0;
    test_playing=1;
    run("POST /asset/stop HTTP/1.1\r\nContent-Length: 0\r\n\r\n",pack,0,1);
    CHECK(strstr(test_output,"200 OK") && strstr(test_output,"{\"ok\":true,\"playing\":1}") && test_stops==1 && !test_plays);
    test_playing=0;
    run("POST /asset/stop HTTP/1.1\r\n\r\n",pack,0,3);
    CHECK(strstr(test_output,"{\"ok\":true,\"playing\":0}") && test_stops==1);
    /* A stop must work during an upload handoff too: it never waits on the player. */
    test_busy=1;
    run("POST /asset/stop HTTP/1.1\r\n\r\n",pack,0,1);CHECK(strstr(test_output,"200 OK") && test_stops==1);
    test_busy=0;
    test_valid=1;
    run("POST /save HTTP/1.1\r\nContent-Length: 0\r\n\r\n",pack,0,1);
    CHECK(strstr(test_output,"202 Accepted") && strstr(test_output,"\"reset\":true"));
    test_valid=0;
    run("POST /save HTTP/1.1\r\n\r\n",pack,0,1);
    CHECK(strstr(test_output,"409 Error") && strstr(test_output,"no valid retained"));
    test_send_blocked=1;
    run("GET /status HTTP/1.1\r\n\r\n",pack,0,1);CHECK(test_clock>=5000 && test_clock<11000);
    puts("production HTTP adapter PASS: split stream/short writes, upload handoff, CRC, abort, status/play, stalled send");
    return 0;
}
