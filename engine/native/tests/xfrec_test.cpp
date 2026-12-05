// Copyright (C) 2026 Sacrappy
// Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

// HeyListen native engine: the transform-record builder (hl/math/XfRec.h, guest 0x8027d040) and the vector operations of
// hl/math/NeonOps.h, with no game. The checks do not repeat the kernel's own reading of the guest's program: they test what a
// record IS, in double precision (the copies exactly; the product of the two transforms; the inverse blocks times their sources
// give the identity; the normalised axis; the stored counts and their quotient), then the operations one by one against plain
// float code (fused ones against std::fmaf, the estimate against its definition), then that a value outside the exact rules
// is declined. The write-log replay check of the translated function (host/hl_b2g11.c under hl_replay.c) proves it against the guest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "hl/c/hl_b2g11.h"
#include "hl/math/NeonOps.h"
#include "hl/math/XfRec.h"

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

using namespace hl::math;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); std::exit(1); } } while (0)

namespace {

uint64_t rng_state = 0x9e3779b97f4a7c15ull;
uint32_t rnd() {
    rng_state = rng_state * 6364136223846793005ull + 1442695040888963407ull;
    return (uint32_t)(rng_state >> 33);
}
double drnd(double lo, double hi) { return lo + (hi - lo) * ((double)(rnd() & 0xffffff) / 16777216.0); }

float ldf(const uint8_t* p, int word) { float f; std::memcpy(&f, p + 4 * word, 4); return f; }
uint32_t ldw(const uint8_t* p, int word) { uint32_t w; std::memcpy(&w, p + 4 * word, 4); return w; }

// a 3x3 rotation (Gram-Schmidt of random vectors) times scales: well conditioned
void make_rows(double m[3][3]) {
    double a[3][3];
    for (auto& r : a) for (double& x : r) x = drnd(-1, 1);
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < i; j++) {
            double d = 0;
            for (int k = 0; k < 3; k++) d += a[i][k] * a[j][k];
            for (int k = 0; k < 3; k++) a[i][k] -= d * a[j][k];
        }
        double n = 0;
        for (int k = 0; k < 3; k++) n += a[i][k] * a[i][k];
        n = std::sqrt(n);
        if (n < 0.2) { a[i][0] = (i == 0), a[i][1] = (i == 1), a[i][2] = (i == 2); n = 1; }
        const double s = drnd(0.5, 2.0);
        for (int k = 0; k < 3; k++) {
            a[i][k] /= n;   // (kept unit: the next rows are projected against it)
            m[i][k] = a[i][k] * s;
        }
    }
}

// inverse of an n x n matrix by Gauss-Jordan in double
bool inverse(const double* m, double* inv, int n) {
    double a[4][8];
    for (int i = 0; i < n; i++) for (int j = 0; j < 2 * n; j++) a[i][j] = j < n ? m[i * n + j] : (j - n == i);
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-9) return false;
        for (int j = 0; j < 2 * n; j++) std::swap(a[c][j], a[p][j]);
        const double d = a[c][c];
        for (int j = 0; j < 2 * n; j++) a[c][j] /= d;
        for (int r = 0; r < n; r++) if (r != c) {
            const double f = a[r][c];
            for (int j = 0; j < 2 * n; j++) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) inv[i * n + j] = a[i][n + j];
    return true;
}

struct Case { XfRecArgs a; double M[16], B[16]; };

void make_case(Case& c, bool fz) {
    std::memset(&c, 0, sizeof c);
    double m[3][3];
    make_rows(m);
    for (int r = 0; r < 4; r++) {
        for (int k = 0; k < 4; k++) {
            const double v = r < 3 && k < 3 ? m[r][k] : (r < 3 ? drnd(-1, 1) : (k < 3 ? drnd(-3, 3) : drnd(-1, 1)));
            c.a.v[r][k] = (float)v;
        }
    }
    // the second basis: diagonally dominant, so the full 4x4 inverse is well conditioned
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) c.a.v[4 + r][k] = (float)(drnd(-0.4, 0.4) + (r == k ? drnd(1.5, 2.5) : 0.0));
    c.a.w1 = 1 + rnd() % 200;
    c.a.w2 = 1 + rnd() % 200;
    c.a.arg0 = rnd();
    c.a.arg1 = rnd();
    c.a.fz = fz;
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) { c.M[r * 4 + k] = (r < 3 && k < 3) ? c.a.v[r][k] : (r == 3 ? (k < 3 ? c.a.v[3][k] : 1.0) : 0.0); c.B[r * 4 + k] = c.a.v[4 + r][k]; }
}

