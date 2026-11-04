/*
 * XGEM - Copyright (C) 2026 Francis C Bullen
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.  It is distributed WITHOUT ANY WARRANTY; see
 * the file COPYING for details.
 */
/*
 * aes_menu.c - menu bars, drop-down tracking, the MultiTOS desk menu,
 *              the workspace badge, menu_popup and the menu_* calls.
 *
 * Every workspace has its own menu bar showing the menu of the active
 * application on that workspace.  The right end of the bar carries a
 * workspace badge ("2:Paint"); clicking it cycles workspaces.  Drop-down
 * backgrounds are saved and restored with the blitter.
 */
#include "aes.h"

typedef struct {
    OBJECT *mn_tree;
    WORD    mn_menu, mn_item, mn_scroll, mn_keystate;
} MENU;

#define THEBAR    1
#define THEACTIVE 2

/* Built-in menu bar for a workspace where no program has a menu (with
 * desktops=first: every workspace except the first, and the first one
 * too if XDesk is not running): XGEM > Start Program..., Open Desktop.
 * Workspaces themselves are managed from the popup on the workspace name
 * at the right of every menu bar. */
enum { BM_ROOT, BM_BAR, BM_ACTIVE, BM_TITLE, BM_SCREEN, BM_BOX, BM_START, BM_OPEN, BM_N };
static OBJECT bmenu[XG_MAXWS][BM_N];
static const char bm_title[] = " XGEM ";
static const char bm_start[] = "  Start Program...    ", bm_open[] = "  Open Desktop        ";

static void bm_item(OBJECT *p, const char *txt, WORD y, WORD w, WORD ch)
{
    p->ob_type = G_STRING; p->ob_spec = (LONG)txt;
    p->ob_x = 0; p->ob_y = y; p->ob_width = w; p->ob_height = ch;
    p->ob_head = p->ob_tail = NIL; p->ob_flags = 0; p->ob_state = 0;
}

static OBJECT *builtin_menu(WORD ws)
{
    OBJECT *o = bmenu[ws];
    WSP *s = &G.ws[ws];
    SURFACE *sf = &g_surf[ws];
    WORD cw = s->cellw, ch = s->cellh, w = 22 * cw;

    if (o[BM_ROOT].ob_width == sf->w) return o;       /* built already */
    kmemset(o, 0, sizeof bmenu[ws]);
    o[BM_ROOT].ob_next = NIL; o[BM_ROOT].ob_type = G_IBOX;
    o[BM_ROOT].ob_head = BM_BAR; o[BM_ROOT].ob_tail = BM_SCREEN;
    o[BM_ROOT].ob_width = sf->w; o[BM_ROOT].ob_height = sf->h;
    o[BM_BAR].ob_next = BM_SCREEN; o[BM_BAR].ob_head = o[BM_BAR].ob_tail = BM_ACTIVE;
    o[BM_BAR].ob_type = G_BOX; o[BM_BAR].ob_spec = 0x00001100L;
    o[BM_BAR].ob_width = sf->w; o[BM_BAR].ob_height = s->mbh;
    o[BM_ACTIVE].ob_next = BM_BAR; o[BM_ACTIVE].ob_head = o[BM_ACTIVE].ob_tail = BM_TITLE;
    o[BM_ACTIVE].ob_type = G_IBOX; o[BM_ACTIVE].ob_x = 2 * cw;
    o[BM_ACTIVE].ob_width = 6 * cw; o[BM_ACTIVE].ob_height = s->mbh + 1;
    o[BM_TITLE].ob_next = BM_ACTIVE; o[BM_TITLE].ob_head = o[BM_TITLE].ob_tail = NIL;
    o[BM_TITLE].ob_type = G_TITLE; o[BM_TITLE].ob_spec = (LONG)bm_title;
    o[BM_TITLE].ob_width = 6 * cw; o[BM_TITLE].ob_height = s->mbh - 1;
    o[BM_SCREEN].ob_next = BM_ROOT; o[BM_SCREEN].ob_head = o[BM_SCREEN].ob_tail = BM_BOX;
    o[BM_SCREEN].ob_type = G_IBOX; o[BM_SCREEN].ob_y = s->mbh;
    o[BM_SCREEN].ob_width = sf->w; o[BM_SCREEN].ob_height = sf->h - s->mbh;
    o[BM_BOX].ob_next = BM_SCREEN; o[BM_BOX].ob_head = BM_START; o[BM_BOX].ob_tail = BM_OPEN;
    o[BM_BOX].ob_type = G_BOX; o[BM_BOX].ob_spec = 0x00FF1100L;
    o[BM_BOX].ob_x = 2 * cw; o[BM_BOX].ob_width = w; o[BM_BOX].ob_height = 2 * ch;
    bm_item(&o[BM_START], bm_start, 0, w, ch); o[BM_START].ob_next = BM_OPEN;
    bm_item(&o[BM_OPEN], bm_open, ch, w, ch);  o[BM_OPEN].ob_next = BM_BOX;
    o[BM_OPEN].ob_flags = OF_LASTOB;
    return o;
}

