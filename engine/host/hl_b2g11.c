// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) NATIVE batch 2, group g11: hot game functions of the HOT120 tail answered natively, one unit each, in this
   file (its own switches and counters; the shared hl_math.c stays as it is). Notes: docs/native-engine/b2-g11.md.

   Units:
     xfrec  0x8027d040  the transform-record builder (hl/math/XfRec.h): 0x200 bytes of matrices and inverse blocks built from eight vector
                        arguments, then the guest's hash of those bytes (0x812bb500, kept translated and called after the native stores)

   HL_B2G11=xfrec      the units named (a list, or "all") native; HL_B2G11_XFREC=0|1 the one unit off / on
   HL_MATH=0           nothing native (hl_math.c's switch, read here too)
   Off by default (the gate's hash is a placeholder, TO RETAKE from the integrator's one check build). The write-log replay check of the
   generic module (hl_replay.c): HL_REPLAY=0x8027d040 (or all) in a check build; every store goes through hl_replay_store.
   A call is declined (the translated function runs, nothing written, the Ctx untouched) for an FPCR with a bit but FZ set, an output that
   overlaps the caller's argument words or the function's own frame, or any value outside the exact rules.
   Counters every 10 s and at exit. */
#include "hl_host.h"
#include "hl/c/hl_b2g11.h"
#include "hl_guest.h"
#include "hl_replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define FPCR_FZ (1ull << 24)
#define FPSR_IXC 0x10ull

enum { XFREC, B2G11_UNITS };

typedef struct {
    const char *name, *env;
    uint64_t guest;
    int on;
    A64Fn translated;
    volatile LONG64 calls, answered, d_fpcr, d_overlap, d_value;
} B2Unit;

static B2Unit units[B2G11_UNITS] = {
    [XFREC] = {.name = "xfrec", .env = "HL_B2G11_XFREC", .guest = 0x8027d040ULL},
};
static A64Fn t_hash;   /* the callee kept translated: 0x812bb500 (a 64-bit hash of x1 bytes at x0) */
static volatile LONG started;
static _Thread_local int bypass;   /* the translated function runs on this thread: the gate says 0 */

static int listed(const char *list, const char *name) {
    if (!strcmp(list, "all")) return 1;
    const size_t n = strlen(name);
    for (const char *p = list; *p;) {
        while (*p == ',' || *p == ' ') p++;
        size_t k = 0;
        while (p[k] && p[k] != ',' && p[k] != ' ') k++;
        if (k == n && !_strnicmp(p, name, n)) return 1;
        p += k;
    }
    return 0;
}

static void start(void);
static void report(int force);
static void report_at_exit(void) { report(1); }

/* a store of the native: logged while it is replayed (host/hl_replay.c), else the plain guest store with its page marks */
static void gstore(uint64_t a, const void *p, uint32_t n) { hl_replay_store(a, p, n); }

static void zero_upper_d8_d15(Ctx *c, unsigned from, unsigned to) {
    for (unsigned i = from; i < to; i++) memset((char *)c->vreg[i] + 8, 0, 8);
}

/* ---- xfrec: 0x8027d040(x0 record, w1, w2, v0..v7 eight vectors, two floats on the caller's stack at sp + 0 and sp + 8) ----
   Results: x0 = the hash of the record's first 0x200 bytes, which the guest also stores at +0x200; memory: the ranges of
   hl_b2g11_xfrec_ranges and +0x200. The guest saves and restores x19-x21, x28, x29, x30 and d8-d15 (their upper halves come back zero: an
   LDP of D registers); its frame (sp - 0x190 .. sp) is dead data below the entry stack pointer. The vector results stay in scratch registers
   only. The tail reads back what 814e6be0 stored, which the kernel holds in its own copy. */
static int native_xfrec(Ctx *c, void *user) {
    (void)user;
    B2Unit *u = &units[XFREC];
    if (started != 1) start();
    if (!t_hash) return 0;
    if (c->fpcr & ~FPCR_FZ) { InterlockedIncrement64(&u->d_fpcr); return 0; }
    const uint64_t x0 = c->x[0], sp0 = c->x[31];
    if (x0 < sp0 + 16 && x0 + 0x208 > sp0 - 0x190) { InterlockedIncrement64(&u->d_overlap); return 0; }   /* the record against the frame and the argument words */
    hl_b2g11_xfrec_args a;
    memcpy(a.v, c->vreg, sizeof a.v);   /* v0..v7 are the first eight registers, 16 bytes each */
    a.w1 = (uint32_t)c->x[1];
    a.w2 = (uint32_t)c->x[2];
    memcpy(&a.arg0, GP(sp0), 4);
    memcpy(&a.arg1, GP(sp0 + 8), 4);
    a.fz = (c->fpcr & FPCR_FZ) != 0;
    uint8_t rec[0x200];
    if (hl_b2g11_xfrec(&a, rec)) { InterlockedIncrement64(&u->d_value); return 0; }
    /* committed: the guest's stores, then its call of the hash over the record as it now is */
    for (int i = 0; i < 5; i++) gstore(x0 + hl_b2g11_xfrec_ranges[i][0], rec + hl_b2g11_xfrec_ranges[i][0], hl_b2g11_xfrec_ranges[i][1] - hl_b2g11_xfrec_ranges[i][0]);
    uint64_t h;
    {
        const Ctx keep = *c;
        c->x[0] = x0;
        c->x[1] = 0x200;
        t_hash(c);
        h = c->x[0];
        *c = keep;
    }
    gstore(x0 + 0x200, &h, 8);
    c->x[0] = h;
    c->fpsr |= FPSR_IXC;
    zero_upper_d8_d15(c, 8, 16);
    return 1;
}

/* the replay check (host/hl_replay.c, docs/native-engine/replay.md): HL_REPLAY=0x8027d040 in a check build. The function returns x0 (the hash). */
HL_REPLAY_UNIT(xfrec_replay, 0x8027d040ULL, "xfrec", native_xfrec, NULL, HLR_X0, 0, 0, NULL)

static void report(int force) {
    static volatile LONG64 last;
    const int64_t now = hos_now_ns(), was = last;
    if (!force && (now - was < 10000000000LL || InterlockedCompareExchange64(&last, now, was) != was)) return;
    for (int i = 0; i < B2G11_UNITS; i++) {
        const B2Unit *u = &units[i];
        if (u->calls)
            hos_log("hl b2g11: %s: calls %lld native %lld declined %lld (fpcr %lld, overlap %lld, value %lld)", u->name, (long long)u->calls,
                    (long long)u->answered, (long long)(u->d_fpcr + u->d_overlap + u->d_value), (long long)u->d_fpcr, (long long)u->d_overlap,
                    (long long)u->d_value);
    }
}

static int mode = 1;
static const char *chosen;
extern volatile int hl_gate_on_8027d040;
__attribute__((constructor)) static void hl_b2g11_switches(void) {
    const char *m = getenv("HL_MATH");
    mode = m && m[0] ? atoi(m) : 1;
    chosen = getenv("HL_B2G11");
    if (chosen && !chosen[0]) chosen = NULL;
    for (int i = 0; i < B2G11_UNITS; i++) {
        B2Unit *u = &units[i];
        u->on = mode != 0 && chosen && listed(chosen, u->name);
        const char *o = getenv(u->env);
        if (o && o[0]) u->on = atoi(o) != 0 && mode != 0;
    }
    hl_gate_on_8027d040 = units[XFREC].on || hl_replay_wanted(&xfrec_replay);
}

static void start(void) {
    for (;;) {
        const LONG s = started;
        if (s == 1) return;
        if (s == 0 && InterlockedCompareExchange(&started, 2, 0) == 0) break;
        Sleep(0);
    }
    const int supported = hl_supported_build();
    t_hash = hl_translated(0x812bb500ULL);
    char line[256];
    int n = snprintf(line, sizeof line, "hl b2g11:");
    for (int i = 0; i < B2G11_UNITS; i++) {
        B2Unit *u = &units[i];
        u->translated = hl_translated(u->guest);
        if (!supported || !u->translated || !t_hash) u->on = 0;
        if (i == XFREC) hl_gate_on_8027d040 = u->on || hl_replay_wanted(&xfrec_replay);
        n += snprintf(line + n, sizeof line - n, " %s %s;", u->name, u->on ? "native" : "off");
    }
    if (!supported) snprintf(line + n, sizeof line - n, " (not the build the native engine's addresses are of)");
    hos_log("%s", line);
    atexit(report_at_exit);
    started = 1;
}

static int gate(B2Unit *u, int (*fn)(Ctx *, void *), Ctx *c) {
    if (bypass || !u->on) return 0;
    if (started != 1) start();
    if (!u->on) return 0;
    InterlockedIncrement64(&u->calls);
    const int done = fn(c, NULL);
    if (done) InterlockedIncrement64(&u->answered);
    report(0);
    return done;
}

/* 0x8027d040 has no gate elsewhere (placeholder hash, TO RETAKE: python -I nx2/hl_gates.py <gen> --hash 8027d040; until then the lift leaves the function alone) */
HL_GATE(8027d040, "00000000b2110001") {
    if (hl_replay_wanted(&xfrec_replay) && hl_replay_gate(&xfrec_replay, c)) return 1;
    return gate(&units[XFREC], native_xfrec, c);
}
