// Copyright (C) 2026 Sacrappy

// HeyListen native engine: the C surface (hl/c/hl_b2g11.h) over the kernels of NATIVE batch 2, group g11.
#include "hl/c/hl_b2g11.h"

#include <cstring>

#include "hl/math/XfRec.h"

using namespace hl;

extern "C" {
const uint32_t hl_b2g11_xfrec_ranges[5][2] = {{0, 0xc}, {0x10, 0x1c}, {0x20, 0x30}, {0x38, 0x3c}, {0x40, 0x200}};
}

extern "C" int hl_b2g11_xfrec(const hl_b2g11_xfrec_args* a, uint8_t* out) {
    math::XfRecArgs k;
    std::memcpy(k.v, a->v, sizeof k.v);
    k.w1 = a->w1;
    k.w2 = a->w2;
    k.arg0 = a->arg0;
    k.arg1 = a->arg1;
    k.fz = a->fz != 0;
    return math::xfrec_build(k, out);
}
