# The generic write-log replay (native/replay)

The exact check of a native unit against the translation of the same guest function, whatever the function calls. Code: `engine/host/hl_replay.h`,
`engine/host/hl_replay.c`; test: `engine/tests/hl_replay_test.c` (`python -I -B tests/test_hl_replay.py --cc clang`, game-free). First user:
the cloth integrate operator (`hl_integrate.c`). Method: `cloth-step.md` (SUBSYS2 / CLOTH2).

A CHECK build only: `RX_STORE_LOG=1` at build time (the lift logs every store). A normal build has no code for it: `hl_replay_gate` is 0,
`hl_replay_wanted` is 0, `hl_replay_store` is a plain store, `HL_GATE` is what it was.

## What one replayed call does

1. The translation runs on the entry registers with the thread's store log on (address, size, old, new of every store).
2. Every logged byte is put back to its first old value (the rewind), the registers to the entry's.
3. The native runs on them with the log on again. Translated callees it calls (virtual ones too) are logged by the lift; its own stores are logged
   by `hl_replay_store`.
4. Compared: every byte the translation wrote (bytes below the entry `sp` and within 32 KB of it are dead stack and skipped); every store of the
   native against the translation's set (a store to a byte the translation never wrote is an "outside" store); x19..x30, sp, d8..d15 (all 128
   bits, or the low 64 with `HLR_D_LOW64`), FPCR, FPSR (the IXC bit apart); and the result registers the unit names (`ret_x`, `ret_v`).
5. The native's stores are undone (newest first), the translation's final bytes and registers put back: the game always gets the translation's.

A native that declines (returns 0: it must not have stored anything nor touched `c`) is counted as declined and the translation's results stay.
If it did store, or changed a register, the call is also counted as "declined with a trace" (a bug: in production the translation would then run on
changed memory) and logged; the report is not CLEAN while that counter is above 0.

## API (what a unit writes)

```c
#include "hl_replay.h"

static int my_native(Ctx *c, void *user) {      /* 1 answered, 0 declined. EVERY store to guest memory goes through hl_replay_store */
    ...
    uint32_t v = ...;
    hl_replay_store(addr, &v, 4);               /* logged while replayed, then memcpy + HOS_WRITTEN */
    ...                                         /* calls into translated callees: as the unit does today (hl_translated(...)(c) on a saved Ctx) */
    return 1;
}
HL_REPLAY_UNIT(my_unit, 0x80123450ULL, "my unit", my_native, NULL /*user*/, HLR_X0 /*result x regs*/, 0 /*result v regs*/, 0 /*flags*/, NULL /*describe*/)

HL_GATE(80123450, "<hash>") {
    if (hl_replay_gate(&my_unit, c)) return 1;  /* the check, when HL_REPLAY names this function: c holds the translation's results */
    ...the unit's normal path (native when its own switch is on, else return 0)...
}
/* where the unit sets hl_gate_on_80123450:  ... || hl_replay_wanted(&my_unit) */
```

- `ret_x` / `ret_v`: bit i for a result register x_i / v_i (void function: 0). v results are compared in all 128 bits.
- `describe(entry, buf, n, user)`: optional, adds the unit's own view of its inputs to the first mismatch's log line.
- `HL_REPLAY_UNIT` registers the unit from a constructor (`hl_replay_register`); `hl_replay_enable(unit, control)` is what `HL_REPLAY=` does,
  for a unit's own legacy switch (integrate's `HL_INTEGRATE_REPLAY=1|2` still works, `=2` is the control).
- `hl_replay_gate` returns 0 when the unit is not wanted, when a replay already runs on the thread, when `HL_REPLAY_EVERY` skips the call,
  or when the function has no translation: the unit's normal path then runs. It returns 1 after a replayed call (compared, declined, or too big / overflowed).
- The gate must run before the unit's other paths and the unit must not have stored anything before it (the replay owns the first run).

## Switches (check builds; all read once at start)

