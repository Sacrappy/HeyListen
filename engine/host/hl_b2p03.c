// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) NATIVE batch 2, packet P03 (TRIAGE1): hot functions of the animated-object module answered natively, one unit
   each, in this file (its own switches and counters; the shared hl_math.c stays as it is). Notes: docs/native-engine/b2-p03.md.

   Units:
     anchor  0x81281850  the offset of an attachment point through two basis inverses (hl/math/AnimRows.h); the power function it calls
                         (the import stub 0x83c61d10) stays translated and is called back into on the guest's stack

   HL_B2P03=anchor     the units named (a list, or "all") native; HL_B2P03_ANCHOR=0|1 the one unit off / on
   HL_MATH=0           nothing native (hl_math.c's switch, read here too)
   Off by default; the gate's hash is a placeholder (TO RETAKE from the integrator's one check build: nx2/hl_gates.py <gen> --hash <addr>).
   The write-log replay check of the generic module (hl_replay.c): HL_REPLAY=0x81281850 (or all) in a check build; every store goes
   through hl_replay_store. A call is declined (the translated function runs, nothing written, the Ctx as at entry) for an FPCR with a
   bit but FZ set, a null pointer, an output overlapping an input, or any value outside the exact rules. Counters every 10 s and at exit. */
#include "hl_host.h"
#include "hl/c/hl_b2p03.h"
#include "hl_guest.h"
#include "hl_replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define FPCR_FZ (1ull << 24)
#define FPSR_IXC 0x10ull

enum { ANCHOR, B2P03_UNITS };

typedef struct {
    const char *name, *env;
    uint64_t guest;
    int on;
    A64Fn translated;
    volatile LONG64 calls, answered, d_fpcr, d_ptr, d_overlap, d_value;
} P3Unit;

static P3Unit units[B2P03_UNITS] = {
    [ANCHOR] = {.name = "anchor", .env = "HL_B2P03_ANCHOR", .guest = 0x81281850ULL},
};
static A64Fn t_powf;   /* the callee kept translated: the import stub 0x83c61d10 (the game's libm powf) */
static volatile LONG started;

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

static void zero_upper_d(Ctx *c, unsigned from, unsigned to) {
    for (unsigned i = from; i < to; i++) memset((char *)c->vreg[i] + 8, 0, 8);
}
static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, GP(a), 8); return v; }
static int guest_ok(uint64_t a) { return a != 0 && a < (1ULL << 40); }
static int overlaps(uint64_t a0, uint64_t n0, uint64_t a1, uint64_t n1) { return a0 < a1 + n1 && a1 < a0 + n0; }

/* ---- anchor: 0x81281850(x0 object, x1 context, s0 step) ----
   Reads: object +0x30 (a vector's address), +0x38 (a scale's), +0x40 (a float's address), +0x48 (the mode byte); the context +8 (a
   record whose +0x70.. holds three basis rows), +0x10 (a record: +0x530 / +0x538 / +0x540 are three-float addresses, +0x548.. three
   floats); the game's data: a shift vector, a sine and a cosine polynomial (each reached through one pointer slot of the module's
   import table), read at each call. Writes: object +0x98 (the power function's result) and +0x9c..+0xa7 (the offset), 16 bytes in
   all. The guest saves and restores x19, x20, x29, x30 and d8-d13 (their upper halves come back zero): d8-d13 are zeroed above 64
   bits. It has a frame of 0xf0 bytes below the entry stack pointer: the power function is called with that frame's stack pointer. */
