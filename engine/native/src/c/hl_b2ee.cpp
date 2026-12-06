// Copyright (C) 2026 Sacrappy

// HeyListen native engine: the C surface (hl/c/hl_b2ee.h) over the RESCUE10 kernels.
#include "hl/c/hl_b2ee.h"

#include <cstring>
#include <memory>

#include "hl/math/VertexPush.h"

namespace {
static_assert(hl::math::kVpMaxEntries == HL_B2EE_MAX_ENTRIES, "the C header and the kernel agree on the entry cap");
}

extern "C" int hl_b2ee_push(const HlB2EEMem* mem, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t tpidr, uint64_t sp, uint32_t s0bits,
                            HlB2EEPushOut* out) {
    static thread_local std::unique_ptr<hl::math::VpOut> scratch;
    if (!scratch) scratch.reset(new hl::math::VpOut());
    hl::math::VpMem m{mem->read, mem->ctx};
    hl::math::VpArgs a{x0, x1, x2, x3, tpidr, sp, s0bits};
    const int rc = hl::math::vertex_push(m, a, *scratch);
    if (rc != hl::math::VP_ANSWERED) return rc;
    out->nstores = scratch->nstores;
    static_assert(sizeof(HlB2EEStore) == sizeof(hl::math::VpStore), "same layout");
    std::memcpy(out->stores, scratch->stores, sizeof(HlB2EEStore) * scratch->nstores);
    out->fpsr_add = scratch->fpsr_add;
    out->set_x0 = scratch->set_x0;
    out->x0val = scratch->x0val;
    return HL_B2EE_ANSWERED;
}
