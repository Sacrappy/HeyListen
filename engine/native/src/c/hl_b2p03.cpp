// Copyright (C) 2026 Sacrappy

// HeyListen native engine: the C surface (hl/c/hl_b2p03.h) over the kernels of NATIVE batch 2, packet P03.
#include "hl/c/hl_b2p03.h"

#include <cstring>

#include "hl/math/AnimRows.h"

using namespace hl;

namespace {
inline float rf(const uint8_t* p, int i) {
    float f;
    std::memcpy(&f, p + 4 * i, 4);
    return f;
}
inline void rf3(const uint8_t* p, float d[3]) {
    for (int i = 0; i < 3; i++) d[i] = rf(p, i);
}
inline void poly(const uint8_t* p, math::EvenPoly& e) {
    e.lead = rf(p, 0);
    for (int i = 0; i < 4; i++) e.c[i] = rf(p, 1 + i);
}
}   // namespace

extern "C" int hl_b2p03_anchor_offset(const hl_b2p03_anchor_args* a, float out[3]) {
    math::AnchorArgs k;
    rf3(a->vec, k.v);
    k.rotate = a->rotate;
    k.base_scale = a->base_scale;
    k.dt = a->dt;
    if (a->rotate) {
        for (int r = 0; r < 3; r++) std::memcpy(k.basis[r].v, a->rows + 16 * r, 16);
        rf3(a->row_scale, k.scale);
        rf3(a->ang_base, k.ang_base);
        rf3(a->ang_mul0, k.ang_mul0);
        rf3(a->ang_mul1, k.ang_mul1);
        rf3(a->shift, k.shift);
        poly(a->sin_poly, k.sin_poly);
        poly(a->cos_poly, k.cos_poly);
    }
    return math::anchor_offset(k, out);
}
