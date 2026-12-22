// Native versions of the SDK routines the 3D models spend the most time in.
// Each does what the guest code does, bit for bit, without the per-word bus
// and dispatch work. Hooks in config/hooks/dq9_arm9.toml, "Part 10".
#include "gpu3d.h"
#include "io.h"
#include "title_hooks.h"

#include <cmath>
#include <cstdint>

namespace {

constexpr uint32_t kGxFifo = 0x04000400u;
constexpr uint32_t kMtxMode = 0x04000440u;
constexpr uint32_t kMtxStore = 0x0400044Cu;
constexpr uint32_t kMtxRestore = 0x04000450u;
constexpr uint32_t kMtxIdentity = 0x04000454u;
constexpr uint32_t kGxStat = 0x04000600u;
constexpr uint32_t kGxStatBusy = 1u << 27;
constexpr uint32_t kClipMatrix = 0x04000640u;
constexpr uint32_t kVectorMatrix = 0x04000680u;

constexpr uint32_t kLoad4x3 = 0x17u;
constexpr uint32_t kMult4x3 = 0x19u;
constexpr uint32_t kMult3x3 = 0x1Au;

// NNS G3D's cache of each joint's matrices: clip 4x4, then vector 3x3.
constexpr uint32_t kJointCache = 0x0210B678u;
constexpr uint32_t kJointCacheStride = 100u;
constexpr uint32_t kJointCacheVector = 0x40u;
// The model's inverse bind matrices: 4x3 position, then 3x3 direction.
constexpr uint32_t kInverseStride = 84u;
constexpr uint32_t kInverseVector = 0x30u;

void Gx(uint32_t port, uint32_t value) { nds_gpu3d_write(port, value, 4u); }

void GxFromMemory(uint32_t command, uint32_t address, uint32_t words) {
    Gx(kGxFifo, command);
    for (uint32_t i = 0u; i < words; ++i)
        Gx(kGxFifo, bus_read_u32(address + i * 4u));
}

void Accumulate(uint32_t& sum, uint32_t value, int32_t weight) {
    sum += static_cast<uint32_t>(
        (static_cast<int64_t>(weight) * static_cast<int32_t>(value)) >> 12);
}

uint32_t Sqrt64(uint64_t value) {
    uint64_t root = static_cast<uint64_t>(std::sqrt(static_cast<double>(value)));
    if (root > 0xFFFFFFFFu) root = 0xFFFFFFFFu;
    while (root * root > value) --root;
    while (root < 0xFFFFFFFFu && (root + 1u) * (root + 1u) <= value) ++root;
    return static_cast<uint32_t>(root);
}

}  // namespace

