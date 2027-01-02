/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
/* A network client that hangs up in the middle of an answer must not end the player (pipe_guard.c). */
int xz_pipe_guard_start(void);    /* runtime constructor: 1 when the default, which ends the player, was in place */
void xz_pipe_guard_service(void) __attribute__((weak)); /* about once a second: again, should something have put the default back */
int xz_pipe_guard_tick(char *line, size_t room) __attribute__((weak)); /* about once a second: 1 and a line for the log after each new case */
