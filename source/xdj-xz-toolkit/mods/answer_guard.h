/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
/* A database answer that gets lost must not stop DECK 1 and 2 from loading for good (answer_guard.c). */
int xz_answer_guard_start(void); /* runtime constructor: 1 when the waits are watched, 0 when this is not the firmware it knows */
int xz_answer_guard_tick(char *line, size_t room) __attribute__((weak)); /* about once a second: ends a wait that is too long; 1 and a line for the log */
