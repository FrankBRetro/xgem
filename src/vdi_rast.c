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
 * vdi_rast.c - raster operations, all expressed as blitter jobs.
 *
 * Rectangle fills  -> halftone (pattern) jobs, one per plane, or a single
 *                     job across all interleaved planes when word aligned.
 * Copies/scrolls   -> source jobs with skew/FXSR and correct direction
 *                     for overlapping areas (window moves, scrolling).
 * Expansion        -> mono -> colour (text, icons, vrt_cpyfm) with a
 *                     per-plane logic op chosen from fg/bg colour bits.
 * Spans            -> blitter when long, tight CPU loop when short (the
 *                     job setup costs more than ~4 words of CPU work).
 */
#include "vdi.h"

static const UWORD solid16[16] = {
    0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,
    0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0xFFFF
};

void bm_from_surface(BITMAP *b, const SURFACE *s)
{
    b->base = s->base; b->w = s->w; b->h = s->h; b->planes = s->planes;
    b->bpl = s->bpl; b->interleave = 1; b->plane_off = 2; b->stride = s->hwplanes;
    b->chunky = s->chunky;
    b->pen0 = s->chunky ? (UWORD)s->hwpal[0] : 0;
}

int bm_from_mfdb(BITMAP *b, const MFDB *m, const SURFACE *screen)
{
    if (!m || !m->fd_addr) { bm_from_surface(b, screen); return 1; }
    if (m->fd_wdwidth <= 0) return 0;
    b->base = m->fd_addr; b->w = m->fd_w; b->h = m->fd_h; b->planes = m->fd_nplanes;
    b->stride = m->fd_nplanes;
    b->chunky = 0; b->pen0 = 0;
    if (m->fd_nplanes == 16 && !m->fd_stand) {           /* true colour, device format */
        b->chunky = 1;
        b->pen0 = screen->chunky ? (UWORD)screen->hwpal[0] : 0xFFFF;
        b->interleave = 1; b->plane_off = 2; b->stride = 16;
        b->bpl = m->fd_wdwidth * 32;
        return 1;
    }
    if (m->fd_nplanes < 1 || m->fd_nplanes > 8) return 0;
    if (m->fd_stand && m->fd_nplanes > 1) {
        b->interleave = 0;
        b->bpl = m->fd_wdwidth * 2;
        b->plane_off = (long)m->fd_wdwidth * 2 * m->fd_h;
    } else {
        b->interleave = 1;
        b->bpl = m->fd_wdwidth * 2 * m->fd_nplanes;
        b->plane_off = 2;
    }
    return 1;
}

static inline UWORD *bm_addr(const BITMAP *b, WORD wx, WORD y, WORD k)
{
    char *p = (char *)b->base + (long)y * b->bpl;
    if (b->interleave) p += ((long)wx * b->stride + k) * 2;
    else               p += (long)k * b->plane_off + (long)wx * 2;
    return (UWORD *)p;
}
static inline WORD bm_xstep(const BITMAP *b) { return b->interleave ? b->stride * 2 : 2; }

static UBYTE fill_op(WORD mode, int bit)
{
    switch (mode) {
    case MD_TRANS: return bit ? 7 : 4;
    case MD_XOR:   return 6;
    case MD_ERASE: return bit ? 13 : 1;
    default:       return bit ? 3 : 0;
    }
}

/* ------------------------------------------- 16-bit packed pixels
 * Falcon true colour: one word per pixel.  Pattern bits pick the pen's
 * colour or (replace mode) pen 0's; XOR inverts every bit.  Word-wide
 * copies and solid fills still go to the BLiTTER as a one-plane bitmap
 * sixteen times as wide - no shifting is ever needed.                 */
static inline UWORD *ck_addr(const BITMAP *b, WORD x, WORD y)
{
    return (UWORD *)((char *)b->base + (long)y * b->bpl) + x;
}

static void ck_span(BITMAP *b, WORD x1, WORD x2, WORD y, UWORD pat, WORD pixel, WORD mode)
{
    UWORD *p = ck_addr(b, x1, y), fg = (UWORD)pixel, bg = b->pen0;
    WORD x;
    for (x = x1; x <= x2; x++, p++) {
        int bit = (pat >> (15 - (x & 15))) & 1;
        switch (mode) {
        case MD_TRANS: if (bit) *p = fg; break;
        case MD_XOR:   if (bit) *p = (UWORD)~*p; break;
        case MD_ERASE: if (!bit) *p = fg; break;
        default:       *p = bit ? fg : bg; break;
        }
    }
}

/* the same memory seen as a 1-plane bitmap, 16 bits per pixel */
static void ck_as_plane(const BITMAP *b, BITMAP *o)
{
    *o = *b;
    o->planes = 1; o->stride = 1; o->chunky = 0;
    o->w = (WORD)(b->w * 16 > 32767 ? 32767 : b->w * 16);
}

