#include "dbterm.h"

#include <stdlib.h>
#include <string.h>

Window *cur_window(void) {
    if (S.n_wins <= 0) return NULL;
    return &S.wins[S.cur_win];
}

Pane *focused_pane(void) {
    Window *w = cur_window();
    return w ? w->focus : NULL;
}

Node *node_leaf(Pane *p) {
    Node *n = xcalloc(1, sizeof *n);
    n->kind = NODE_LEAF;
    n->pane = p;
    return n;
}

void node_free(Node *n) {
    if (!n) return;
    if (n->kind == NODE_SPLIT) {
        node_free(n->a);
        node_free(n->b);
    } else if (n->pane) {
        pane_free(n->pane);
    }
    free(n);
}

Node *find_node(Node *n, Pane *p) {
    if (!n) return NULL;
    if (n->kind == NODE_LEAF) return n->pane == p ? n : NULL;
    Node *r = find_node(n->a, p);
    return r ? r : find_node(n->b, p);
}

static void layout_node(Node *n, int x, int y, int w, int h) {
    if (!n) return;
    if (n->kind == NODE_LEAF) {
        if (!n->pane) return;
        n->pane->x = x;
        n->pane->y = y;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (n->pane->rows != h || n->pane->cols != w)
            pane_resize(n->pane, h, w);
        return;
    }
    if (n->orient == SPLIT_V) {
        int wa = (int)((float)w * n->ratio);
        if (wa < MIN_PANE_W) wa = MIN_PANE_W;
        if (wa > w - MIN_PANE_W - 1) wa = w - MIN_PANE_W - 1;
        if (wa < 1) wa = w / 2;
        layout_node(n->a, x,          y, wa,            h);
        layout_node(n->b, x + wa + 1, y, w - wa - 1,    h);
    } else {
        int ha = (int)((float)h * n->ratio);
        if (ha < MIN_PANE_H) ha = MIN_PANE_H;
        if (ha > h - MIN_PANE_H - 1) ha = h - MIN_PANE_H - 1;
        if (ha < 1) ha = h / 2;
        layout_node(n->a, x, y,          w, ha);
        layout_node(n->b, x, y + ha + 1, w, h - ha - 1);
    }
}

void layout_apply(void) {
    Window *w = cur_window();
    if (!w || !w->root) return;
    int rows = S.rows - 1; /* status bar */
    if (rows < 1) rows = 1;
    layout_node(w->root, 0, 0, S.cols, rows);
}

void split_pane(SplitOrient orient) {
    Window *w = cur_window();
    if (!w || !w->focus) return;
    Node *leaf = find_node(w->root, w->focus);
    if (!leaf) return;

    /* sanity: enough room? */
    Pane *cur = w->focus;
    if (orient == SPLIT_V && cur->cols < 2 * MIN_PANE_W + 1) return;
    if (orient == SPLIT_H && cur->rows < 2 * MIN_PANE_H + 1) return;

    int new_rows = cur->rows;
    int new_cols = cur->cols;
    if (orient == SPLIT_V) new_cols = cur->cols / 2;
    else                   new_rows = cur->rows / 2;
    Pane *np = pane_spawn(new_rows, new_cols);
    if (!np) return;

    Node *new_leaf = node_leaf(np);
    Node *split = xcalloc(1, sizeof *split);
    split->kind   = NODE_SPLIT;
    split->orient = orient;
    split->ratio  = 0.5f;
    split->parent = leaf->parent;

    /* original pane becomes a-leaf; new pane becomes b-leaf */
    Node *old_leaf = node_leaf(cur); /* re-wrap: we will replace existing leaf node */
    /* Simpler: reuse the existing leaf as `a` and adjust pointers */
    free(old_leaf);
    split->a = leaf;
    split->b = new_leaf;
    leaf->parent     = split;
    new_leaf->parent = split;

    if (split->parent) {
        if (split->parent->a == leaf) split->parent->a = split;
        else                          split->parent->b = split;
    } else {
        w->root = split;
    }
    w->focus = np;
    layout_apply();
    S.full_redraw = true;
}

