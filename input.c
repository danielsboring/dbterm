#include "dbterm.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>

/* --- actions --- */

void act_split_v(const Arg *a) { (void)a; split_pane(SPLIT_V); }
void act_split_h(const Arg *a) { (void)a; split_pane(SPLIT_H); }

void act_kill_pane(const Arg *a) {
    (void)a;
    Pane *p = focused_pane();
    if (!p) return;
    if (p->pid > 0) kill(p->pid, SIGHUP);
    /* Mark dead now so the window collapses promptly even if SIGCHLD races. */
    p->dead = true;
    close_focused_pane();
}

void act_new_window(const Arg *a) {
    (void)a;
    if (S.n_wins >= MAX_WINDOWS) return;
    int idx = S.n_wins++;
    snprintf(S.wins[idx].name, sizeof S.wins[idx].name, "%d", idx + 1);
    Pane *p = pane_spawn(S.rows - 1, S.cols);
    if (!p) { S.n_wins--; return; }
    S.wins[idx].root  = node_leaf(p);
    S.wins[idx].focus = p;
    S.cur_win = idx;
    layout_apply();
    S.full_redraw = true;
}

void act_next_win(const Arg *a) {
    (void)a;
    if (S.n_wins < 2) return;
    S.cur_win = (S.cur_win + 1) % S.n_wins;
    layout_apply();
    S.full_redraw = true;
}

void act_prev_win(const Arg *a) {
    (void)a;
    if (S.n_wins < 2) return;
    S.cur_win = (S.cur_win - 1 + S.n_wins) % S.n_wins;
    layout_apply();
    S.full_redraw = true;
}

void act_focus_dir(const Arg *a) { focus_dir((Dir)a->i); }

void act_select_win(const Arg *a) {
    int idx = a->i;
    if (idx < 0 || idx >= S.n_wins) return;
    S.cur_win = idx;
    layout_apply();
    S.full_redraw = true;
}

void act_quit(const Arg *a)   { (void)a; request_quit(); }
void act_redraw(const Arg *a) { (void)a; request_redraw(); }
void act_help(const Arg *a)   { (void)a; S.help_open = !S.help_open; S.full_redraw = true; }

/* --- bindings (after prefix) --- */

static const Binding bindings[] = {
    { '%',  act_split_v,    {0} },
    { '|',  act_split_v,    {0} },
    { '"',  act_split_h,    {0} },
    { '-',  act_split_h,    {0} },
    { 'x',  act_kill_pane,  {0} },
    { 'c',  act_new_window, {0} },
    { 'n',  act_next_win,   {0} },
    { 'p',  act_prev_win,   {0} },
    { 'h',  act_focus_dir,  {.i = DIR_LEFT } },
    { 'j',  act_focus_dir,  {.i = DIR_DOWN } },
    { 'k',  act_focus_dir,  {.i = DIR_UP   } },
    { 'l',  act_focus_dir,  {.i = DIR_RIGHT} },
    { 'q',  act_quit,       {0} },
    { '?',  act_help,       {0} },
    { CTRL('l'), act_redraw,{0} },
    { '1',  act_select_win, {.i = 0} },
    { '2',  act_select_win, {.i = 1} },
    { '3',  act_select_win, {.i = 2} },
    { '4',  act_select_win, {.i = 3} },
    { '5',  act_select_win, {.i = 4} },
    { '6',  act_select_win, {.i = 5} },
    { '7',  act_select_win, {.i = 6} },
    { '8',  act_select_win, {.i = 7} },
    { '9',  act_select_win, {.i = 8} },
};

static void dispatch_prefix(unsigned char k) {
    for (size_t i = 0; i < sizeof bindings / sizeof *bindings; i++) {
        if ((unsigned char)bindings[i].key == k) {
            bindings[i].fn(&bindings[i].arg);
            return;
        }
    }
    /* unknown: ignore */
}

void handle_host_input(void) {
    unsigned char buf[256];
    ssize_t n = read(S.host_fd, buf, sizeof buf);
    if (n <= 0) {
        if (n < 0 && errno != EINTR && errno != EAGAIN)
            S.running = false;
        return;
    }
    for (ssize_t i = 0; i < n; i++) {
        unsigned char b = buf[i];
        if (S.help_open) {
            S.help_open = false;
            S.mode = MODE_NORMAL;
            S.full_redraw = true;
            continue;
        }
        if (S.mode == MODE_PREFIX) {
            /* allow Ctrl-A Ctrl-A to send literal Ctrl-A */
            if (b == PREFIX_KEY) {
                Pane *p = focused_pane();
                if (p) { unsigned char k = b; pane_write(p, &k, 1); }
            } else {
                dispatch_prefix(b);
            }
            S.mode = MODE_NORMAL;
            S.full_redraw = true;
            continue;
        }
        if (b == PREFIX_KEY) {
            S.mode = MODE_PREFIX;
            clock_gettime(CLOCK_MONOTONIC, &S.prefix_deadline);
            add_ms(&S.prefix_deadline, PREFIX_TIMEOUT_MS);
            S.full_redraw = true;
            continue;
        }
        Pane *p = focused_pane();
        if (p) pane_write(p, &b, 1);
    }
}
