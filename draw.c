#include "dbterm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>

static Cell blank_cell(void) {
    return (Cell){ .ch = ' ', .fg = COLOR_DEFAULT, .bg = COLOR_DEFAULT,
                   .attr = 0, .width = 1 };
}

void buffers_alloc(int rows, int cols) {
    free(S.front); free(S.back);
    size_t n = (size_t)rows * (size_t)cols;
    S.front = xcalloc(n, sizeof *S.front);
    S.back  = xcalloc(n, sizeof *S.back);
    Cell b = blank_cell();
    for (size_t i = 0; i < n; i++) { S.front[i] = b; S.back[i] = b; }
    /* Force the back buffer to differ so the first compose triggers a full repaint. */
    if (n) S.back[0].ch = 0;
}

void buffers_free(void) {
    free(S.front); free(S.back);
    S.front = S.back = NULL;
}

static inline Cell *cellp(Cell *buf, int r, int c) {
    return &buf[(size_t)r * S.cols + c];
}

static void put_cell(int r, int c, Cell v) {
    if (r < 0 || c < 0 || r >= S.rows || c >= S.cols) return;
    *cellp(S.front, r, c) = v;
}

/* recursive composer: paint pane contents and split borders */
static void compose_node(Node *n, bool is_focused_window) {
    if (!n) return;
    if (n->kind == NODE_LEAF) {
        Pane *p = n->pane;
        if (!p) return;
        for (int r = 0; r < p->rows; r++) {
            for (int c = 0; c < p->cols; c++) {
                Cell vc = vt_cell(p, r, c);
                put_cell(p->y + r, p->x + c, vc);
            }
        }
        return;
    }
    compose_node(n->a, is_focused_window);
    compose_node(n->b, is_focused_window);

    /* paint border between a and b */
    Pane *aleaf = NULL;
    Node *cur = n->a;
    while (cur && cur->kind == NODE_SPLIT) cur = cur->b; /* rightmost/bottom of a */
    if (cur && cur->kind == NODE_LEAF) aleaf = cur->pane;

    Pane *bleaf = NULL;
    cur = n->b;
    while (cur && cur->kind == NODE_SPLIT) cur = cur->a;
    if (cur && cur->kind == NODE_LEAF) bleaf = cur->pane;

    if (!aleaf || !bleaf) return;

    Cell border = blank_cell();
    border.fg = BORDER_FG;

    if (n->orient == SPLIT_V) {
        int bx = aleaf->x + aleaf->cols;
        int y0 = aleaf->y < bleaf->y ? aleaf->y : bleaf->y;
        int y1 = (aleaf->y + aleaf->rows) > (bleaf->y + bleaf->rows)
                  ? (aleaf->y + aleaf->rows) : (bleaf->y + bleaf->rows);
#if USE_UTF8_BORDERS
        border.ch = BORDER_CHAR_V;
#else
        border.ch = '|';
#endif
        for (int y = y0; y < y1; y++) put_cell(y, bx, border);
    } else {
        int by = aleaf->y + aleaf->rows;
        int x0 = aleaf->x < bleaf->x ? aleaf->x : bleaf->x;
        int x1 = (aleaf->x + aleaf->cols) > (bleaf->x + bleaf->cols)
                  ? (aleaf->x + aleaf->cols) : (bleaf->x + bleaf->cols);
#if USE_UTF8_BORDERS
        border.ch = BORDER_CHAR_H;
#else
        border.ch = '-';
#endif
        for (int x = x0; x < x1; x++) put_cell(by, x, border);
    }
}

static void clear_front(void) {
    Cell b = blank_cell();
    size_t n = (size_t)S.rows * S.cols;
    for (size_t i = 0; i < n; i++) S.front[i] = b;
}

/* --- diff and emit --- */

typedef struct OutBuf {
    char  *data;
    size_t len, cap;
} OutBuf;