#define ANCHOR_SLOT_SHIFT 0x84cad728ULL
#define ANCHOR_SLOT_SIN 0x84ca2be8ULL
#define ANCHOR_SLOT_COS 0x84ca2bf0ULL
static int native_anchor(Ctx *c, void *user) {
    (void)user;
    P3Unit *u = &units[ANCHOR];
    if (started != 1) start();
    if (!t_powf) return 0;
    if (c->fpcr & ~FPCR_FZ) { InterlockedIncrement64(&u->d_fpcr); return 0; }
    const uint64_t obj = c->x[0], ctx = c->x[1], sp0 = c->x[31];
    float dt;
    memcpy(&dt, c->vreg[0], 4);
    if (!guest_ok(obj) || !guest_ok(ctx)) { InterlockedIncrement64(&u->d_ptr); return 0; }
    const uint64_t pa = rd64(obj + 0x40), pv = rd64(obj + 0x30), ps = rd64(obj + 0x38);
    if (!guest_ok(pa) || !guest_ok(pv) || !guest_ok(ps)) { InterlockedIncrement64(&u->d_ptr); return 0; }
    const int rotate = *(const uint8_t *)GP(obj + 0x48) == 1;
    hl_b2p03_anchor_args a;
    memset(&a, 0, sizeof a);
    a.vec = (const uint8_t *)GP(pv);
    a.rotate = rotate;
    memcpy(&a.base_scale, GP(ps), 4);
    a.dt = dt;
    uint64_t reads[12][2];
    int nr = 0;
    reads[nr][0] = pv; reads[nr++][1] = 12;
    reads[nr][0] = ps; reads[nr++][1] = 4;
    reads[nr][0] = pa; reads[nr++][1] = 4;
    if (rotate) {
        const uint64_t rec = rd64(ctx + 8), g = rd64(ctx + 0x10);
        if (!guest_ok(rec) || !guest_ok(g)) { InterlockedIncrement64(&u->d_ptr); return 0; }
        const uint64_t pscale = rd64(g + 0x530), pbase = rd64(g + 0x538), pmul1 = rd64(g + 0x540);
        const uint64_t pshift = rd64(ANCHOR_SLOT_SHIFT) + 0x30;
        const uint64_t psin = rd64(ANCHOR_SLOT_SIN), pcos = rd64(ANCHOR_SLOT_COS);
        if (!guest_ok(pscale) || !guest_ok(pbase) || !guest_ok(pmul1) || !guest_ok(pshift) || !guest_ok(psin) || !guest_ok(pcos)) {
            InterlockedIncrement64(&u->d_ptr);
            return 0;
        }
        a.rows = (const uint8_t *)GP(rec + 0x70);
        a.row_scale = (const uint8_t *)GP(pscale);
        a.ang_base = (const uint8_t *)GP(pbase);
        a.ang_mul0 = (const uint8_t *)GP(g + 0x548);
        a.ang_mul1 = (const uint8_t *)GP(pmul1);
        a.shift = (const uint8_t *)GP(pshift);
        a.sin_poly = (const uint8_t *)GP(psin);
        a.cos_poly = (const uint8_t *)GP(pcos);
        reads[nr][0] = rec + 0x70; reads[nr++][1] = 48;
        reads[nr][0] = pscale; reads[nr++][1] = 12;
        reads[nr][0] = pbase; reads[nr++][1] = 12;
        reads[nr][0] = g + 0x548; reads[nr++][1] = 12;
        reads[nr][0] = pmul1; reads[nr++][1] = 12;
        reads[nr][0] = pshift; reads[nr++][1] = 12;
        reads[nr][0] = psin; reads[nr++][1] = 20;
        reads[nr][0] = pcos; reads[nr++][1] = 20;
    }
    for (int i = 0; i < nr; i++)
        if (overlaps(obj + 0x98, 16, reads[i][0], reads[i][1])) { InterlockedIncrement64(&u->d_overlap); return 0; }
    float out[3];
    if (hl_b2p03_anchor_offset(&a, out)) { InterlockedIncrement64(&u->d_value); return 0; }
    /* the power function (translated): s0 = *pa ^ dt (s0 = base, s1 = exponent), on the frame the guest's own call had */
    float base, r;
    memcpy(&base, GP(pa), 4);
    {
        const Ctx keep = *c;
        memset(c->vreg[0], 0, 16);
        memset(c->vreg[1], 0, 16);
        memcpy(c->vreg[0], &base, 4);
        memcpy(c->vreg[1], &dt, 4);
        c->x[31] = sp0 - 0xf0;
        t_powf(c);
        memcpy(&r, c->vreg[0], 4);
        const uint64_t fps = c->fpsr;
        *c = keep;
        c->fpsr = fps;
    }
    float all[4] = {r, out[0], out[1], out[2]};
    gstore(obj + 0x98, all, 16);
    c->fpsr |= FPSR_IXC;
    zero_upper_d(c, 8, 14);
    return 1;
}

