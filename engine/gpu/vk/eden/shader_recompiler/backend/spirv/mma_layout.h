// (hookshot) The device's element order of the 16x8x16 f16 cooperative matrices HMMA_nx2 runs on.
//
// A lane's HMMA fragment registers hold its matrix elements in the console's order (PTX mma.m16n8k16's: two f16
// a register, low half first). The host's cooperative matrices hold each lane's share in an order of the
// implementation's own; vk_coopmat.cpp measures it at start, and only when every lane holds the same positions in
// both does the back end turn HMMA_nx2 on. Element e of the console's fragment is then the device's element
// mma_order_x[e].
#pragma once

#include <array>
#include <cstdint>

namespace Shader::Backend::SPIRV {

inline std::array<uint32_t, 8> mma_order_a{0, 1, 2, 3, 4, 5, 6, 7};
inline std::array<uint32_t, 4> mma_order_b{0, 1, 2, 3};
inline std::array<uint32_t, 4> mma_order_c{0, 1, 2, 3};
inline bool mma_software = false;   // (HMMA_nx2 in software: emit_spirv_warp.cpp, RX_VK_MMA_SOFTWARE=1)
// (longshot) and in which form (mma_software.h SoftwareMmaForm: 0 the loop, 1 unrolled, 2 unrolled with the GPU's f16 rounding),
// chosen by vk_coopmat.cpp's self-test; and whether its quad broadcasts may be used (the device has quad operations in every stage)
inline uint32_t mma_software_form = 0;
inline bool mma_software_quad = false;
// (amd-fix) float colour outputs carry no NaN or infinity to their target (EmitSetFragColor): one NaN texel spreads
// through bloom/blur/downsample averages into glowing blocks (OoT's flowers on AMD, Hookshot issue 606). On for every
// card but NVIDIA (vk_coopmat.cpp coopmat_init); RX_VK_NO_NAN_GUARD=1 turns it off. Idea from NX2navi patch 0027.
inline bool frag_nan_guard = false;
// ((heylisten-arc, from Triforce-arc) the guard's upper clamp of colour output i is specialization constant kFragClampSpecId + i,
// by default the float of bits kFragClampDefaultBits + i (about 1e30, the clamp before; each its own value). vk_draw.cpp
// build_graphics sets it from the pipeline's target formats)
inline constexpr unsigned kFragClampSpecId = 200;
inline constexpr unsigned kFragClampDefaultBits = 0x7149F2CAu;
// (amd-fix) gl_Position decorated Invariant (vertex and mesh outputs): the game draws a depth pre-pass, then the colour
// pass again with depth EQUAL; Maxwell computes the same position in both, AMD's compiler may not without Invariant, and
// the colour pass is then rejected in spots: holes showing the bright sky, blown up by bloom (the glowing flowers).
// On for every card but NVIDIA (vk_coopmat.cpp); RX_VK_NO_INVARIANT=1 off. From NX2navi patch 0007.
inline bool position_invariant = false;
// (hookshot, Longshot fce53453 #2457) An out-of-bounds texel fetch answers zero, as NVIDIA's GPUs answer it, rather than
// whatever the host's does (EmitImageFetch). Every card but NVIDIA (vk_coopmat.cpp); RX_VK_FETCH_BOUNDS=0 or 1
inline bool fetch_bounds = false;
// (and texel buffers' fetches too: only when robustBufferAccess2 is off)
inline bool fetch_bounds_buffers = false;
// (isnan tested on the value's bits, for AMD's older Windows shader compiler; RX_VK_NAN_BITS=0 or 1)
inline bool nan_bits = false;

} // namespace Shader::Backend::SPIRV
