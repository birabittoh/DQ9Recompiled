// Shared story (shared_story.cpp): the host's setting, as the title message
// (battle_multipliers.cpp) carries it.
#pragma once

namespace dq9 {

// This machine's own setting.
bool SharedStorySetting();

// The host's, for a guest: 1 on, 0 off, -1 with no message from it.
int HostSharedStory();

// Once a frame (mouse_menus.cpp): keeps the host's latest value.
void SharedStoryFrame();

}  // namespace dq9