double rec(const uint8_t* o, int off, int lane) { return ldf(o + off, lane); }

// X * Y - I, the largest entry (4 x 4 row-major in double; X from the record at off)
double ident_err(const uint8_t* o, int off, const double* src) {
    double e = 0;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        double s = 0;
        for (int k = 0; k < 4; k++) s += rec(o, off + 16 * i, k) * src[k * 4 + j];
        e = std::fmax(e, std::fabs(s - (i == j)));
    }
    return e;
}

void test_record() {
    int answered = 0;
    for (int it = 0; it < 4000; it++) {
        Case c;
        make_case(c, (it & 1) != 0);
        uint8_t out[0x200];
        std::memset(out, 0xaa, sizeof out);
        if (xfrec_build(c.a, out)) continue;
        // the bytes outside the written ranges are untouched
        for (int b = 0; b < 0x200; b++) {
            bool in = false;
            for (const XfRange& r : xfrec_ranges) in |= b >= (int)r.lo && b < (int)r.hi;
            if (!in) CHECK(out[b] == 0xaa);
        }
        // +0x40: the first transform, rows of three words and (0, 0, 0, 1.0): exact
        for (int r = 0; r < 4; r++) {
            for (int k = 0; k < 3; k++) CHECK(std::memcmp(out + 0x40 + 16 * r + 4 * k, &c.a.v[r][k], 4) == 0);
            CHECK(ldw(out + 0x40 + 16 * r, 3) == (r == 3 ? 0x3f800000u : 0u));
        }
        // +0x80: the second basis, exact
        for (int r = 0; r < 4; r++) CHECK(std::memcmp(out + 0x80 + 16 * r, c.a.v[4 + r], 16) == 0);
        // +0xc0: the product (row r = r0 B0 + r1 B1 + r2 B2, plus B3 for the translation row)
        for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) {
            double s = 0, mag = 0;
            for (int j = 0; j < 3; j++) { s += (double)c.a.v[r][j] * c.a.v[4 + j][k]; mag += std::fabs((double)c.a.v[r][j] * c.a.v[4 + j][k]); }
            if (r == 3) { s += c.a.v[7][k]; mag += std::fabs((double)c.a.v[7][k]); }
            CHECK(std::fabs(rec(out, 0xc0 + 16 * r, k) - s) <= 4e-7 * mag + 1e-30);
        }
        // +0x100 and +0x1c0: the inverse of the three rows (row-vector convention: R * inv = I), the translation row -T inv at +0x100
        double m3[9], i3[9];
        for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) m3[r * 3 + k] = c.a.v[r][k];
        {   // (a case whose three rows are nearly dependent is left out: the guest's float inverse is only as good as the matrix is conditioned)
            double am = 0, ai = 0;
            if (!inverse(m3, i3, 3)) continue;
            for (int k = 0; k < 9; k++) am = std::fmax(am, std::fabs(m3[k])), ai = std::fmax(ai, std::fabs(i3[k]));
            if (am * ai > 6.0) continue;
            answered++;
        }
        for (const int off : {0x100, 0x1c0}) {
            for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
                double s = 0;
                for (int k = 0; k < 3; k++) s += m3[i * 3 + k] * rec(out, off + 16 * k, j);
                if (!(std::fabs(s - (i == j)) < 2e-5))
                    std::fprintf(stderr, "3x3 inverse: error %g (case %d, entry %d %d, block %#x)\n", std::fabs(s - (i == j)), it, i, j, off);
                CHECK(std::fabs(s - (i == j)) < 2e-5);
            }
            for (int r = 0; r < 3; r++) CHECK(ldw(out + off + 16 * r, 3) == 0);
        }
        for (int j = 0; j < 3; j++) {
            double s = 0;
            for (int k = 0; k < 3; k++) s -= (double)c.a.v[3][k] * rec(out, 0x100 + 16 * k, j);
            CHECK(std::fabs(rec(out, 0x130, j) - s) < 5e-5 * (1 + std::fabs(s)));
        }
        CHECK(ldw(out + 0x130, 3) == 0x3f800000u);
        // +0x140: the inverse of the second basis, +0x180: of the product
        CHECK(ident_err(out, 0x140, c.B) < 5e-5);
        double P[16];
        for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) P[r * 4 + k] = rec(out, 0xc0 + 16 * r, k);
        CHECK(ident_err(out, 0x180, P) < 1e-3);
        // the head: the inverse's translation row, the normalised axis, the raw words, the counts and their quotient
        CHECK(std::memcmp(out, out + 0x130, 8) == 0);
        CHECK(std::memcmp(out + 8, out + 0x138, 4) == 0);
        double zx = -(double)c.a.v[0][2], zy = -(double)c.a.v[1][2], zz = -(double)c.a.v[2][2];
        const double zn = std::sqrt(zx * zx + zy * zy + zz * zz);
        if (zn > 1e-3) {
            CHECK(std::fabs(rec(out, 0x10, 0) - zx / zn) < 3e-6);
            CHECK(std::fabs(rec(out, 0x10, 1) - zy / zn) < 3e-6);
            CHECK(std::fabs(rec(out, 0x10, 2) - zz / zn) < 3e-6);
        }
        CHECK(ldw(out + 0x20, 0) == c.a.arg0 && ldw(out + 0x20, 1) == c.a.arg1);
        CHECK(ldw(out + 0x20, 2) == c.a.w1 && ldw(out + 0x20, 3) == c.a.w2);
        const float q = (float)c.a.w1 / (float)c.a.w2;
        CHECK(ldw(out + 0x38, 0) == hl::math::bits(q));
    }
    CHECK(answered > 3500);   // (a conditioned input is nearly always answered)
    std::printf("record: %d of 4000 conditioned cases answered, structure checks pass\n", answered);
}

