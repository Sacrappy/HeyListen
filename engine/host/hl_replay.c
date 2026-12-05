// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) The generic write-log replay (hl_replay.h; docs/native-engine/replay.md). Extracted from CLOTH2's
   hl_integrate.c: any gated unit can be checked exactly, calls into translated callees included.

   One replayed call, in steps:
     1  the translation runs on a copy of the registers with the thread's store log on (the lift logs every store: address, size, old, new);
     2  every logged byte is put back to its first old value (the rewind); the registers go back to the entry's;
     3  the native runs on them with the log on again: the lift logs what the translated callees store, hl_replay_store what the native stores;
     4  compared: every byte the translation wrote (below the entry sp and above it by at most 32 KB is dead stack, skipped), every
        store of the native against the translation's set (outside = a store to a byte the translation did not write), x19..x30,
        sp, d8..d15, FPCR, FPSR (the IXC bit apart), and the result registers the unit names;
     5  the native's stores are undone (newest first), the translation's final bytes and registers are put back: the game sees the translation.
   While it runs, thread-local hl_replay_nest is 1 and every HL_GATE of the thread answers 0 (hl_host.h): a nested native unit would
   store without being logged, so inner units run translated. Not logged, so not checked: atomics, stores of the host's own code (the
   SDK mutex), another thread's concurrent writes (those are clobbered by the rewind: check data the function owns). */
#include "hl_replay.h"
#include <stdio.h>
#include <stdlib.h>

#if defined(A64_STORE_LOG)
extern _Thread_local uint32_t a64_slog_on;
void a64_slog_rec(uint64_t a, uint32_t n, uint64_t v);
void hl_slog_reset(void);
const void *hl_slog_stores(uint32_t *n, uint32_t *over);
typedef struct { uint64_t a, old, nw; uint32_t n; } sl_ent;

#define FPSR_IXC 0x10ull
#define MAX_UNITS 128
#define MAX_BYTES (1u << 22)   /* distinct bytes a call may write and still be replayed (16 bytes of table each) */

_Thread_local int hl_replay_nest;
static _Thread_local int recording;
static HlReplayUnit *units[MAX_UNITS];
static int nunits;
static int parsed, want_all, want_n, control_all, every = 1, max_log = 12;
static uint64_t want[MAX_UNITS];
static int64_t report_ns = 60 * 1000000000LL;
static volatile int64_t last_report;
static volatile int64_t n_nested;   /* gates that answered 0 because a replay was running on the thread */
static volatile int atexit_set;

void hl_replay_nested_note(void) { __atomic_fetch_add(&n_nested, 1, __ATOMIC_RELAXED); }

#define ADD(f) __atomic_fetch_add(&(f), 1, __ATOMIC_RELAXED)
#define ADDN(f, k) __atomic_fetch_add(&(f), (int64_t)(k), __ATOMIC_RELAXED)

/* HL_REPLAY=<addresses | all> (a check build, RX_STORE_LOG=1): the guest functions whose native unit is replayed against the translation on every call
   (hex, 0x optional, separated by commas, spaces or semicolons); HL_REPLAY_CONTROL=1 runs the translation twice instead (the method's own noise);
   HL_REPLAY_EVERY=n replays one call in n; HL_REPLAY_LOG=n logs the first n mismatches of a unit (default 12); HL_REPLAY_REPORT_S=n seconds
   between the counter lines (default 60; also at exit). docs/native-engine/replay.md. Idempotent (constructors run in any order). */
