// Copyright (C) 2026 Sacrappy

/* HeyListen native engine: the C types and entry points of the RESCUE10 kernels for the OS layer (engine/host/hl_b2ee.c).
   Result of hl_b2ee_push: 0 answered (out.nstores stores to make, flags to add, x0 to set), else a decline code (HL_B2EE_*). */
#ifndef HL_C_B2EE_H
#define HL_C_B2EE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define HL_B2EE_ANSWERED 0
#define HL_B2EE_PROFILER 1  /* the profiler scope would call translated callees */
#define HL_B2EE_READ 2      /* a guest read outside guest memory */
#define HL_B2EE_OVERLAP 3   /* a store would land on bytes the guest reads after it, or on its frame */
#define HL_B2EE_VALUE 4     /* a value outside the exact rules */
#define HL_B2EE_BIG 5       /* more entries than the unit walks */

typedef struct HlB2EEMem {
    int (*read)(void *ctx, uint64_t addr, void *out, uint64_t n);   /* 1 when the range is guest memory */
    void *ctx;
} HlB2EEMem;

#define HL_B2EE_MAX_ENTRIES 1024
typedef struct HlB2EEStore {
    uint64_t addr;
    uint32_t len;   /* 4 or 16 */
    uint8_t bytes[16];
} HlB2EEStore;

/* 0x81b409e0: the vertex transform and push-out (hl/math/VertexPush.h). */
typedef struct HlB2EEPushOut {
    uint32_t nstores;
    HlB2EEStore stores[HL_B2EE_MAX_ENTRIES * 2];
    uint32_t fpsr_add;
    int set_x0;
    uint64_t x0val;
} HlB2EEPushOut;

int hl_b2ee_push(const HlB2EEMem *mem, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t tpidr, uint64_t sp, uint32_t s0bits, HlB2EEPushOut *out);

#ifdef __cplusplus
}
#endif
#endif
