#ifndef TEST_SOCKETS_H
#define TEST_SOCKETS_H
#include <stddef.h>
#include <stdint.h>
#define AF_INET 2
#define SOCK_STREAM 1
#define SOL_SOCKET 1
#define SO_RCVTIMEO 1
#define MSG_DONTWAIT 1
#define INADDR_ANY 0
#define PP_HTONS(x) (x)
#define PP_HTONL(x) (x)
struct sockaddr { unsigned unused; };
struct timeval { long tv_sec, tv_usec; };
struct sockaddr_in { int sin_family; uint16_t sin_port; struct { uint32_t s_addr; } sin_addr; };
int lwip_socket(int af, int type, int protocol);
int lwip_bind(int socket, const struct sockaddr *address, size_t size);
int lwip_listen(int socket, int backlog);
int lwip_accept(int socket, void *address, void *size);
int lwip_setsockopt(int socket, int level, int option, const void *value, size_t size);
int lwip_recv(int socket, void *data, size_t size, int flags);
int lwip_send(int socket, const void *data, size_t size, int flags);
int lwip_close(int socket);
#endif
