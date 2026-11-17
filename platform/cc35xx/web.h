#ifndef WEB_H
#define WEB_H
#include <stdint.h>
/* Start once after tcpip_init, from the station worker, outside the core lock. */
int web_init(void);
uint32_t web_stack_free(void);
#endif
