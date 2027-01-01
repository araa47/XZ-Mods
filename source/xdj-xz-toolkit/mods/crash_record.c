/* SPDX-License-Identifier: MIT */
/* How did the player die? Appends one record per fatal signal (first eight per process) and one for exit() to
 * /dev/shm/xz-crash.log, then lets the stock handler (or the default action) run exactly as before.
 *
 * Stock rbp installs its own handlers for SIGBUS, SIGSEGV, SIGILL and SIGTRAP (exception_initialize): on its
 * registered thread it siglongjmps back to a recovery point, on any other thread it returns. SIGABRT (glibc's heap
 * checks) has no stock handler. Deaths of the Link file service left no kernel line and no log, so the record is
 * the evidence: signal, code, fault address, pc, lr, sp, r0-r12, 16 stack words, the thread id and its name.
 * The handler uses only async-signal-safe calls (open, write, read, close, syscall). It chains to whatever was
 * installed before it; xz_crash_record_service re-arms (normal-priority worker) when stock replaces it later.
 *
 * /dev/shm is gone with the next power cycle, and after a dead player there is no other way on. Seen on 2027-01-02: the
 * player ended 0.1 s after a LOAD and its record could not be had. So a fatal signal also writes the record and the end of
 * the mods' log to XZ_CRASH.TXT on the stick the mods came from (any writable one else), known beforehand from a look at
 * the mounts about every 5 s (xz_crash_record_tick). Nothing is written there on a normal exit.
 *
 * Stock puts its four handlers in with sigaction at the begin of every call of its database and takes them out at the end,
 * so a fault in there left no record at all: only the window "Device library is corrupted." and two decks that load for
 * ever. Those calls go through this library's sigaction below: with stock's handler (0x12af38) on_database is installed,
 * which writes the record ("DATABASE") and then calls stock's own, with the same outcome. */
#define _GNU_SOURCE
#include "crash_record.h"
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef CRASH_LOG
#define CRASH_LOG "/dev/shm/xz-crash.log"
#endif
#ifndef CRASH_MODS_LOG
#define CRASH_MODS_LOG "/dev/shm/xz-mods.log"
#define CRASH_MOUNTS "/proc/mounts"
#define CRASH_MEDIA "/media/usb"
#endif
#define KEEP_MOST (256 * 1024) /* XZ_CRASH.TXT is not added to beyond this */
/* Two places, so that a crash never reads one that is being written. */
static struct stick { char folder[128], file[160]; dev_t device; } sticks[2];
static int stick_now = -1;
static const int watched[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT, SIGFPE};
#define WATCHED (int)(sizeof watched / sizeof watched[0])
static struct sigaction previous[WATCHED];
static int records;
static volatile sig_atomic_t fatal_latch;

static uintptr_t context_pc(const void *context)
{
    if (!context) return 0;
    const ucontext_t *uc = (const ucontext_t *)context;
#if defined(__arm__)
    return (uintptr_t)uc->uc_mcontext.arm_pc;
#elif defined(__x86_64__) && defined(REG_RIP)
    return (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__i386__) && defined(REG_EIP)
    return (uintptr_t)uc->uc_mcontext.gregs[REG_EIP];
#elif defined(__aarch64__)
    return (uintptr_t)uc->uc_mcontext.pc;
#else
    (void)uc;
    return 0;
#endif
}

static int is_sync_fault(int sig, const siginfo_t *si)
{
    if (sig != SIGSEGV && sig != SIGBUS && sig != SIGILL && sig != SIGFPE && sig != SIGTRAP) return 0;
    return !si || si->si_code > 0;
}

static char *hex(char *p, uint32_t v)
{
    static const char d[] = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) *p++ = d[(v >> (i * 4)) & 15];
    return p;
}
static char *dec(char *p, long v)
{
    char t[24]; int n = 0;
    if (v < 0) { *p++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 23);
    while (n) *p++ = t[--n];
    return p;
}
static char *str(char *p, const char *s) { while (*s) *p++ = *s++; return p; }