static void ob_grow(OutBuf *o, size_t need) {
    if (o->len + need <= o->cap) return;
    size_t nc = o->cap ? o->cap * 2 : 4096;
    while (nc < o->len + need) nc *= 2;
    o->data = realloc(o->data, nc);
    if (!o->data) die("oom");
    o->cap = nc;
}
static void ob_put(OutBuf *o, const char *s, size_t n) {
    ob_grow(o, n);
    memcpy(o->data + o->len, s, n);
    o->len += n;
}
static void ob_putf(OutBuf *o, const char *fmt, ...) {
    char tmp[64];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) ob_put(o, tmp, (size_t)n);
}

static void emit_sgr(OutBuf *o, Cell prev, Cell cur, bool *first) {
    bool need = *first
        || prev.fg != cur.fg
        || prev.bg != cur.bg
        || prev.attr != cur.attr;
    if (!need) return;
    ob_put(o, "\x1b[0", 3);
    if (cur.attr & ATTR_BOLD)    ob_put(o, ";1", 2);
    if (cur.attr & ATTR_ITALIC)  ob_put(o, ";3", 2);
    if (cur.attr & ATTR_UNDER)   ob_put(o, ";4", 2);
    if (cur.attr & ATTR_REVERSE) ob_put(o, ";7", 2);
    if (cur.fg != COLOR_DEFAULT) {
        if (cur.fg < 8)        ob_putf(o, ";%d", 30 + cur.fg);
        else if (cur.fg < 16)  ob_putf(o, ";%d", 90 + (cur.fg - 8));
        else                   ob_putf(o, ";38;5;%u", cur.fg);
    }
    if (cur.bg != COLOR_DEFAULT) {
        if (cur.bg < 8)        ob_putf(o, ";%d", 40 + cur.bg);
        else if (cur.bg < 16)  ob_putf(o, ";%d", 100 + (cur.bg - 8));
        else                   ob_putf(o, ";48;5;%u", cur.bg);
    }
    ob_put(o, "m", 1);
    *first = false;
}

static const char *HELP_LINES[] = {
    "  dbterm — keys (prefix: Ctrl-A)",
    "",
    "  %  |     vertical split",
    "  \"  -     horizontal split",
    "  c        new window",
    "  n  p     next / previous window",
    "  1..9     jump to window N",
    "  h j k l  focus pane left/down/up/right",
    "  x        kill focused pane",
    "  Ctrl-A   send literal Ctrl-A to pane",
    "  Ctrl-L   force redraw",
    "  ?        toggle this help",
    "  q        quit dbterm",
    "",
    "  press any key to dismiss",
    NULL,
};

static void put_str_overlay(int row, int col, const char *s,
                            uint16_t fg, uint16_t bg) {
    while (*s && col < S.cols) {
        unsigned char b = (unsigned char)*s++;
        uint32_t cp = b;
        int extra = 0;
        if      ((b & 0x80) == 0)    extra = 0;
        else if ((b & 0xE0) == 0xC0) { extra = 1; cp = b & 0x1F; }
        else if ((b & 0xF0) == 0xE0) { extra = 2; cp = b & 0x0F; }
        else if ((b & 0xF8) == 0xF0) { extra = 3; cp = b & 0x07; }
        for (int i = 0; i < extra && *s; i++)
            cp = (cp << 6) | ((unsigned char)*s++ & 0x3F);
        if (row >= 0 && row < S.rows && col >= 0 && col < S.cols) {
            Cell *c = &S.front[(size_t)row * S.cols + col];
            c->ch = cp; c->fg = fg; c->bg = bg; c->attr = 0; c->width = 1;
        }
        col++;
    }
}

