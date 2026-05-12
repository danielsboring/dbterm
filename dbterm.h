#ifndef DBTERM_H
#define DBTERM_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <vterm.h>

#include "config.h"

#define MAX_PANES   64
#define READ_BUFSZ  8192

typedef struct Cell {
    uint32_t ch;
    uint16_t fg, bg;
    uint8_t  attr;
    uint8_t  width;
} Cell;

#define ATTR_BOLD    (1u<<0)
#define ATTR_UNDER   (1u<<1)
#define ATTR_REVERSE (1u<<2)
#define ATTR_ITALIC  (1u<<3)
#define COLOR_DEFAULT 0xFFFF

typedef struct Pane {
    int     id;
    pid_t   pid;
    int     pty_fd;
    VTerm  *vt;
    VTermScreen *vts;
    int     rows, cols;
    int     x, y;
    bool    dirty;
    bool    dead;
    bool    has_focus_styling;
    char    title[64];
} Pane;

typedef enum { NODE_LEAF, NODE_SPLIT } NodeKind;
typedef enum { SPLIT_H, SPLIT_V } SplitOrient; /* H = stacked, V = side-by-side */
typedef enum { DIR_LEFT, DIR_RIGHT, DIR_UP, DIR_DOWN } Dir;

typedef struct Node {
    NodeKind kind;
    struct Node *parent;
    /* leaf */
    Pane *pane;
    /* split */
    SplitOrient orient;
    float ratio;
    struct Node *a, *b;
} Node;

typedef struct Window {
    char  name[32];
    Node *root;
    Pane *focus;
} Window;

typedef enum { MODE_NORMAL, MODE_PREFIX } Mode;

typedef union { int i; const char *s; } Arg;

typedef struct Binding {
    int   key;          /* literal byte after prefix */
    void (*fn)(const Arg *);
    Arg   arg;
} Binding;

typedef struct State {
    int     host_fd;
    int     sig_fd;
    struct termios saved_tios;
    bool    tios_saved;
    int     rows, cols;
    Window  wins[MAX_WINDOWS];
    int     n_wins, cur_win;
    Cell   *front, *back;
    Mode    mode;
    struct timespec prefix_deadline;
    bool    running;
    bool    full_redraw;
    bool    help_open;
} State;

extern State S;

/* util.c */
void  die(const char *fmt, ...);
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
char *xstrdup(const char *s);
ssize_t write_all(int fd, const void *buf, size_t n);
int   utf8_encode(uint32_t cp, char out[4]);
int   ms_until(const struct timespec *deadline);
void  add_ms(struct timespec *t, int ms);

/* main.c */
void  request_quit(void);
void  request_redraw(void);

/* pty.c */
Pane *pane_spawn(int rows, int cols);
void  pane_free(Pane *p);
void  pane_resize(Pane *p, int rows, int cols);
void  pane_write(Pane *p, const void *buf, size_t n);
void  pane_read(Pane *p);            /* read from pty_fd, feed vt */
void  reap_children(void);

/* vt.c */
void  vt_init(Pane *p, int rows, int cols);
void  vt_destroy(Pane *p);
void  vt_resize(Pane *p, int rows, int cols);
void  vt_feed(Pane *p, const char *bytes, size_t n);
Cell  vt_cell(const Pane *p, int row, int col);
bool  vt_cursor(const Pane *p, int *row, int *col, bool *visible);

/* layout.c */
Window *cur_window(void);
Pane   *focused_pane(void);
Node   *node_leaf(Pane *p);
void    node_free(Node *n);
void    layout_apply(void);
void    split_pane(SplitOrient orient);
void    close_focused_pane(void);
void    focus_dir(Dir d);
Node   *find_node(Node *n, Pane *p);
bool    prune_dead(Window *w);

/* draw.c */
void  buffers_alloc(int rows, int cols);
void  buffers_free(void);
void  compose_and_render(void);

/* input.c */
void  handle_host_input(void);

/* status.c */
void  status_render(void);

/* actions (input.c) */
void act_split_v(const Arg *);
void act_split_h(const Arg *);
void act_kill_pane(const Arg *);
void act_new_window(const Arg *);
void act_next_win(const Arg *);
void act_prev_win(const Arg *);
void act_focus_dir(const Arg *);
void act_select_win(const Arg *);
void act_quit(const Arg *);
void act_redraw(const Arg *);
void act_help(const Arg *);

/* draw.c */
void draw_help_overlay(void);

#endif
