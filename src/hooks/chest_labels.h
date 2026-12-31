// What the chests of the grotto floor the party is on hold (chest_labels.cpp).
#pragma once

#include <cstdint>
#include <vector>

// 0 once the chest has been opened, until the floor loads again.
enum Dq9ChestHolds : uint32_t {
    kChestNothing = 0,
    kChestGold = 1,
    kChestItem = 2,
    kChestMonster = 3
};

struct Dq9GrottoChest {
    uint32_t object;  // its address: fx32 x, y, z first
    bool closed;
    uint32_t holds;  // Dq9ChestHolds
    uint32_t value;  // the gold, or the item's or monster's id
};

// The Chest contents setting is on.
bool Dq9ChestContents();

// The floor's chests, in the order the game made them. False when they are not
// all in place (the floor loads, a menu has its memory); true and none on a
// floor without any. Only for a grotto's floor.
bool Dq9ReadGrottoChests(std::vector<Dq9GrottoChest>* out);
