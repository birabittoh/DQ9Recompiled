// party_record.h — the party as the save keeps it, made from RAM: what the save
// builder (0x020A9EC8) does for the slot's first section, for the companion.
// Only reads guest memory.
//
// The section (offsets in it; the slot has it at 136): up to 13 records of 572
// bytes, the stored characters, then the party; +7436 u8 how many are stored,
// +7437 u8[4] the party's ids, +7441 u8 how many they are, +7442 what each
// carries (18 bytes each, 16 used). +7984 the equipment in the bag, eight kinds
// one after the other, +10000 how many of each, +11008 a byte per kind: here
// because a piece put on leaves the bag.
#pragma once

#include <cstdint>

#include "title_hooks.h"

namespace dq9 {
namespace party {

constexpr uint32_t kCtx = 0x020F33D8u;
constexpr uint32_t kInventory = kCtx + 10756u;  // 0x02010838
constexpr uint32_t kRecordSize = 572u;
constexpr uint32_t kRecords = 13u;
constexpr uint32_t kMembers = 4u;

inline bool InRam(uint32_t address, uint32_t size) {
    return address >= 0x02000000u && address + size <= 0x02400000u;
}
inline void Copy(uint8_t* to, uint32_t from, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) to[i] = bus_read_u8(from + i);
}
inline void Put16(uint8_t* to, uint32_t v) {
    to[0] = static_cast<uint8_t>(v);
    to[1] = static_cast<uint8_t>(v >> 8);
}
inline void Put32(uint8_t* to, uint32_t v) {
    Put16(to, v);
    Put16(to + 2, v >> 16);
}

// 0x020426CC: a name's text as glyph indices of the menus' font (0x020424F4:
// the first glyph whose sequence the text goes on with), a space 0xFF.
inline bool Name(uint8_t* to, uint32_t text) {
    constexpr uint32_t kFont = 0x0210782Cu + 4u;
    constexpr uint32_t kText = 48u, kSize = 12u;
    const uint32_t font = bus_read_u32(kFont);
    if (!InRam(font, 0x14u)) return false;
    const uint32_t count = bus_read_u32(font + 4u);
    const uint32_t glyphs = bus_read_u32(font + 16u);
    if (!count || count > 0x4000u || !InRam(glyphs, 8u * count)) return false;
    uint8_t name[kText];
    Copy(name, text, kText);
    uint32_t n = 0;
    for (uint32_t at = 0; at < kText && name[at] && n < kSize;) {
        uint32_t glyph = 0, length = 1;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t entry = glyphs + 8u * i;
            const uint32_t size = bus_read_u8(entry + 5u) & 0x3Fu;
            const uint32_t sequence = bus_read_u32(entry);
            if (!size || at + size > kText || !InRam(sequence, size)) continue;
            uint32_t same = 0;
            while (same < size && bus_read_u8(sequence + same) == name[at + same]) ++same;
            if (same != size) continue;
            glyph = i;
            length = size;
            break;
        }
        to[n++] = static_cast<uint8_t>(glyph ? glyph : name[at] == ' ' ? 0xFFu : 0u);
        at += length;
    }
    return n != 0;
}