void test_declines() {
    Case c;
    uint8_t out[0x200];
    auto run = [&](const Case& x) { return xfrec_build(x.a, out); };
    make_case(c, true);
    CHECK(run(c) == 0);
    Case d = c;
    d.a.v[0][0] = std::nanf("");
    CHECK(run(d) != 0);
    d = c;
    d.a.v[5][2] = INFINITY;
    CHECK(run(d) != 0);
    d = c;
    d.a.v[4][0] = f32(0x00000400u);   // subnormal: the translation flushes it under FZ, x86 does not
    CHECK(run(d) != 0);
    d = c;
    for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) d.a.v[r][k] = (r == k && r < 2) ? 1.0f : 0.0f;   // a singular 3x3: a determinant of exactly zero (FRECPE of zero)
    CHECK(run(d) != 0);
    d = c;
    d.a.v[0][2] = d.a.v[1][2] = d.a.v[2][2] = 0.0f;   // a zero axis: FRSQRTE of zero
    CHECK(run(d) != 0);
    d = c;
    d.a.w2 = 0;   // the quotient of the counts: a division by zero
    CHECK(run(d) != 0);
    d = c;
    d.a.v[0][0] = d.a.v[0][1] = d.a.v[1][0] = d.a.v[1][1] = 1e30f;   // overflowing products
    CHECK(run(d) != 0);
    std::printf("declines: NaN, infinity, subnormal, singular, zero axis, zero count, overflow\n");
}