static void parse_env(void) {
    if (parsed) return;
    parsed = 1;
    const char *r = getenv("HL_REPLAY"), *ctl = getenv("HL_REPLAY_CONTROL"), *ev = getenv("HL_REPLAY_EVERY"), *lg = getenv("HL_REPLAY_LOG"),
               *rs = getenv("HL_REPLAY_REPORT_S");
    control_all = ctl && atoi(ctl) > 0;
    if (ev && atoi(ev) > 1) every = atoi(ev);
    if (lg && atoi(lg) >= 0 && lg[0]) max_log = atoi(lg);
    if (rs && atoi(rs) > 0) report_ns = (int64_t)atoi(rs) * 1000000000LL;
    if (!r || !r[0]) return;
    if (!strcmp(r, "all") || !strcmp(r, "ALL")) { want_all = 1; return; }
    const char *p = r;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == ';' || *p == '\t') p++;
        if (!*p) break;
        char *end;
        const unsigned long long v = strtoull(p, &end, 16);   /* (base 16: "0x" is accepted, a bare 8003dac0 too) */
        if (end == p) { p++; continue; }
        if (want_n < MAX_UNITS) want[want_n++] = v;
        p = end;
    }
}

static void at_exit(void) { hl_replay_report(1); }

void hl_replay_register(HlReplayUnit *u) {
    parse_env();
    if (nunits < MAX_UNITS) units[nunits++] = u;   /* (constructors: one thread) */
    int w = want_all;
    for (int i = 0; i < want_n; i++) w |= want[i] == u->guest;
    if (w) { u->wanted = 1; u->control |= control_all; }
    if (u->wanted && !atexit_set) { atexit_set = 1; atexit(at_exit); }
}

void hl_replay_enable(HlReplayUnit *u, int control) {
    parse_env();
    u->wanted = 1;
    u->control |= control != 0;
    if (!atexit_set) { atexit_set = 1; atexit(at_exit); }
}

/* a native store: logged (address, size, old, new) while this thread's native is replayed, then done */
void hl_replay_store(uint64_t a, const void *p, uint32_t n) {
    if (recording) {
        const uint8_t *s = (const uint8_t *)p;
        for (uint32_t o = 0; o < n; o += 8) {
            const uint32_t k = n - o < 8 ? n - o : 8;
            uint64_t v = 0;
            memcpy(&v, s + o, k);
            a64_slog_rec(a + o, k, v);
        }
    }
    memcpy(GP(a), p, n);
    HOS_WRITTEN(GP(a), n);
}

typedef struct { uint64_t a; uint32_t seq; uint8_t oldb, newb, fin; } Bt;
static _Thread_local Bt *tb;
static _Thread_local size_t tb_cap;

static int cmp_bt(const void *x, const void *y) {
    const Bt *a = x, *b = y;
    if (a->a != b->a) return a->a < b->a ? -1 : 1;
    return a->seq < b->seq ? -1 : a->seq > b->seq;
}
static int find_addr(const Bt *t, uint32_t n, uint64_t a) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2;
        if (t[m].a < a) lo = m + 1; else hi = m;
    }
    return lo < n && t[lo].a == a ? (int)lo : -1;
}
static int dead(uint64_t a, uint64_t sp) { return a < sp && a + 0x8000 >= sp; }
static uint64_t lo64(const void *v16) { uint64_t r; memcpy(&r, v16, 8); return r; }

/* which registers differ, as text: "x19 x23 d9" */
static int reg_diff(const HlReplayUnit *u, const Ctx *a, const Ctx *b, char *out, size_t cap) {
    int bad = 0;
    size_t len = 0;
#define NOTE(...) do { bad = 1; if (len + 12 < cap) len += (size_t)snprintf(out + len, cap - len, __VA_ARGS__); } while (0)
    out[0] = 0;
    for (int i = 19; i <= 31; i++) if (a->x[i] != b->x[i]) NOTE("x%d ", i);
    for (int i = 0; i < 8; i++) if ((u->ret_x >> i & 1) && a->x[i] != b->x[i]) NOTE("x%d ", i);
    for (int i = 8; i < 16; i++) if (memcmp(a->vreg[i], b->vreg[i], (u->flags & HLR_D_LOW64) ? 8 : 16) != 0) NOTE("v%d ", i);
    for (int i = 0; i < 8; i++) if ((u->ret_v >> i & 1) && memcmp(a->vreg[i], b->vreg[i], 16) != 0) NOTE("v%d ", i);
    if (a->fpcr != b->fpcr) NOTE("fpcr ");
#undef NOTE
    return bad;
}

