/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The kernel-work guard with real real-time threads on core 0 (verify_kernel_guard.py). */
#include GUARD_SOURCE
#include <assert.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
static char logged[40][240];
static volatile unsigned lines;
void xz_log(const char *message) { if (lines < 40) { snprintf(logged[lines], sizeof logged[0], "%s", message); lines++; } }
int xz_core_use_report(uint64_t a, uint64_t b, char *t, size_t n) { (void)a; (void)b; if (n) *t = 0; return 0; }
#define QUIET 12
static volatile int over, spin_ms, tid_of[QUIET + 2], took;
static volatile unsigned rounds;
static int prio(int tid) { struct sched_param p; return sched_getscheduler(tid) == SCHED_OTHER || sched_getparam(tid, &p) ? 0 : p.sched_priority; }
static void become(int tid, int priority) { assert(!sched_setscheduler(tid, SCHED_RR, &(struct sched_param){.sched_priority = priority})); }
static void *quiet(void *a) { int i = (int)(intptr_t)a; pin(1u); become(0, 10 + i); tid_of[i] = (int)syscall(SYS_gettid); while (!over) nap_us(20000); return NULL; }
/* A thread to which the player gives a priority while it is lowered. */
static void *own(void *a)
{
    (void)a; pin(2u); int me = (int)syscall(SYS_gettid); tid_of[QUIET + 1] = me;
    while (!over) { if (took == 1 && __atomic_load_n(&tid_of[0], __ATOMIC_ACQUIRE) && !prio(tid_of[0])) { become(tid_of[0], 33); took = 2; } }
    return NULL;
}
/* Set once the stand-ins for the kernel's threads run (below): what the first of them counts, and what it counted while
 * the hog kept the core. */
