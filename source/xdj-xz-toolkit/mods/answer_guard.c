/* SPDX-License-Identifier: MIT */
/* A database answer that gets lost must not stop DECK 1 and 2 from loading for good.
 *
 * In firmware 1.26 one task, DB_Client, asks the database for the file of every track that DECK 1 and 2 load, and for the
 * waveforms on the screen. It waits for each answer in RecvFromCommTask (0x209cb8): looks of 50 ms, and after 12.5 s
 * (-50, no answer) it begins again at 0x209d1c, without an end. An answer can be lost: SndDataToClient (0x209884) needs a
 * block from the asking task's pool and returns without a word when there is none (0x2098c4). From then on both decks
 * stay in load state 7/14 and only a restart of the player helps, though the database itself goes on answering others.
 *
 * Here a wait of more than 30 s is ended the way stock ends one when another player disappears: the task's abort word
 * (0x209d44) makes the wait return -100 at its next look, and the next question clears it (0x20a594). The number of the
 * question goes into stock's ring of cancelled ones (SetCanceledReqTable 0x20ccb8) first, so that an answer that comes
 * after all is dropped (0x20ab58) and not taken for the next one's. A lookup that failed is still reported to the load
 * (0x21d7bc), which puts the deck back to the track it had.
 *
 * 30 s: a real answer was seen to take 14.5 s with four decks asked to load at once again and again. Waits for a computer
 * with rekordbox (players 17 and 18) are left alone. */
#define _GNU_SOURCE
#include "answer_guard.h"
#include <stdint.h>
#include <stdio.h>
#include "clock_compat.h"

extern int xz_hook_arm(uint32_t address, const unsigned char expected[8], void *replacement, void **original);
#ifndef WAIT_MS
#define WAIT_MS 30000u
#endif
#define TASKS 48u /* vget_tsk_param 0x13f590 knows as many */
typedef int (*recv_fn)(void *message, uint32_t task, uint32_t player);
typedef int (*send_fn)(void *remote, uint32_t *question);
typedef int (*deliver_fn)(uint32_t kind, uint32_t arg, void *answer, uint32_t task);
static recv_fn stock_recv;
static send_fn stock_send;
static deliver_fn stock_deliver;
static void (*cancelled)(uint32_t number) = (void (*)(uint32_t))(uintptr_t)0x20ccb8u;
static uint8_t *const volatile *shared = (uint8_t *const volatile *)(uintptr_t)0x1b86150u;
static uint32_t (*task_index)(void) = (uint32_t (*)(void))(uintptr_t)0x13f590u; /* vget_tsk_param: the calling task's place in the tables */
static uint32_t asked[TASKS]; /* the number of each task's last question; only that task touches it */
static struct { uint32_t began, player, ended; } waits[TASKS];
static uint32_t ended, dropped, last_task, last_player, last_error;

static uint32_t now_ms(void)
{
    struct timespec t = {0, 0};
    xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static int on_send(void *remote, uint32_t *question)
{
    const uint32_t task = task_index();
    if (task < TASKS) asked[task] = question[0]; /* before the call: the question is freed by whoever answers it */
    return stock_send(remote, question);
}
static int on_recv(void *message, uint32_t task, uint32_t player)
{
    if (task >= TASKS) return stock_recv(message, task, player);
    waits[task].player = player;
    __atomic_store_n(&waits[task].ended, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&waits[task].began, now_ms() | 1u, __ATOMIC_RELEASE); /* never 0; may be 1 ms ahead of the clock */
    const int rc = stock_recv(message, task, player);
    __atomic_store_n(&waits[task].began, 0, __ATOMIC_RELEASE);
    if (rc && __atomic_load_n(&waits[task].ended, __ATOMIC_ACQUIRE)) cancelled(asked[task]); /* in the asking task, before its next question */
    return rc;
}
static int on_deliver(uint32_t kind, uint32_t arg, void *answer, uint32_t task)
{
    const int rc = stock_deliver(kind, arg, answer, task);
    if (kind != 4 && rc) {
        last_error = (uint32_t)rc;
        __atomic_add_fetch(&dropped, 1, __ATOMIC_RELEASE);
    }
    return rc;
}
int xz_answer_guard_tick(char *line, size_t room)
{
    static uint32_t told_ended, told_dropped;
    uint8_t *const base = stock_recv ? *shared : NULL;
    for (uint32_t task = 0; base && task < TASKS; task++) {
        const uint32_t began = __atomic_load_n(&waits[task].began, __ATOMIC_ACQUIRE);
        if (!began || (int32_t)(now_ms() - began) < (int32_t)WAIT_MS || waits[task].player == 17 || waits[task].player == 18) continue;
        if (__atomic_exchange_n(&waits[task].ended, 1, __ATOMIC_ACQ_REL)) continue;
        if (__atomic_load_n(&waits[task].began, __ATOMIC_ACQUIRE) != began) { __atomic_store_n(&waits[task].ended, 0, __ATOMIC_RELEASE); continue; } /* it came after all */
        __atomic_store_n((uint32_t *)(void *)(base + (task + 2u) * 4u), 1, __ATOMIC_RELEASE);
        last_task = task; last_player = waits[task].player; ended++;
    }
    const uint32_t lost = __atomic_load_n(&dropped, __ATOMIC_ACQUIRE);
    if (ended != told_ended) {
        told_ended = ended;
        snprintf(line, room, "DATABASE ANSWER LOST %u: task %u waited %u s for player %u; the wait is ended, without this DECK 1 and 2 could not load again", ended, last_task, WAIT_MS / 1000u, last_player);
        return 1;
    }
    if (lost != told_dropped) {
        told_dropped = lost;
        snprintf(line, room, "DATABASE ANSWER DROPPED %u: the player had no room to deliver it (%d)", lost, (int)last_error);
        return 1;
    }
    return 0;
}
int xz_answer_guard_start(void)
{
    static const unsigned char send_is[8] = {0xf8, 0x40, 0x2d, 0xe9, 0x01, 0x40, 0xa0, 0xe1}, recv_is[8] = {0xf0, 0x4f, 0x2d, 0xe9, 0x1c, 0xd0, 0x4d, 0xe2}, deliver_is[8] = {0xf0, 0x40, 0x2d, 0xe9, 0x04, 0x00, 0x50, 0xe3};
    if (*(const volatile uint32_t *)(uintptr_t)0x20ccb8u != 0xe59f3038u || *(const volatile uint32_t *)(uintptr_t)0x209d44u != 0xe7931108u) return 0;
    if (xz_hook_arm(0x20a550u, send_is, (void *)on_send, (void **)&stock_send)) return 0;
    (void)xz_hook_arm(0x209884u, deliver_is, (void *)on_deliver, (void **)&stock_deliver); /* only counts */
    return !xz_hook_arm(0x209cb8u, recv_is, (void *)on_recv, (void **)&stock_recv);
}
