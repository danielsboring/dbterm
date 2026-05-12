#include "dbterm.h"

#include <stdio.h>
#include <string.h>

static void put(int row, int col, uint32_t ch, uint16_t fg, uint16_t bg) {
    if (row < 0 || col < 0 || row >= S.rows || col >= S.cols) return;
    Cell *c = &S.front[(size_t)row * S.cols + col];
    c->ch = ch ? ch : ' ';
    c->fg = fg;
    c->bg = bg;
    c->attr = 0;
    c->width = 1;
}

static int put_str(int row, int col, const char *s,
                   uint16_t fg, uint16_t bg) {
    while (*s && col < S.cols) {
        unsigned char b = (unsigned char)*s++;
        uint32_t cp = b;
        int extra = 0;
        if      ((b & 0x80) == 0)    extra = 0;
        else if ((b & 0xE0) == 0xC0) { extra = 1; cp = b & 0x1F; }
        else if ((b & 0xF0) == 0xE0) { extra = 2; cp = b & 0x0F; }
        else if ((b & 0xF8) == 0xF0) { extra = 3; cp = b & 0x07; }
        else                          { cp = '?'; }
        for (int i = 0; i < extra && *s; i++) {
            cp = (cp << 6) | ((unsigned char)*s++ & 0x3F);
        }
        put(row, col++, cp, fg, bg);
    }
    return col;
}

void status_render(void) {
    int row = S.rows - 1;
    if (row < 0) return;
    /* fill */
    for (int c = 0; c < S.cols; c++)
        put(row, c, ' ', STATUS_FG, STATUS_BG);

    int col = put_str(row, 0, " dbterm ", STATUS_FG, STATUS_BG);

    for (int i = 0; i < S.n_wins && col < S.cols; i++) {
        char tag[32];
        bool active = (i == S.cur_win);
        snprintf(tag, sizeof tag, " %d:%s ", i + 1,
                 S.wins[i].name[0] ? S.wins[i].name : "?");
        uint16_t fg = active ? STATUS_ACTIVE_FG : STATUS_FG;
        uint16_t bg = active ? STATUS_ACTIVE_BG : STATUS_BG;
        col = put_str(row, col, tag, fg, bg);
    }

    Pane *fp = focused_pane();
    if (fp && fp->title[0]) {
        char buf[128];
        snprintf(buf, sizeof buf, "  [%s]", fp->title);
        put_str(row, col, buf, STATUS_FG, STATUS_BG);
    }

    /* prefix indicator */
    if (S.mode == MODE_PREFIX) {
        const char *tag = " ^A ";
        int len = (int)strlen(tag);
        put_str(row, S.cols - len, tag, STATUS_ACTIVE_FG, STATUS_ACTIVE_BG);
    }
}