static void log_first(HlReplayUnit *u, const Ctx *c0, const Ctx *tr, const Ctx *na, const char *regs, int fpsrbad, uint32_t bad, uint32_t out,
                      uint64_t first_out, const Bt *t, uint32_t nd, const uint32_t *badidx, uint32_t nbad) {
    char in[256], desc[200] = "";
    snprintf(in, sizeof in, "x0 %#llx x1 %#llx x2 %#llx x3 %#llx x4 %#llx x5 %#llx x6 %#llx x7 %#llx sp %#llx v0 %#llx v1 %#llx v2 %#llx v3 %#llx fpcr %#llx fpsr %#llx",
             (unsigned long long)c0->x[0], (unsigned long long)c0->x[1], (unsigned long long)c0->x[2], (unsigned long long)c0->x[3],
             (unsigned long long)c0->x[4], (unsigned long long)c0->x[5], (unsigned long long)c0->x[6], (unsigned long long)c0->x[7],
             (unsigned long long)c0->x[31], (unsigned long long)lo64(c0->vreg[0]), (unsigned long long)lo64(c0->vreg[1]),
             (unsigned long long)lo64(c0->vreg[2]), (unsigned long long)lo64(c0->vreg[3]), (unsigned long long)c0->fpcr, (unsigned long long)c0->fpsr);
    if (u->describe) u->describe(c0, desc, sizeof desc, u->user);
    char bytes[360] = "";
    size_t len = 0;
    for (uint32_t k = 0; k < nbad && k < 6; k++) {
        const Bt *b = &t[badidx[k]];
        if (len + 40 < sizeof bytes) len += (size_t)snprintf(bytes + len, sizeof bytes - len, " [%#llx: translated %02x native %02x]", (unsigned long long)b->a, b->fin, *(uint8_t *)GP(b->a));
    }
    (void)nd;
    hos_log("hl replay %s %#llx: MISMATCH bytes %u outside %u (first %#llx) regs [%s] fpsr %d (%#llx vs %#llx): inputs %s%s%s;%s",
            u->name, (unsigned long long)u->guest, bad, out, (unsigned long long)first_out, regs, fpsrbad, (unsigned long long)tr->fpsr,
            (unsigned long long)na->fpsr, in, desc[0] ? " | " : "", desc, bytes);
}