void test_ops() {
    using namespace hl::math::neon;
    // FMLA / FMLS against fmaf, bit for bit, over normal operands and results
    int n = 0, gave_up = 0;
    for (int it = 0; it < 400000; it++) {
        float a[4], b[4], d[4];
        for (int k = 0; k < 4; k++) {
            a[k] = (float)drnd(-8, 8);
            b[k] = (float)drnd(-8, 8);
            d[k] = (float)drnd(-8, 8);
            if (it % 5 == 0) d[k] = -a[k] * b[k];   // near cancellation
        }
        for (const bool minus : {false, true}) {
            Block bk(true);
            const F4 r = minus ? fmls_g(bk, load4(d), load4(a), load4(b), lanes(15)) : fmla_g(bk, load4(d), load4(a), load4(b), lanes(15));
            if (!bk.ok()) { gave_up++; continue; }
            float got[4];
            store4(got, r);
            for (int k = 0; k < 4; k++) {
                const float want = minus ? std::fmaf(-a[k], b[k], d[k]) : std::fmaf(a[k], b[k], d[k]);
                CHECK(bits(got[k]) == bits(want));
            }
            n++;
        }
    }
    CHECK(n > 700000);
    // an exact cancellation is a zero (kept), a tiny or NaN or infinite one is given up
    {
        Block bk(true);
        const F4 r = fmla_g(bk, splat(-6.0f), splat(2.0f), splat(3.0f), lanes(15));
        CHECK(bk.ok() && lane0(r) == 0.0f && bits(lane0(r)) == 0);
        Block b2(true);
        fmla_g(b2, splat(0.0f), splat(1e-30f), splat(1e-30f), lanes(15));
        CHECK(!b2.ok());
        Block b3(true);
        fmla_g(b3, splat(1.0f), splat(std::nanf("")), splat(1.0f), lanes(15));
        CHECK(!b3.ok());
    }
    // FRECPS: 2 - a b rounded once
    for (int it = 0; it < 100000; it++) {
        const float a = (float)drnd(-4, 4), b = (float)drnd(-4, 4);
        Block bk(true);
        const F4 r = rcps(bk, splat(a), splat(b));
        if (!bk.ok()) continue;
        CHECK(bits(lane0(r)) == bits(std::fmaf(-a, b, 2.0f)));
    }
    // FRECPE: the definition (the nine-bit estimate of the reciprocal of the significand, round to nearest), every exponent
    for (uint32_t e = 1; e <= 252; e++) for (uint32_t m = 0; m < 256; m++) {
        const uint32_t x = (e << 23) | (m << 15) | (rnd() & 0x7fff) | ((e & 1) << 31);
        const uint32_t r = rcpe_bits(x);
        const double sig = 1.0 + (double)((x >> 15) & 255) / 256.0;    // the significand with only the eight bits the estimate sees
        const double est = 1.0 + (double)((r >> 15) & 255) / 256.0;    // 1 .. 2: the estimate in [0.5, 1) times two
        CHECK((r & 0x80000000u) == (x & 0x80000000u));
        CHECK(((r >> 23) & 255) == 253 - e);
        CHECK((r & 0x7fff) == 0);
        const double rel = std::fabs(est * 0.5 * sig - 1.0);
        CHECK(rel < 1.0 / 256.0);
    }
    // the data moves
    {
        const F4 x = _mm_setr_ps(1, 2, 3, 4), y = _mm_setr_ps(5, 6, 7, 8);
        float f[4];
        store4(f, ext<8>(x, y)); CHECK(f[0] == 3 && f[1] == 4 && f[2] == 5 && f[3] == 6);
        store4(f, ext<12>(x, y)); CHECK(f[0] == 4 && f[1] == 5 && f[2] == 6 && f[3] == 7);
        store4(f, zip12(x, y)); CHECK(f[0] == 1 && f[1] == 5 && f[2] == 0 && f[3] == 0);
        store4(f, zip22(x, y)); CHECK(f[0] == 2 && f[1] == 6 && f[2] == 0 && f[3] == 0);
        store4(f, tb2<2, 0>(x)); CHECK(f[0] == 3 && f[1] == 1 && f[2] == 0 && f[3] == 0);
        store4(f, movd<1, 0>(x, y)); CHECK(f[0] == 1 && f[1] == 2 && f[2] == 5 && f[3] == 6);
        store4(f, movd<0, 0>(x, y)); CHECK(f[0] == 5 && f[1] == 6 && f[2] == 3 && f[3] == 4);
        store4(f, movd<0, 1>(x, y)); CHECK(f[0] == 7 && f[1] == 8 && f[2] == 3 && f[3] == 4);
        store4(f, movd<1, 1>(x, y)); CHECK(f[0] == 1 && f[1] == 2 && f[2] == 7 && f[3] == 8);
        store4(f, ins<2, 1>(x, y)); CHECK(f[0] == 1 && f[1] == 2 && f[2] == 6 && f[3] == 4);
        store4(f, neg_d(x)); CHECK(f[0] == 1 && f[1] == -2 && f[2] == 3 && f[3] == -4);
        Block bk(true);
        store4(f, faddp4(bk, x, y)); CHECK(f[0] == 3 && f[1] == 7 && f[2] == 11 && f[3] == 15);
        store4(f, faddp2(bk, x, y)); CHECK(f[0] == 3 && f[1] == 11 && f[2] == 0 && f[3] == 0);
        CHECK(bk.ok());
    }
    std::printf("ops: %d fused checks (%d given up), estimate, moves\n", n, gave_up);
}

}   // namespace

int main() {
    test_ops();
    test_record();
    test_declines();
    // the host table of written ranges is the kernel's
    for (int i = 0; i < 5; i++) CHECK(hl_b2g11_xfrec_ranges[i][0] == xfrec_ranges[i].lo && hl_b2g11_xfrec_ranges[i][1] == xfrec_ranges[i].hi);
    std::printf("xfrec_test: ok\n");
    return 0;
}