static OBJECT *ws_menu_tree(WORD ws)
{
    APP *a = app_by_apid(G.ws[ws].menu_apid);
    if (a && a->menu) return a->menu;
    return builtin_menu(ws);
}

static void builtin_action(WORD ws, WORD item)
{
    switch (item) {
    case BM_START: srv_start_program(ws); break;
    case BM_OPEN:  srv_open_desktop(ws); break;
    }
}

/* Right end of the menu bar: the workspace name in bold, then an
 * Amiga-style depth gadget flush right.  *r is the whole clickable area,
 * *g the gadget alone.  Clicking either brings the next workspace forward. */
static void badge_rect(WORD ws, GRECT *r, GRECT *g, char *txt)
{
    WSP *s = &G.ws[ws];
    SURFACE *sf = &g_surf[ws];
    WORD len, right = sf->vx + sf->dw;
    txt[0] = (char)('1' + ws); txt[1] = ':';
    kstrncpy0(txt + 2, sf->name, 14);
    len = (WORD)kstrlen(txt);
    g->g_h = s->mbh - 1;
    /* medium res pixels are half width: 2 cells look as wide as 3 elsewhere */
    g->g_w = (surf_tallpx(sf) ? 2 : 3) * s->cellw;
    if (th_get(ws)->look == LK_AMIGA13 && !surf_narrow(sf)) g->g_w = 22;   /* Workbench width */
    g->g_x = right - g->g_w;
    g->g_y = 0;
    r->g_w = g->g_w + (len + 2) * s->cellw;
    r->g_x = right - r->g_w;
    r->g_y = 0; r->g_h = s->mbh - 1;
}

static void draw_badge(WORD ws, WORD vh, int sel)
{
    WSP *s = &G.ws[ws];
    GRECT br, gr;
    char txt[20];
    badge_rect(ws, &br, &gr, txt);
    xv_fill(vh, &br, 0, 1, 1, MD_REPLACE);
    xv_penmap_sel(vh, 2);                   /* coloured like the menu titles */
    xv_text(vh, br.g_x + s->cellw, (s->mbh - 1 - s->cellh) / 2, txt, 1, MD_TRANS, 0);
    xv_penmap_sel(vh, 0);
    th_menu_map(ws, vh, 0);                 /* the gadget uses the theme's own pens */
    draw_depth_gadget(ws, vh, &gr, sel);
    th_menu_map(ws, vh, 1);
}

static WORD menu_screen_box(OBJECT *tree) { return tree[THEBAR].ob_next; }

/* k-th title <-> k-th drop-down box */
static WORD nth_child(OBJECT *tree, WORD parent, WORD n)
{
    WORD c = tree[parent].ob_head;
    while (n-- > 0 && c != parent && c != NIL) c = tree[c].ob_next;
    return (c == parent) ? NIL : c;
}

static WORD child_pos(OBJECT *tree, WORD parent, WORD obj)
{
    WORD c, n = 0;
    for (c = tree[parent].ob_head; c != parent && c != NIL; c = tree[c].ob_next, n++)
        if (c == obj) return n;
    return -1;
}

void menu_draw_bar(WORD ws)
{
    WSP *s = &G.ws[ws];
    SURFACE *sf = &g_surf[ws];
    OBJECT *tree;
    WORD vh;
    GRECT bar, inner;

    if (!s->exists || !sf->exists) return;
    vh = ctx_vh(ws);
    bar.g_x = 0; bar.g_y = 0; bar.g_w = sf->w; bar.g_h = s->mbh;
    if (!mtx_lock(&s->scr, 3000)) return;
    xv_mouse_off(vh);
    th_menu_map(ws, vh, 1);
    xv_clip(vh, &bar);
    xv_fill(vh, &bar, 0, 1, 1, MD_REPLACE);
    /* Titles are drawn above the separator only: programs' THEACTIVE and
     * G_TITLE objects are often taller than the bar and would paint over it. */
    inner = bar; inner.g_h = s->mbh - 1;
    tree = ws_menu_tree(ws);
    if (tree) {
        tree[ROOT].ob_x = 0; tree[ROOT].ob_y = 0;
        tree[THEBAR].ob_width = sf->w;
        ob_draw(tree, THEACTIVE, 1, &inner, vh);
    }
    xv_clip(vh, &inner);
    draw_badge(ws, vh, 0);
    xv_clip(vh, &bar);
    xv_line(vh, 0, s->mbh - 1, sf->w - 1, s->mbh - 1, 1, MD_REPLACE);
    th_menu_map(ws, vh, 0);
    xv_clip(vh, NULL);
    xv_mouse_on(vh);
    s->want_redraw_bar = 0;
    mtx_unlock(&s->scr);
}

