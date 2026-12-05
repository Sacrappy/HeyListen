// Copyright (C) 2026 Sacrappy

// HeyListen native engine: the C surface (hl/c/hl_b2g18.h) over the kernels of NATIVE batch 2, group g18.
#include "hl/c/hl_b2g18.h"

#include <cstring>

#include "hl/math/PoseWorld.h"

using namespace hl;

static_assert(HL_B2G18_POSE_MAX_SLOTS == math::PoseWorldOut::kMaxSlots && HL_B2G18_POSE_MAX_FLAGS == math::PoseWorldOut::kMaxFlags, "limits");

extern "C" int hl_b2g18_pose_world(const uint8_t* mem, uint64_t pose, uint32_t index, hl_b2g18_pose_out* out) {
    static thread_local math::PoseWorldOut k;
    const int why = math::pose_world(mem, pose, index, k);
    if (why) return why;
    out->result = k.result;
    out->n_slots = k.n_slots;
    out->n_flags = k.n_flags;
    for (int i = 0; i < k.n_slots; i++) {
        out->slot[i].addr = k.slot[i].addr;
        std::memcpy(out->slot[i].b, k.slot[i].b, 28);
    }
    for (int i = 0; i < k.n_flags; i++) {
        out->flag[i].addr = k.flag[i].addr;
        out->flag[i].val = k.flag[i].val;
    }
    return 0;
}
