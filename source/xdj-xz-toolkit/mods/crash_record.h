/* SPDX-License-Identifier: MIT */
#ifndef XZ_CRASH_RECORD_H
#define XZ_CRASH_RECORD_H
/* Record how the player dies (crash_record.c): fatal signals with fault address, registers and the faulting
 * thread's name, and exit(), appended to /dev/shm/xz-crash.log; then the stock handler or default runs as before. */
void xz_crash_record_start(void);   /* runtime constructor */
/* About once a second from one normal-priority thread: looks for the stick a crash is written to as well (XZ_CRASH.TXT),
 * and says 1 with a line for the log when a call of stock's database has failed since. */
#include <stddef.h>
int xz_crash_record_tick(char *line, size_t room) __attribute__((weak));
void xz_crash_record_service(void); /* normal-priority worker, about once a second: re-arm after stock installs its own */
#endif
