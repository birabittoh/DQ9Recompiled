// The game's own sound code, driven from a hook: which guest functions to
// call, in order, to play or stop a track, a jingle or an effect. One thing
// plays at a time.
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
    uint32_t r3 = 0;
};
using Calls = std::deque<Call>;

// The effects' archive file, by the number of its system archive.
constexpr int kFieldBank = 100;   // se_norm.sdat
constexpr int kBattleBank = 101;  // se_btl.sdat

// Before anything else: notes what the field had, for Leave to put back.
void Enter();
void Leave(Calls* calls);

// `id`: a sequence of bgm.sdat, or a stream of it from 154 on.
bool MusicPlays(int id);
void PlayMusic(int id, Calls* calls);

// The music stays off once the jingle has ended.
bool JinglePlays(int id);
void PlayJingle(int id, Calls* calls);

bool EffectPlays(int archive, int index);
void PlayEffect(int bank, int archive, int index, Calls* calls);

void Stop(Calls* calls);

}  // namespace sound_player
