// Copyright (C) 2026 Sacrappy
// Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

// HeyListen native engine: the angular-step integrator of hl/math/RotStep.h. The operations are the guest's, in its order and with its
// fused steps (FMADD d = a + n m, FNMSUB d = n m - a), the scalar ones tested by Guard (hl/math/Exact.h), the four-lane ones by block
// (hl/math/Vec.h): any value the translation and x86 could tell differently makes the call give up with nothing written.
#include "hl/math/RotStep.h"

#include <cstring>

#include "hl/math/Exact.h"
#include "hl/math/Vec.h"

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace hl::math {

namespace {

inline float rdf(const uint8_t* p) {
    float f;
    std::memcpy(&f, p, 4);
    return f;
}
inline uint32_t rdw(const uint8_t* p) {
    uint32_t w;
    std::memcpy(&w, p, 4);
    return w;
}
inline float neg(float a) { return f32(bits(a) ^ 0x80000000u); }

// FCVTZS Xd, Sn then the split the game makes: the top byte of the 32-bit integer part indexes the table, the low 24 bits over 2^24 are
// the fraction (UCVTF with 24 fractional bits: exact). False when the conversion would saturate (or the value is not finite).
inline bool split(float s, uint32_t& idx, float& frac) {
    if (!(s >= -9223372036854775808.0f && s < 9223372036854775808.0f)) return false;
    const uint64_t x = static_cast<uint64_t>(static_cast<int64_t>(s));
    idx = static_cast<uint32_t>(x >> 24) & 0xffu;
    frac = static_cast<float>(static_cast<uint32_t>(x) & 0xffffffu) * (1.0f / 16777216.0f);
    return true;
}

}   // namespace

int rot_step(const RotStepArgs& a, RotStepOut& o) {
    Guard g;
    Block b(a.fz);
    const float dt = g.in(a.dt);
    const F4 dtv = _mm_set1_ps(dt);

    // the three angles in fixed point
    const float kTurn = f32(0x4e22f983u);   // 2^32 / 2 pi
    const float s1 = g.mul(g.in(rdf(a.p + 0x20)), kTurn);
    const float s2 = g.mul(g.in(rdf(a.p + 0x24)), kTurn);
    const float s3 = g.mul(g.in(rdf(a.p + 0x28)), kTurn);
    if (!g.ok) return 2;
    uint32_t i1, i2, i3;
    float f1, f2, f3;
    if (!split(s1, i1, f1) || !split(s2, i2, f2) || !split(s3, i3, f3)) return 2;
    const uint8_t *e1 = a.tbl + (size_t)i1 * 16, *e2 = a.tbl + (size_t)i2 * 16, *e3 = a.tbl + (size_t)i3 * 16;
    // entry k: (k0, k1, k2, k3) from the four floats
    const float a0 = g.in(rdf(e1)), a1 = g.in(rdf(e1 + 4)), a2 = g.in(rdf(e1 + 8)), a3 = g.in(rdf(e1 + 12));
    const float b0 = g.in(rdf(e2)), b1 = g.in(rdf(e2 + 4)), b2 = g.in(rdf(e2 + 8)), b3 = g.in(rdf(e2 + 12));
    const float c0 = g.in(rdf(e3)), c1 = g.in(rdf(e3 + 4)), c2 = g.in(rdf(e3 + 8)), c3 = g.in(rdf(e3 + 12));
    // FMADD Sd, Sn, Sm, Sa = Sa + Sn * Sm, once rounded
    const float A3 = g.fma(a1, a3, f1);   // s3 = e1 + e3 f1
    const float A1 = g.fma(a0, a2, f1);   // s1 = e0 + e2 f1
    const float B2 = g.fma(b1, b3, f2);   // s5
    const float B1 = g.fma(b0, b2, f2);   // s2
    const float p6 = g.mul(A3, B2);       // s6 = s3 * s5
    const float C2 = g.fma(c1, c3, f3);   // s16
    const float C1 = g.fma(c0, c2, f3);   // s0
    const float m7 = g.mul(B1, C1);       // s7
    const float m4 = g.mul(A1, C1);       // s4
    const float m1 = g.mul(A1, C2);       // s1
    const float m2 = g.mul(B1, C2);       // s2
    float m18 = g.mul(A3, C2);            // s18
    const float r17 = g.fma(neg(m1), p6, C1);        // FNMSUB s17, s6, s0, s1 = s6 s0 - s1
    m18 = g.fma(m18, m4, B2);                        // FMADD s18, s4, s5, s18
    const float r4 = g.fma(m4, p6, C2);              // FMADD s4, s6, s16, s4
    const float n0 = neg(g.mul(C1, A3));             // FNMUL s0, s0, s3
    const float r0 = g.fma(n0, m1, B2);              // FMADD s0, s1, s5, s0
    if (!g.ok) return 2;

    // the entry's +0x20 / +0x30 vectors plus the increments times dt (lane 3 adds 0 * dt)
    const F4 inc20 = _mm_setr_ps(m7, r17, m18, 0.0f), inc30 = _mm_setr_ps(m2, r4, r0, 0.0f);
    b.chk(dtv, lanes(15));
    const F4 n20 = b.add(load4(reinterpret_cast<const float*>(a.rec + 0x20)), b.mul(inc20, dtv));
    const F4 n30 = b.add(load4(reinterpret_cast<const float*>(a.rec + 0x30)), b.mul(inc30, dtv));
    if (!b.ok()) return 2;

    const float old44 = g.in(rdf(a.rec + 0x44));
    const uint32_t w40 = rdw(a.rec + 0x40) | ~rdw(a.p);
    F4 n00, n10;
    const F4 q10 = load4(reinterpret_cast<const float*>(a.rec + 0x10));
    const F4 t456 = _mm_setr_ps(rdf(a.p + 0x10), rdf(a.p + 0x14), rdf(a.p + 0x18), 0.0f);
    if (!a.damped) {
        const F4 t123 = _mm_setr_ps(rdf(a.p + 4), rdf(a.p + 8), rdf(a.p + 0xc), 0.0f);
        n00 = b.add(load4(reinterpret_cast<const float*>(a.rec)), b.mul(t123, dtv));
    } else {
        const float x1 = rdf(a.p + 4), x2 = rdf(a.p + 8), x3 = rdf(a.p + 0xc);
        const float w1 = a.powf(a.user, x1, dt), w2 = a.powf(a.user, x2, dt), w3 = a.powf(a.user, x3, dt);
        // |+0x44| below 0.00001 (ordered: both are ordinary here) selects the game's constant vector
        const bool small = fabs_bits(old44) < f32(0x3727c5acu);
        const F4 base = small ? load4(reinterpret_cast<const float*>(a.ident)) : load4(reinterpret_cast<const float*>(a.rec));
        n00 = b.mul(_mm_setr_ps(w1, w2, w3, 0.0f), base);
    }
    n10 = b.add(q10, b.mul(t456, dtv));
    const float s44 = g.add(dt, old44);
    if (!b.ok() || !g.ok) return 2;

    store4(o.v00, n00);
    store4(o.v10, n10);
    store4(o.v20, n20);
    store4(o.v30, n30);
    o.w40 = w40;
    o.s44 = s44;
    return 0;
}

}   // namespace hl::math