/* Remove leaf node from window's tree, freeing its pane.
   If the focused pane is removed, refocus the sibling's leftmost leaf.
   Returns true if window now has no live panes. */
static bool remove_leaf(Window *w, Node *leaf) {
    Pane *p = leaf->pane;
    Node *parent = leaf->parent;
    if (p) pane_free(p);
    leaf->pane = NULL;

    if (!parent) {
        free(leaf);
        w->root  = NULL;
        w->focus = NULL;
        return true;
    }
    Node *sibling = (parent->a == leaf) ? parent->b : parent->a;
    Node *grand   = parent->parent;
    sibling->parent = grand;
    if (grand) {
        if (grand->a == parent) grand->a = sibling;
        else                    grand->b = sibling;
    } else {
        w->root = sibling;
    }
    free(leaf);
    free(parent);

    if (w->focus == p) {
        Node *cur = sibling;
        while (cur && cur->kind == NODE_SPLIT) cur = cur->a;
        w->focus = (cur && cur->kind == NODE_LEAF) ? cur->pane : NULL;
    }
    return false;
}

static Node *find_dead_leaf(Node *n) {
    if (!n) return NULL;
    if (n->kind == NODE_LEAF) {
        return (n->pane && n->pane->dead) ? n : NULL;
    }
    Node *r = find_dead_leaf(n->a);
    return r ? r : find_dead_leaf(n->b);
}

bool prune_dead(Window *w) {
    bool changed = false;
    for (;;) {
        Node *d = find_dead_leaf(w->root);
        if (!d) break;
        remove_leaf(w, d);
        changed = true;
        if (!w->root) break;
    }
    if (changed) {
        layout_apply();
        S.full_redraw = true;
    }
    return w->root == NULL;
}

void close_focused_pane(void) {
    Window *w = cur_window();
    if (!w || !w->focus) return;
    Node *leaf = find_node(w->root, w->focus);
    if (!leaf) return;
    remove_leaf(w, leaf);
    layout_apply();
    S.full_redraw = true;
}

static int rect_dist(Pane *from, Pane *to, Dir d) {
    /* return non-negative distance if `to` lies in the requested direction
       relative to `from`, else -1. */
    int fx1 = from->x, fy1 = from->y;
    int fx2 = from->x + from->cols, fy2 = from->y + from->rows;
    int tx1 = to->x,   ty1 = to->y;
    int tx2 = to->x   + to->cols,   ty2 = to->y   + to->rows;
    switch (d) {
    case DIR_LEFT:
        if (tx2 > fx1) return -1;
        if (ty2 <= fy1 || ty1 >= fy2) return -1;
        return fx1 - tx2;
    case DIR_RIGHT:
        if (tx1 < fx2) return -1;
        if (ty2 <= fy1 || ty1 >= fy2) return -1;
        return tx1 - fx2;
    case DIR_UP:
        if (ty2 > fy1) return -1;
        if (tx2 <= fx1 || tx1 >= fx2) return -1;
        return fy1 - ty2;
    case DIR_DOWN:
        if (ty1 < fy2) return -1;
        if (tx2 <= fx1 || tx1 >= fx2) return -1;
        return ty1 - fy2;
    }
    return -1;
}

static void collect(Node *n, Pane **list, int *count) {
    if (!n) return;
    if (n->kind == NODE_LEAF) { if (n->pane && !n->pane->dead) list[(*count)++] = n->pane; return; }
    collect(n->a, list, count);
    collect(n->b, list, count);
}

void focus_dir(Dir d) {
    Window *w = cur_window();
    if (!w || !w->focus) return;
    Pane *list[MAX_PANES];
    int n = 0;
    collect(w->root, list, &n);
    Pane *best = NULL;
    int bestd = 1<<30;
    for (int i = 0; i < n; i++) {
        if (list[i] == w->focus) continue;
        int dist = rect_dist(w->focus, list[i], d);
        if (dist < 0) continue;
        if (dist < bestd) { bestd = dist; best = list[i]; }
    }
    if (best) {
        w->focus = best;
        S.full_redraw = true;
    }
}