void draw_help_overlay(void) {
    int n = 0;
    int max = 0;
    for (const char **p = HELP_LINES; *p; p++, n++) {
        int len = (int)strlen(*p);
        if (len > max) max = len;
    }
    int box_h = n + 2;
    int box_w = max + 4;
    if (box_w > S.cols) box_w = S.cols;
    if (box_h > S.rows - 1) box_h = S.rows - 1;
    int y0 = (S.rows - 1 - box_h) / 2;
    int x0 = (S.cols - box_w) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;

    Cell fill = (Cell){ .ch = ' ', .fg = STATUS_ACTIVE_FG, .bg = 235,
                        .attr = 0, .width = 1 };
    for (int r = 0; r < box_h; r++)
        for (int c = 0; c < box_w; c++) {
            int yy = y0 + r, xx = x0 + c;
            if (yy < 0 || yy >= S.rows || xx < 0 || xx >= S.cols) continue;
            S.front[(size_t)yy * S.cols + xx] = fill;
        }
    for (int i = 0; i < n; i++)
        put_str_overlay(y0 + 1 + i, x0 + 2, HELP_LINES[i],
                        STATUS_ACTIVE_FG, 235);
}

void compose_and_render(void) {
    if (S.rows < 1 || S.cols < 1) return;

    Window *w = cur_window();
    clear_front();
    if (w && w->root) compose_node(w->root, true);
    status_render();
    if (S.help_open) draw_help_overlay();

    /* diff and emit */
    OutBuf out = (OutBuf){0};
    /* hide cursor while drawing */
    ob_put(&out, "\x1b[?25l", 6);
    Cell sgr_state = blank_cell();
    bool first_sgr = true;
    int  cur_r = -1, cur_c = -1;

    for (int r = 0; r < S.rows; r++) {
        int c = 0;
        while (c < S.cols) {
            Cell *fc = cellp(S.front, r, c);
            Cell *bc = cellp(S.back,  r, c);
            if (!S.full_redraw &&
                fc->ch == bc->ch && fc->fg == bc->fg &&
                fc->bg == bc->bg && fc->attr == bc->attr &&
                fc->width == bc->width) {
                c++; continue;
            }
            ob_putf(&out, "\x1b[%d;%dH", r + 1, c + 1);
            cur_r = r; cur_c = c;
            int run_start = c;
            while (c < S.cols) {
                Cell *fc2 = cellp(S.front, r, c);
                Cell *bc2 = cellp(S.back,  r, c);
                bool diff = S.full_redraw
                    || fc2->ch != bc2->ch || fc2->fg != bc2->fg
                    || fc2->bg != bc2->bg || fc2->attr != bc2->attr
                    || fc2->width != bc2->width;
                if (!diff) break;
                emit_sgr(&out, sgr_state, *fc2, &first_sgr);
                sgr_state = *fc2;
                char tmp[4];
                uint32_t cp = fc2->ch ? fc2->ch : ' ';
                int nb = utf8_encode(cp, tmp);
                ob_put(&out, tmp, (size_t)nb);
                cur_c++;
                if (fc2->width == 2) {
                    /* skip continuation */
                    if (c + 1 < S.cols) c++;
                }
                c++;
            }
            (void)run_start;
        }
    }

    /* place + show cursor at focused pane */
    Pane *fp = S.help_open ? NULL : focused_pane();
    if (fp && !fp->dead) {
        int cr, cc;
        bool vis;
        if (vt_cursor(fp, &cr, &cc, &vis)) {
            int sr = fp->y + cr + 1;
            int sc = fp->x + cc + 1;
            if (sr >= 1 && sc >= 1 && sr <= S.rows && sc <= S.cols) {
                ob_putf(&out, "\x1b[%d;%dH", sr, sc);
                ob_put(&out, "\x1b[?25h", 6);
            }
        }
    }
    (void)cur_r; (void)cur_c;

    if (out.len) write_all(S.host_fd, out.data, out.len);
    free(out.data);

    memcpy(S.back, S.front, (size_t)S.rows * S.cols * sizeof(Cell));
    S.full_redraw = false;
}