static void redraw_title(WORD ws, OBJECT *tree, WORD title, WORD vh)
{
    GRECT r;
    WSP *s = &G.ws[ws];
    ob_offset(tree, title, &r.g_x, &r.g_y);
    r.g_w = tree[title].ob_width; r.g_h = s->mbh - 1;
    ob_draw(tree, title, 0, &r, vh);
}

WORD menu_title_at(WORD ws, WORD x, WORD y)
{
    OBJECT *tree = ws_menu_tree(ws);
    WORD o;
    if (!tree || y >= G.ws[ws].mbh) return NIL;
    o = ob_find(tree, THEACTIVE, 1, x, y);
    if (o == NIL || (tree[o].ob_type & 0xFF) != G_TITLE) return NIL;
    return o;
}

/* --------------------------------------------- the MultiTOS desk menu */
#define DESK_MAX 12
typedef struct {
    OBJECT  ob[DESK_MAX + 3];
    char    txt[DESK_MAX + 2][24];
    WORD    apid[DESK_MAX + 3];
    WORD    n;
} DESKMENU;

static void build_desk(WORD ws, OBJECT *tree, WORD box, DESKMENU *d, WORD x, WORD y)
{
    WSP *s = &G.ws[ws];
    WORD first = tree[box].ob_head, i, n = 1, wmax;
    kmemset(d, 0, sizeof *d);
    d->ob[0].ob_next = NIL; d->ob[0].ob_head = 1;
    d->ob[0].ob_type = G_BOX; d->ob[0].ob_spec = 0x00FF1100L;
    d->ob[0].ob_x = x; d->ob[0].ob_y = y;
    wmax = tree[first].ob_width;
    /* the application's own "About ..." entry */
    d->ob[n] = tree[first];
    d->ob[n].ob_x = 0; d->ob[n].ob_y = 0; d->ob[n].ob_head = d->ob[n].ob_tail = NIL;
    d->apid[n] = -1;
    n++;
    d->ob[n].ob_type = G_STRING; d->ob[n].ob_state = OS_DISABLED;
    kstrcpy(d->txt[0], "--------------------");
    d->ob[n].ob_spec = (LONG)d->txt[0];
    d->ob[n].ob_y = s->cellh; d->ob[n].ob_height = s->cellh;
    d->apid[n] = -2;
    n++;
    if (!G.desk_all && ws != 0) {             /* no desktop here: offer a launcher */
        kstrcpy(d->txt[DESK_MAX], "  Start Program...");
        d->ob[n].ob_type = G_STRING; d->ob[n].ob_flags = OF_SELECTABLE;
        d->ob[n].ob_spec = (LONG)d->txt[DESK_MAX];
        d->ob[n].ob_y = (n - 1) * s->cellh; d->ob[n].ob_height = s->cellh;
        d->apid[n] = -3;
        if (18 * s->cellw > wmax) wmax = 18 * s->cellw;
        n++;
    }
    if (!G.desk_all && G.ws[ws].shell_pid < 0) {
        kstrcpy(d->txt[DESK_MAX + 1], "  Open Desktop");
        d->ob[n].ob_type = G_STRING; d->ob[n].ob_flags = OF_SELECTABLE;
        d->ob[n].ob_spec = (LONG)d->txt[DESK_MAX + 1];
        d->ob[n].ob_y = (n - 1) * s->cellh; d->ob[n].ob_height = s->cellh;
        d->apid[n] = -4;
        n++;
    }
    for (i = 1; i < MAX_APPS && n < DESK_MAX + 2; i++) {
        APP *a = &G.apps[i];
        if (!a->used || a->ws != ws) continue;
        kstrcpy(d->txt[n - 2], "  ");
        if (a->regname[0]) kstrncpy0(d->txt[n - 2] + 2, a->regname, 21);
        else kstrncpy0(d->txt[n - 2] + 2, a->name, 9);
        d->ob[n].ob_type = G_STRING;
        d->ob[n].ob_flags = OF_SELECTABLE;
        if (a->apid == G.ws[ws].menu_apid) d->ob[n].ob_state = OS_CHECKED;
        d->ob[n].ob_spec = (LONG)d->txt[n - 2];
        d->ob[n].ob_y = (n - 1) * s->cellh;
        d->ob[n].ob_height = s->cellh;
        if ((WORD)kstrlen(d->txt[n - 2]) * s->cellw > wmax) wmax = (WORD)kstrlen(d->txt[n - 2]) * s->cellw;
        d->apid[n] = a->apid;
        n++;
    }
    for (i = 1; i < n; i++) {
        d->ob[i].ob_width = wmax;
        d->ob[i].ob_next = (i + 1 < n) ? i + 1 : 0;
        d->ob[i].ob_head = d->ob[i].ob_tail = NIL;
    }
    d->ob[n - 1].ob_flags |= OF_LASTOB;
    d->ob[0].ob_tail = n - 1;
    d->ob[0].ob_width = wmax;
    d->ob[0].ob_height = (n - 1) * s->cellh;
    d->n = n;
}

