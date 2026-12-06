# NATIVE batch 2, RESCUE10 (Sonnet): continuing rescue7

Local branch `native/b2-rescue10` from `native/b2-rescue7` (not pushed). Code and game-free tests only: no game build, no run. Gate hashes are placeholders
(`00000000b2ee....`), TO RETAKE by the integrator (`python -I nx2/hl_gates.py <gen> --hash <addr>`). Everything is off by default. Method as in `b2-rescue7.md`
(Fast policy of `hl/math/ArmOps.h`; an oracle test against the REAL lifted function copied from the local lift at run time, SKIP without it; mutants).
Oracle runs: llvm-mingw's `bin` on PATH (`E:\OOT\rl-devbuild\tools\llvm-mingw\bin`), `TMP`/`TEMP` on E:.

## 1. 0x81b409e0 "push": path A DONE (oracle: 0 mismatches)

Arguments: x0 = a record (entry list pointer `+0x28`, count `+0x30`, mode-2 limit `+0x38`, mode-3 limit `+0x40`), x1 = the output record (`+0x20` -> output vectors, 16 bytes each),
x2 = the transform record (`+0x18` source base, byte `+0x24` source stride, 4x4 block `+0x90..+0xcf`: three rows and the translation), x3 = a control record (word `+0x40` the mode,
float `+0x28` the current value, `+0x18` -> float array for mode 2), s0 the float argument. No result but x0 (the profiler slot) and x0 only matters to the replay.
- Returns at once (no store, no register but d8's upper half): mode 0, or `s0 <= 0` (ordered) with mode 2 or 3.
- The profiler scope: `slot = [tpidr_el0 + 0x20]`; **path A = slot non-null and `[slot + 0x3e0] == 0`** (plus the byte read through the pointer at 0x84cb83b0 must be readable).
  Slot null (the mutex path) and a non-zero profiler state (callees 0x816e09e0 / 0x800430a0 ...) are declined before anything is read for the compute, nothing stored.
  On path A the scope exit is a plain `ret` whatever that byte says (`w8 = 1`), so path A has no call at all.
- Prefix: `s2 = q1[0] / s0` with q1 the 16 bytes at `[[0x84ca4680] + 0x60]`; the guest's `fdiv v2.2s` also divides `q1[1]` by zero (lane 1, unused): the translation raises
  **no flag** for a non-zero numerator and IOC for 0 / 0, which is what the kernel reports (`fpsr_add`) and the oracle compares (the hardware would raise DZC: a replay
  against real hardware is not what this unit is checked with). Subnormal / NaN / infinite q1[1] declines.
- Per entry (16 bytes: `u16 out index`, `u16 source index`, floats at `+4`, `+8`, `+0xc`): source vector at `srcbase + stride * source index`, moved by the block
  `pos = ((T + M0 x) + M1 y) + M2 z` lane by lane (four lanes, products and sums rounded alone, no fused form).
  - mode 1: store `pos` at `out + 16 * out index`.
  - mode 3 (`s7 = cur - [entry + 8]`, `cur` the float at x3 + 0x28): `s7 <= [[0x84ca4680] + 0x50]` stores `pos`; `s7 >= [x0 + 0x40]` ENDS the loop; else the stored vector `out`, `diff = out - pos`,
    `dist = sqrt((d0^2 + d1^2) + d2^2)`, `lim = scale * (s7 * [entry + 0xc])` with `scale = (q1[0] / [x0 + 0x40]) * s2`; `dist <= lim` stores nothing, else `out + diff * {a, b, a, b}`
    with `a = (q1[0] / dist) * (lim - dist)`, `b = (q1[1] / dist) * (lim - dist)`.
  - mode 2 (`s18 = cur - [entry + 4]`, limit `[x0 + 0x38]`): `s18 <= s4` stores the **distance** (float) at `[x3 + 0x18] + 4 * out index` (no vector); `s18 >= limit` stores `pos`;
    else the push-out above with `lim = (s2 - s5 * s18) * floatarray[out index]`, `s5 = (q1[0] / limit) * s2`; the float array and the vector array are read through the kernel's own
    overlay of what it has already written (duplicate out indices work).
  - any other mode word (4, 5, ...) stores nothing.
- Declines (before any store): FPCR bit but FZ (host), a read outside the guest, a store range meeting any range the guest reads after it (entries, sources, block, cells, the other
  output array, its own frame), more than 1,024 entries, and any value outside the exact rules (the push-out of a zero distance divides by zero: the translation runs).
- Files: `engine/native/include/hl/math/VertexPush.h`, `engine/native/src/math/VertexPush.cpp`, `engine/native/include/hl/c/hl_b2ee.h` + `src/c/hl_b2ee.cpp`, `engine/host/hl_b2ee.c`
  (gate `00000000b2ee0001`, HL_REPLAY_UNIT `push` with result x0, switches `HL_B2EE=push|all`, `HL_B2EE_PUSH=0|1`). Host file syntax-checked with and without `-DA64_STORE_LOG=1`.
- **Test:** `engine/tests/test_push_oracle.py` (+ `push_oracle_lift.c`, `push_oracle_drv.cpp`); the lift's eight callees are stubs that fail the test if reached (scenes where the guest would take the profiler
  scope only check that the native declines with VP_PROFILER). Compared: the whole 1 MB window but the guest's frame, x0, FPSR (but IXC), x19-x30, sp, d8 (upper half zero), d9-d15 untouched.
  Per FPCR.FZ setting, 20,000 runs: answered 17,668 (modes 1 / 2 / 3 / other: 4,531 / 5,171 / 5,269 / 1,724; with stores 11,554; IOC raised 799), declined 998 (overlap 247 = the aliasing scenes the
  generator makes; zero-distance push-outs 380; every other decline of a random scene is counted as a mismatch: 0), profiler scenes 1,334, **0 mismatches**. Branch counts: mode 1 26,656; mode 3 near 12,206 /
  loop end 760 / push 7,921 / skip 1,706; mode 2 distance 12,923 / pos 1,697 / push 9,003 / skip 2,169. A quarter of the mode 2 / 3 scenes are tie scenes (s7 equal to the near limit or to the limit,
  distance and push limit both zero) so that the strict / non-strict compares are told apart.
- **Mutants** (43, `E:\OOT\scratch-b2-rescue10\mutrun.py` + `mut_push.py`, local): 42 killed (transform order / lanes, each compare's boundary, the mode-3 loop end, the scale, the push-out's lane
  pairing, signs, the limit order, which entry float, s0 versus s0 read from the record, the overlay of the vector and the float array, the output / source index strides, the early returns,
  x0, the flag, the block offsets, the overlap rule, the profiler test, signed count). One survivor, equivalent for answered scenes: `s0 >= 0` for `s0 > 0` in the early return (at
  s0 = 0 the guest returns at once, the mutant carries on into the zero division, which declines).
- Not covered by the oracle: the replay's own checks of the write set against the store log (run `HL_REPLAY=0x81b409e0` in a `RX_STORE_LOG=1` check build); the unit has not run in the game.
  Hardware DZC for the lane-1 division is not raised (neither by the translation).