| switch | meaning |
|---|---|
| `HL_REPLAY=<addrs \| all>` | the functions replayed: hex addresses (0x optional) separated by commas, spaces or semicolons; `all` = every unit that has a `HL_REPLAY_UNIT` |
| `HL_REPLAY_CONTROL=1` | the control: the translation runs twice instead of the native (the method's own noise: shared data, host-side stores, non-determinism) |
| `HL_REPLAY_EVERY=n` | replay one call in n (the others take the unit's normal path); default every call |
| `HL_REPLAY_LOG=n` | the first n mismatching calls of a unit are logged with their inputs (default 12) |
| `HL_REPLAY_REPORT_S=n` | seconds between counter lines (default 60); one more at exit |

Counter line, one per unit that was called (the game log):
`hl replay integrate 0x8003d320 (native against the translation): calls N compared N declined N (with a trace N) skipped N; mismatching calls N (B bytes), outside-store calls N (B bytes), register differences N, fpsr differences N, log overflows N, too big N; S stores, D distinct bytes: CLEAN|DIFFERS|nothing compared`.
A clean unit has `compared > 0` and all four difference counters 0. A mismatch line is `hl replay <name> <addr>: MISMATCH bytes B outside O (first A) regs [x19 v9 ...] fpsr F (translated vs native): inputs x0..x7, sp, v0..v3 (low 64 bits), fpcr, fpsr | <describe text>; [addr: translated XX native YY] ...` (first six bad bytes).
`log overflows` counts calls whose log passed 1 M stores (not compared); `too big` those that wrote more than 4 M distinct bytes (not compared).

## The nested-units rule

While a replay runs on a thread (`hl_replay_nest` > 0, both runs), **every `HL_GATE` of that thread answers 0**: the translation of the function
and of every callee runs, so every store is in the log. The rule is in the `HL_GATE` macro (`hl_host.h`, check builds only), so gated units follow it
without any code. Consequences:

- Only the outermost replayed function is checked in a call; an inner unit that is also in `HL_REPLAY` shows `calls` but stays untouched (the
  report says how many gate calls answered 0 for the nest). To check the inner unit, run with HL_REPLAY naming only it (the outer unit then runs
  translated or native, outside any replay, and the inner is replayed when it is reached), or name it in a second run.
- A native unit being **checked** may call translated callees: they run translated (their gates decline); its own native sub-kernels (plain C) are fine.
- Functions answered through a pointer (`HL_ANSWER`) follow it too: in a check build `a64_lookup_replaced` (hl_host.c) hands the lifted code a
  trampoline per answer that runs the translation (`hl_translated(guest)`) while a replay runs on the thread. Nothing to write in the unit.
- The lift hooks (`hl_math_probe_hit` / `hl_math_probe_jump`: the contact solver's record-loop and row hooks, the culling and occlusion hooks) do nothing
  while nested. Such a unit is replayed from the gate of its function like the others (the hook stays out of the replayed run).
- The blanket bypass also switches off the gates that are not native units (jobs, mainloop, gfx, trace, the cloth-60 hold, the timers of
  `cl_timer`) inside a replayed tree: a function whose tree reaches them is out of scope of this check.
- Native code that is neither a gate, an answer nor a lift hook (step hooks, the GPU side, a unit's own switches read in a callee) is not stopped.

## What the method cannot see (so a clean replay does not prove it)

- Atomic read-modify-writes and stores of host code the guest calls (the SDK mutex, thread functions): not logged, so not rewound or compared.
- Another thread writing the same bytes during the call: the rewind overwrites them (check functions whose data the thread owns for the call; the
  control run shows the noise), and a different value read by the second run shows as a mismatch.
- Reads: the replay reads the memory as the translation had it (the rewind), so inputs read from memory are the same; but an input from outside
  (a clock, an I/O result, a host callback) must be deterministic across the two runs.
- A function that spawns work for another thread: that work runs once or twice, unlogged.
- Overflow of the log (1 M stores) and bytes written by the native with `memcpy` straight into `GP()` (not `hl_replay_store`): the second is a bug of the
  unit, it shows as a mismatch or is lost: use `hl_replay_store` for every store.

## Porting a unit (checklist)

1. Make the native body a function `int fn(Ctx *c, void *user)` that leaves `c` untouched and stores nothing when it declines (check every value rule BEFORE the first store).
2. Replace every guest store by `hl_replay_store(a, p, n)` (or a thin local wrapper like integrate's `gstore`).
3. Declare `HL_REPLAY_UNIT`, name the result registers, add the `hl_replay_gate` line at the top of the gate and `hl_replay_wanted` where the gate is switched on.
4. A check build (`RX_STORE_LOG=1`), `HL_REPLAY=0x<addr>` (or `all`), play the scene; the report must say CLEAN with `compared` in the tens of thousands.
   Run `HL_REPLAY_CONTROL=1` once: it must be clean too (otherwise the function is not checkable by this method: shared writes, or non-determinism).
5. Take the hash of the function's lifted text from that same lift (`python -I nx2/hl_gates.py <gen> --hash <addr>`) and put it in `HL_GATE`.

## First user: the integrate operator

`hl_integrate.c` declares `replay_unit` (guest `0x8003d320`, no result register, describe = `dt`, `n`, the mode flags). `HL_INTEGRATE_REPLAY=1` and
`HL_REPLAY=0x8003d320` are the same thing. The earlier advice to run with `HL_MATH_UNITS=none` is no longer needed: the nest rule keeps other units off while
it is replayed.