static void activate_app(WORD ws, WORD apid)
{
    WSP *s = &G.ws[ws];
    APP *a = app_by_apid(apid);
    WORD i;
    if (!a) return;
    if (a->is_acc) { send_msg8(apid, AC_OPEN, apid, 0, 0, 0, 0); return; }
    for (i = 0; i < s->nz; i++) {
        WIN *w = win_get(s->z[i]);
        if (w && w->owner == apid) { win_set_top(w); break; }
    }
    if (a->menu) { s->menu_apid = apid; menu_draw_bar(ws); }
}

/* --------------------------------------------------------- tracking */
static WORD track_box(WORD ws, WORD vh, OBJECT *t, WORD box, WORD *title_change,
                      OBJECT *bartree, WORD title)
{
    WORD cur = NIL, mx, my, mb, ks, was_down, sel = NIL;
    get_mouse(ws, &mx, &my, &mb, &ks);
    was_down = mb & 1;
    *title_change = NIL;
    for (;;) {
        WORD it;
        /* A key closes the menu without consuming it: the server then
         * handles it as usual, so workspace hot keys work with a menu
         * open.  A switch made any other way closes it too.             */
        if (Bconstat(2) || g_front != ws || g_front_req >= 0) { sel = NIL; break; }
        get_mouse(ws, &mx, &my, &mb, &ks);
        if (my < G.ws[ws].mbh) {
            WORD nt = menu_title_at(ws, mx, my);
            if (nt != NIL && nt != title && bartree) { *title_change = nt; break; }
        }
        it = ob_find(t, box, 1, mx, my);
        if (it == box) it = NIL;
        if (it != NIL && ((t[it].ob_state & OS_DISABLED) || (t[it].ob_type & 0xFF) == G_IBOX)) it = NIL;
        if (it != cur) {
            if (cur != NIL) ob_change(t, cur, NULL, t[cur].ob_state & ~OS_SELECTED, 1, vh);
            if (it != NIL) ob_change(t, it, NULL, t[it].ob_state | OS_SELECTED, 1, vh);
            cur = it;
        }
        if ((mb & 1) && !was_down) {                   /* a fresh click ends it */
            sel = cur;
            break;
        }
        if (!(mb & 1) && was_down) {                   /* released after a press-drag */
            was_down = 0;
            if (cur != NIL) { sel = cur; break; }
        }
        aes_sleep(20);
    }
    if (cur != NIL) t[cur].ob_state &= ~OS_SELECTED;
    return sel;
}

/* ---------------------------------------------------- workspace popup
 * Clicking the workspace name at the right of any menu bar: go to a
 * workspace, open a new one in any mode the monitor can show, close this
 * or all empty ones, and choose the workspace's theme.  Runs in the server.
 */
#define PU_MAX 28
#define PA_WS     1                 /* + workspace */
#define PA_NEW    20                /* + XREZ_*    */
#define PA_BIG    29                /* STe 640x400 medium */
#define PA_CLOSE  30
#define PA_CLEAN  31
#define PA_THEME  40
#define PA_TH     50                /* + TH_*      */
#define PA_NEWMENU 60               /* TT/Falcon: the modes sub-popup */
#define PA_OVERSCAN 61              /* Falcon RGB/TV: the overscan modes */
#define PA_MODE   100               /* + index into scr_mode_get */
static struct {
    OBJECT o[PU_MAX + 1];
    char   txt[PU_MAX][44];
    WORD   act[PU_MAX], n, len;
} pu;

static void pu_start(void) { pu.n = 0; pu.len = 0; }

static void pu_add(const char *text, WORD act, WORD state)
{
    WORD i = pu.n, l;
    if (i >= PU_MAX) return;
    pu.txt[i][0] = ' '; pu.txt[i][1] = ' ';
    kstrncpy0(pu.txt[i] + 2, text, 40);
    l = (WORD)kstrlen(pu.txt[i]) + 2;
    if (l > pu.len) pu.len = l;
    kmemset(&pu.o[i + 1], 0, sizeof(OBJECT));
    pu.o[i + 1].ob_state = state;
    pu.act[i] = act;
    pu.n++;
}

static void pu_sep(void) { pu_add("", 0, OS_DISABLED); pu.txt[pu.n - 1][0] = 0; }

/* show the popup with its top right corner at (right, y); returns the
 * chosen action or 0 */
