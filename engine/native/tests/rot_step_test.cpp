// Copyright (C) 2026 Sacrappy
// Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

// HeyListen native engine: the angular-step kernel (hl/math/RotStep.h) with no game. The reference is the guest's listing written with
// plain scalar float operations (std::fmaf for the fused ones), instruction for instruction; the table is random, the powf callback a
// stand-in (the same function on both sides). A call the kernel answers must give the reference's bytes; one it declines must be a call
// whose values the exactness rules exclude. The proof against the guest is the replay check (host/hl_b2g12.c under host/hl_replay.c).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "hl/math/Exact.h"
#include "hl/math/RotStep.h"

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

using namespace hl::math;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); std::exit(1); } } while (0)

namespace {

uint64_t rng_state = 0x13198a2e03707344ull;
uint32_t rnd() {
    rng_state = rng_state * 6364136223846793005ull + 1442695040888963407ull;
    return (uint32_t)(rng_state >> 33);
}
float frnd(float lo, float hi) { return lo + (hi - lo) * ((float)(rnd() & 0xffffff) / 16777216.0f); }
float ld(const uint8_t* p) { float f; std::memcpy(&f, p, 4); return f; }
void st(uint8_t* p, float f) { std::memcpy(p, &f, 4); }
uint32_t ldw(const uint8_t* p) { uint32_t w; std::memcpy(&w, p, 4); return w; }

int powf_calls = 0;
float powf_fn(void*, float x, float y) {
    powf_calls++;
    return std::pow(std::fabs(x), y);
}

bool ok_flag;
float chk(float v) { if (!ordinary(v)) ok_flag = false; return v; }

struct Ref { float v[16]; uint32_t w40; float s44; };

// the listing of 0x814f6c60, lane by lane
bool ref(const uint8_t* rec, const uint8_t* p, const uint8_t* tbl, const uint8_t* ident, bool damped, float dt, Ref& r) {
    ok_flag = true;
    chk(dt);
    float s1 = chk(chk(ld(p + 0x20)) * f32(0x4e22f983u)), s2 = chk(chk(ld(p + 0x24)) * f32(0x4e22f983u));
    float s16 = chk(chk(ld(p + 0x28)) * f32(0x4e22f983u));
    auto cv = [&](float s, uint32_t& idx, float& fr) {
        if (!(s >= -9223372036854775808.0f && s < 9223372036854775808.0f)) { ok_flag = false; idx = 0; fr = 0; return; }
        const int64_t x = (int64_t)s;
        idx = (uint32_t)((uint64_t)x >> 24) & 0xff;
        fr = (float)((uint32_t)x & 0xffffff) / 16777216.0f;
    };
    uint32_t i1 = 0, i2 = 0, i3 = 0;
    float f1, f2, f3;
    cv(s1, i1, f1); cv(s2, i2, f2); cv(s16, i3, f3);
    if (!ok_flag) return false;
    const float* e1 = (const float*)(tbl + i1 * 16);
    const float* e2 = (const float*)(tbl + i2 * 16);
    const float* e3 = (const float*)(tbl + i3 * 16);
    float s4 = chk(e1[0]), s3 = chk(e1[1]), s6 = chk(e1[2]), s5 = chk(e1[3]);
    s3 = chk(std::fmaf(s5, f1, s3));
    s1 = chk(std::fmaf(s6, f1, s4));
    float s7 = chk(e2[0]); s5 = chk(e2[1]);
    float s17 = chk(e2[2]); s16 = chk(e2[3]);
    s5 = chk(std::fmaf(s16, f2, s5));
    s2 = chk(std::fmaf(s17, f2, s7));
    s6 = chk(s3 * s5);
    float s18 = chk(e3[0]); s16 = chk(e3[1]);
    float s20 = chk(e3[2]), s19 = chk(e3[3]);
    s16 = chk(std::fmaf(s19, f3, s16));
    float s0 = chk(std::fmaf(s20, f3, s18));
    s7 = chk(s2 * s0);
    s4 = chk(s1 * s0);
    s1 = chk(s1 * s16);
    s2 = chk(s2 * s16);
    s18 = chk(s3 * s16);
    s17 = chk(std::fmaf(s6, s0, -s1));    // FNMSUB: s6 s0 - s1
    s18 = chk(std::fmaf(s4, s5, s18));
    s4 = chk(std::fmaf(s6, s16, s4));
    s0 = -chk(s0 * s3);
    s0 = chk(std::fmaf(s1, s5, s0));
    const float v20[4] = {s7, s17, s18, 0.0f}, v19[4] = {s2, s4, s0, 0.0f};
    for (int l = 0; l < 4; l++) {
        r.v[8 + l] = chk(ld(rec + 0x20 + 4 * l) + chk(v20[l] * dt));
        r.v[12 + l] = chk(ld(rec + 0x30 + 4 * l) + chk(v19[l] * dt));
    }
    const uint32_t w9 = ldw(rec + 0x40);
    const float old44 = chk(ld(rec + 0x44));
    const float t456[4] = {ld(p + 0x10), ld(p + 0x14), ld(p + 0x18), 0.0f};
    if (!damped) {
        const float t123[4] = {ld(p + 4), ld(p + 8), ld(p + 0xc), 0.0f};
        for (int l = 0; l < 4; l++) r.v[l] = chk(ld(rec + 4 * l) + chk(t123[l] * dt));
    } else {
        float w[3];
        for (int k = 0; k < 3; k++) w[k] = powf_fn(nullptr, ld(p + 4 + 4 * k), dt);
        const bool small = std::fabs(old44) < f32(0x3727c5acu);
        const uint8_t* base = small ? ident : rec;
        for (int l = 0; l < 4; l++) r.v[l] = chk((l < 3 ? w[l] : 0.0f) * chk(ld(base + 4 * l)));
    }
    for (int l = 0; l < 4; l++) r.v[4 + l] = chk(ld(rec + 0x10 + 4 * l) + chk(t456[l] * dt));
    r.w40 = w9 | ~ldw(p);
    r.s44 = chk(dt + old44);
    return ok_flag;
}

struct Rig {
    uint8_t rec[0x50], p[0x30], ident[16];
    float tbl[256 * 4];
};
void random_rig(Rig& g) {
    for (int i = 0; i < 256; i++) {
        const float a = (float)i * 6.2831853f / 256.0f, b = (float)(i + 1) * 6.2831853f / 256.0f;
        g.tbl[i * 4 + 0] = std::cos(a);
        g.tbl[i * 4 + 1] = std::sin(a);
        g.tbl[i * 4 + 2] = std::cos(b) - std::cos(a);
        g.tbl[i * 4 + 3] = std::sin(b) - std::sin(a);
    }
    for (uint8_t& c : g.rec) c = 0;
    for (int i = 0; i < 0x48 / 4; i++) st(g.rec + 4 * i, frnd(-2.0f, 2.0f));
    std::memcpy(g.rec + 0x40, &(const uint32_t&)(rnd()), 4);
    st(g.rec + 0x44, (rnd() & 3) == 0 ? frnd(-0.000005f, 0.000005f) : frnd(-3.0f, 3.0f));
    for (int i = 0; i < 12; i++) st(g.p + 4 * i, frnd(-2.0f, 2.0f));
    const uint32_t w0 = rnd() * 2654435761u;
    std::memcpy(g.p, &w0, 4);
    for (int k = 0; k < 3; k++) st(g.p + 0x20 + 4 * k, frnd(-7.0f, 7.0f));
    st(g.p + 4, frnd(0.2f, 1.0f)); st(g.p + 8, frnd(0.2f, 1.0f)); st(g.p + 0xc, frnd(0.2f, 1.0f));
    for (int l = 0; l < 4; l++) st(g.ident + 4 * l, l < 3 ? 1.0f : 0.0f);
}

void matches_the_listing() {
    int answered = 0, declined = 0, damped_n = 0;
    for (int it = 0; it < 300000; it++) {
        Rig g;
        random_rig(g);
        const bool damped = (it & 1) != 0;
        const float dt = frnd(0.0f, 0.1f);
        Ref r;
        const bool ref_ok = ref(g.rec, g.p, (const uint8_t*)g.tbl, g.ident, damped, dt, r);
        RotStepArgs a{g.rec, g.p, (const uint8_t*)g.tbl, g.ident, damped, dt, (it & 2) != 0, nullptr, powf_fn};
        RotStepOut o;
        if (rot_step(a, o)) { declined++; continue; }
        answered++;
        damped_n += damped;
        CHECK(ref_ok);
        CHECK(std::memcmp(o.v00, r.v + 0, 16) == 0 && std::memcmp(o.v10, r.v + 4, 16) == 0);
        CHECK(std::memcmp(o.v20, r.v + 8, 16) == 0 && std::memcmp(o.v30, r.v + 12, 16) == 0);
        CHECK(o.w40 == r.w40 && bits(o.s44) == bits(r.s44));
    }
    std::printf("rot_step: answered %d declined %d (damped %d), powf calls %d\n", answered, declined, damped_n, powf_calls);
    CHECK(answered > 280000 && damped_n > 100000);
}

void abnormal_values_are_declined() {
    Rig g;
    random_rig(g);
    RotStepOut o;
    RotStepArgs a{g.rec, g.p, (const uint8_t*)g.tbl, g.ident, false, 0.01f, true, nullptr, powf_fn};   // (FZ set: a subnormal lane gives up)
    CHECK(rot_step(a, o) == 0);
    const uint32_t bad[] = {0x7fc00000u, 0x7f800000u, 0xff800000u, 0x00000001u, 0x80400000u, 0x7f800001u};
    for (uint32_t b : bad) {
        a.dt = f32(b);
        CHECK(rot_step(a, o) != 0);
        a.dt = 0.01f;
        for (int off : {0x20, 0x24, 0x28}) {
            const float save = ld(g.p + off);
            st(g.p + off, f32(b));
            CHECK(rot_step(a, o) != 0);
            st(g.p + off, save);
        }
        const float save = ld(g.rec + 0x44);
        st(g.rec + 0x44, f32(b));
        CHECK(rot_step(a, o) != 0);
        st(g.rec + 0x44, save);
        const float s2 = ld(g.rec + 0x20);
        st(g.rec + 0x20, f32(b));
        CHECK(rot_step(a, o) != 0);
        st(g.rec + 0x20, s2);
    }
    st(g.p + 0x20, 1e30f);   // an angle beyond the 64-bit fixed point: FCVTZS saturates in the guest
    CHECK(rot_step(a, o) != 0);
    st(g.p + 0x20, 1.0f);
    CHECK(rot_step(a, o) == 0);
    a.damped = true;
    st(g.p + 8, 0.0f);   // 0 ^ dt = 0: fine (a zero lane)
    CHECK(rot_step(a, o) == 0);
    a.dt = 1.5e-38f;   // a tiny step: its products are subnormal (not a zero from a zero operand): given up
    CHECK(rot_step(a, o) != 0);
}

}   // namespace

int main() {
    matches_the_listing();
    abnormal_values_are_declined();
    std::printf("rot_step_test: ok\n");
    return 0;
}
