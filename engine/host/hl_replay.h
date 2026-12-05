// Copyright (C) 2026 Sacrappy

/* (HeyListen native engine) The generic write-log replay: the exact check of a native unit against the translation of the same guest
   function, whatever the function calls. Notes and the rules: docs/native-engine/replay.md.

   A CHECK build only (RX_STORE_LOG=1 at build time: the lifted code logs its stores). A normal build compiles every call below to
   nothing: hl_replay_wanted is 0, hl_replay_gate is 0, hl_replay_store is a plain guest store.

   One call checked: the translation runs with the thread's store log on; the logged bytes are put back to their old values; the
   native runs on the same registers (it may call translated callees, virtual ones included: their stores are logged by the lift,
   its own go through hl_replay_store); then every byte the translation wrote is compared, no store of the native may land outside
   that set, the callee-saved registers (x19..x30, sp, d8..d15), FPCR, FPSR and the result registers the unit names are compared.
   The game always gets the translation's bytes and registers.

   A unit:

       static int my_native(Ctx *c, void *user) { ...; return 1; }   // 1 answered, 0 declined (nothing stored, c untouched)
       HL_REPLAY_UNIT(my_unit, 0x80123450ULL, "my unit", my_native, NULL, HLR_X0, 0, 0, NULL);
       HL_GATE(80123450, "<hash>") {
           if (hl_replay_gate(&my_unit, c)) return 1;     // the check, when HL_REPLAY names this function
           ...the unit's normal path...
       }
       // and where the unit sets its hl_gate_on_80123450: `|| hl_replay_wanted(&my_unit)`.

   Switches (read once; check builds only): HL_REPLAY=<addresses | all>, HL_REPLAY_CONTROL=1, HL_REPLAY_EVERY=n, HL_REPLAY_LOG=n,
   HL_REPLAY_REPORT_S=n (docs/native-engine/replay.md). */
#ifndef HL_REPLAY_H
#define HL_REPLAY_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef HL_REPLAY_TEST
#include "hl_replay_test_stubs.h"
#else
#include "hl_host.h"
#endif

/* HlReplayUnit.flags */
enum {
    HLR_D_LOW64 = 1,   /* compare only the low 64 bits of v8..v15 (the AAPCS callee-saved part); default: all 128 bits */
};
/* ret_x / ret_v: bit i set when x_i / v_i carries a result of the function (compared after the call) */
enum {
    HLR_X0 = 1u, HLR_X1 = 2u, HLR_V0 = 1u, HLR_V1 = 2u,
};

typedef int (*HlReplayNative)(Ctx *c, void *user);
/* optional: text for the first mismatches' log line, from the registers at the call's entry (the unit's own view of its inputs) */
typedef void (*HlReplayDescribe)(const Ctx *entry, char *buf, size_t n, void *user);

typedef struct HlReplayCounters {
    volatile int64_t calls, skipped, compared, declined, declined_dirty, mismatch_calls, mismatch_bytes, outside_calls, outside_bytes, reg_calls, fpsr_calls,
        overflow, too_big, stores, bytes, logged;
} HlReplayCounters;

typedef struct HlReplayUnit {
    uint64_t guest;
    const char *name;
    HlReplayNative native;
    void *user;
    uint32_t ret_x, ret_v, flags;
    HlReplayDescribe describe;
    int wanted, control;    /* set by HL_REPLAY at registration (hl_replay_enable can set them too) */
    void *translated;       /* (the lifted function, found at the first call) */
    HlReplayCounters n;
} HlReplayUnit;

#if defined(A64_STORE_LOG)
extern _Thread_local int hl_replay_nest;   /* > 0 while this thread runs a replay: every HL_GATE answers 0 then (the translation runs) */
void hl_replay_register(HlReplayUnit *u);
void hl_replay_enable(HlReplayUnit *u, int control);   /* what HL_REPLAY=<its address> does (HL_REPLAY_CONTROL: control != 0) */
int hl_replay_gate(HlReplayUnit *u, Ctx *c);           /* 1: the call was replayed, c and memory hold the translation's results */
void hl_replay_store(uint64_t guest, const void *p, uint32_t n);   /* a native store to guest memory: logged while the native is replayed */
void hl_replay_report(int final);
static inline int hl_replay_wanted(const HlReplayUnit *u) { return u->wanted; }
#define HL_REPLAY_NESTED() (hl_replay_nest != 0)
#else
static inline void hl_replay_register(HlReplayUnit *u) { (void)u; }
static inline void hl_replay_enable(HlReplayUnit *u, int control) { (void)u; (void)control; }
static inline int hl_replay_gate(HlReplayUnit *u, Ctx *c) { (void)u; (void)c; return 0; }
static inline void hl_replay_store(uint64_t guest, const void *p, uint32_t n) {
    memcpy(GP(guest), p, n);
    HOS_WRITTEN(GP(guest), n);
}
static inline void hl_replay_report(int final) { (void)final; }
static inline int hl_replay_wanted(const HlReplayUnit *u) { (void)u; return 0; }
#define HL_REPLAY_NESTED() 0
#endif

/* a unit's record, registered at start (a constructor) */
#define HL_REPLAY_UNIT(var, addr, nm, fn, usr, retx, retv, flg, desc) \
    static HlReplayUnit var = {(addr), (nm), (fn), (usr), (retx), (retv), (flg), (desc), 0, 0, NULL, {0}}; \
    __attribute__((constructor)) static void hl_replay_reg_##var(void) { hl_replay_register(&var); }

#endif
