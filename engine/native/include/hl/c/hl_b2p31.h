// Copyright (C) 2026 Sacrappy

/* HeyListen native engine: the C types and entry point of the NATIVE batch 2 packet P31 kernel (hl/math/CurveKernels.h) for the OS
   layer (engine/host/hl_b2p31.c). The kernel reads nothing: the host reads the record, the cursor and the table entries the guest
   reads, and stores what the kernel returns. Result: 1 answered, 0 declined (nothing to undo). */
#ifndef HL_C_B2P31_H
#define HL_C_B2P31_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct HlB2P31In {
    float key;                     /* s0 */
    float lo, hi;                  /* the cursor's +0, +4 */
    int32_t index;                 /* the cursor's +8 */
    uint8_t armed;                 /* the cursor's +0x1c (nonzero: the coefficients are valid) */
    float coef[4];                 /* the cursor's +0xc, +0x10, +0x14, +0x18: D, C, B, A */
    float a, b, c0, c1;            /* the record's +0x24, +0x28; the table's +0, +4 (read when a segment is computed) */
    uint32_t n;                    /* the record's +0x12 (u16) */
    uint32_t u_i, v_i, u_j, v_j;   /* the entries index and index + 1 (time, value), as read: the host reads only what the guest reads */
} HlB2P31In;

typedef struct HlB2P31Out {
    float result;                  /* s0 */
    uint8_t stores;                /* 1: write coef[] at the cursor's +0xc..+0x18 and the armed byte 1 at +0x1c */
    float coef[4];
} HlB2P31Out;

int hl_b2p31_curve(const HlB2P31In *in, HlB2P31Out *out);

#ifdef __cplusplus
}
#endif
#endif