static size_t last_record(char *to, size_t room);
static void write_record(const char *what, int sig, const siginfo_t *si, const ucontext_t *uc)
{
    char line[1024], *p = line;
    long tid = syscall(SYS_gettid);
    p = str(p, what); p = str(p, " sig="); p = dec(p, sig);
    p = str(p, " tid="); p = dec(p, tid); p = str(p, " pid="); p = dec(p, (long)getpid());
    char comm[32] = {0}, path[48], *q = path;
    q = str(q, "/proc/self/task/"); q = dec(q, tid); q = str(q, "/comm"); *q = 0;
    int c = open(path, O_RDONLY);
    if (c >= 0) { ssize_t n = read(c, comm, sizeof comm - 1); close(c); if (n > 0) comm[n - (comm[n - 1] == '\n')] = 0; }
    p = str(p, " thread="); p = str(p, comm[0] ? comm : "?");
    if (si) { p = str(p, " code="); p = dec(p, si->si_code); p = str(p, " addr="); p = hex(p, (uint32_t)(uintptr_t)si->si_addr); }
#if defined(__arm__)
    if (uc) {
        const mcontext_t *m = &uc->uc_mcontext;
        p = str(p, " pc="); p = hex(p, m->arm_pc); p = str(p, " lr="); p = hex(p, m->arm_lr);
        p = str(p, " sp="); p = hex(p, m->arm_sp); p = str(p, " fault="); p = hex(p, m->fault_address);
        const unsigned long r[13] = {m->arm_r0, m->arm_r1, m->arm_r2, m->arm_r3, m->arm_r4, m->arm_r5, m->arm_r6,
                                     m->arm_r7, m->arm_r8, m->arm_r9, m->arm_r10, m->arm_fp, m->arm_ip};
        p = str(p, " r=");
        for (int i = 0; i < 13; i++) { p = hex(p, (uint32_t)r[i]); *p++ = i < 12 ? ',' : ' '; }
        /* 16 words of the faulting stack, read through /proc/self/mem so a bad sp cannot fault again here */
        int mem = open("/proc/self/mem", O_RDONLY);
        uint32_t words[16];
        if (mem >= 0 && pread(mem, words, sizeof words, (off_t)m->arm_sp) == (ssize_t)sizeof words) {
            p = str(p, "stack=");
            for (int i = 0; i < 16; i++) { p = hex(p, words[i]); *p++ = i < 15 ? ',' : ' '; }
        }
        /* and every word of its next 2 KiB that may be a way back into the player's code */
        p = str(p, "calls=");
        for (unsigned k = 0, found = 0; mem >= 0 && k < 32 && found < 28; k++) {
            if (pread(mem, words, sizeof words, (off_t)(m->arm_sp + k * sizeof words)) != (ssize_t)sizeof words) break;
            for (int i = 0; i < 16 && found < 28; i++) if (words[i] >= 0xe8c8u && words[i] < 0x3d5000u && !(words[i] & 3u)) { p = hex(p, words[i]); *p++ = ','; found++; }
        }
        if (mem >= 0) close(mem);
    }
#else
    (void)uc;
#endif
    *p++ = '\n';
    int fd = open(CRASH_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { ssize_t w = write(fd, line, (size_t)(p - line)); (void)w; close(fd); }
}

/* The last bytes of a file. */
static size_t tail_of(const char *path, char *to, size_t room)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    off_t end = lseek(fd, 0, SEEK_END);
    ssize_t n = end > 0 ? pread(fd, to, room, end > (off_t)room ? end - (off_t)room : 0) : 0;
    close(fd);
    return n > 0 ? (size_t)n : 0;
}
static size_t last_record(char *to, size_t room) { return tail_of(CRASH_LOG, to, room); }
static int keep(const char *bytes, size_t n, const char *more, size_t m)
{
    const int now = __atomic_load_n(&stick_now, __ATOMIC_ACQUIRE);
    struct stat there;
    if (now < 0 || stat(sticks[now].folder, &there) || there.st_dev != sticks[now].device) return -1; /* gone: its folder is no stick's now */
    int fd = open(sticks[now].file, O_WRONLY | O_CREAT | O_APPEND, 0644), done = -1;
    if (fd < 0) return -1;
    if (lseek(fd, 0, SEEK_END) < KEEP_MOST && write(fd, bytes, n) == (ssize_t)n && (!m || write(fd, more, m) == (ssize_t)m)) done = fdatasync(fd);
    close(fd);
    return done;
}
static void keep_all(void)
{
    static char record[2048], log[12288]; /* not on a stack that may be what failed */
    static int once;
    if (__atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL)) return;
    keep(record, last_record(record, sizeof record), log, tail_of(CRASH_MODS_LOG, log, sizeof log));
}
static void find_stick(void)
{
    struct stick best = {{0}, {0}, 0};
    int own = 0;
    char line[512], folder[128], options[160], try[160];
    FILE *mounts = fopen(CRASH_MOUNTS, "re");
    if (!mounts) return;
    while (!own && fgets(line, sizeof line, mounts)) {
        struct stat at;
        char *end;
        /* device, folder, type, options */
        char *word = strtok_r(line, " ", &end), *where = word ? strtok_r(NULL, " ", &end) : NULL, *type = where ? strtok_r(NULL, " ", &end) : NULL,
             *how = type ? strtok_r(NULL, " ", &end) : NULL;
        if (!how || strncmp(where, CRASH_MEDIA, sizeof CRASH_MEDIA - 1) || strlen(where) >= sizeof folder || strlen(how) >= sizeof options) continue;
        strcpy(folder, where); strcpy(options, how);
        if (strncmp(options, "rw", 2) || (options[2] && options[2] != ',') || strchr(folder, '\\') || stat(folder, &at)) continue;
        snprintf(try, sizeof try, "%s/autoexec.bin", folder);
        own = !access(try, R_OK);
        if (!own && best.folder[0]) continue;
        strcpy(best.folder, folder); snprintf(best.file, sizeof best.file, "%s/XZ_CRASH.TXT", folder); best.device = at.st_dev;
    }
    fclose(mounts);
    const int now = __atomic_load_n(&stick_now, __ATOMIC_RELAXED);
    if (!best.folder[0]) { __atomic_store_n(&stick_now, -1, __ATOMIC_RELEASE); return; }
    if (now >= 0 && !strcmp(sticks[now].file, best.file) && sticks[now].device == best.device) return;
    const int next = now == 0;
    sticks[next] = best;
    __atomic_store_n(&stick_now, next, __ATOMIC_RELEASE);
}
static int database_faults;
int xz_crash_record_tick(char *line, size_t room)
{
    static unsigned looks;
    static int told;
    if (looks++ % 5u == 0) find_stick();
    const int faults = __atomic_load_n(&database_faults, __ATOMIC_ACQUIRE);
    if (faults == told) return 0;
    told = faults;
    static char record[1024];
    size_t n = last_record(record, sizeof record);
    const int kept = keep(record, n, NULL, 0);
    snprintf(line, room, "DATABASE FAULT %d: stock's database failed in the middle of a call; the record is in %s%s", faults, CRASH_LOG, kept ? "" : " and in XZ_CRASH.TXT on the stick");
    return 1;
}