static void ck_fill(BITMAP *b, WORD x1, WORD y1, WORD x2, WORD y2,
                    WORD pixel, const UWORD *pat, WORD mode)
{
    WORD y, i;
    int solid = 1;
    for (i = 0; i < 16; i++) if (pat[i] != 0xFFFF) { solid = 0; break; }
    if (solid && mode == MD_REPLACE && (x2 - x1) >= 7) {
        BITMAP o;
        UWORD ht[16];
        for (i = 0; i < 16; i++) ht[i] = (UWORD)pixel;
        ck_as_plane(b, &o);
        rast_fill(&o, (WORD)(x1 * 16), y1, (WORD)(x2 * 16 + 15), y2, 1, ht, 1, MD_REPLACE);
        return;
    }
    for (y = y1; y <= y2; y++) ck_span(b, x1, x2, y, pat[y & 15], pixel, mode);
}

/* --------------------------------------------------------------- fills */
void rast_fill(BITMAP *b, WORD x1, WORD y1, WORD x2, WORD y2,
               WORD pixel, const UWORD *pat, WORD patplanes, WORD mode)
{
    BJOB j;
    WORD k, w0 = x1 >> 4, w1 = x2 >> 4;
    UWORD xc = w1 - w0 + 1;

    if (x1 > x2 || y1 > y2) return;
    if (!pat) { pat = solid16; patplanes = 1; }
    if (b->chunky) { ck_fill(b, x1, y1, x2, y2, pixel, pat, mode); return; }

    j.em1 = 0xFFFF >> (x1 & 15);
    j.em2 = 0xFFFF;
    j.em3 = 0xFFFF << (15 - (x2 & 15));
    j.hop = HOP_HT;
    j.skew = 0;
    j.sxinc = j.syinc = 0;
    j.src = NULL;
    j.ycount = y2 - y1 + 1;
    j.line = y1 & 15;

    /* Fast path: word-aligned span, same op on every plane, interleaved
     * screen -> one job sweeps all planes (great for clears/inverts).   */
    if (b->interleave && patplanes == 1 && j.em1 == 0xFFFF && j.em3 == 0xFFFF) {
        UWORD allbits = (1 << b->planes) - 1;
        int uniform = (mode == MD_XOR) || ((pixel & allbits) == 0) || ((pixel & allbits) == allbits);
        if (uniform && b->planes > 1 && b->stride == b->planes) {
            kmemcpy(j.ht, pat, sizeof j.ht);
            j.op = fill_op(mode, pixel & 1);
            j.xcount = xc * b->planes;
            j.dxinc = 2;
            j.dyinc = b->bpl - (j.xcount - 1) * 2;
            j.dst = bm_addr(b, w0, y1, 0);
            blt_run(&j);
            return;
        }
    }

    if (xc == 1) j.em1 &= j.em3;
    j.xcount = xc;
    j.dxinc = bm_xstep(b);
    j.dyinc = b->bpl - (xc - 1) * j.dxinc;
    for (k = 0; k < b->planes; k++) {
        const UWORD *pp = (patplanes > 1) ? pat + 16 * (k % patplanes) : pat;
        kmemcpy(j.ht, pp, sizeof j.ht);
        j.op = (patplanes > 1 && mode == MD_REPLACE) ? 3 : fill_op(mode, (pixel >> k) & 1);
        j.dst = bm_addr(b, w0, y1, k);
        blt_run(&j);
    }
}

