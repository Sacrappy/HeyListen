// Copyright (C) 2026 Sacrappy

// HeyListen native engine: the C surface (hl/c/hl_b2p31.h) over hl/math/CurveKernels.h.
#include "hl/c/hl_b2p31.h"

#include "hl/math/CurveKernels.h"

extern "C" int hl_b2p31_curve(const HlB2P31In* in, HlB2P31Out* out) {
    hl::math::CurveInput k;
    k.key = in->key;
    k.cursor.lo = in->lo;
    k.cursor.hi = in->hi;
    k.cursor.index = in->index;
    k.cursor.armed = in->armed;
    for (int i = 0; i < 4; i++) k.cursor.coef[i] = in->coef[i];
    k.table.a = in->a;
    k.table.b = in->b;
    k.table.c0 = in->c0;
    k.table.c1 = in->c1;
    k.table.n = in->n;
    k.u_i = in->u_i;
    k.v_i = in->v_i;
    k.u_j = in->u_j;
    k.v_j = in->v_j;
    hl::math::CurveOutput o;
    const int done = hl::math::curve_eval(k, o);
    if (!done) return 0;
    out->result = o.result;
    out->stores = o.stores ? 1 : 0;
    for (int i = 0; i < 4; i++) out->coef[i] = o.coef[i];
    return 1;
}
