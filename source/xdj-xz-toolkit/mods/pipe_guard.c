/* SPDX-License-Identifier: MIT */
/* A network client that hangs up in the middle of an answer must not end the player.
 *
 * Firmware 1.26 answers rekordbox, other players and light shows from its database over TCP with writev and with send
 * without MSG_NOSIGNAL (edb_socket_write 0x38dc98, edb_socket_send 0x38dcd0). When the other side has closed by then, the
 * kernel sends SIGPIPE, and its default ends the whole program: music off, screen frozen, not even a crash record. Stock
 * never changes that by itself: the one place that does is libfuse's fuse_set_signal_handlers, called by fuse_start
 * (0x392718) while an iPod is mounted.
 *
 * With a handler here the write fails with EPIPE instead, which stock takes as it takes every other lost connection. It is
 * a handler and not SIG_IGN because programs that the player starts would inherit SIG_IGN, and because it can count. */
#define _GNU_SOURCE
#include "pipe_guard.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned hung_up;
static void on_pipe(int sig) { (void)sig; __atomic_add_fetch(&hung_up, 1, __ATOMIC_RELAXED); }

void xz_pipe_guard_service(void)
{
    struct sigaction now;
    if (sigaction(SIGPIPE, NULL, &now) || now.sa_flags & SA_SIGINFO || now.sa_handler != SIG_DFL) return; /* ours, or somebody's choice */
    memset(&now, 0, sizeof now);
    now.sa_handler = on_pipe;
    now.sa_flags = SA_RESTART;
    sigemptyset(&now.sa_mask);
    sigaction(SIGPIPE, &now, NULL);
}
int xz_pipe_guard_tick(char *line, size_t room)
{
    static unsigned told;
    const unsigned n = __atomic_load_n(&hung_up, __ATOMIC_RELAXED);
    if (n == told) return 0;
    told = n;
    snprintf(line, room, "NETWORK CLIENT GONE %u: a connection was closed in the middle of an answer; without this guard the player would have ended here", n);
    return 1;
}
int xz_pipe_guard_start(void)
{
    struct sigaction was;
    const int open = !sigaction(SIGPIPE, NULL, &was) && !(was.sa_flags & SA_SIGINFO) && was.sa_handler == SIG_DFL;
    xz_pipe_guard_service();
    return open;
}