static volatile uint64_t *counted;
static volatile uint64_t during;
static void *hog(void *a)
{
    (void)a; pin(1u); become(0, 30); tid_of[QUIET] = (int)syscall(SYS_gettid);
    while (!over) {
        if (!spin_ms) { nap_us(5000); continue; }
        uint64_t was = counted ? counted[0] : 0;
        uint64_t end = now_us() + (uint64_t)spin_ms * 1000u; while (now_us() < end) {} spin_ms = 0;
        during = counted ? counted[0] - was : 0; rounds++;
    }
    return NULL;
}
static unsigned relieved(void) { return reliefs[0]; }
/* Stand-ins for the kernel's threads: processes of this test, named as the kernel names its own, that count while they run. */
static int helper(const char *name, unsigned core, int fifo, unsigned slot)
{
    int pid = fork();
    assert(pid >= 0);
    if (pid) return pid;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (slot == 5) { /* named like one of them, but the child of another process than their parent */
        int child = fork();
        if (child) { for (;;) nap_us(50000); }
        prctl(PR_SET_PDEATHSIG, SIGKILL);
    }
    prctl(PR_SET_NAME, name, 0, 0, 0); pin(1u << core);
    if (fifo) sched_setscheduler(0, SCHED_FIFO, &(struct sched_param){.sched_priority = fifo});
    for (;;) { if (fifo) nap_us(20000); else counted[slot]++; }
}
/* Another core watches: was one of the player's threads ever at normal priority? */
static volatile int watching, lowered_seen;
static void *watch(void *a)
{
    (void)a; pin(2u);
    while (!over) { if (watching) for (int i = 0; i <= QUIET; i++) if (tid_of[i] && sched_getscheduler(tid_of[i]) == SCHED_OTHER) lowered_seen = 1; }
    return NULL;
}
/* The kernel takes real-time threads off a core that they used for 0.95 s of a second: a pause before each. */
static void spin_now(int ms) { unsigned was = rounds; spin_ms = ms; while (rounds == was) nap_us(2000); }
static void spin(int ms) { nap_us(900000); spin_now(ms); }
int main(void)
{
    pthread_t t; over = 0;
    for (int i = 0; i < QUIET; i++) assert(!pthread_create(&t, NULL, quiet, (void *)(intptr_t)i));
    assert(!pthread_create(&t, NULL, hog, NULL)); assert(!pthread_create(&t, NULL, own, NULL));
    worker_parent = -1; /* first without any kernel thread to raise: the last resort */
    pin(4u); assert(!xz_kernel_guard_start()); nap_us(2600000);
    assert(rosters[roster_live & 1u].count >= QUIET + 1);
    /* As long as a long load, for this limit: nothing is lowered. */
    unsigned before = relieved();
    for (int k = 0; k < 4; k++) { spin(XZ_GUARD_STARVED_US / 1000 * 7 / 10); }
    assert(relieved() == before); puts("a load's length: no relief");
    /* A thread that was raised when the table was read, and is not any more. */
    become(tid_of[3], 42); nap_us(1300000); become(tid_of[3], 13);
    spin_now(XZ_GUARD_STARVED_US / 1000 * 3 / 2); assert(relieved() > before); nap_us(20000);
    for (int i = 0; i < QUIET; i++) if (prio(tid_of[i]) != 10 + i) { printf("thread %d has priority %d\n", i, prio(tid_of[i])); return 1; }
    assert(prio(tid_of[QUIET]) == 30); puts("relief: each thread has the priority it had");
    /* The table after a relief still holds them all, whenever it was read. */
    for (int k = 0; k < 6; k++) {
        unsigned was = relieved(); /* housekeeping is due each second: after half of these it runs as soon as the canary does */
        spin(XZ_GUARD_STARVED_US / 1000 * 3 / 2); assert(relieved() > was);
        unsigned n = rosters[roster_live & 1u].count; if (n < QUIET + 1) { printf("the table holds %u threads after a relief\n", n); return 1; }
    }
    puts("the table is never read while they are lowered");
    took = 1; spin(XZ_GUARD_STARVED_US / 1000 * 3 / 2); nap_us(20000);
    if (took != 2) { puts("SKIP: the window was missed"); } else if (prio(tid_of[0]) != 33) { printf("the player's own change was undone: %d\n", prio(tid_of[0])); return 1; } else puts("a priority given meanwhile stays");
    for (unsigned i = 0; i < lines; i++) if (strstr(logged[i], "relief ") && strstr(logged[i], " lowered")) { puts(logged[i]); break; }
    /* With the core's kernel threads known: they are raised, and no thread of the player is touched. */
    counted = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(counted != MAP_FAILED);
    int helpers[6] = {helper("events/0", 0, 0, 0), helper("events/1", 1, 0, 1), helper("migration/0", 0, 95, 2), helper("events/10", 0, 0, 3), helper("xz/0 x", 0, 0, 4),
                      helper("kblockd/0", 0, 0, 5)};
    assert(!pthread_create(&t, NULL, watch, NULL));
    worker_parent = (int)getpid(); workers_found_us = 0; nap_us(2600000);
    {
        const struct workers *w = &worker_tables[workers_live & 1u];
        if (w->count[0] != 1 || w->pid[0][0] != helpers[0] || w->count[1] != 1 || w->pid[1][0] != helpers[1] || w->count[2]) {
            printf("kernel threads found: %u %u %u\n", w->count[0], w->count[1], w->count[2]); goto failed; }
    }
    puts("the core's kernel threads are found by parent, name and priority");
    for (int k = 0; k < 3; k++) {
        unsigned was = relieved(), up = raised[0]; lines = 0;
        nap_us(900000); watching = 1; spin_now(XZ_GUARD_STARVED_US / 1000 * 3 / 2); nap_us(20000); watching = 0;
        if (relieved() == was || raised[0] == up) { puts("no relief by the kernel's threads"); goto failed; }
        if (lowered_seen) { puts("a thread of the player was lowered though the kernel's threads could be raised"); goto failed; }
        if (!during) { puts("the kernel's thread did not run while the core was kept"); goto failed; }
        if (sched_getscheduler(helpers[0]) != SCHED_OTHER || sched_getscheduler(helpers[1]) != SCHED_OTHER || sched_getscheduler(helpers[3]) != SCHED_OTHER ||
            sched_getscheduler(helpers[4]) != SCHED_OTHER || sched_getscheduler(canary_tid[0]) != SCHED_OTHER) { puts("a raised thread was not put back"); goto failed; }
        if (prio(guard_tid) != XZ_GUARD_PRIORITY || prio(helpers[2]) != 95) { printf("the guard has priority %d, the kernel's own real-time thread %d\n", prio(guard_tid), prio(helpers[2])); goto failed; }
        for (int i = 0; i < QUIET; i++) if (i && prio(tid_of[i]) != 10 + i) { printf("thread %d has priority %d\n", i, prio(tid_of[i])); goto failed; }
        int said = 0;
        for (unsigned i = 0; i < lines; i++) if (strstr(logged[i], "1 kernel threads of the core raised, no thread lowered")) said = 1;
        if (k == 0 && !said) { puts("the log does not say so"); goto failed; }
    }
    puts("relief: the core's kernel threads ran above the player's, which kept their priorities; all were put back");
    for (int i = 0; i < 6; i++) { kill(helpers[i], SIGKILL); waitpid(helpers[i], NULL, 0); }
    puts("PASS"); fflush(stdout); _exit(0);
failed:
    for (int i = 0; i < 6; i++) { kill(helpers[i], SIGKILL); waitpid(helpers[i], NULL, 0); }
    fflush(stdout); _exit(1);
}
