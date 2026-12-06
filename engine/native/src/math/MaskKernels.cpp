// Copyright (C) 2026 Sacrappy
// Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

// HeyListen native engine: the P21 kernel (hl/math/MaskKernels.h). The decisions and their order are those of the guest; the bodies
// are written as the three tests they make (the object's two planes, the box of the bit-3 path, and the masks).
#include "hl/math/MaskKernels.h"

#include <cstring>

#include "hl/math/Exact.h"

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace hl::math {

namespace {

bool rd(const HlB2P21Mem& m, uint64_t a, void* p, uint64_t n) { return m.read(m.ctx, a, p, n) != 0; }

float ldf(const uint8_t* b, uint32_t off) {
    float f;
    std::memcpy(&f, b + off, 4);
    return f;
}

bool overlaps(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) { return a < b + bn && b < a + an; }

// the guest's masks of the record word for index idx: index 0 clears bits 0 and 1, any other index clears its own bit
uint32_t index_mask(uint32_t idx) { return idx == 0 ? 0xfffffffcu : ~(1u << (idx & 31u)); }

// the largest of the four lanes, as fmaxv (FMAX of ordinary values: +0 above -0)
float max4(const float* v) { return fmax(fmax(v[0], v[1]), fmax(v[2], v[3])); }

}   // namespace

int mask_update(const HlB2P21Mem& mem, uint64_t rec, uint64_t in, float sIn, uint32_t flags, HlB2P21Out& out) {
    out.store = 0;
    out.word = 0;
    out.addr = rec + 0x10;

    // the record: the table pointer (+0), the index's pointer (+8, its byte at +0x22); the occlusion test first
    uint64_t a = 0, b = 0, obj = 0;
    uint8_t idx = 0;
    if (!rd(mem, rec, &a, 8) || !rd(mem, rec + 8, &b, 8) || !rd(mem, b + 0x22, &idx, 1)) return HL_B2P21_READ;
    if (flags & 0x10u) {
        uint64_t occ = 0;
        if (!rd(mem, a + 0x818, &occ, 8)) return HL_B2P21_READ;
        if (occ) return HL_B2P21_OCCLUSION;
    }
    if (!rd(mem, a + 8 * (uint64_t)idx + 0x18, &obj, 8)) return HL_B2P21_READ;
    uint8_t xin[16], f24 = 0;
    uint32_t word = 0;
    if (!rd(mem, in, xin, 16) || !rd(mem, rec + 0x10, &word, 4) || !rd(mem, rec + 0x24, &f24, 1)) return HL_B2P21_READ;
    const float r = ldf(xin, 0xc), p0 = ldf(xin, 0), p1 = ldf(xin, 4), p2 = ldf(xin, 8);

    Guard g;
    const float s = g.in(sIn);
    const float rr = g.in(r);
    const float q0 = g.in(p0), q1 = g.in(p1), q2 = g.in(p2);
    uint8_t t8[4];
    if (!rd(mem, obj + 0x1c8, t8, 4)) return HL_B2P21_READ;
    const float tObj = g.in(ldf(t8, 0));

    // step 1: the first test (the object's bound against the radius and the scalar), then the projection of the query vector onto
    // two planes at obj+0xa8, combined with four rows at obj+8 and the scalar; the mask word loses the index bit unless the largest of
    // the four results is below the radius
    bool clearIdx = false;
    const float d1 = g.sub(tObj, rr);
    if (d1 > -s) {
        clearIdx = true;
    } else {
        uint8_t P[32], G[64];
        if (!rd(mem, obj + 0xa8, P, 32) || !rd(mem, obj + 8, G, 64)) return HL_B2P21_READ;
        float dist[2];
        for (uint32_t l = 0; l < 2; l++) {
            // ld4 of .2s: plane l reads floats 4l..4l+3 of the 8 (element k of lane l at byte 16l + 4k)
            const float f0 = g.in(ldf(P, 16 * l + 0)), f1 = g.in(ldf(P, 16 * l + 4)), f2 = g.in(ldf(P, 16 * l + 8));
            const float f3 = g.in(ldf(P, 16 * l + 12));
            float t = g.mul(f0, q0);
            t = g.fma(t, f1, q1);
            t = g.fma(t, f2, q2);
            dist[l] = g.add(f3, t);
        }
        float v[4];
        for (uint32_t l = 0; l < 4; l++) {
            // ld4 of .4s: row l of the 16 floats of G (element k of lane l at byte 16l + 4k)
            const float a0 = g.in(ldf(G, 16 * l + 0)), a1 = g.in(ldf(G, 16 * l + 4));
            const float a2 = g.in(ldf(G, 16 * l + 8)), a3 = g.in(ldf(G, 16 * l + 12));
            float t = g.mul(a0, dist[0]);
            t = g.fma(t, a1, dist[1]);
            t = g.fma(t, a2, s);
            v[l] = g.sub(t, a3);
        }
        clearIdx = !(max4(v) < rr);
    }

    // step 2: bit 3 of the record's flag byte: the second object's (+0x30 of the table) four rows at +0x108 transform the query vector,
    // then its test and its rows at +8 decide the bit
    bool clear3 = false;
    if (f24 & 8u) {
        uint64_t o0 = 0;
        if (!rd(mem, a + 0x30, &o0, 8)) return HL_B2P21_READ;
        // the spans read after the store of step 1: a store onto them would change what the guest reads
        const uint64_t w = rec + 0x10;
        if (overlaps(w, 4, in, 16) || overlaps(w, 4, a + 0x30, 8) || overlaps(w, 4, o0 + 8, 64) ||
            overlaps(w, 4, o0 + 0x108, 64) || overlaps(w, 4, o0 + 0x1c8, 4))
            return HL_B2P21_OVERLAP;
        uint8_t R[64], F[64], T0b[4];
        if (!rd(mem, o0 + 0x108, R, 64) || !rd(mem, o0 + 8, F, 64) || !rd(mem, o0 + 0x1c8, T0b, 4)) return HL_B2P21_READ;
        float W[4];
        for (uint32_t l = 0; l < 4; l++) {
            // ld1 of four .4s rows: row k lane l at byte 16k + 4l
            const float r0 = g.in(ldf(R, 4 * l)), r1 = g.in(ldf(R, 16 + 4 * l));
            const float r2 = g.in(ldf(R, 32 + 4 * l)), r3 = g.in(ldf(R, 48 + 4 * l));
            float t = g.mul(r0, q0);
            t = g.fma(t, r1, q1);
            t = g.fma(t, r2, q2);
            W[l] = g.add(r3, t);
        }
        const float tBox = g.in(ldf(T0b, 0));
        const float d3 = g.sub(tBox, rr);
        if (d3 > -W[2]) {
            clear3 = true;
        } else {
            float v[4];
            for (uint32_t l = 0; l < 4; l++) {
                const float a0 = g.in(ldf(F, 16 * l + 0)), a1 = g.in(ldf(F, 16 * l + 4));
                const float a2 = g.in(ldf(F, 16 * l + 8)), a3 = g.in(ldf(F, 16 * l + 12));
                float t = g.mul(a0, W[0]);
                t = g.fma(t, a1, W[1]);
                t = g.fma(t, a2, W[2]);
                v[l] = g.sub(t, a3);
            }
            clear3 = !(max4(v) < rr);
        }
    }

    if (!g.ok) return HL_B2P21_VALUE;
    if (!clearIdx && !clear3) return HL_B2P21_ANSWERED;
    uint32_t nw = word;
    if (clearIdx) nw &= index_mask(idx);
    if (clear3) nw &= ~8u;
    out.store = 1;
    out.word = nw;
    return HL_B2P21_ANSWERED;
}

}   // namespace hl::math