/* ------------------------------------------------- copy one plane pair */
static void blit_plane(BITMAP *s, WORD sk, BITMAP *d, WORD dk,
                       WORD sx, WORD sy, WORD dx, WORD dy, WORD w, WORD h, UBYTE op)
{
    BJOB j;
    WORD sstep = bm_xstep(s), dstep = bm_xstep(d);
    int backward = 0;

    if (w <= 0 || h <= 0) return;
    if (s->base == d->base && (dy > sy || (dy == sy && dx > sx))) backward = 1;

    j.hop = HOP_SRC;
    j.op = op;
    j.em2 = 0xFFFF;
    j.ycount = h;
    j.line = 0;

    if (!backward) {
        WORD dl0 = dx >> 4, dl1 = (dx + w - 1) >> 4;
        WORD ds = (dx & 15) - (sx & 15);
        UWORD xc = dl1 - dl0 + 1;
        int fx = ds < 0;
        WORD reads = xc + fx;
        j.skew = (UBYTE)((ds & 15) | (fx ? SK_FXSR : 0));
        j.em1 = 0xFFFF >> (dx & 15);
        j.em3 = 0xFFFF << (15 - ((dx + w - 1) & 15));
        if (xc == 1) j.em1 &= j.em3;
        j.xcount = xc;
        j.sxinc = sstep;
        j.syinc = s->bpl - (reads - 1) * sstep;
        j.dxinc = dstep;
        j.dyinc = d->bpl - (xc - 1) * dstep;
        j.src = bm_addr(s, sx >> 4, sy, sk);
        j.dst = bm_addr(d, dl0, dy, dk);
    } else {
        WORD ex = dx + w - 1, sxe = sx + w - 1;
        WORD dl0 = dx >> 4, dr = ex >> 4;
        WORD ds = (ex & 15) - (sxe & 15);
        UWORD xc = dr - dl0 + 1;
        int fx = ds >= 0;
        WORD reads = xc + fx;
        j.skew = (UBYTE)((fx ? ds : ds + 16) | (fx ? SK_FXSR : 0));
        j.em1 = 0xFFFF << (15 - (ex & 15));
        j.em3 = 0xFFFF >> (dx & 15);
        if (xc == 1) j.em1 &= j.em3;
        j.xcount = xc;
        j.sxinc = -sstep;
        j.syinc = -s->bpl + (reads - 1) * sstep;
        j.dxinc = -dstep;
        j.dyinc = -d->bpl + (xc - 1) * dstep;
        j.src = bm_addr(s, sxe >> 4, sy + h - 1, sk);
        j.dst = bm_addr(d, dr, dy + h - 1, dk);
    }
    blt_run(&j);
}

void rast_copy(BITMAP *src, BITMAP *dst, WORD sx, WORD sy, WORD dx, WORD dy,
               WORD w, WORD h, WORD op)
{
    WORD k, n = kmin(src->planes, dst->planes);

    if (src->chunky || dst->chunky) {               /* word per pixel: no shifts */
        BITMAP s2, d2;
        if (!src->chunky || !dst->chunky) return;   /* formats must match */
        ck_as_plane(src, &s2); ck_as_plane(dst, &d2);
        blit_plane(&s2, 0, &d2, 0, (WORD)(sx * 16), sy, (WORD)(dx * 16), dy, (WORD)(w * 16), h, (UBYTE)op);
        return;
    }

    /* Interleaved, same geometry, word aligned, plain copy: one job over
     * all planes at once (typical for scrolling a whole window line).   */
    if (src->interleave && dst->interleave && src->planes == dst->planes
        && src->stride == src->planes && dst->stride == dst->planes
        && ((sx | dx) & 15) == 0 && (w & 15) == 0 && op == 3
        && !(src->base == dst->base && dy == sy && dx > sx)) {
        BITMAP s2 = *src, d2 = *dst;
        WORD p = src->planes;
        s2.planes = d2.planes = 1;          /* treat planes as extra words */
        s2.stride = d2.stride = 1;
        blit_plane(&s2, 0, &d2, 0, sx * p, sy, dx * p, dy, w * p, h, 3);
        return;
    }
    for (k = 0; k < n; k++)
        blit_plane(src, k, dst, k, sx, sy, dx, dy, w, h, (UBYTE)op);
}

void rast_expand(BITMAP *src, BITMAP *dst, WORD sx, WORD sy, WORD dx, WORD dy,
                 WORD w, WORD h, WORD mode, WORD fgpix, WORD bgpix)
{
    WORD k;
    if (dst->chunky) {                                  /* mono -> true colour */
        WORD y, x;
        for (y = 0; y < h; y++) {
            const UWORD *sl = bm_addr(src, 0, sy + y, 0);
            UWORD *p = ck_addr(dst, dx, dy + y);
            for (x = 0; x < w; x++, p++) {
                WORD xx = sx + x;
                int bit = (*(const UWORD *)((const char *)sl + (long)(xx >> 4) * bm_xstep(src)) >> (15 - (xx & 15))) & 1;
                switch (mode) {
                case MD_TRANS: if (bit) *p = (UWORD)fgpix; break;
                case MD_XOR:   if (bit) *p = (UWORD)~*p; break;
                case MD_ERASE: if (!bit) *p = (UWORD)fgpix; break;
                default:       *p = (UWORD)(bit ? fgpix : bgpix); break;
                }
            }
        }
        return;
    }
    for (k = 0; k < dst->planes; k++) {
        int f = (fgpix >> k) & 1, b = (bgpix >> k) & 1;
        UBYTE op;
        switch (mode) {
        case MD_TRANS: op = f ? 7 : 4; break;
        case MD_XOR:   op = 6; break;
        case MD_ERASE: op = f ? 13 : 1; break;
        default:       op = f ? (b ? 15 : 3) : (b ? 12 : 0); break;
        }
        blit_plane(src, 0, dst, k, sx, sy, dx, dy, w, h, op);
    }
}