static WORD pu_run(WORD ws, WORD right, WORD y)
{
    WSP *s = &G.ws[ws];
    SURFACE *sf = &g_surf[ws];
    WORD vh = ctx_vh(ws), i, w = pu.len * s->cellw, sel, chg, mx, my, mb, ks;
    OBJECT *o = pu.o;
    GRECT area;
    MFDB save;

    if (!pu.n) return 0;
    kmemset(&o[0], 0, sizeof(OBJECT));
    o[0].ob_next = NIL; o[0].ob_head = 1; o[0].ob_tail = pu.n;
    o[0].ob_type = G_BOX; o[0].ob_spec = 0x00FF1100L;
    o[0].ob_x = right - w; o[0].ob_y = y; o[0].ob_width = w; o[0].ob_height = pu.n * s->cellh;
    if (o[0].ob_x < 0) o[0].ob_x = 0;
    if (o[0].ob_x + w > sf->w - 2) o[0].ob_x = sf->w - 2 - w;
    if (o[0].ob_y + o[0].ob_height > sf->h - 2) o[0].ob_y = sf->h - 2 - o[0].ob_height;   /* long lists */
    if (o[0].ob_y < 0) o[0].ob_y = 0;
    if (o[0].ob_y + o[0].ob_height > sf->h - 2) o[0].ob_y = sf->h - 2 - o[0].ob_height;   /* long lists */
    if (o[0].ob_y < 0) o[0].ob_y = 0;
    for (i = 1; i <= pu.n; i++) {
        OBJECT *p = &o[i];
        char *t = pu.txt[i - 1];
        if (!t[0]) {                              /* separator: dashes to the width */
            WORD k;
            for (k = 0; k < pu.len && k < 43; k++) t[k] = '-';
            t[k] = 0;
        }
        p->ob_next = i < pu.n ? i + 1 : 0;
        p->ob_head = p->ob_tail = NIL;
        p->ob_type = G_STRING; p->ob_spec = (LONG)t;
        p->ob_y = (i - 1) * s->cellh; p->ob_width = w; p->ob_height = s->cellh;
    }
    o[pu.n].ob_flags = OF_LASTOB;

    if (!mtx_lock(&s->scr, 2000)) return 0;
    area.g_x = o[0].ob_x - 1; area.g_y = o[0].ob_y - 1; area.g_w = w + 4; area.g_h = o[0].ob_height + 4;
    xv_mouse_off(vh);
    ws_save_area(ws, vh, &area, &save);
    th_menu_map(ws, vh, 1);
    ob_draw(o, 0, 1, &area, vh);
    xv_mouse_on(vh);
    sel = track_box(ws, vh, o, 0, &chg, NULL, NIL);
    th_menu_map(ws, vh, 0);
    xv_mouse_off(vh);
    if (save.fd_addr) ws_restore_area(vh, &area, &save);
    else expose_area(ws, &area);
    xv_mouse_on(vh);
    mtx_unlock(&s->scr);
    do { get_mouse(ws, &mx, &my, &mb, &ks); aes_sleep(20); } while (mb & 1);
    return (sel > 0 && sel <= pu.n) ? pu.act[sel - 1] : 0;
}

static void ws_newws(WORD rez, WORD w, WORD h)
{
    int n = ws_create(rez, w, h, G.desk_all);
    /* no alert here: the server would wait on input only it delivers */
    if (n < 0) { ste_sound(STE_SND_ALERT); xlog("WSNOMEM", rez, w, h, 0); mem_report("no memory for another workspace"); return; }
    ws_switch((WORD)n);
}

