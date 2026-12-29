// The game's own music player (0x02109BF4), driven from a hook: which guest
// functions to call, in order, to play or stop a track or a jingle.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>

namespace sound_player {

// One guest call. `then` runs once it has returned, with its r0; it may
// queue more calls.
struct Call {
    uint32_t function = 0;
    uint32_t r0 = 0, r1 = 0, r2 = 0;
    std::function<void(uint32_t)> then;
};
using Calls = std::deque<Call>;

// The current field music id (0 or less for none).
int Music();
// Whether music `id` is the current one and was not stopped here.
bool MusicPlays(int id);
// Whether jingle `id` was asked for and has not ended.
bool JinglePlays(int id);

void PlayMusic(int id, Calls* calls);
void StopMusic(Calls* calls);
// Leaves the music stopped, also once the jingle has ended.
void PlayJingle(int id, Calls* calls);
void StopJingle(Calls* calls);

}  // namespace sound_player