/* ------------------------------------------------------------- spans */
void rast_hline(BITMAP *b, WORD x1, WORD x2, WORD y, WORD pixel, UWORD pat, WORD mode)
{
    WORD k, w0, w1, step;
    UWORD em1, em3;

    if (x1 > x2) { WORD t = x1; x1 = x2; x2 = t; }
    if (b->chunky) { ck_span(b, x1, x2, y, pat, pixel, mode); return; }
    if (x2 - x1 >= 96 && g_blit_on && !g_split) {
        UWORD p16[16];
        for (k = 0; k < 16; k++) p16[k] = pat;
        rast_fill(b, x1, y, x2, y, pixel, p16, 1, mode);
        return;
    }
    w0 = x1 >> 4; w1 = x2 >> 4; step = bm_xstep(b) / 2;
    em1 = 0xFFFF >> (x1 & 15);
    em3 = 0xFFFF << (15 - (x2 & 15));
    for (k = 0; k < b->planes; k++) {
        UWORD *p = bm_addr(b, w0, y, k);
        int bit = (pixel >> k) & 1;
        WORD wx;
        for (wx = w0; wx <= w1; wx++, p += step) {
            UWORD m = 0xFFFF, r;
            if (wx == w0) m &= em1;
            if (wx == w1) m &= em3;
            switch (mode) {
            case MD_TRANS: r = bit ? (*p | pat) : (*p & ~pat); break;
            case MD_XOR:   r = *p ^ pat; break;
            case MD_ERASE: r = bit ? (*p | ~pat) : (*p & pat); break;
            default:       r = bit ? pat : 0; break;
            }
            *p = (*p & ~m) | (r & m);
        }
    }
}

void rast_pixel(BITMAP *b, WORD x, WORD y, WORD pixel, WORD mode)
{
    WORD k;
    UWORD m = 0x8000 >> (x & 15);
    if (b->chunky) {
        UWORD *p = ck_addr(b, x, y);
        *p = mode == MD_XOR ? (UWORD)~*p : (UWORD)pixel;
        return;
    }
    for (k = 0; k < b->planes; k++) {
        UWORD *p = bm_addr(b, x >> 4, y, k);
        int bit = (pixel >> k) & 1;
        switch (mode) {
        case MD_XOR:   *p ^= m; break;
        case MD_TRANS:
        case MD_ERASE: if (bit) *p |= m; else *p &= ~m; break;
        default:       if (bit) *p |= m; else *p &= ~m; break;
        }
    }
}

WORD rast_getpixel(BITMAP *b, WORD x, WORD y)
{
    WORD k, v = 0;
    UWORD m = 0x8000 >> (x & 15);
    if (b->chunky) return (WORD)*ck_addr(b, x, y);
    for (k = 0; k < b->planes; k++)
        if (*bm_addr(b, x >> 4, y, k) & m) v |= 1 << k;
    return v;
}

/* vr_trnfm: standard (plane after plane) <-> device (interleaved). */
void rast_transform(const MFDB *src, MFDB *dst)
{
    const UWORD *s = src->fd_addr;
    UWORD *d = dst->fd_addr;
    long wpl = src->fd_wdwidth, h = src->fd_h, planes = src->fd_nplanes;
    long y, x, k, plane = wpl * h;

    if (planes == 16) {                 /* true colour: 16 planes <-> packed words */
        long n = wpl * 16 * h, i;
        if (s == d) { dst->fd_stand = !src->fd_stand; return; }
        if (src->fd_stand) {
            long pl = wpl * h;             /* words per plane */
            for (i = 0; i < n; i++) {
                long wi = i >> 4;
                UWORD m = (UWORD)(0x8000 >> (i & 15)), v = 0;
                for (k = 0; k < 16; k++) if (s[k * pl + wi] & m) v |= (UWORD)(1 << k);
                d[i] = v;
            }
        } else {
            long pl = wpl * h;
            kmemset(d, 0, pl * 32);
            for (i = 0; i < n; i++) {
                long wi = i >> 4;
                UWORD m = (UWORD)(0x8000 >> (i & 15)), v = s[i];
                for (k = 0; k < 16; k++) if (v & (1 << k)) d[k * pl + wi] |= m;
            }
        }
        dst->fd_stand = !src->fd_stand;
        return;
    }
    if (planes == 1 || s == d) {
        if (s != d) kmemcpy(d, s, plane * 2);
        dst->fd_stand = !src->fd_stand;
        return;
    }
    if (src->fd_stand) {
        for (y = 0; y < h; y++)
            for (x = 0; x < wpl; x++)
                for (k = 0; k < planes; k++)
                    d[(y * wpl + x) * planes + k] = s[k * plane + y * wpl + x];
    } else {
        for (y = 0; y < h; y++)
            for (x = 0; x < wpl; x++)
                for (k = 0; k < planes; k++)
                    d[k * plane + y * wpl + x] = s[(y * wpl + x) * planes + k];
    }
    dst->fd_stand = !src->fd_stand;
}