static void on_signal(int sig, siginfo_t *si, void *context)
{
    int index = -1;
    for (int i = 0; i < WATCHED; i++) if (watched[i] == sig) index = i;
    if (__atomic_add_fetch(&records, 1, __ATOMIC_RELAXED) <= 8) write_record("CRASH", sig, si, context);
    if (index < 0) return;
    uintptr_t pc_before = context_pc(context);
    int sync_fault = is_sync_fault(sig, si);
    const struct sigaction *was = &previous[index];
    if (was->sa_flags & SA_SIGINFO) {
        if (was->sa_sigaction && was->sa_sigaction != on_signal) {
            was->sa_sigaction(sig, si, context);
            /* Stock rbp's exception handler siglongjmps on its registered thread, but returns on every other
             * thread with arm_pc unchanged; returning here would re-execute the faulting instruction forever. */
            if (sig != SIGABRT && (!sync_fault || (pc_before && context_pc(context) != pc_before))) return;
        }
    } else if (was->sa_handler != SIG_DFL && was->sa_handler != SIG_IGN) {
        was->sa_handler(sig);
        if (!sync_fault && sig != SIGABRT) return;
    } else if (was->sa_handler == SIG_IGN) {
        if (!sync_fault && sig != SIGABRT) return;
    }
    /* Default action: latch against 1 Hz re-arming, put SIG_DFL back, and let the fault end the process. */
    __atomic_store_n(&fatal_latch, 1, __ATOMIC_RELEASE);
    struct sigaction def; memset(&def, 0, sizeof def); def.sa_handler = SIG_DFL; sigemptyset(&def.sa_mask);
    sigaction(sig, &def, NULL);
    keep_all();
    if (sig == SIGABRT || sig == SIGTRAP || sig == SIGFPE || (si && si->si_code <= 0)) raise(sig);
}