static void ws_popup(WORD ws, WORD right)
{
    WSP *s = &G.ws[ws];
    WORD i, act, napps = ws_napps(ws);
    char line[36];

    pu_start();
    for (i = 0; i < XG_MAXWS; i++) {
        if (!G.ws[i].exists) continue;
        line[0] = (char)('1' + i); line[1] = ':';
        kstrncpy0(line + 2, g_surf[i].name[0] ? g_surf[i].name : "Workspace", 16);
        pu_add(line, PA_WS + i, i == ws ? OS_CHECKED : 0);
    }
    pu_sep();
#ifdef XGEM_030
    pu_add("New Workspace...", PA_NEWMENU, 0);
#else
    if (g_hw.mono) pu_add("New High Res Workspace", PA_NEW + XREZ_STHIGH, 0);
    else {
        pu_add("New Low Res Workspace", PA_NEW + XREZ_STLOW, 0);
        pu_add("New Medium Res Workspace", PA_NEW + XREZ_STMED, 0);
        pu_add("New Medium Res Mono Workspace", PA_NEW + XREZ_STDUO, 0);
        if (g_hw.is_ste) pu_add("New Large STe Workspace", PA_BIG, 0);
    }
#endif
    pu_sep();
    if (ws != 0) pu_add(napps ? "Close When Its Programs Quit" : "Close Workspace", PA_CLOSE, 0);
    pu_add("Close Empty Workspaces", PA_CLEAN, 0);
#ifdef XGEM_THEMES
    pu_sep();
    kstrcpy(line, "Theme: ");
    kstrncpy0(line + 7, th_name(TH(ws)), 20);
    pu_add(line, PA_THEME, 0);
#endif
    {   /* free memory: the largest free ST and alternate RAM blocks (adding
         * up every block would mean briefly allocating all of memory) */
        long st = (long)Mxalloc(-1L, 0), alt = (long)Mxalloc(-1L, 1);
        char num[12];
        if (st < 0) st = 0;
        if (alt < 0) alt = 0;
        pu_sep();
        kstrcpy(line, "Free: ");
        kitoa((st + alt) / 1024, num);
        kstrcat(line, num);
        kstrcat(line, " KB");
        pu_add(line, 0, 0);                  /* information only: picking it does nothing */
    }
    act = pu_run(ws, right, s->mbh);

    if (act >= PA_WS && act < PA_WS + XG_MAXWS) { ws_switch(act - PA_WS); return; }
    if (act >= PA_NEW && act <= PA_NEW + XREZ_STDUO) { ws_newws(act - PA_NEW, 0, 0); return; }
    switch (act) {
    case PA_BIG: ws_newws(XREZ_STMED, 640, 400); break;
    case PA_NEWMENU: {                       /* every mode this monitor shows */
        WORD n = scr_mode_count(), cur = g_surf[ws].rez, pass, nover = 0;
        char name[40];
        /* first the normal modes (and an entry for the overscan ones, on a
         * Falcon with an RGB/TV monitor), then, if picked, those */
        for (pass = 0; pass < 2; pass++) {
            pu_start();
            for (i = 0; i < n; i++) {
                WORD r = scr_mode_get(i, NULL, NULL, NULL, name);
                WORD over = XREZ_IS_FALCON(r) && (r & 0x40);
                if (over) nover++;
                if (over != pass) continue;
                pu_add(name, PA_MODE + i, r == cur ? OS_CHECKED : 0);
            }
            if (!pass && nover) { pu_sep(); pu_add("Overscan Modes...", PA_OVERSCAN, 0); }
            act = pu_run(ws, right, s->mbh);
            if (act != PA_OVERSCAN) break;
        }
        if (act >= PA_MODE && act < PA_MODE + n) ws_newws(scr_mode_get(act - PA_MODE, NULL, NULL, NULL, NULL), 0, 0);
        break;
    }
    case PA_CLOSE:
        if (ws == 0) break;
        s->close_when_empty = 1;            /* goes now if empty, else when the last program quits */
        if (!napps) ws_switch(0);
        break;
    case PA_CLEAN:
        for (i = 1; i < XG_MAXWS; i++)
            if (G.ws[i].exists && i != g_front && !ws_napps(i)) ws_delete(i);
        menu_draw_bar(ws);
        break;
#ifdef XGEM_THEMES
    case PA_THEME:
        pu_start();
        for (i = 0; i < TH_N; i++) pu_add(th_name(i), PA_TH + i, i == TH(ws) ? OS_CHECKED : 0);
        act = pu_run(ws, right, s->mbh);
        if (act >= PA_TH && act < PA_TH + TH_N && act - PA_TH != TH(ws)) th_apply(ws, act - PA_TH, 1);
        break;
#endif
    }
}

