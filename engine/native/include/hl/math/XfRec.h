// Copyright (C) 2026 Sacrappy
// Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

// HeyListen native engine (NATIVE batch 2, group g11): the transform-record builder at guest 0x8027d040 (HOT120 rank 107). It is a
// straight run of vector arithmetic (no loop, no branch on data) that builds, in a record of 0x200 bytes plus a hash word, a
// transform given as four rows (v0..v3, the fourth the translation) with a second basis (v4..v7: three rows and a translation),
// their composition, and the inverse blocks of the first transform's 3x3 (cofactors over the determinant, the Newton-refined
// reciprocal of the guest, a zero determinant giving zero rows). The tail takes the record's first axis from the translation of the
// inverse (+0x130..+0x13c), normalises a direction (reciprocal square root, two Newton steps), and stores w1 / w2 and their quotient.
// The hash of the 0x200 bytes (0x812bb500) and the 814e6be0 row copies are the host's business: this kernel only fills the record
// bytes the guest writes (xfrec_ranges), in an image the caller then stores.
#ifndef HL_MATH_XFREC_H
#define HL_MATH_XFREC_H

#include <cstdint>

namespace hl::math {

struct XfRecArgs {
    float v[8][4];       // v0..v7 at entry
    uint32_t w1, w2;     // w1, w2 at entry (the two counts stored at +0x28 / +0x2c; their quotient at +0x38)
    uint32_t arg0, arg1; // the two caller-stack words at entry sp + 0 and sp + 8 (copied raw to +0x20 / +0x24)
    bool fz;             // FPCR.FZ
};

// The record bytes the guest writes before it hashes the record: [0, 0xc) [0x10, 0x1c) [0x20, 0x30) [0x38, 0x3c) [0x40, 0x200).
struct XfRange { uint32_t lo, hi; };
extern const XfRange xfrec_ranges[5];

// 0: done (out holds those bytes: out is 0x200 bytes, the others left as they were), 1: a value outside the exact rules
// (out content undefined, nothing else touched)
int xfrec_build(const XfRecArgs& a, uint8_t* out);

}   // namespace hl::math

#endif
