// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) NATIVE batch 2, group g4: hot game functions of the HOT40 list answered natively, one unit each, in this file
   beside hl_integrate.c's (its own switches and counters; the shared hl_math.c stays as it is). Notes: docs/native-engine/b2-g4.md.

   Units:
     rate  0x81b3a558  the relative motion of two pose records (hl/math/PoseRate.h): the +0x70 and +0x80 vectors of an object and the copy of
                       the second record; the angle function 0x81692750 stays translated (called back into, on the guest's stack below
                       the entry stack pointer, as 0x8003d320's native does for 0x8003dac0); the quaternion build is the quat unit's kernel
     quat  0x801c0d7c  the leaf that turns three rows into a quaternion (hl/math/QuatRows.h), 34 direct callers; a gate of its own

   HL_B2G4=rate        the units named (a list, or "all") native; HL_B2G4_RATE=0|1 the one unit off / on
   HL_MATH=0           nothing native (hl_math.c's switch, read here too)
   Off by default (placeholder hashes: the gates are TO RETAKE from the integrator's one check build). The write-log replay check of the
   generic module (hl_replay.c, branch native/replay) is meant to wrap native_rate: see the note at the gate below.
   A call is declined (the translated function runs, nothing written, the Ctx untouched but for what a translated callee leaves in the
   scratch registers) for an FPCR with a bit but FZ set, overlapping buffers, or any value outside the exact rules.
   Counters every 10 s and at exit. */
#include "hl_host.h"
#include "hl/c/hl_b2g4.h"
#include "hl_guest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define FPCR_FZ (1ull << 24)
#define FPSR_IXC 0x10ull

enum { RATE, QUAT, B2G4_UNITS };

typedef struct {
    const char *name, *env;
    uint64_t guest;
    int on;
    A64Fn translated;
    volatile LONG64 calls, answered, d_fpcr, d_overlap, d_value;
} B2Unit;

static B2Unit units[B2G4_UNITS] = {
    [RATE] = {.name = "rate", .env = "HL_B2G4_RATE", .guest = 0x81b3a558ULL},
    [QUAT] = {.name = "quat", .env = "HL_B2G4_QUAT", .guest = 0x801c0d7cULL},
};
static A64Fn t_angle;   /* the callee kept translated: 0x81692750 */
static volatile LONG started;
static _Thread_local int bypass;   /* the translated function (or a replay's) runs on this thread: the gate says 0 */
static _Thread_local int rec;      /* this thread's native run logs its stores (a replay check) */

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

static void report(int force);
static void report_at_exit(void) { report(1); }

#if defined(A64_STORE_LOG)
extern _Thread_local uint32_t a64_slog_on;
void a64_slog_rec(uint64_t a, uint32_t n, uint64_t v);
#endif
/* a store of the native: logged when a replay asks, the page marks as every lifted store */
static void gstore(uint64_t a, const void *p, uint32_t n) {
#if defined(A64_STORE_LOG)
    if (rec) {
        const uint8_t *s = (const uint8_t *)p;
        for (uint32_t o = 0; o < n; o += 8) {
            const uint32_t k = n - o < 8 ? n - o : 8;
            uint64_t v = 0;
            memcpy(&v, s + o, k);
            a64_slog_rec(a + o, k, v);
        }
    }
#else
    (void)rec;
#endif
    memcpy(GP(a), p, n);
    HOS_WRITTEN(GP(a), n);
}

static void zero_upper_d8_d15(Ctx *c, unsigned from, unsigned to) {
    for (unsigned i = from; i < to; i++) memset((char *)c->vreg[i] + 8, 0, 8);
}

/* ---- rate: 0x81b3a558(x0 object, x1 record a, x2 record b, s0 step, w3 flag) ----
   Results: no register (a void function); memory: object +0x20..+0x70 (the 0x50 bytes of b), +0x70 and +0x80 (a vector each). The guest
   saves and restores x19-x21, x29, x30 and d8 only: d8's low half is as at entry and its upper half is zero afterwards (an LDR D8).
   Its own frame (sp - 0x60 .. sp) is dead data below the entry stack pointer. The one call site is 0x81b47afc (the simulate operator's
   mode 1), which reads nothing of the scratch registers after it. */
typedef struct { Ctx *c; uint64_t sp1; } Slow;
static float slow_angle(void *u, const float v[4]) {
    Slow *s = (Slow *)u;
    Ctx *c = s->c;
    const Ctx keep = *c;
    memcpy(GP(s->sp1), v, 16);   /* the guest's own [sp]: dead stack, nothing marked */
    c->x[0] = s->sp1;
    c->x[31] = s->sp1;
    t_angle(c);
    float r;
    memcpy(&r, c->vreg[0], 4);
    const uint64_t fps = c->fpsr;
    *c = keep;
    c->fpsr = fps;
    return r;
}

/* ---- quat: 0x801c0d7c(x0 output (16 bytes), x1 the three rows) ----
   A leaf: it writes the 16 bytes at x0 and only scratch registers (x8, v0-v7, v16-v19), reads the rows (three 16-byte vectors). */
static int native_quat(Ctx *c) {
    B2Unit *u = &units[QUAT];
    if (c->fpcr & ~FPCR_FZ) { InterlockedIncrement64(&u->d_fpcr); return 0; }
    float q[4];
    if (hl_b2g4_quat_rows(GP(c->x[1]), q)) { InterlockedIncrement64(&u->d_value); return 0; }
    gstore(c->x[0], q, 16);
    c->fpsr |= FPSR_IXC;
    return 1;
}

static int native_rate(Ctx *c) {
    B2Unit *u = &units[RATE];
    if (c->fpcr & ~FPCR_FZ) { InterlockedIncrement64(&u->d_fpcr); return 0; }
    const uint64_t x0 = c->x[0], x1 = c->x[1], x2 = c->x[2], sp0 = c->x[31];
    float dt;
    memcpy(&dt, c->vreg[0], 4);
    Slow slow = {c, sp0 - 0x60};
    hl_b2g4_rate_args a;
    memset(&a, 0, sizeof a);
    a.out = (const uint8_t *)GP(x0);
    a.a = (const uint8_t *)GP(x1);
    a.b = (const uint8_t *)GP(x2);
    a.dt = dt;
    a.normalise = (int)(c->x[3] & 1);
    a.fz = (c->fpcr & FPCR_FZ) != 0;
    static const uint64_t tbl[5] = {0x83e405d0ULL, 0x83e41130ULL, 0x83e409d0ULL, 0x83e40020ULL, 0x83e40130ULL};   /* (the guest's constants, read at the call) */
    for (int i = 0; i < 5; i++) a.tbl[i] = (const uint8_t *)GP(tbl[i]);
    a.thr = (const uint8_t *)GP(0x83eb0c40ULL);
    a.user = &slow;
    a.angle = slow_angle;
    float v70[4], v80[4];
    const int why = hl_b2g4_pose_rate(&a, v70, v80);
    if (why) { InterlockedIncrement64(why == 1 ? &u->d_overlap : &u->d_value); return 0; }
    /* committed: the guest's stores */
    gstore(x0 + 0x20, GP(x2), 0x50);
    gstore(x0 + 0x70, v70, 16);
    gstore(x0 + 0x80, v80, 16);
    c->fpsr |= FPSR_IXC;
    zero_upper_d8_d15(c, 8, 9);
    return 1;
}

static void report(int force) {
    static volatile LONG64 last;
    const int64_t now = hos_now_ns(), was = last;
    if (!force && (now - was < 10000000000LL || InterlockedCompareExchange64(&last, now, was) != was)) return;
    for (int i = 0; i < B2G4_UNITS; i++) {
        const B2Unit *u = &units[i];
        if (u->calls)
            hos_log("hl b2g4: %s: calls %lld native %lld declined %lld (fpcr %lld, overlap %lld, value %lld)", u->name, (long long)u->calls,
                    (long long)u->answered, (long long)(u->d_fpcr + u->d_overlap + u->d_value), (long long)u->d_fpcr, (long long)u->d_overlap,
                    (long long)u->d_value);
    }
}

static int mode = 1;
static const char *chosen;
extern volatile int hl_gate_on_801c0d7c;
__attribute__((constructor)) static void hl_b2g4_switches(void) {
    const char *m = getenv("HL_MATH");
    mode = m && m[0] ? atoi(m) : 1;
    chosen = getenv("HL_B2G4");
    if (chosen && !chosen[0]) chosen = NULL;
    for (int i = 0; i < B2G4_UNITS; i++) {
        B2Unit *u = &units[i];
        u->on = mode != 0 && chosen && listed(chosen, u->name);
        const char *o = getenv(u->env);
        if (o && o[0]) u->on = atoi(o) != 0 && mode != 0;
    }
    hl_gate_on_801c0d7c = units[QUAT].on;
}

static void start(void) {
    for (;;) {
        const LONG s = started;
        if (s == 1) return;
        if (s == 0 && InterlockedCompareExchange(&started, 2, 0) == 0) break;
        Sleep(0);
    }
    const int supported = hl_supported_build();
    t_angle = hl_translated(0x81692750ULL);
    char line[256];
    int n = snprintf(line, sizeof line, "hl b2g4:");
    for (int i = 0; i < B2G4_UNITS; i++) {
        B2Unit *u = &units[i];
        u->translated = hl_translated(u->guest);
        if (!supported || !u->translated || !t_angle) u->on = 0;
        if (i == QUAT) hl_gate_on_801c0d7c = u->on;
        n += snprintf(line + n, sizeof line - n, " %s %s;", u->name, u->on ? "native" : "off");
    }
    if (!supported) snprintf(line + n, sizeof line - n, " (not the build the native engine's addresses are of)");
    hos_log("%s", line);
    atexit(report_at_exit);
    started = 1;
}

static int gate(B2Unit *u, int (*fn)(Ctx *), Ctx *c) {
    if (bypass || !u->on) return 0;
    if (started != 1) start();
    if (!u->on) return 0;
    InterlockedIncrement64(&u->calls);
    /* TO WIRE (native/replay): under HL_REPLAY the generic module runs this unit's translation with the store log, rewinds, runs `fn` with
       `rec` set and compares (docs/native-engine/replay.md); here the plain native call. */
    const int done = fn(c);
    if (done) InterlockedIncrement64(&u->answered);
    report(0);
    return done;
}

/* 0x81b3a558 already has its gate in hl_math.c (HL_MATH_TIME's timer: hash 22d464ce57f109b0, one gate a function): that line calls
   hl_b2g4_rate_gate first, and hl_math.c's gates_extra() raises hl_gate_on_81b3a558 when hl_b2g4_rate_on() says so. The hash is that
   file's own (TO RETAKE by the integrator with the others from the one check build's lift). */
int hl_b2g4_rate_on(void) { return units[RATE].on; }
int hl_b2g4_rate_gate(Ctx *c) { return gate(&units[RATE], native_rate, c); }

/* 0x801c0d7c has no gate in hl_math.c: its own (placeholder hash, TO RETAKE: nx2/hl_gates.py --hash 801c0d7c; until then the lift leaves
   the function alone) */
HL_GATE(801c0d7c, "00000000b2040002") { return gate(&units[QUAT], native_quat, c); }