int menu_track(WORD ws, WORD mx, WORD my)
{
    WSP *s = &G.ws[ws];
    SURFACE *sf = &g_surf[ws];
    OBJECT *tree = ws_menu_tree(ws);
    WORD title, vh = ctx_vh(ws), mb, ks;
    GRECT br, gr;
    char txt[20];

    badge_rect(ws, &br, &gr, txt);
    if (rc_inside(mx, my, &br) && !rc_inside(mx, my, &gr)) {   /* the name: popup */
        ws_popup(ws, br.g_x + br.g_w - gr.g_w);
        return 1;
    }
    if (rc_inside(mx, my, &gr)) {           /* the depth gadget: next workspace */
        /* Switch on the press, not the release: while programs are busy
         * drawing, the screen lock is held and the server may only see the
         * button late.  The pressed look is drawn only if the screen is free
         * right now (try-lock), so a busy program never delays the switch. */
        static ULONG last_t;
        WORD n = ws_neighbour(ws, 1);
        GRECT inner;
        if (g_hz200 - last_t < 60) {        /* a second press within 300 ms */
            do { get_mouse(ws, &mx, &my, &mb, &ks); aes_sleep(20); } while (mb & 1);
            return 1;
        }
        inner.g_x = 0; inner.g_y = 0; inner.g_w = sf->w; inner.g_h = s->mbh - 1;
        if (mtx_lock(&s->scr, 0)) {
            xv_mouse_off(vh); xv_clip(vh, &inner);
            draw_depth_gadget(ws, vh, &gr, 1);
            xv_clip(vh, NULL); xv_mouse_on(vh);
            mtx_unlock(&s->scr);
        }
        xlog("BADGE", ws, n, 0, 0);
        /* Amiga style: an inactive screen comes to the front (and is
         * active); the active one goes to the back of the stack, which
         * brings up the next one - so presses step through the stack */
        if (ws != g_front) ws_switch(ws);
        else if (n != ws) ws_lower(ws);
        do { get_mouse(ws, &mx, &my, &mb, &ks); aes_sleep(20); } while (mb & 1);
        last_t = g_hz200;                   /* measured from the release */
        s->want_redraw_bar = 1;             /* gadget back up, whenever free */
        return 1;
    }
    title = menu_title_at(ws, mx, my);
    if (!tree || title == NIL) return 0;
    {
        APP *ma = app_by_apid(s->menu_apid);
        if (ma && ma->blocked) {             /* its dialog is up: menus wait */
            WIN *d = win_get(ma->dlg);
            ste_sound(STE_SND_CLICK);
            if (d && win_top(ws) != d->handle) win_set_top(d);
            do { get_mouse(ws, &mx, &my, &mb, &ks); aes_sleep(20); } while (mb & 1);
            return 1;
        }
    }
    if (!mtx_lock(&s->scr, 0)) return 0;
    th_menu_map(ws, vh, 1);

    while (title != NIL) {
        WORD k = child_pos(tree, THEACTIVE, title);
        WORD box = nth_child(tree, menu_screen_box(tree), k);
        WORD bx, by, sel, change;
        GRECT area;
        MFDB save;
        DESKMENU *dm = NULL;
        OBJECT *t = tree;
        WORD tb = box;

        if (box == NIL) break;
        tree[title].ob_state |= OS_SELECTED;
        redraw_title(ws, tree, title, vh);

        ob_offset(tree, title, &bx, &by);
        by = s->mbh;
        if (k == 0 && tree != bmenu[ws]) {
            dm = kalloc(sizeof *dm);
            if (dm) { build_desk(ws, tree, box, dm, bx, by); t = dm->ob; tb = 0; }
        }
        if (t == tree) {
            WORD px, py;
            ob_offset(tree, ob_parent(tree, box), &px, &py);
            tree[box].ob_x = bx - px;
            if (bx + tree[box].ob_width > sf->w) tree[box].ob_x = sf->w - tree[box].ob_width - 1 - px;
            tree[box].ob_y = by - py;
        } else if (bx + t[0].ob_width > sf->w) t[0].ob_x = sf->w - t[0].ob_width - 1;

        ob_offset(t, tb, &area.g_x, &area.g_y);
        area.g_x -= 1; area.g_y -= 1;
        area.g_w = t[tb].ob_width + 4; area.g_h = t[tb].ob_height + 4;
        ws_save_area(ws, vh, &area, &save);
        ob_draw(t, tb, 1, &area, vh);

        sel = track_box(ws, vh, t, tb, &change, tree, title);

        if (save.fd_addr) ws_restore_area(vh, &area, &save);
        else { th_menu_map(ws, vh, 0); expose_area(ws, &area); th_menu_map(ws, vh, 1); }

        if (change != NIL) {
            tree[title].ob_state &= ~OS_SELECTED;
            redraw_title(ws, tree, title, vh);
            title = change;
            if (dm) kfree(dm);
            continue;
        }
        if (sel == NIL) {
            tree[title].ob_state &= ~OS_SELECTED;
            redraw_title(ws, tree, title, vh);
        } else if (tree == bmenu[ws] || (dm && (dm->apid[sel] == -3 || dm->apid[sel] == -4))) {
            tree[title].ob_state &= ~OS_SELECTED;
            redraw_title(ws, tree, title, vh);
            th_menu_map(ws, vh, 0);
            mtx_unlock(&s->scr);
            if (tree == bmenu[ws]) builtin_action(ws, sel);
            else if (dm->apid[sel] == -3) srv_start_program(ws);
            else srv_open_desktop(ws);
            mtx_lock(&s->scr, -1);
            th_menu_map(ws, vh, 1);
        } else if (dm && dm->apid[sel] >= 0) {
            tree[title].ob_state &= ~OS_SELECTED;
            redraw_title(ws, tree, title, vh);
            th_menu_map(ws, vh, 0);
            mtx_unlock(&s->scr);
            activate_app(ws, dm->apid[sel]);
            mtx_lock(&s->scr, -1);
            th_menu_map(ws, vh, 1);
        } else {
            WORD item = dm ? tree[box].ob_head : sel;
            /* title stays highlighted until the app calls menu_tnormal */
            xlog("MN_SELECT", title, item, s->menu_apid, 0);
            send_msg8(s->menu_apid, MN_SELECTED, title, item,
                      (WORD)((ULONG)tree >> 16), (WORD)(ULONG)tree, box);
        }
        if (dm) kfree(dm);
        break;
    }
    th_menu_map(ws, vh, 0);
    mtx_unlock(&s->scr);
    do { get_mouse(ws, &mx, &my, &mb, &ks); aes_sleep(20); } while (mb & 1);
    return 1;
}

