#include "dbterm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <locale.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>

State S;

static const char ENTER_SEQ[] = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
static const char LEAVE_SEQ[] = "\x1b[?25h\x1b[0m\x1b[?1049l";

static void restore_tty(void) {
    if (S.host_fd >= 0) {
        write_all(S.host_fd, LEAVE_SEQ, sizeof LEAVE_SEQ - 1);
        if (S.tios_saved)
            tcsetattr(S.host_fd, TCSANOW, &S.saved_tios);
    }
}

static void atexit_restore(void) { restore_tty(); }

static void panic_handler(int sig) {
    restore_tty();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void setup_panic(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = panic_handler;
    sa.sa_flags   = SA_RESETHAND;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS,  &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGFPE,  &sa, NULL);
    sigaction(SIGILL,  &sa, NULL);
}

static int open_host_tty(const char *path) {
    int fd = open(path, O_RDWR | O_NOCTTY);
    if (fd < 0) die("open %s: %s", path, strerror(errno));
    if (!isatty(fd)) die("%s is not a tty", path);
    return fd;
}

static void enter_raw(int fd) {
    if (tcgetattr(fd, &S.saved_tios) < 0)
        die("tcgetattr: %s", strerror(errno));
    S.tios_saved = true;
    struct termios t = S.saved_tios;
    cfmakeraw(&t);
    t.c_cc[VMIN]  = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &t) < 0)
        die("tcsetattr: %s", strerror(errno));
}

static void get_size(int fd) {
    struct winsize ws;
    if (ioctl(fd, TIOCGWINSZ, &ws) < 0 || ws.ws_row == 0 || ws.ws_col == 0) {
        S.rows = 24; S.cols = 80;
    } else {
        S.rows = ws.ws_row;
        S.cols = ws.ws_col;
    }
}

static int setup_signalfd(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGWINCH);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    int fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (fd < 0) die("signalfd: %s", strerror(errno));
    return fd;
}

static void handle_signals(void) {
    struct signalfd_siginfo si;
    while (read(S.sig_fd, &si, sizeof si) == sizeof si) {
        switch (si.ssi_signo) {
        case SIGCHLD:
            reap_children();
            break;
        case SIGWINCH:
            get_size(S.host_fd);
            buffers_alloc(S.rows, S.cols);
            layout_apply();
            S.full_redraw = true;
            break;
        case SIGINT:
        case SIGTERM:
        case SIGHUP:
            S.running = false;
            break;
        }
    }
}

void request_quit(void)   { S.running = false; }
void request_redraw(void) { S.full_redraw = true; }

static void collect_panes(Node *n, Pane **list, int *count) {
    if (!n) return;
    if (n->kind == NODE_LEAF) {
        if (n->pane && !n->pane->dead && *count < MAX_PANES)
            list[(*count)++] = n->pane;
        return;
    }
    collect_panes(n->a, list, count);
    collect_panes(n->b, list, count);
}

int main(int argc, char **argv) {
    setlocale(LC_CTYPE, "");

    const char *tty_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) {
            tty_path = argv[++i];
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            fprintf(stderr,
                "usage: dbterm [-t /dev/ttyN]\n"
                "  Default: controlling tty.\n"
                "  Prefix: Ctrl-A then key. Try '?' for help (TODO), 'q' quits.\n");
            return 0;
        }
    }
    if (!tty_path) tty_path = ttyname(STDIN_FILENO);
    if (!tty_path) die("no tty: pass -t /dev/ttyN");

    S.host_fd = open_host_tty(tty_path);
    enter_raw(S.host_fd);
    atexit(atexit_restore);
    setup_panic();
    write_all(S.host_fd, ENTER_SEQ, sizeof ENTER_SEQ - 1);

    get_size(S.host_fd);
    buffers_alloc(S.rows, S.cols);

    S.sig_fd  = setup_signalfd();
    S.running = true;
    S.mode    = MODE_NORMAL;
    S.cur_win = 0;
    S.n_wins  = 1;
    snprintf(S.wins[0].name, sizeof S.wins[0].name, "1");

    Pane *p = pane_spawn(S.rows - 1, S.cols);
    S.wins[0].root  = node_leaf(p);
    S.wins[0].focus = p;
    layout_apply();
    S.full_redraw = true;

    while (S.running) {
        Pane *plist[MAX_PANES];
        int   nplist = 0;
        for (int w = 0; w < S.n_wins; w++)
            collect_panes(S.wins[w].root, plist, &nplist);

        struct pollfd pfd[MAX_PANES + 2];
        int npfd = 0;
        pfd[npfd].fd = S.host_fd; pfd[npfd].events = POLLIN; npfd++;
        pfd[npfd].fd = S.sig_fd;  pfd[npfd].events = POLLIN; npfd++;
        int pty_base = npfd;
        for (int i = 0; i < nplist; i++) {
            pfd[npfd].fd = plist[i]->pty_fd;
            pfd[npfd].events = POLLIN;
            npfd++;
        }

        int timeout = -1;
        if (S.mode == MODE_PREFIX)
            timeout = ms_until(&S.prefix_deadline);

        int r = poll(pfd, npfd, timeout);
        if (r < 0) {
            if (errno == EINTR) continue;
            die("poll: %s", strerror(errno));
        }
        if (r == 0 && S.mode == MODE_PREFIX) {
            S.mode = MODE_NORMAL;
        }

        if (pfd[0].revents & POLLIN) handle_host_input();
        if (pfd[1].revents & POLLIN) handle_signals();
        for (int i = 0; i < nplist; i++) {
            if (pfd[pty_base + i].revents & (POLLIN | POLLHUP)) {
                pane_read(plist[i]);
            }
        }

        /* prune dead panes; drop windows that become empty */
        for (int w = 0; w < S.n_wins; ) {
            bool empty = prune_dead(&S.wins[w]);
            if (empty) {
                node_free(S.wins[w].root);
                for (int j = w; j < S.n_wins - 1; j++)
                    S.wins[j] = S.wins[j+1];
                S.n_wins--;
                if (S.cur_win >= S.n_wins) S.cur_win = S.n_wins - 1;
                S.full_redraw = true;
            } else {
                w++;
            }
        }
        if (S.n_wins == 0) { S.running = false; break; }

        compose_and_render();
    }

    /* clean up children: send SIGHUP to all live panes */
    for (int w = 0; w < S.n_wins; w++) {
        Pane *plist3[MAX_PANES];
        int n3 = 0;
        collect_panes(S.wins[w].root, plist3, &n3);
        for (int i = 0; i < n3; i++)
            if (plist3[i]->pid > 0) kill(plist3[i]->pid, SIGHUP);
    }
    return 0;
}