// NNS G3D's NODEMIX (0x020B5768), after its flush of the geometry buffer: a
// skinned joint is the weighted sum of other joints' matrices. The guest has
// the 3D engine multiply each source joint by its inverse bind matrix, reads
// the products back and sums them. Needs an engine that is never behind
// (nds_gpu3d_set_instant_geometry); otherwise the guest code runs.
// r6 = the first {stack slot, joint, weight} triple; on the stack, the render
// state, the triple count (+0x10) and the inverse bind matrices (+0x14).
NDS_TITLE_HOOK bool Dq9JointBlend(uint32_t* r6, uint32_t* sp) {
    const uint32_t count = bus_read_u32(*sp + 0x10u);
    if (count == 0u || !nds_gpu3d_instant_geometry() || nds_gxfifo_stalled() ||
        (nds_gpu3d_read(kGxStat, 4u) & kGxStatBusy) != 0u)
        return false;
    const uint32_t state = bus_read_u32(*sp);
    const uint32_t inverses = bus_read_u32(*sp + 0x14u);

    // Position: rows of 3; the clip matrix it comes from has rows of 4.
    uint32_t position[12] = {};
    uint32_t vector[9] = {};

    Gx(kMtxMode, 0u);
    Gx(kMtxStore, 1u);
    Gx(kMtxIdentity, 0u);
    Gx(kMtxMode, 2u);
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t triple = *r6 + i * 3u;
        const uint32_t joint = bus_read_u8(triple + 1u);
        const int32_t weight = static_cast<int32_t>(bus_read_u8(triple + 2u)) << 4;
        const uint32_t cache = kJointCache + joint * kJointCacheStride;
        const uint32_t inverse = inverses + joint * kInverseStride;
        const uint32_t flags = state + 0xCCu + (joint >> 5u) * 4u;
        const uint32_t bit = 1u << (joint & 31u);
        const uint32_t cached = bus_read_u32(flags);
        if ((cached & bit) == 0u) {
            bus_write_u32(flags, cached | bit);
            Gx(kMtxRestore, bus_read_u8(triple));
            Gx(kMtxMode, 1u);
            GxFromMemory(kMult4x3, inverse, 12u);
            for (uint32_t k = 0u; k < 16u; ++k)
                bus_write_u32(cache + k * 4u,
                              nds_gpu3d_read(kClipMatrix + k * 4u, 4u));
            Gx(kMtxMode, 2u);
            GxFromMemory(kMult3x3, inverse + kInverseVector, 9u);
            for (uint32_t k = 0u; k < 9u; ++k)
                bus_write_u32(cache + kJointCacheVector + k * 4u,
                              nds_gpu3d_read(kVectorMatrix + k * 4u, 4u));
        }
        for (uint32_t k = 0u; k < 12u; ++k)
            Accumulate(position[k],
                       bus_read_u32(cache + (k / 3u * 4u + k % 3u) * 4u), weight);
        for (uint32_t k = 0u; k < 9u; ++k)
            Accumulate(vector[k],
                       bus_read_u32(cache + kJointCacheVector + k * 4u), weight);
    }

    // Loads both matrices. The translation the guest sends here is whatever
    // is on its stack; the position load below replaces it.
    Gx(kGxFifo, kLoad4x3);
    for (uint32_t k = 0u; k < 12u; ++k) Gx(kGxFifo, k < 9u ? vector[k] : 0u);
    Gx(kMtxMode, 1u);
    Gx(kGxFifo, kLoad4x3);
    for (const uint32_t value : position) Gx(kGxFifo, value);
    Gx(kMtxMode, 0u);
    Gx(kMtxRestore, 1u);
    Gx(kMtxMode, 2u);
    const uint32_t command = bus_read_u32(state);
    Gx(kMtxStore, bus_read_u8(command + 1u));
    bus_write_u32(state, command + (count + 1u) * 3u);
    return true;
}

// The SDK's 12-word send (0x020C6924), `ldmia r0!, {r2, r3, r12} ;
// stmia r1, {r2, r3, r12}` four times, when it goes to GXFIFO.
NDS_TITLE_HOOK bool Dq9Gx12Words(uint32_t* r0, uint32_t* r1) {
    if (*r1 != kGxFifo || nds_gxfifo_stalled()) return false;
    for (uint32_t i = 0u; i < 12u; ++i)
        Gx(kGxFifo, bus_read_u32(*r0 + i * 4u));
    *r0 += 48u;
    return true;
}

// MI_CpuFill16 (0x020CA3A0): value, destination, bytes.
NDS_TITLE_HOOK void Dq9Fill16(uint32_t* r0, uint32_t* r1, uint32_t* r2) {
    const int32_t bytes = static_cast<int32_t>(*r2);
    for (int32_t i = 0; i < bytes; i += 2)
        bus_write_u16(*r1 + static_cast<uint32_t>(i),
                      static_cast<uint16_t>(*r0));
}

// VEC_Normalize (0x020C2F28): source, destination. The guest runs the
// hardware divider and square root and polls both:
// v * (2^56 / |v|^2) * sqrt(4 * |v|^2), rounded.
NDS_TITLE_HOOK void Dq9VecNormalize(uint32_t* r0, uint32_t* r1) {
    int32_t v[3];
    uint64_t square = 0u;
    for (uint32_t i = 0u; i < 3u; ++i) {
        v[i] = static_cast<int32_t>(bus_read_u32(*r0 + i * 4u));
        square += static_cast<uint64_t>(static_cast<int64_t>(v[i]) * v[i]);
    }
    const int64_t divisor = static_cast<int64_t>(square);
    // The divider's answer for a positive number over zero is -1.
    const int64_t inverse =
        divisor == 0 ? -1 : (int64_t{1} << 56) / divisor;
    const int64_t root = static_cast<int32_t>(Sqrt64(square << 2u));
    const uint64_t scale =
        static_cast<uint64_t>(inverse) * static_cast<uint64_t>(root);
    for (uint32_t i = 0u; i < 3u; ++i) {
        const uint64_t product =
            scale * static_cast<uint64_t>(static_cast<int64_t>(v[i]));
        const uint32_t high = static_cast<uint32_t>(product >> 32u) + 0x1000u;
        bus_write_u32(*r1 + i * 4u,
                      static_cast<uint32_t>(static_cast<int32_t>(high) >> 13));
    }
}
