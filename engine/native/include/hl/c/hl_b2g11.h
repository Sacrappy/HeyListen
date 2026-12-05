// Copyright (C) 2026 Sacrappy

/* HeyListen native engine: the C surface of the NATIVE batch 2 group g11 kernels for the OS layer (engine/host/hl_b2g11.c). Pointers
   are host pointers to the guest's memory. */
#ifndef HL_C_B2G11_H
#define HL_C_B2G11_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* 0x8027d040 (hl/math/XfRec.h) */
typedef struct {
    float v[8][4];       /* v0..v7 at entry */
    uint32_t w1, w2;
    uint32_t arg0, arg1; /* the caller-stack words at entry sp + 0 and sp + 8 */
    int fz;
} hl_b2g11_xfrec_args;

/* the bytes of the record the guest writes before its hash call: [lo, hi) pairs */
extern const uint32_t hl_b2g11_xfrec_ranges[5][2];

/* 0 answered (out: 0x200 bytes, only the ranges above are filled), 1 a value outside the exact rules */
int hl_b2g11_xfrec(const hl_b2g11_xfrec_args *a, uint8_t *out);

#ifdef __cplusplus
}
#endif
#endif