/* A fault inside a call of stock's database. Stock's handler leaves the call when the fault is its task's, and returns
 * when it is another thread's: the instruction is then run again, and fails again. That is stock's own behaviour and
 * stays; the record is written at most 8 times in all. */
static void (*stock_handler)(int);
static void on_database(int sig, siginfo_t *si, void *context)
{
    if (__atomic_add_fetch(&records, 1, __ATOMIC_RELAXED) <= 8) {
        write_record("DATABASE", sig, si, context);
        __atomic_add_fetch(&database_faults, 1, __ATOMIC_RELEASE);
    }
    stock_handler(sig);
}
/* What the library's sigaction installs in the place of `asked`: 1 and `mine` for stock's database handler, else 0. */
int xz_crash_record_replace(const struct sigaction *asked, uintptr_t stock, struct sigaction *mine)
{
    if (!asked || asked->sa_flags & SA_SIGINFO || (uintptr_t)asked->sa_handler != stock) return 0;
    *mine = *asked;
    stock_handler = asked->sa_handler;
    mine->sa_sigaction = on_database;
    mine->sa_flags |= SA_SIGINFO;
    return 1;
}
#if defined(__arm__) && defined(__linux__) && !defined(CRASH_RECORD_TEST)
extern int __sigaction(int, const struct sigaction *, struct sigaction *);
__attribute__((visibility("default"))) int sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
    struct sigaction mine;
    return __sigaction(sig, xz_crash_record_replace(act, 0x12af38u, &mine) ? &mine : act, old);
}
#endif

static void on_exit_record(void) { write_record("EXIT", 0, NULL, NULL); }

void xz_crash_record_service(void)
{
    if (__atomic_load_n(&fatal_latch, __ATOMIC_ACQUIRE)) return;
    for (int i = 0; i < WATCHED; i++) {
        struct sigaction now;
        if (sigaction(watched[i], NULL, &now)) continue;
        if ((now.sa_flags & SA_SIGINFO) && now.sa_sigaction == on_signal) continue;
        struct sigaction mine; memset(&mine, 0, sizeof mine);
        mine.sa_sigaction = on_signal; mine.sa_flags = SA_SIGINFO | SA_NODEFER; sigemptyset(&mine.sa_mask);
        previous[i] = now; /* stock's (or the default) runs after the record */
        sigaction(watched[i], &mine, NULL);
    }
}

void xz_crash_record_start(void)
{
    xz_crash_record_service();
    atexit(on_exit_record);
}
