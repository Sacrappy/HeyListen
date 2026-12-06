// Copyright (C) 2026 Sacrappy
// Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

// HeyListen native engine: the P31 curve kernel (hl/math/CurveKernels.h) with no game. Checks what the segment must do, not a copy of
// its arithmetic: the endpoints of the time warp (t = 0 gives the segment's first time exactly, t = 1 its second within rounding), a
// hand-computed segment, the armed call against the general call that stored the coefficients (bit for bit), the last entry answering
// its own time with no key, and the declines (NaN or subnormal operands, an empty interval, an index outside the table, an armed
// cursor with bad coefficients). The replay check of the translated functions (host/hl_b2p31.c) is the proof against the guest.
//
// Build and run (game-free):
//   clang++ -std=c++20 -O2 -Wall -Wextra -ffp-contract=off -I engine/native/include engine/native/tests/curve_kernels_test.cpp \
//       engine/native/src/math/CurveKernels.cpp -o curve_kernels_test && ./curve_kernels_test
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>

#include "hl/math/CurveKernels.h"
#include "hl/math/Exact.h"

using namespace hl::math;

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                 \
    do {                                 \
        checks++;                        \
        if (!(cond)) {                   \
            failures++;                  \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);    \
            std::printf("\n");           \
        }                                \
    } while (0)

static uint32_t B(float f) { return std::bit_cast<uint32_t>(f); }

// a general call on a segment (index in range, not armed): the table header (a, b, c0, c1), entries (u, v), the cursor's lo and hi
static CurveInput general(float key, float lo, float hi, int32_t index, uint32_t n, float a, float b, float c0, float c1,
                          uint32_t ui, uint32_t vi, uint32_t uj, uint32_t vj) {
    CurveInput in;
    in.key = key;
    in.cursor.lo = lo;
    in.cursor.hi = hi;
    in.cursor.index = index;
    in.cursor.armed = 0;
    in.table = {a, b, c0, c1, n};
    in.u_i = ui;
    in.v_i = vi;
    in.u_j = uj;
    in.v_j = vj;
    return in;
}

// the kernel's fields as the guest stores them after a call that stored: the cursor takes the coefficients and the armed flag
static CurveInput armed_from(const CurveInput& g0, const CurveOutput& o, float key) {
    CurveInput in = g0;
    in.key = key;
    in.cursor.armed = 1;
    for (int k = 0; k < 4; k++) in.cursor.coef[k] = o.coef[k];
    return in;
}

static void test_hand_segment() {
    // a = 1, b = 0, c0 = 1, c1 = 0: times are the raw u values, values the raw v values. Segment [0, 4] in time, values 2 and 2,
    // span 1: A = 1*4 - 2*4 = -4 ... with the formulas: A = span (w_i + w_j) - 2 dt = 4 - 8 = -4; B = 3 dt - span (2 w_i + w_j) = 12 - 6 = 6;
    // C = span w_i = 2; D = t_i = 0; answer = -4 t^3 + 6 t^2 + 2 t
    CurveOutput o;
    const CurveInput in = general(0.5f, 0.0f, 1.0f, 0, 3, 1, 0, 1, 0, 0, 2, 4, 2);
    CHECK(curve_eval(in, o) == 1, "hand segment: answered");
    CHECK(o.stores, "hand segment: the general call stores");
    CHECK(o.coef[0] == 0.0f && o.coef[1] == 2.0f && o.coef[2] == 6.0f && o.coef[3] == -4.0f, "hand segment: coefficients D C B A = %g %g %g %g",
          o.coef[0], o.coef[1], o.coef[2], o.coef[3]);
    CHECK(o.result == 2.0f, "hand segment: t = 0.5 gives 2 (got %g)", o.result);
    CurveOutput p;
    CHECK(curve_eval(general(0.25f, 0.0f, 1.0f, 0, 3, 1, 0, 1, 0, 0, 2, 4, 2), p) == 1 && p.result == 0.8125f,
          "hand segment: t = 0.25 gives 0.8125 (got %g)", p.result);
}