// 0x020830DC: a character's record, over zeros.
inline bool Record(uint8_t* to, uint32_t from) {
    constexpr uint32_t k10 = 0x3FFu, k30 = 0x3FFFFFFFu;
    const uint32_t kind = bus_read_u8(from + 1387u);
    to[1] = static_cast<uint8_t>((bus_read_u8(from + 1386u) & 15u) |
                                 (bus_read_u32(from + 120u) >> 30 & 1u) << 4 |
                                 (kind & 7u) << 5);
    for (uint32_t v = 0; v < 13u; ++v) {
        to[2u + v] = bus_read_u8(from + 364u + 2u * v);
        to[15u + v] = bus_read_u8(from + 390u + v);
    }
    Copy(to + 28, from + 312u, 52u);
    Copy(to + 80, from + 2384u, 4u);
    Copy(to + 84, from + 2388u, 2u);
    Copy(to + 88, from + 2128u, 156u);
    Copy(to + 244, from + 1380u, 2u);
    Copy(to + 246, from + 1124u, 27u);
    Copy(to + 273, from + 2320u, 9u);
    Copy(to + 282, from + 2284u, 36u);
    to[318] = bus_read_u8(from + 24u) & 7u;
    to[319] = static_cast<uint8_t>((kind >> 4 & 7u) | bus_read_u8(from + 2380u) << 3);
    if (!Name(to + 320, from + 60u)) return false;
    const auto half = [from](uint32_t at) { return bus_read_u16(from + at) & k10; };
    Put32(to + 332, bus_read_u32(from) & k30);
    Put32(to + 336, bus_read_u32(from + 4u) & k30);
    Put32(to + 340, (bus_read_u32(from + 8u) & k10) | half(28u) << 10 | half(30u) << 20);
    Put32(to + 344, half(108u) | half(110u) << 10 | half(112u) << 20);
    Put32(to + 348, half(114u) | (bus_read_u32(from + 12u) & k10) << 10);
    Copy(to + 352, from + 1160u, 28u);
    Copy(to + 380, from + 1188u, 192u);
    return true;
}

// Writes the characters and the bag's equipment into `section`; false, with it
// in any state, when they are not all there.
inline bool Write(uint8_t* section) {
    constexpr uint32_t kStoredCount = 7436u, kIds = 7437u, kCount = 7441u, kCarried = 7442u;
    constexpr uint32_t kGear = 7984u, kGearCounts = 10000u, kGearBytes = 11008u;
    constexpr uint32_t kGearMax = 1008u;
    const uint32_t stored = bus_read_u8(kInventory + 11404u);
    const uint32_t members = bus_read_u8(kCtx + 22300u);
    if (!members || members > kMembers || stored + members > kRecords) return false;
    for (uint32_t i = 0; i < kStoredCount; ++i) section[i] = 0;
    for (uint32_t i = kCarried; i < kCarried + 18u * kMembers; ++i) section[i] = 0;
    Copy(section, kInventory + 3968u, kRecordSize * stored);
    section[kStoredCount] = static_cast<uint8_t>(stored);
    for (uint32_t i = 0; i < kMembers; ++i)
        section[kIds + i] = i < members ? bus_read_u8(kCtx + 22296u + i) : 0;
    for (uint32_t i = 0; i < members; ++i) {
        const uint32_t id = section[kIds + i];
        if (id >= 233u) return false;
        const uint32_t entity = bus_read_u32(kCtx + 8u + 4u * id);
        if (!InRam(entity, 340u) || !(bus_read_u16(entity) & 0x100u)) return false;
        const uint32_t character = bus_read_u32(entity + 336u);
        if (!InRam(character, 2392u)) return false;
        if (!Record(section + kRecordSize * (stored + i), character)) return false;
        Copy(section + kCarried + 18u * i, character + 1108u, 16u);
    }
    section[kCount] = static_cast<uint8_t>(members);
    // In someone else's world only this player's own is kept.
    const uint32_t guest = bus_read_u32(kCtx + 940u) |
                           (bus_read_u32(0x020FEFECu) ? bus_read_u16(0x021015A0u) : 0u);
    if (guest) {
        section[kIds] = 0;
        section[kCount] = 1;
    }
    const uint32_t gear = kInventory + 468u;
    uint32_t at = 0;
    for (uint32_t kind = 0; kind < 8u; ++kind) {
        const uint32_t ids = bus_read_u32(gear + 0xBD0u + 4u * kind);
        const uint32_t counts = bus_read_u32(gear + 0xBF0u + 4u * kind);
        const uint32_t n = bus_read_u16(gear + 0xC10u + 2u * kind);
        if (at + n > kGearMax || !InRam(ids, 2u * n) || !InRam(counts, n)) return false;
        Copy(section + kGear + 2u * at, ids, 2u * n);
        Copy(section + kGearCounts + at, counts, n);
        section[kGearBytes + kind] = bus_read_u8(gear + 0xC28u + kind);
        at += n;
    }
    return at != 0;
}

}  // namespace party
}  // namespace dq9