/* ------------------------------------------------------ menu_popup */
static WORD do_popup(MENU *me, WORD x, WORD y, MENU *out)
{
    APP *a = cur_app();
    WORD ws = app_ws(a), vh = ctx_vh(ws), sel, chg, px, py;
    WSP *s = &G.ws[ws];
    SURFACE *sf = &g_surf[ws];
    OBJECT *t = me->mn_tree;
    WORD box = me->mn_menu;
    GRECT area;
    MFDB save;

    if (!t) return 0;
    ob_offset(t, ob_parent(t, box), &px, &py);
    if (me->mn_item > 0) y -= t[me->mn_item].ob_y;
    if (x + t[box].ob_width > sf->w) x = sf->w - t[box].ob_width - 2;
    if (y + t[box].ob_height > sf->h) y = sf->h - t[box].ob_height - 2;
    if (y < s->mbh) y = s->mbh;
    t[box].ob_x = x - (ob_parent(t, box) != NIL ? px : 0);
    t[box].ob_y = y - (ob_parent(t, box) != NIL ? py : 0);

    mtx_lock(&s->scr, -1);
    mtx_lock(&s->mctrl, -1);
    s->mctrl_apid = a ? a->apid : 0;
    ob_offset(t, box, &area.g_x, &area.g_y);
    area.g_x -= 1; area.g_y -= 1; area.g_w = t[box].ob_width + 4; area.g_h = t[box].ob_height + 4;
    ws_save_area(ws, vh, &area, &save);
    th_menu_map(ws, vh, 1);
    ob_draw(t, box, MAX_DEPTH, &area, vh);
    sel = track_box(ws, vh, t, box, &chg, NULL, NIL);
    th_menu_map(ws, vh, 0);
    if (save.fd_addr) ws_restore_area(vh, &area, &save);
    else expose_area(ws, &area);
    s->mctrl_apid = -1;
    mtx_unlock(&s->mctrl);
    mtx_unlock(&s->scr);
    {
        WORD mx, my, mb, ks;
        do { get_mouse(ws, &mx, &my, &mb, &ks); aes_sleep(20); } while (mb & 1);
        if (out) { *out = *me; out->mn_item = sel; out->mn_keystate = ks; }
    }
    return sel != NIL;
}

/* ------------------------------------------------------------ dispatch */
WORD menu_dispatch(WORD op, WORD *in, WORD *out, void **ain, void **aout)
{
    APP *a = cur_app();
    WORD ws = app_ws(a);
    WSP *s = &G.ws[ws];
    OBJECT *tree = ain[0];
    (void)out; (void)aout;

    switch (op) {
    case 30:                                         /* menu_bar */
        if (in[0] == -1) return s->menu_apid;
        if (!a) return 0;
        if (in[0] == 1 && tree) {
            a->menu = tree;
            s->menu_apid = a->apid;
            menu_draw_bar(ws);
        } else if (in[0] == 0) {
            a->menu = NULL;
            if (s->menu_apid == a->apid) { s->menu_apid = -1; ws_pick_menu(ws); menu_draw_bar(ws); }
        }
        return 1;
    case 31:
        if (!tree) return 0;
        if (in[1]) tree[in[0]].ob_state |= OS_CHECKED; else tree[in[0]].ob_state &= ~OS_CHECKED;
        return 1;
    case 32: {
        WORD item = in[0] & 0x7FFF;
        if (!tree) return 0;
        if (in[1]) tree[item].ob_state &= ~OS_DISABLED; else tree[item].ob_state |= OS_DISABLED;
        if ((in[0] & 0x8000) && ws_menu_tree(ws) == tree) menu_draw_bar(ws);
        return 1;
    }
    case 33:                                         /* menu_tnormal */
        if (!tree) return 0;
        if (in[1]) tree[in[0]].ob_state &= ~OS_SELECTED; else tree[in[0]].ob_state |= OS_SELECTED;
        if (ws_menu_tree(ws) == tree && mtx_lock(&s->scr, -1)) {
            th_menu_map(ws, ctx_vh(ws), 1);
            redraw_title(ws, tree, in[0], ctx_vh(ws));
            th_menu_map(ws, ctx_vh(ws), 0);
            mtx_unlock(&s->scr);
        }
        return 1;
    case 34:
        if (!tree || !ain[1]) return 0;
        kstrcpy(ob_string(&tree[in[0]]), ain[1]);
        return 1;
    case 35: {                                       /* menu_register */
        APP *t = in[0] < 0 ? a : app_by_apid(in[0]);
        if (!t || !ain[0]) return -1;
        kstrncpy0(t->regname, ain[0], sizeof t->regname);
        return t->apid;
    }
    case 36: return do_popup(ain[0], in[0], in[1], ain[1]);
    case 37: case 38: return 0;
    case 39:
        if (ain[0]) {
            LONG *ms = ain[0];
            ms[0] = 200; ms[1] = 10000; ms[2] = 250; ms[3] = 0; ms[4] = 16;
        }
        return 1;
    }
    return 0;
}
