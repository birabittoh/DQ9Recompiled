// The Krak Pot's "How many shall I cook up?" goes up to 99 instead of 9.
//
// The picker (0x021599C0) keeps the count at s+0x38B and checks the
// ingredients itself (0x02153A78), so only its two 9s need changing. Past 9
// the count also stops at what the bag has room for: the bag holds 99 of an
// item, what does not fit is lost, and an equipment count is a signed byte
// (0x0207C388) that a sum over 127 would break. Up to 9 the game never looks
// at the bag, and still does not.
// See config/hooks/dq9_arm9_ov006.toml.
#include <algorithm>
#include <cstdint>

#include "title_hooks.h"

namespace {

constexpr int kGameMax = 9;
constexpr int kMax = 99;

constexpr uint32_t kRecipe = 0x34u;     // u32 -> the chosen recipe
constexpr uint32_t kItemIds = 0x48u;    // u32 -> per kind, u32 -> s16 ids
constexpr uint32_t kItemCounts = 0x4Cu; // u32 -> per kind, u32 -> u8 counts
constexpr uint32_t kItemKinds = 0x50u;  // u32 -> per kind, u16 entries
constexpr uint32_t kKinds = 9u;
constexpr uint32_t kRecipes = 0x14Cu;   // the recipe table: +4 list, +10 u16
constexpr uint32_t kRecipeSize = 32u;   // s16 number, s16 result, ...
constexpr uint32_t kRecipeUpgrade = 20u;  // s16 number of the upgrade
constexpr uint32_t kCount = 0x38Bu;     // u8, how many to cook

// How many of an item the player has, from the list the scene makes of the
// bag and what the party carries (0x02158DE0).
int Held(uint32_t s, int16_t item) {
    const uint32_t ids = bus_read_u32(s + kItemIds);
    const uint32_t counts = bus_read_u32(s + kItemCounts);
    const uint32_t kinds = bus_read_u32(s + kItemKinds);
    if (item <= 0 || ids == 0u || counts == 0u || kinds == 0u) return 0;
    for (uint32_t k = 0; k < kKinds; ++k) {
        const uint32_t list = bus_read_u32(ids + 4u * k);
        const uint32_t n = bus_read_u16(kinds + 2u * k);
        for (uint32_t i = 0; i < n; ++i) {
            if (static_cast<int16_t>(bus_read_u16(list + 2u * i)) == item)
                return bus_read_u8(bus_read_u32(counts + 4u * k) + i);
        }
    }
    return 0;
}

// The most the picker may offer, ingredients aside.
int Limit(uint32_t s) {
    const uint32_t recipe = bus_read_u32(s + kRecipe);
    if (recipe == 0u) return kGameMax;
    int held = Held(s, static_cast<int16_t>(bus_read_u16(recipe + 2u)));
    // An alchemiracle makes the upgrade instead.
    const uint16_t upgrade = bus_read_u16(recipe + kRecipeUpgrade);
    if (static_cast<int16_t>(upgrade) > 0) {
        const uint32_t list = bus_read_u32(s + kRecipes + 4u);
        const uint32_t n = bus_read_u16(s + kRecipes + 10u);
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t r = list + i * kRecipeSize;
            if (bus_read_u16(r) != upgrade) continue;
            held = std::max(
                held, Held(s, static_cast<int16_t>(bus_read_u16(r + 2u))));
            break;
        }
    }
    return std::clamp(kMax - held, kGameMax, kMax);
}

}  // namespace

// Before `cmp r5, #0` at 0x02159A9C: r5 is the count the d-pad jumps to (9
// for the most, 1 for the least, 0 for no jump), r8 the scene. The game then
// lowers it until there are enough ingredients.
NDS_TITLE_HOOK void Dq9KrakPotMost(uint32_t* jump, uint32_t* scene) {
    if (*jump == static_cast<uint32_t>(kGameMax))
        *jump = static_cast<uint32_t>(Limit(*scene));
}

// In place of the clamp to 9 at 0x02159B50: r0 is the new count, r8 the
// scene.
NDS_TITLE_HOOK bool Dq9KrakPotClamp(uint32_t* count, uint32_t* scene) {
    if (*count > static_cast<uint32_t>(kGameMax)) {
        const uint32_t limit = static_cast<uint32_t>(Limit(*scene));
        if (*count > limit)
            bus_write_u8(*scene + kCount, static_cast<uint8_t>(limit));
    }
    return true;
}
