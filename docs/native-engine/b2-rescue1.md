# NATIVE batch 2, RESCUE1 (Sonnet): the units the packet agents left undone

Local branch `native/b2-rescue1` from `native/replay2` (not pushed); it contains `native/b2-p12` by merge. Code and game-free tests only: no game build, no run.
Gate hashes are placeholders (`00000000b2e5....`), TO RETAKE by the integrator (`python -I nx2/hl_gates.py <gen> --hash <addr>`). Everything is off by default.

## 1. 0x814ee4a0 `span` (b2-p12): finished
See `b2-p12.md`. New: `hl/math/ArmFma.h`, a TOTAL Arm FMADD (`arm_fmadd32(addend, n, m, fz, dn, &flags)`: any operands, FZ, DN, the FPSR flags; it is the
first thing `span_result` calls, after the table callback, so the unit never declines there). Test `engine/native/tests/arm_fma_test.cpp`: a NaN / invalid
truth table, 35,152 table cases and 1.3 million random, cancellation and tiny-range cases against the CPU's own FMA3 (MXCSR DAZ/FTZ as FZ), hand cases of
Arm's tininess-before-rounding flush, six mutants all failing. The header is separate from `ArmScalar.h` of `native/b2-g12` (names `kFma*`) so the two merge.
Also checked against the lift runtime's own exact FMADD (`recomp_fpe_fma32` of `a64_suyu.c`): `engine/tests/test_armfma_lift.py`, 4,000,000 triples (specials, NaNs, FZ off/on), same bits and FPSR flags (IXC apart): 0 differences. (So the replay will not report fpsr differences for `span`.)

## 2. 0x80731c40 (b2-p15): the volume-plane builder, DONE (all paths but the stale-register ones)
Not an inverse-matrix leaf in the sense of the triage: x0 = a list (count word +0x490, 24 entries of 16 bytes from +0x494), x1 = a 3x4 block, x2 = a 4x4 block,
x3 = optional reference direction (3 floats), w4 bit 0 = also the edge planes, s0 / s1 the two depths. It inverts the 4x4 (cofactors, one division), inverts
the 3x3 and carries the translation, builds the eight box corners (x, y = +-1; z = s1 for corners 0, 1, 4, 5 and s0 for 2, 3, 6, 7), maps each through both
inverses with a perspective divide per coefficient, then for six faces (a table of corner indices, guest 0x83f498ac, ints) makes a plane (the cross product
of two normalised edges, unit-checked to 2^-20, flipped to face the centre) and merges it into the list; with a reference it also makes six edge planes
(reference x face normal, crossed again) that must have every corner on the inner side. Merge: a stored plane with the same direction (|dot - 1| <= 2^-20)
keeps the larger offset (an offset-lane store), else the plane is appended (count + 1; the list is full at 0x18 and then every index clamps to slot 0, as the
game's `csel` does).
- Files: `engine/native/include/hl/math/PlaneSet.h`, `engine/native/src/math/PlaneSet.cpp` (the kernel on a copy of the list, tells which parts the guest writes),
  `hl/c/hl_b2e5.h` + `src/c/hl_b2e5.cpp` (C surface), `engine/host/hl_b2e5.c` (gate `00000000b2e50001`, HL_REPLAY_UNIT, switches `HL_B2E5=planes|all`,
  `HL_B2E5_PLANES=0|1`, counters). Syntax-checked with and without `-DA64_STORE_LOG=1` against the runtime headers.
- Arithmetic: every operation is the game's in the game's order and fused forms (the planes are compared with tolerances and merged on exact direction match).
  Two policies run the same code: `Fast` (Exact.h's Guard) and, if it declines, `Total` (ArmFma.h: also answers the exact-zero fused sums and binary32
  midpoints Guard gives up on; any flag but inexact still declines). Subnormals, infinities, NaNs and a division by zero decline.
- Declines (before any store; the unit stores at the end): FPCR bits but FZ; a read outside the guest; a count above 0x18; a corner index outside 0..7;
  a reference or the table overlapping the list; a zero determinant of either matrix (the game then continues on stale registers; not replicated); a length
  of infinity (the game's two constant-scaled branches 0x83e60ccc / 0x83e610e0 are not replicated).
- Stack: the game's frame is dead stack; v8-v15 upper halves are zeroed as its epilogue's `ldp d` does.
- **Test (the strong one):** `engine/tests/test_planeset_oracle.py` runs random inputs through the kernel and through the REAL lifted function (the text is
  copied from the lift at run time into a temp header, SKIP without it; the runtime is the kit's `a64.h` with the lift's `a64_fpx.h` / `a64_suyu.c`):
  20,000 runs (a third with structured 0 / +-1 / +-0.5 / 2 matrices, half with a reference, a quarter with edge planes, lists pre-seeded from a first run so
  directions repeat, counts up to the cap): answered 19,455, declined 545, MISMATCHES 0, count changed in 17,775 runs. Seven mutants (dot order, length
  order, offset max, flip, an edge corner, a determinant term, the output order) each fail with 200 to 3,800 mismatches.
- `engine/native/tests/plane_set_test.cpp`: game-free hand cases (box, merge, singular, NaN, cap clamp, reference).
- Risks: the d8-d15 handling (checked by the replay, `HLR_D_LOW64` is not set); `p` the host struct is 0x4f0 bytes on the stack; the unit has not run in the
  game. Stale-register paths (a zero determinant) always decline.

## 3. Not done (precise next steps)
- 0x8025bcc0 (b2-p08), 0x80210ae0 FP block (b2-p13), 0x80833760 (b2-p09), 0x835c1d10 stage 2 (b2-p21), 0x81b409e0 (b2-p20), 0x8020c8a0, 0x8020dd20,
  0x80733be0, 0x807352f0: not started in this session (context). The method that worked for 0x80731c40 and should be reused: (a) read the asm into a
  symbolic trace (a scratch script that maps registers to expressions over the input arrays: `E:\OOT\scratch-b2-rescue1\tools\sym.py`, `nest.py`), (b) write
  the arithmetic as nested named formulas, (c) check against the lifted function with `tests/planeset_oracle_lift.c` / `planeset_oracle_drv.cpp` as the
  model (the lift harness is generic: change the function text and the driver), (d) mutate.
