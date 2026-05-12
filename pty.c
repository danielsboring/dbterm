#include "dbterm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <pty.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/wait.h>

static int next_pane_id = 1;

static const char *user_shell(void) {
    const char *sh = getenv("SHELL");
    if (sh && *sh) return sh;
    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_shell && *pw->pw_shell) return pw->pw_shell;
    return DEFAULT_SHELL;
}

Pane *pane_spawn(int rows, int cols) {
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    Pane *p = xcalloc(1, sizeof *p);
    p->id = next_pane_id++;
    snprintf(p->title, sizeof p->title, "shell");

    struct winsize ws = { .ws_row = (unsigned short)rows,
                          .ws_col = (unsigned short)cols };
    int master;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) {
        free(p);
        return NULL;
    }
    if (pid == 0) {
        /* child: unblock signals we blocked in parent */
        sigset_t mask;
        sigemptyset(&mask);
        sigprocmask(SIG_SETMASK, &mask, NULL);
        setenv("TERM", DEFAULT_TERM, 1);
        unsetenv("COLUMNS");
        unsetenv("LINES");
        const char *sh = user_shell();
        execl(sh, sh, (char *)NULL);
        _exit(127);
    }
    /* parent */
    int fl = fcntl(master, F_GETFL, 0);
    fcntl(master, F_SETFL, fl | O_NONBLOCK);
    fcntl(master, F_SETFD, FD_CLOEXEC);
    p->pid    = pid;
    p->pty_fd = master;
    p->rows   = rows;
    p->cols   = cols;
    vt_init(p, rows, cols);
    p->dirty  = true;
    return p;
}

void pane_free(Pane *p) {
    if (!p) return;
    if (p->pty_fd >= 0) close(p->pty_fd);
    vt_destroy(p);
    free(p);
}

void pane_resize(Pane *p, int rows, int cols) {
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (rows == p->rows && cols == p->cols) return;
    p->rows = rows;
    p->cols = cols;
    vt_resize(p, rows, cols);
    struct winsize ws = { .ws_row = (unsigned short)rows,
                          .ws_col = (unsigned short)cols };
    ioctl(p->pty_fd, TIOCSWINSZ, &ws);
    p->dirty = true;
}

void pane_write(Pane *p, const void *buf, size_t n) {
    if (!p || p->dead) return;
    const char *cp = buf;
    while (n) {
        ssize_t w = write(p->pty_fd, cp, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            return;
        }
        cp += w; n -= (size_t)w;
    }
}

void pane_read(Pane *p) {
    char buf[READ_BUFSZ];
    for (;;) {
        ssize_t n = read(p->pty_fd, buf, sizeof buf);
        if (n > 0) {
            vt_feed(p, buf, (size_t)n);
            p->dirty = true;
            if (n < (ssize_t)sizeof buf) break;
            continue;
        }
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            p->dead = true;
            break;
        }
        /* n == 0: EOF */
        p->dead = true;
        break;
    }
}

static void mark_dead_by_pid(pid_t pid) {
    extern State S;
    for (int w = 0; w < S.n_wins; w++) {
        Node *stack[64];
        int sp = 0;
        if (S.wins[w].root) stack[sp++] = S.wins[w].root;
        while (sp) {
            Node *n = stack[--sp];
            if (n->kind == NODE_LEAF) {
                if (n->pane && n->pane->pid == pid)
                    n->pane->dead = true;
            } else {
                if (n->a) stack[sp++] = n->a;
                if (n->b) stack[sp++] = n->b;
            }
        }
    }
}

void reap_children(void) {
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0) break;
        mark_dead_by_pid(pid);
    }
}