/* one call, replayed. Returns 1 (c and memory hold the translation's results). */
static int run(HlReplayUnit *u, Ctx *c) {
    A64Fn tr = (A64Fn)u->translated;
    const Ctx c0 = *c;
    const uint64_t sp0 = c0.x[31];
    hl_replay_nest++;
    hl_slog_reset();
    a64_slog_on = 1;
    tr(c);
    a64_slog_on = 0;
    const Ctx c1 = *c;
    uint32_t ns = 0, over = 0;
    const sl_ent *log = (const sl_ent *)hl_slog_stores(&ns, &over);
    uint64_t total = 0;
    for (uint32_t i = 0; log && i < ns; i++) total += log[i].n;
    if (over || (!log && ns)) { ADD(u->n.overflow); hl_replay_nest--; return 1; }
    if (total > MAX_BYTES) { ADD(u->n.too_big); hl_replay_nest--; return 1; }
    if (tb_cap < total + 1) {
        free(tb);
        tb_cap = (size_t)(total + 1) * 2;
        tb = (Bt *)malloc(sizeof(Bt) * tb_cap);
        if (!tb) { tb_cap = 0; ADD(u->n.too_big); hl_replay_nest--; return 1; }
    }
    Bt *t = tb;
    uint32_t nb = 0;
    for (uint32_t i = 0; i < ns; i++)
        for (uint32_t j = 0; j < log[i].n; j++) {
            t[nb].a = log[i].a + j;
            t[nb].seq = nb;
            t[nb].oldb = (uint8_t)(log[i].old >> (8 * j));
            t[nb].newb = (uint8_t)(log[i].nw >> (8 * j));
            nb++;
        }
    qsort(t, nb, sizeof(Bt), cmp_bt);
    uint32_t nd = 0;   /* distinct bytes: the first old value, the last logged new value, the byte as memory holds it now */
    for (uint32_t i = 0; i < nb;) {
        uint32_t k = i;
        while (k + 1 < nb && t[k + 1].a == t[i].a) k++;
        t[nd] = t[i];
        t[nd].newb = t[k].newb;
        t[nd].fin = *(uint8_t *)GP(t[i].a);
        nd++;
        i = k + 1;
    }
    ADDN(u->n.stores, ns);
    ADDN(u->n.bytes, nd);
    for (uint32_t i = 0; i < nd; i++) *(uint8_t *)GP(t[i].a) = t[i].oldb;   /* the rewind */
    *c = c0;
    hl_slog_reset();
    a64_slog_on = 1;
    int answered;
    if (u->control) {
        tr(c);   /* the control: the translation twice (the method's own noise) */
        answered = 1;
    } else {
        recording = 1;
        answered = u->native(c, u->user);
        recording = 0;
    }
    a64_slog_on = 0;
    uint32_t ns2 = 0, over2 = 0;
    const sl_ent *log2 = (const sl_ent *)hl_slog_stores(&ns2, &over2);
    if (!answered) {
        /* a decline must leave no trace: nothing stored (the log is empty) and the registers as they were */
        ADD(u->n.declined);
        const int dirty = ns2 || over2 || memcmp(c->x, c0.x, sizeof c->x) || memcmp(c->vreg, c0.vreg, sizeof c->vreg) || c->fpcr != c0.fpcr || c->fpsr != c0.fpsr;
        if (dirty) {
            ADD(u->n.declined_dirty);
            if ((int)__atomic_add_fetch(&u->n.logged, 1, __ATOMIC_RELAXED) <= max_log)
                hos_log("hl replay %s %#llx: a DECLINE LEFT A TRACE: %u stores logged (first %#llx), registers %s: x0 %#llx x1 %#llx x2 %#llx x3 %#llx sp %#llx",
                        u->name, (unsigned long long)u->guest, ns2, ns2 ? (unsigned long long)log2[0].a : 0ULL,
                        memcmp(c->x, c0.x, sizeof c->x) || memcmp(c->vreg, c0.vreg, sizeof c->vreg) ? "changed" : "as at entry",
                        (unsigned long long)c0.x[0], (unsigned long long)c0.x[1], (unsigned long long)c0.x[2], (unsigned long long)c0.x[3], (unsigned long long)c0.x[31]);
        }
        for (uint32_t i = ns2; log2 && i-- > 0;) memcpy(GP(log2[i].a), &log2[i].old, log2[i].n);
        for (uint32_t i = 0; i < nd; i++) *(uint8_t *)GP(t[i].a) = t[i].fin;
        *c = c1;
        hl_replay_nest--;
        return 1;
    }
    ADD(u->n.compared);
    if (over2) ADD(u->n.overflow);
    uint32_t bad = 0, out = 0;
    uint32_t badidx[6];
    for (uint32_t i = 0; i < nd; i++) {
        if (dead(t[i].a, sp0)) continue;
        if (*(uint8_t *)GP(t[i].a) != t[i].fin) { if (bad < 6) badidx[bad] = i; bad++; }
    }
    uint64_t first_out = 0;
    for (uint32_t i = 0; log2 && i < ns2; i++)
        for (uint32_t j = 0; j < log2[i].n; j++) {
            const uint64_t a = log2[i].a + j;
            if (dead(a, sp0) || find_addr(t, nd, a) >= 0) continue;
            if (!out) first_out = a;
            out++;
        }
    char regs[96];
    const int regbad = reg_diff(u, c, &c1, regs, sizeof regs);
    const int fpsrbad = (c->fpsr | FPSR_IXC) != (c1.fpsr | FPSR_IXC);
    if (bad) { ADD(u->n.mismatch_calls); ADDN(u->n.mismatch_bytes, bad); }
    if (out) { ADD(u->n.outside_calls); ADDN(u->n.outside_bytes, out); }
    if (regbad) ADD(u->n.reg_calls);
    if (fpsrbad) ADD(u->n.fpsr_calls);
    if ((bad || out || regbad || fpsrbad) && (int)(__atomic_add_fetch(&u->n.logged, 1, __ATOMIC_RELAXED)) <= max_log)
        log_first(u, &c0, &c1, c, regs, fpsrbad, bad, out, first_out, t, nd, badidx, bad < 6 ? bad : 6);
    /* the aftermath: undo what the second run stored (newest first), then put the translation's final bytes back */
    for (uint32_t i = ns2; log2 && i-- > 0;) memcpy(GP(log2[i].a), &log2[i].old, log2[i].n);
    for (uint32_t i = 0; i < nd; i++) *(uint8_t *)GP(t[i].a) = t[i].fin;
    *c = c1;
    hl_replay_nest--;
    return 1;
}

