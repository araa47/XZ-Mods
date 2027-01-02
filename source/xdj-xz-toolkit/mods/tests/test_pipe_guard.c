/* SPDX-License-Identifier: MIT */
/* pipe_guard.c: a write to a connection whose other side is gone. Run by verify_pipe_guard.py. Built with XZ_STOCK_WRITE it is a library
 * for the real rbp: its constructor sends with the player's own edb_socket_write (0x38dc98) and edb_socket_send (0x38dcd0) and ends. */
#define _GNU_SOURCE
#include "../pipe_guard.c"
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#ifdef XZ_STOCK_WRITE
static ssize_t send_piece(int fd, int by_send)
{
    static char bytes[64]; struct iovec v = {bytes, sizeof bytes}; uint32_t stream[8] = {0}; stream[4] = (uint32_t)fd;
    return by_send ? ((ssize_t (*)(int, const void *, size_t, int))(uintptr_t)0x38dcd0u)(fd, bytes, sizeof bytes, 0)
                   : ((ssize_t (*)(void *, const struct iovec *, int))(uintptr_t)0x38dc98u)(stream, &v, 1);
}
#else
static ssize_t send_piece(int fd, int by_send)
{
    static char bytes[64]; struct iovec v = {bytes, sizeof bytes};
    return by_send ? send(fd, bytes, sizeof bytes, 0) : writev(fd, &v, 1);
}
#endif
/* A player that answers in pieces and a client that hangs up after the first: 0 when the player saw an error, else its death. */
static int answer(int guarded, int by_send)
{
    pid_t player = fork(); int status; assert(player >= 0);
    if (!player) {
        struct sockaddr_in at; socklen_t n = sizeof at; memset(&at, 0, sizeof at);
        int door = socket(AF_INET, SOCK_STREAM, 0), client = socket(AF_INET, SOCK_STREAM, 0); alarm(20);
        signal(SIGPIPE, SIG_DFL); at.sin_family = AF_INET; at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (guarded && !xz_pipe_guard_start()) _exit(7);
        if (bind(door, (void *)&at, sizeof at) || listen(door, 1) || getsockname(door, (void *)&at, &n) || connect(client, (void *)&at, n)) _exit(3);
        int fd = accept(door, NULL, NULL); char line[240], first[64];
        if (send_piece(fd, by_send) != 64 || recv(client, first, 64, MSG_WAITALL) != 64) _exit(4);
        close(client);
        for (int i = 0; i < 50; i++) { if (send_piece(fd, by_send) < 0) { if (errno != EPIPE) continue; /* ECONNRESET comes once, before it */
                _exit(guarded && (!xz_pipe_guard_tick(line, sizeof line) || !strstr(line, "GONE 1:") || xz_pipe_guard_tick(line, sizeof line)) ? 5 : 0); } usleep(2000); }
        _exit(6);
    }
    assert(waitpid(player, &status, 0) == player);
    return status;
}
static void both(const char *who)
{
    for (int by_send = 0; by_send < 2; by_send++) {
        int s = answer(0, by_send);
        if (!WIFSIGNALED(s) || WTERMSIG(s) != SIGPIPE) { printf("FAIL %s without the guard: status %x\n", who, (unsigned)s); exit(1); }
        s = answer(1, by_send);
        if (!WIFEXITED(s) || WEXITSTATUS(s)) { printf("FAIL %s with the guard: status %x\n", who, (unsigned)s); exit(1); }
    }
    printf("PASS %s: a client that hangs up in the middle of an answer ends the player without the guard, and is an error and a line in the log with it\n", who);
}
#ifdef XZ_STOCK_WRITE
__attribute__((constructor)) static void begin(void) { both("firmware 1.26's own writev and send"); fflush(stdout); _exit(0); }
#else
int main(void)
{
    struct sigaction now; int s;
    both("host");
    assert(xz_pipe_guard_start() && !xz_pipe_guard_start() && !sigaction(SIGPIPE, NULL, &now) && now.sa_handler == on_pipe);
    s = system("kill -PIPE $$"); assert(WIFSIGNALED(s) ? WTERMSIG(s) == SIGPIPE : WEXITSTATUS(s) == 128 + SIGPIPE); /* a program the player starts has the default */
    signal(SIGPIPE, SIG_IGN); xz_pipe_guard_service(); assert(!sigaction(SIGPIPE, NULL, &now) && now.sa_handler == SIG_IGN); /* libfuse's choice stays */
    signal(SIGPIPE, SIG_DFL); xz_pipe_guard_service(); assert(!sigaction(SIGPIPE, NULL, &now) && now.sa_handler == on_pipe); /* the default does not */
    puts("PASS programs the player starts keep the default, somebody else's choice stays, and the default is replaced again");
    return 0;
}
#endif
