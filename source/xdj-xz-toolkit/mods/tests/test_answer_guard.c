/* SPDX-License-Identifier: MIT */
/* answer_guard.c against a stand-in for RecvFromCommTask that waits as firmware 1.26 does: for an answer or the abort word. */
#define WAIT_MS 300u
#include "../answer_guard.c"
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <string.h>
int xz_hook_arm(uint32_t a, const unsigned char g[8], void *r, void **o) { (void)a; (void)g; (void)r; (void)o; return -1; }
static uint32_t area[1024]; static uint8_t *base = (uint8_t *)area;
static uint32_t ring[8], rings, answer, me = 3;
static uint32_t index_of(void) { return me; }
static void to_ring(uint32_t number) { ring[rings++ & 7] = number; }
static int send_it(void *remote, uint32_t *question) { (void)remote; question[0] = 0xdead; area[me + 2] = 0; return 0; } /* freed by then; a new question clears the abort word */
static int wait_for(void *message, uint32_t task, uint32_t player)
{
    (void)message; (void)player;
    for (;;) {
        usleep(5000);
        if (__atomic_load_n(&area[task + 2], __ATOMIC_ACQUIRE)) return -100;
        if (__atomic_exchange_n(&answer, 0, __ATOMIC_ACQ_REL)) return 0;
    }
}
static int deliver_rc; static int deliver(uint32_t k, uint32_t a, void *b, uint32_t t) { (void)k; (void)a; (void)b; (void)t; return deliver_rc; }
static uint32_t player = 1; static int result; static uint32_t done;
static void *asker(void *number) { uint32_t q[2] = {(uint32_t)(uintptr_t)number, 0}; on_send(NULL, q); result = on_recv(NULL, me, player); __atomic_store_n(&done, 1, __ATOMIC_RELEASE); return NULL; }
/* One question; the answer comes after `after` ms, or never (0). Ticks as the service does, for at most `limit` ms. The lines told. */
static int ask(uint32_t number, unsigned after, unsigned limit, char *line, size_t room)
{
    pthread_t t; int told = 0; const uint32_t from = now_ms(); char one[240];
    done = 0; assert(!pthread_create(&t, NULL, asker, (void *)(uintptr_t)number));
    while (!__atomic_load_n(&done, __ATOMIC_ACQUIRE) && now_ms() - from < limit) {
        if (after && now_ms() - from >= after) { __atomic_store_n(&answer, 1, __ATOMIC_RELEASE); after = 0; }
        if (xz_answer_guard_tick(one, sizeof one)) { told++; snprintf(line, room, "%s", one); }
        usleep(10000);
    }
    if (!__atomic_load_n(&done, __ATOMIC_ACQUIRE)) { __atomic_store_n(&answer, 1, __ATOMIC_RELEASE); pthread_join(t, NULL); return -1; } /* still waiting: let it go, for the next case */
    pthread_join(t, NULL);
    return told;
}
int main(void)
{
    char line[240] = "";
    assert(!xz_answer_guard_tick(line, sizeof line)); /* not armed: nothing is read */
    stock_recv = wait_for; stock_send = send_it; stock_deliver = deliver; cancelled = to_ring; task_index = index_of; shared = (uint8_t *const volatile *)&base;
    assert(ask(70, 50, 2000, line, sizeof line) == 0 && result == 0 && !rings);                    /* an answer in time */
    assert(ask(71, 0, 2000, line, sizeof line) == 1 && result == -100);                             /* none: ended, told once */
    assert(rings == 1 && ring[0] == 71 && strstr(line, "LOST 1: task 3 ") && strstr(line, "player 1;"));
    assert(ask(72, 50, 2000, line, sizeof line) == 0 && result == 0 && rings == 1 && !area[5]);     /* the next question is as before */
    assert(ask(73, 0, 2000, line, sizeof line) == 1 && result == -100 && rings == 2 && ring[1] == 73 && strstr(line, "LOST 2:"));
    player = 17; assert(ask(74, 0, 900, line, sizeof line) == -1 && result == 0 && rings == 2);     /* a computer may take its time */
    player = 2; area[me + 2] = 0;
    uint32_t q[1] = {75}; on_send(NULL, q); area[me + 2] = 1; assert(on_recv(NULL, me, player) == -100 && rings == 2); area[me + 2] = 0; /* ended by stock itself: not ours to cancel */
    assert(!xz_answer_guard_tick(line, sizeof line));
    for (int i = 0; i < 20; i++) { /* a wait that began in this very millisecond, which its odd time may put 1 ms ahead */
        waits[me].ended = 0; waits[me].began = now_ms() + 1u; assert(!xz_answer_guard_tick(line, sizeof line) && !area[me + 2]); waits[me].began = 0; usleep(700);
    }
    deliver_rc = 0; on_deliver(1, 0, NULL, 3); assert(!xz_answer_guard_tick(line, sizeof line));
    deliver_rc = -50; on_deliver(4, 0, NULL, 3); assert(!xz_answer_guard_tick(line, sizeof line)); /* a lost connection: no answer in it */
    assert(on_deliver(1, 0, NULL, 3) == -50 && xz_answer_guard_tick(line, sizeof line) && strstr(line, "DROPPED 1:") && strstr(line, "(-50)") && !xz_answer_guard_tick(line, sizeof line));
    puts("PASS a lost database answer ends the wait, its late copy is cancelled, others are left alone");
    return 0;
}
