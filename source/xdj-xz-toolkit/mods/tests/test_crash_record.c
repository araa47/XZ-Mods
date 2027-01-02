/* SPDX-License-Identifier: MIT */
/* crash_record.c: what a crash leaves on the stick, and faults inside stock's database. Run by verify_crash_record.py in a folder of its own. */
#define _GNU_SOURCE
#define CRASH_RECORD_TEST
#define CRASH_LOG "shm-crash.log"
#define CRASH_MODS_LOG "shm-mods.log"
#define CRASH_MOUNTS "mounts"
#define CRASH_MEDIA "media/usb"
#include "../crash_record.c"
#include <assert.h>
#include <setjmp.h>
#include <sys/wait.h>
static char text[20000];
static const char *read_all(const char *path) { size_t n = tail_of(path, text, sizeof text - 1); text[n] = 0; return text; }
static void put(const char *path, const char *what) { FILE *f = fopen(path, "w"); assert(f); fputs(what, f); fclose(f); }
static void clean(void) { unlink("shm-crash.log"); unlink("media/usb1/sda1/XZ_CRASH.TXT"); unlink("media/usb2/sdb1/XZ_CRASH.TXT"); }
static int status_of(void (*child)(void)) { pid_t p = fork(); int s; assert(p >= 0); if (!p) { alarm(10); child(); _exit(0); } /* a broken copy faults for ever: nothing may be left running */ assert(waitpid(p, &s, 0) == p); return s; }
static char said[240];
static void fault(void) { *(volatile int *)(uintptr_t)16 = 1; }
static void dies(void) { signal(SIGSEGV, SIG_DFL); xz_crash_record_start(); xz_crash_record_tick(said, sizeof said); fault(); }
static void exits(void) { xz_crash_record_start(); xz_crash_record_tick(said, sizeof said); exit(0); }
static void stick_goes(void) { xz_crash_record_start(); xz_crash_record_tick(said, sizeof said); sticks[stick_now].device ^= 1; fault(); }
static sigjmp_buf back;
static int stock_calls, returns;
static void stock(int sig) { (void)sig; stock_calls++; if (!returns) siglongjmp(back, 1); if (stock_calls == 20) _exit(7); }
static int other(int sig, const struct sigaction *act, struct sigaction *old) /* what the library's sigaction does on the unit */
{
    struct sigaction mine;
    return sigaction(sig, xz_crash_record_replace(act, (uintptr_t)stock, &mine) ? &mine : act, old);
}
static void begin(struct sigaction *old) { struct sigaction s; memset(&s, 0, sizeof s); s.sa_handler = stock; assert(!other(SIGSEGV, &s, old)); }
static void database(void)
{
    struct sigaction old, now;
    xz_crash_record_start();
    assert(!xz_crash_record_tick(said, sizeof said));
    for (int i = 0; i < 10; i++) {
        begin(&old);
        assert((old.sa_flags & SA_SIGINFO) && old.sa_sigaction == on_signal);
        if (!sigsetjmp(back, 1)) { fault(); assert(0); }
        assert(!other(SIGSEGV, &old, NULL) && !sigaction(SIGSEGV, NULL, &now) && now.sa_sigaction == on_signal);
    }
    assert(stock_calls == 10 && xz_crash_record_tick(said, sizeof said) && strstr(said, "DATABASE FAULT 8:") && strstr(said, "XZ_CRASH.TXT"));
    assert(!xz_crash_record_tick(said, sizeof said));
    struct sigaction ours; memset(&ours, 0, sizeof ours); ours.sa_handler = SIG_IGN; /* any other handler goes in as it is */
    struct sigaction mine; assert(!xz_crash_record_replace(&ours, (uintptr_t)stock, &mine) && !xz_crash_record_replace(NULL, (uintptr_t)stock, &mine));
}
static void another_thread(void) { struct sigaction old; xz_crash_record_start(); begin(&old); returns = 1; fault(); } /* stock's returns: again and again, as on stock */
int main(void)
{
    put("media/usb2/sdb1/autoexec.bin", "x"); put("shm-mods.log", "a line of the mods\nthe last line\n");
    put("mounts", "rootfs / rootfs rw 0 0\n/dev/sda1 media/usb1/sda1 vfat rw,noatime 0 0\n/dev/sdb1 media/usb2/sdb1 vfat rw,noatime 0 0\n");
    int s = status_of(dies);
    assert(WIFSIGNALED(s) && WTERMSIG(s) == SIGSEGV && access("media/usb1/sda1/XZ_CRASH.TXT", F_OK));
    assert(strstr(read_all("media/usb2/sdb1/XZ_CRASH.TXT"), "CRASH sig=11") && strstr(text, "the last line\n"));
    assert(strstr(read_all("shm-crash.log"), "CRASH sig=11"));
    clean(); /* the stick of the mods does not take writes: the other one */
    put("mounts", "/dev/sdb1 media/usb2/sdb1 vfat ro,noatime 0 0\n/dev/sda1 media/usb1/sda1 vfat rw 0 0\n");
    assert(WIFSIGNALED(status_of(dies)) && access("media/usb2/sdb1/XZ_CRASH.TXT", F_OK) && strstr(read_all("media/usb1/sda1/XZ_CRASH.TXT"), "CRASH"));
    clean(); /* gone at the crash: nothing is written into its empty folder */
    assert(WIFSIGNALED(status_of(stick_goes)) && access("media/usb1/sda1/XZ_CRASH.TXT", F_OK) && strstr(read_all("shm-crash.log"), "CRASH"));
    clean(); /* no stick */
    put("mounts", "/dev/root / cramfs ro 0 0\n");
    assert(WIFSIGNALED(status_of(dies)) && strstr(read_all("shm-crash.log"), "CRASH"));
    clean(); /* a normal exit leaves nothing on the stick */
    put("mounts", "/dev/sda1 media/usb1/sda1 vfat rw 0 0\n");
    assert(!status_of(exits) && access("media/usb1/sda1/XZ_CRASH.TXT", F_OK) && strstr(read_all("shm-crash.log"), "EXIT"));
    clean();
    assert(!status_of(database));
    unsigned n = 0; for (const char *p = read_all("shm-crash.log"); (p = strstr(p, "DATABASE sig=11")); p++) n++;
    assert(n == 8 && strstr(read_all("media/usb1/sda1/XZ_CRASH.TXT"), "DATABASE sig=11"));
    clean();
    s = status_of(another_thread);
    assert(WIFEXITED(s) && WEXITSTATUS(s) == 7);
    clean(); /* a full file is left alone */
    { FILE *f = fopen("media/usb1/sda1/XZ_CRASH.TXT", "w"); assert(f); for (int i = 0; i < KEEP_MOST; i++) fputc('x', f); fclose(f); }
    assert(WIFSIGNALED(status_of(dies)));
    struct stat size; assert(!stat("media/usb1/sda1/XZ_CRASH.TXT", &size) && size.st_size == KEEP_MOST);
    puts("PASS crash record: kept on the stick with the end of the log, never on one that is gone or read-only, not at a normal exit; a fault in stock's database is recorded and ends as on stock");
    return 0;
}
