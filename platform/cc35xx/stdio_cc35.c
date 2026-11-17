/* Adapted from doom_cc35/stdio_cc35.c. SDK libc output must not bypass the
 * credential-safe Report sinks or pull the debugger CIO backend into a build. */
#include <errno.h>
#include <file.h>
#include <stddef.h>
#include "bringup.h"
int open(const char *path, unsigned flags, int mode)
{ (void)path; (void)flags; (void)mode; errno = ENOENT; return -1; }
int write(int fd, const char *data, unsigned count)
{ (void)fd; (void)data; return (int)count; }
int read(int fd, char *data, unsigned count)
{ (void)fd; (void)data; (void)count; errno = EBADF; return -1; }
int close(int fd) { return fd >= 0 && fd <= 2 ? 0 : -1; }
off_t lseek(int fd, off_t offset, int origin)
{ (void)fd; (void)offset; (void)origin; errno = EBADF; return -1; }
int unlink(const char *path) { (void)path; errno = ENOENT; return -1; }
int rename(const char *from, const char *to) { (void)from; (void)to; errno = ENOENT; return -1; }
char *getenv(const char *name) { (void)name; return NULL; }
void HOSTexit(void) { for (;;) { cc35_delay_ms(1000); } }