static void test_endpoints_and_range(uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> fr(-4.0f, 4.0f), fu(0.5f, 3.0f);
    std::uniform_int_distribution<uint32_t> iu(0, 65535);
    int n_ok = 0;
    for (int it = 0; it < 4000; it++) {
        const float lo = fr(rng);
        const float span = fu(rng);
        const float hi = lo + span;
        const float a = fu(rng) * 0.01f, b = fr(rng), c0 = fu(rng) * 0.002f, c1 = fr(rng);
        const uint32_t ui = iu(rng) & 0x3fff, uj = ui + 1 + (iu(rng) & 0x3ff), vi = iu(rng), vj = iu(rng);
        const uint32_t n = 8;
        const int32_t idx = (int32_t)(iu(rng) % (n - 1));
        // the time at index and index + 1 with the same arithmetic the kernel uses, through binary64 (exact for these magnitudes)
        const CurveInput g0 = general(lo, lo, hi, idx, n, a, b, c0, c1, ui, vi, uj, vj);
        CurveOutput o;
        if (!curve_eval(g0, o)) continue;
        n_ok++;
        // t = 0: the first time, exactly
        CurveOutput z;
        CHECK(curve_eval(general(lo, lo, hi, idx, n, a, b, c0, c1, ui, vi, uj, vj), z) == 1 && B(z.result) == B(o.coef[0]),
              "seed %u it %d: t = 0 gives time_i exactly (%.9g vs %.9g)", seed, it, z.result, o.coef[0]);
        // t = 1: the second time within rounding (the coefficients sum to time_j)
        CurveOutput w;
        curve_eval(general(hi, lo, hi, idx, n, a, b, c0, c1, ui, vi, uj, vj), w);
        const double tj = (double)b + (double)uj * (double)a;
        CHECK(std::fabs((double)w.result - tj) <= 1e-4 * (1.0 + std::fabs(tj)), "seed %u it %d: t = 1 gives time_j (%.9g vs %.9g)", seed, it,
              w.result, tj);
        // the armed call with the same key evaluates the same polynomial: identical bits, and no table
        const float key = lo + span * 0.37f;
        CurveOutput gk, ak;
        CHECK(curve_eval(general(key, lo, hi, idx, n, a, b, c0, c1, ui, vi, uj, vj), gk) == 1, "seed %u it %d: general answered", seed, it);
        CHECK(curve_eval(armed_from(g0, gk, key), ak) == 1 && B(ak.result) == B(gk.result) && !ak.stores,
              "seed %u it %d: armed equals general (%.9g vs %.9g)", seed, it, ak.result, gk.result);
    }
    CHECK(n_ok > 3000, "seed %u: most random segments answered (%d)", seed, n_ok);
}

static void test_last_entry() {
    CurveOutput o;
    // the guest returns the last entry's time before it reads the key, the span or the header: any key answers, nothing is stored
    const CurveInput in = general(std::nanf(""), 1.0f, 2.0f, 4, 5, 2.0f, 1.0f, 0.5f, 0.25f, 3, 7, 0, 0);
    CHECK(curve_eval(in, o) == 1 && !o.stores && B(o.result) == B(2.0f * 3.0f + 1.0f), "last entry: time (%.9g), NaN key ignored", o.result);
}

static void test_declines() {
    CurveOutput o;
    const CurveInput ok = general(0.5f, 0.0f, 1.0f, 0, 3, 1, 0, 1, 0, 0, 2, 4, 2);
    CHECK(curve_eval(ok, o) == 1, "baseline answered");
    CurveInput in = ok;
    in.key = std::nanf("");
    CHECK(curve_eval(in, o) == 0, "NaN key on a segment declines");
    in = ok;
    in.cursor.lo = 1.0f;
    in.cursor.hi = 1.0f;   // empty interval: division by zero
    CHECK(curve_eval(in, o) == 0, "empty interval declines");
    in = ok;
    in.cursor.index = -1;
    CHECK(curve_eval(in, o) == 0, "index below zero declines");
    in = ok;
    in.table.n = 3;      // the last entry is 2: index 3 is outside the table
    in.cursor.index = 3;
    CHECK(curve_eval(in, o) == 0, "index past the table declines");
    in = ok;
    in.table.n = 0;
    CHECK(curve_eval(in, o) == 0, "empty table declines");
    in = ok;
    in.table.a = 1.0e-42f;   // subnormal dequantisation scale
    CHECK(curve_eval(in, o) == 0, "subnormal scale declines");
    in = ok;
    in.cursor.lo = std::numeric_limits<float>::infinity();
    CHECK(curve_eval(in, o) == 0, "infinite lo declines");
    // armed: the coefficients must be ordinary, the key too
    CurveOutput g;
    curve_eval(ok, g);
    CurveInput arm = armed_from(ok, g, 0.5f);
    CHECK(curve_eval(arm, o) == 1 && o.result == 2.0f, "armed baseline");
    arm.cursor.coef[3] = std::nanf("");
    CHECK(curve_eval(arm, o) == 0, "armed with a NaN coefficient declines");
    arm = armed_from(ok, g, 0.5f);
    arm.key = 1.0e-40f;   // subnormal key
    CHECK(curve_eval(arm, o) == 0, "armed with a subnormal key declines");
}

int main() {
    test_hand_segment();
    for (uint32_t s = 1; s <= 6; s++) test_endpoints_and_range(s);
    test_last_entry();
    test_declines();
    std::printf("curve kernels: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