/* the replay check (host/hl_replay.c, docs/native-engine/replay.md): HL_REPLAY=0x81281850 in a check build. The function is void. */
HL_REPLAY_UNIT(anchor_replay, 0x81281850ULL, "anchor", native_anchor, NULL, 0, 0, 0, NULL)

static void report(int force) {
    static volatile LONG64 last;
    const int64_t now = hos_now_ns(), was = last;
    if (!force && (now - was < 10000000000LL || InterlockedCompareExchange64(&last, now, was) != was)) return;
    for (int i = 0; i < B2P03_UNITS; i++) {
        const P3Unit *u = &units[i];
        if (u->calls)
            hos_log("hl b2p03: %s: calls %lld native %lld declined %lld (fpcr %lld, pointer %lld, overlap %lld, value %lld)", u->name,
                    (long long)u->calls, (long long)u->answered,
                    (long long)(u->d_fpcr + u->d_ptr + u->d_overlap + u->d_value), (long long)u->d_fpcr, (long long)u->d_ptr,
                    (long long)u->d_overlap, (long long)u->d_value);
    }
}

static int mode = 1;
static const char *chosen;
extern volatile int hl_gate_on_81281850;
static void raise_gates(void) { hl_gate_on_81281850 = units[ANCHOR].on || hl_replay_wanted(&anchor_replay); }
__attribute__((constructor)) static void hl_b2p03_switches(void) {
    const char *m = getenv("HL_MATH");
    mode = m && m[0] ? atoi(m) : 1;
    chosen = getenv("HL_B2P03");
    if (chosen && !chosen[0]) chosen = NULL;
    for (int i = 0; i < B2P03_UNITS; i++) {
        P3Unit *u = &units[i];
        u->on = mode != 0 && chosen && listed(chosen, u->name);
        const char *o = getenv(u->env);
        if (o && o[0]) u->on = atoi(o) != 0 && mode != 0;
    }
    raise_gates();
}

static void start(void) {
    for (;;) {
        const LONG s = started;
        if (s == 1) return;
        if (s == 0 && InterlockedCompareExchange(&started, 2, 0) == 0) break;
        Sleep(0);
    }
    const int supported = hl_supported_build();
    t_powf = hl_translated(0x83c61d10ULL);
    char line[256];
    int n = snprintf(line, sizeof line, "hl b2p03:");
    for (int i = 0; i < B2P03_UNITS; i++) {
        P3Unit *u = &units[i];
        u->translated = hl_translated(u->guest);
        if (!supported || !u->translated || !t_powf) u->on = 0;
        n += snprintf(line + n, sizeof line - n, " %s %s;", u->name, u->on ? "native" : "off");
    }
    if (!supported) snprintf(line + n, sizeof line - n, " (not the build the native engine's addresses are of)");
    raise_gates();
    hos_log("%s", line);
    atexit(report_at_exit);
    started = 1;
}

static int gate(P3Unit *u, int (*fn)(Ctx *, void *), Ctx *c) {
    if (!u->on) return 0;
    if (started != 1) start();
    if (!u->on) return 0;
    InterlockedIncrement64(&u->calls);
    const int done = fn(c, NULL);
    if (done) InterlockedIncrement64(&u->answered);
    report(0);
    return done;
}

/* placeholder hash, TO RETAKE (nx2/hl_gates.py <gen> --hash 81281850): until then the lift leaves the function alone */
HL_GATE(81281850, "00000000b2030001") {
    if (hl_replay_wanted(&anchor_replay) && hl_replay_gate(&anchor_replay, c)) return 1;
    return gate(&units[ANCHOR], native_anchor, c);
}
