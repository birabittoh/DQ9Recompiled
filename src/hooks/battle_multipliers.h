// The battle multipliers' rules for who sets them (battle_multipliers.cpp):
// alone or hosting, this machine's own settings; visiting another player's
// world, the host's, which the Options pages show locked.
#pragma once

#include <string>

namespace dq9 {

// Multiplayer is on and this machine is a guest in another player's world
// (the game's own test, 0x0202C550).
bool VisitingAnotherWorld();

// The rows the host sets while visiting: "title.mult_..." and the shared
// story (shared_story.cpp).
inline bool IsHostSetting(const std::string& key) {
    return key.rfind("title.mult_", 0) == 0 || key == "title.shared_story";
}

// The host's value of such a row (hundredths for a multiplier), for a guest.
int HostValue(const std::string& key);

}  // namespace dq9
