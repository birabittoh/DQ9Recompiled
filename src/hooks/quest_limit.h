// The accepted quests' slots (quest_limit.cpp).
#pragma once

#include <cstdint>

namespace dq9 {

// Whether this player's list of accepted quests has the quest of this row.
bool HasQuestSlot(uint32_t row);

}  // namespace dq9
