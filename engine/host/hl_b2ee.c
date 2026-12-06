// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) NATIVE batch 2, RESCUE10 (Sonnet): units of the rescue list answered natively. Notes: docs/native-engine/b2-rescue10.md.

   0x81b409e0  "push"  x0, x1, x2, x3 four records, s0 a float, the thread pointer (tpidr_el0). A list of 16-byte entries (x0 + 0x28, count x0 + 0x30) names a source
               vector and an output slot; each source is moved by a 4x4 block (x2 + 0x90) and stored (mode [x3 + 0x40] == 1) or kept at a distance from the
               stored vector (modes 3 and 2: a push-out; mode 2 also records the distances). The profiler scope around the work is answered only where
               it makes no call (the thread's record exists and its state pointer is zero); every other path stays translated (declined before any
               store). Result register: x0 = the thread record's slot (hl/math/VertexPush.h).

   0x80833760  "objstep"  x0 an object record (state words at +0xf4 / +0xf8, owner / control / frame records behind pointers), w1 a child mask, w2, w3, w4 flags and a
               compare value. The state machine advances, fields are cleared, one number is drawn from the shared xorshift generator (a float at +0x1f8), and
               then four children are walked, each present and unmasked one being handed to a translated callee. The unit answers only the call-free path (no such child; the
               second walk's link absent) as a set of stores; every path that reaches a callee stays translated (declined before any store). Result register: x0.

   HL_B2EE=push,objstep|all   the units native;  HL_B2EE_PUSH=0|1, HL_B2EE_OBJSTEP=0|1 on / off;  HL_MATH=0 turns everything off.  Off by default; the gate hashes are
   placeholders, TO RETAKE by the integrator (nx2/hl_gates.py <gen> --hash 0x81b409e0 / 0x80833760). Replay: HL_REPLAY=0x81b409e0 or 0x80833760 in a RX_STORE_LOG=1 build.
   Declined calls run the translated function (nothing written, no register touched). Counters every 10 s and at exit. */
#include "hl_host.h"
#include "hl/c/hl_b2ee.h"
#include "hl_guest.h"
#include "hl_replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define FPCR_FZ (1ull << 24)

static int on_push, on_obj;
static volatile LONG started;
static volatile LONG64 calls, answered, stored, d_profiler, d_read, d_overlap, d_value, d_big, n_stores;
static volatile LONG64 o_calls, o_answered, o_runs, d_call, o_read, o_overlap, o_big, o_stage[3];

static void report(int force);
static void report_at_exit(void) { report(1); }

static int host_read(void *ctx, uint64_t a, void *p, uint64_t n) {
    (void)ctx;
    return hl_game_read(a, p, n);
}

static int native_push(Ctx *c, void *user) {
    (void)user;
    static __thread HlB2EEPushOut *out;
    if (!out) {
        out = (HlB2EEPushOut *)malloc(sizeof *out);
        if (!out) return 0;
    }
    HlB2EEMem mem = {host_read, NULL};
    const int r = hl_b2ee_push(&mem, c->x[0], c->x[1], c->x[2], c->x[3], c->tpidr_el0, c->x[31], (uint32_t)c->vreg[0][0], out);
    switch (r) {
    case HL_B2EE_ANSWERED: break;
    case HL_B2EE_PROFILER: InterlockedIncrement64(&d_profiler); return 0;
    case HL_B2EE_READ: InterlockedIncrement64(&d_read); return 0;
    case HL_B2EE_OVERLAP: InterlockedIncrement64(&d_overlap); return 0;
    case HL_B2EE_BIG: InterlockedIncrement64(&d_big); return 0;
    default: InterlockedIncrement64(&d_value); return 0;
    }
    for (uint32_t k = 0; k < out->nstores; k++)
        if (!hl_game_ok(out->stores[k].addr, out->stores[k].len)) { InterlockedIncrement64(&d_read); return 0; }   /* a store the guest could not make: it runs */
    for (uint32_t k = 0; k < out->nstores; k++) hl_replay_store(out->stores[k].addr, out->stores[k].bytes, out->stores[k].len);
    if (out->nstores) { InterlockedIncrement64(&stored); InterlockedAdd64(&n_stores, out->nstores); }
    c->fpsr |= out->fpsr_add;
    if (out->set_x0) c->x[0] = out->x0val;
    /* the epilogue reloads d8 with ldr d: its upper half is zero (d9..d15 are never touched) */
    memset((uint8_t *)c->vreg[8] + 8, 0, 8);
    return 1;
}

static int native_objstep(Ctx *c, void *user) {
    (void)user;
    static __thread HlB2EEObjOut *out;
    if (!out) {
        out = (HlB2EEObjOut *)malloc(sizeof *out);
        if (!out) return 0;
    }
    HlB2EEMem mem = {host_read, NULL};
    const int r = hl_b2ee_objstep(&mem, c->x[0], (uint32_t)c->x[1], (uint32_t)c->x[2], (uint32_t)c->x[3], (uint32_t)c->x[4], c->x[31], out);
    switch (r) {
    case HL_B2EE_ANSWERED: break;
    case HL_B2EE_CALL: InterlockedIncrement64(&d_call); return 0;
    case HL_B2EE_READ: InterlockedIncrement64(&o_read); return 0;
    case HL_B2EE_OVERLAP: InterlockedIncrement64(&o_overlap); return 0;
    default: InterlockedIncrement64(&o_big); return 0;
    }
    for (uint32_t k = 0; k < out->nruns; k++)
        if (!hl_game_ok(out->runs[k].addr, out->runs[k].len)) { InterlockedIncrement64(&o_read); return 0; }   /* a store the guest could not make: it runs */
    for (uint32_t k = 0; k < out->nruns; k++) hl_replay_store(out->runs[k].addr, out->runs[k].bytes, out->runs[k].len);
    InterlockedAdd64(&o_runs, out->nruns);
    if (out->stage >= 0 && out->stage < 3) InterlockedIncrement64(&o_stage[out->stage]);
    if (out->set_x0) c->x[0] = out->x0val;
    return 1;
}

HL_REPLAY_UNIT(objstep_replay, 0x80833760ULL, "objstep", native_objstep, NULL, HLR_X0, 0, 0, NULL)

HL_REPLAY_UNIT(push_replay, 0x81b409e0ULL, "push", native_push, NULL, HLR_X0, 0, 0, NULL)

static void report(int force) {
    static volatile LONG64 last;
    const int64_t now = hos_now_ns(), was = last;
    if (!force && (now - was < 10000000000LL || InterlockedCompareExchange64(&last, now, was) != was)) return;
    if (calls)
        hos_log("hl b2ee: push: calls %lld native %lld (with stores %lld, %lld vector/distance stores) declined %lld (profiler %lld, read %lld, overlap %lld, big %lld, value %lld)",
                (long long)calls, (long long)answered, (long long)stored, (long long)n_stores,
                (long long)(d_profiler + d_read + d_overlap + d_big + d_value), (long long)d_profiler, (long long)d_read, (long long)d_overlap,
                (long long)d_big, (long long)d_value);
    if (o_calls)
        hos_log("hl b2ee: objstep: calls %lld native %lld (%lld byte runs; returned early %lld, after the child walk %lld, after the second walk %lld) declined %lld (callee path %lld, read %lld, own frame %lld, big %lld)",
                (long long)o_calls, (long long)o_answered, (long long)o_runs, (long long)o_stage[0], (long long)o_stage[1], (long long)o_stage[2],
                (long long)(d_call + o_read + o_overlap + o_big), (long long)d_call, (long long)o_read, (long long)o_overlap, (long long)o_big);
}

extern volatile int hl_gate_on_81b409e0, hl_gate_on_80833760;
static void raise_gate(void) {
    hl_gate_on_81b409e0 = on_push || hl_replay_wanted(&push_replay);
    hl_gate_on_80833760 = on_obj || hl_replay_wanted(&objstep_replay);
}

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

__attribute__((constructor)) static void hl_b2ee_switches(void) {
    const char *m = getenv("HL_MATH");
    const int mode = m && m[0] ? atoi(m) : 1;
    const char *chosen = getenv("HL_B2EE");
    on_push = mode != 0 && chosen && chosen[0] && listed(chosen, "push");
    on_obj = mode != 0 && chosen && chosen[0] && listed(chosen, "objstep");
    const char *o = getenv("HL_B2EE_PUSH");
    if (o && o[0]) on_push = atoi(o) != 0 && mode != 0;
    o = getenv("HL_B2EE_OBJSTEP");
    if (o && o[0]) on_obj = atoi(o) != 0 && mode != 0;
    raise_gate();
}

static void start(void) {
    for (;;) {
        const LONG s = started;
        if (s == 1) return;
        if (s == 0 && InterlockedCompareExchange(&started, 2, 0) == 0) break;
        Sleep(0);
    }
    if (!hl_supported_build()) {
        on_push = on_obj = 0;
        hos_log("hl b2ee: off (not the build the native engine's addresses are of)");
    } else {
        hos_log("hl b2ee: push %s, objstep %s", on_push ? "native" : "off", on_obj ? "native" : "off");
    }
    raise_gate();
    atexit(report_at_exit);
    started = 1;
}

/* placeholder hash (a hex string starting 00000000b2ee never matches): TO RETAKE by the integrator, nx2/hl_gates.py <gen> --hash 0x81b409e0 */
HL_GATE(81b409e0, "00000000b2ee0001") {
    if (started != 1) start();
    if (hl_replay_wanted(&push_replay) && hl_replay_gate(&push_replay, c)) return 1;
    if (!on_push) return 0;
    InterlockedIncrement64(&calls);
    const int done = native_push(c, NULL);
    if (done) InterlockedIncrement64(&answered);
    report(0);
    return done;
}

/* placeholder hash (a hex string starting 00000000b2ee never matches): TO RETAKE by the integrator, nx2/hl_gates.py <gen> --hash 0x80833760 */
HL_GATE(80833760, "00000000b2ee0002") {
    if (started != 1) start();
    if (hl_replay_wanted(&objstep_replay) && hl_replay_gate(&objstep_replay, c)) return 1;
    if (!on_obj) return 0;
    InterlockedIncrement64(&o_calls);
    const int done = native_objstep(c, NULL);
    if (done) InterlockedIncrement64(&o_answered);
    report(0);
    return done;
}