void hl_replay_report(int final) {
    const int64_t now = hos_now_ns();
    int64_t was = last_report;
    if (!final && !was) { __atomic_compare_exchange_n(&last_report, (int64_t *)&was, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED); return; }
    if (!final && (now - was < report_ns || !__atomic_compare_exchange_n(&last_report, (int64_t *)&was, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))) return;
    if (final) last_report = now;
    int any = 0;
    for (int i = 0; i < nunits; i++) {
        const HlReplayUnit *u = units[i];
        const HlReplayCounters *n = &u->n;
        if (!u->wanted || !n->calls) continue;
        any = 1;
        const int clean = n->compared && !n->declined_dirty && !n->mismatch_calls && !n->outside_calls && !n->reg_calls && !n->fpsr_calls;
        hos_log("hl replay %s %#llx (%s): calls %lld compared %lld declined %lld (with a trace %lld) skipped %lld; mismatching calls %lld (%lld bytes), outside-store calls %lld (%lld bytes), "
                "register differences %lld, fpsr differences %lld, log overflows %lld, too big %lld; %lld stores, %lld distinct bytes: %s",
                u->name, (unsigned long long)u->guest, u->control ? "control: translation twice" : "native against the translation", (long long)n->calls,
                (long long)n->compared, (long long)n->declined, (long long)n->declined_dirty, (long long)n->skipped, (long long)n->mismatch_calls, (long long)n->mismatch_bytes,
                (long long)n->outside_calls, (long long)n->outside_bytes, (long long)n->reg_calls, (long long)n->fpsr_calls, (long long)n->overflow,
                (long long)n->too_big, (long long)n->stores, (long long)n->bytes, clean ? "CLEAN" : n->compared ? "DIFFERS" : "nothing compared");
    }
    if (any && n_nested) hos_log("hl replay: %lld gate calls answered 0 because a replay was running on the thread (inner units run translated)", (long long)n_nested);
}

int hl_replay_gate(HlReplayUnit *u, Ctx *c) {
    if (!u->wanted || hl_replay_nest) return 0;
    const int64_t k = __atomic_add_fetch(&u->n.calls, 1, __ATOMIC_RELAXED);
    if (!u->translated) u->translated = (void *)hl_translated(u->guest);
    if (!u->translated || !hl_supported_build()) return 0;
    if (every > 1 && k % every) { ADD(u->n.skipped); return 0; }
    const int r = run(u, c);
    hl_replay_report(0);
    return r;
}
#endif
typedef int hl_replay_unit_t;   /* (a normal build: nothing above) */
