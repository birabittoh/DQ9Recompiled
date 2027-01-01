// Shared story (shared_story.cpp): the host's setting, as the title message
// (battle_multipliers.cpp) carries it.
#pragma once

#include <cstddef>
#include <cstdint>

namespace dq9 {

// This machine's own setting.
bool SharedStorySetting();

// The host's, for a guest: 1 on, 0 off, -1 with no message from it.
int HostSharedStory();

// Warns that the setting is in beta and asks whether to turn it on, which is
// done only once the player confirms (options_model.h).
void AskSharedStory();

// Whether the setting cannot be changed: from opening the portal, or going
// through one, to the end of the multiplayer.
bool SharedStoryLocked();

// A treasure map's record, as the game keeps it. The one in use here, for the
// host's message: false without one, or with the setting off.
constexpr size_t kMapRecord = 28;
bool MapInUse(uint8_t* out);

// The one the host's message carries, for a guest.
bool HostMap(uint8_t* out);

// A guest in the host's world, from the end of the join on: a save made then
// keeps the guest's own story.
bool VisitJoined();

// A guest whose own quests and chests are in the game now, as the host shares
// the story.
bool VisitShares();

// Once a frame (mouse_menus.cpp): keeps the host's latest message.
void SharedStoryFrame();

}  // namespace dq9
