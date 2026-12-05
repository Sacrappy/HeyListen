// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) NATIVE batch 2, group g18: game functions answered natively, one unit each, in this file (its own switches
   and counters; the shared hl_math.c stays as it is). Notes: docs/native-engine/b2-g18.md.

   Units:
     pose  0x8031ef80  the lazy world-transform lookup of a pose: x0 pose, w1 bone index; answers x0 = the address of the bone's 28-byte
                       world transform, bringing the dirty chain of ancestors up to date first (hl/math/PoseWorld.h)

   HL_B2G18=pose       the units named (a list, or "all") native; HL_B2G18_POSE=0|1 the one unit off / on
   HL_MATH=0           nothing native (hl_math.c's switch, read here too)
   Off by default (the gate's hash is a placeholder, TO RETAKE from the integrator's one check build: python -I nx2/hl_gates.py <gen> --hash 8031ef80).
   The write-log replay check of the generic module (hl_replay.c): HL_REPLAY=0x8031ef80 (or all) in a check build; every store goes through
   hl_replay_store. A call is declined (the translated function runs, nothing written) for an FPCR with a bit but FZ set, arrays that
   overlap, a chain past the limits, or any value outside the exact rules. Counters every 10 s and at exit. */
#include "hl_host.h"
#include "hl/c/hl_b2g18.h"
#include "hl_guest.h"
#include "hl_replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define FPCR_FZ (1ull << 24)
#define FPSR_IXC 0x10ull

enum { POSE, B2G18_UNITS };

typedef struct {
    const char *name, *env;
    uint64_t guest;
    int on;
    A64Fn translated;
    volatile LONG64 calls, answered, d_fpcr, d_struct, d_value;
} B2Unit;

static B2Unit units[B2G18_UNITS] = {
    [POSE] = {.name = "pose", .env = "HL_B2G18_POSE", .guest = 0x8031ef80ULL},
};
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

/* ---- pose: 0x8031ef80(x0 pose, w1 bone index) -> x0 world transform address ----
   A leaf: it touches x8-x16 and v0-v7, v16-v18 (scratch) and nothing callee-saved; it stores into the world array (28-byte slots) and the
   flag bytes of the pose. All stores are decided before the first one (the kernel holds them back). */
static int native_pose(Ctx *c, void *user) {
    (void)user;
    B2Unit *u = &units[POSE];
    if (started != 1) start();
    if (c->fpcr & ~FPCR_FZ) { InterlockedIncrement64(&u->d_fpcr); return 0; }
    hl_b2g18_pose_out out;
    const int why = hl_b2g18_pose_world((const uint8_t *)GP(0), c->x[0], (uint32_t)c->x[1], &out);
    if (why) { InterlockedIncrement64(why == 2 ? &u->d_value : &u->d_struct); return 0; }
    for (int i = 0; i < out.n_slots; i++) gstore(out.slot[i].addr, out.slot[i].b, 28);
    for (int i = 0; i < out.n_flags; i++) gstore(out.flag[i].addr, &out.flag[i].val, 1);
    if (out.n_slots) c->fpsr |= FPSR_IXC;
    c->x[0] = out.result;
    return 1;
}

/* the replay check (host/hl_replay.c, docs/native-engine/replay.md): HL_REPLAY=0x8031ef80 in a check build; the result register is x0 */
HL_REPLAY_UNIT(pose_replay, 0x8031ef80ULL, "pose", native_pose, NULL, HLR_X0, 0, 0, NULL)

static void report(int force) {
    static volatile LONG64 last;
    const int64_t now = hos_now_ns(), was = last;
    if (!force && (now - was < 10000000000LL || InterlockedCompareExchange64(&last, now, was) != was)) return;
    for (int i = 0; i < B2G18_UNITS; i++) {
        const B2Unit *u = &units[i];
        if (u->calls)
            hos_log("hl b2g18: %s: calls %lld native %lld declined %lld (fpcr %lld, structure %lld, value %lld)", u->name, (long long)u->calls,
                    (long long)u->answered, (long long)(u->d_fpcr + u->d_struct + u->d_value), (long long)u->d_fpcr, (long long)u->d_struct,
                    (long long)u->d_value);
    }
}

static int mode = 1;
static const char *chosen;
extern volatile int hl_gate_on_8031ef80;
__attribute__((constructor)) static void hl_b2g18_switches(void) {
    const char *m = getenv("HL_MATH");
    mode = m && m[0] ? atoi(m) : 1;
    chosen = getenv("HL_B2G18");
    if (chosen && !chosen[0]) chosen = NULL;
    for (int i = 0; i < B2G18_UNITS; i++) {
        B2Unit *u = &units[i];
        u->on = mode != 0 && chosen && listed(chosen, u->name);
        const char *o = getenv(u->env);
        if (o && o[0]) u->on = atoi(o) != 0 && mode != 0;
    }
    hl_gate_on_8031ef80 = units[POSE].on || hl_replay_wanted(&pose_replay);
}

static void start(void) {
    for (;;) {
        const LONG s = started;
        if (s == 1) return;
        if (s == 0 && InterlockedCompareExchange(&started, 2, 0) == 0) break;
        Sleep(0);
    }
    const int supported = hl_supported_build();
    char line[256];
    int n = snprintf(line, sizeof line, "hl b2g18:");
    for (int i = 0; i < B2G18_UNITS; i++) {
        B2Unit *u = &units[i];
        u->translated = hl_translated(u->guest);
        if (!supported || !u->translated) u->on = 0;
        if (i == POSE) hl_gate_on_8031ef80 = u->on || hl_replay_wanted(&pose_replay);
        n += snprintf(line + n, sizeof line - n, " %s %s;", u->name, u->on ? "native" : "off");
    }
    if (!supported) snprintf(line + n, sizeof line - n, " (not the build the native engine's addresses are of)");
    hos_log("%s", line);
    atexit(report_at_exit);
    started = 1;
}

static int gate(B2Unit *u, int (*fn)(Ctx *, void *), Ctx *c) {
    if (!u->on) return 0;
    if (started != 1) start();
    if (!u->on) return 0;
    InterlockedIncrement64(&u->calls);
    const int done = fn(c, NULL);
    if (done) InterlockedIncrement64(&u->answered);
    report(0);
    return done;
}

/* 0x8031ef80 has no gate elsewhere: its own (placeholder hash, TO RETAKE: nx2/hl_gates.py --hash 8031ef80; until then the lift leaves the
   function alone). While a replay runs on the thread every gate answers 0 (hl_host.h), so no bypass flag is needed here. */
HL_GATE(8031ef80, "00000000b2180001") {
    if (hl_replay_wanted(&pose_replay) && hl_replay_gate(&pose_replay, c)) return 1;
    return gate(&units[POSE], native_pose, c);
}
