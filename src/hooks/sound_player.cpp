// See sound_player.h. The player object: +176 state (1 field music, 2 battle
// music), +184 s16 the field music's id, +196 the jingle's handle, +200 flags
// (bit 0: the music is paused for a jingle), +201 the jingle's step (0 none, 1
// asked for, 2 fading the music, 3 playing), +206 s16 its id. The field's main
// loop steps the jingle (0x0209C850) and brings the music back after it.
#include "sound_player.h"

#include "title_hooks.h"

namespace sound_player {
namespace {

constexpr uint32_t kPlayer = 0x02109BF4u;
constexpr uint32_t kMusicId = kPlayer + 184u;     // s16
constexpr uint32_t kJingleHandle = kPlayer + 196u;
constexpr uint32_t kFlags = kPlayer + 200u;       // u8
constexpr uint32_t kJingleStep = kPlayer + 201u;  // u8
constexpr uint32_t kJingleId = kPlayer + 206u;    // s16

constexpr uint32_t kFnPlayMusic = 0x0209C3C4u;     // (player, id)
constexpr uint32_t kFnFadeMusic = 0x0209C688u;     // (player, frames)
constexpr uint32_t kFnAskJingle = 0x0209C840u;     // (player, id)
constexpr uint32_t kFnCancelJingle = 0x0209C74Cu;  // (player): music again
constexpr uint32_t kFnStopHandle = 0x0203AC20u;    // (player, handle, frames)

constexpr uint32_t kFadeFrames = 10u;

// The music was stopped here: the game still has its id as the current one.
bool g_stopped = false;

int S16(uint32_t address) { return static_cast<int16_t>(bus_read_u16(address)); }

bool JingleUp() { return S16(kJingleId) >= 0; }

}  // namespace

int Music() { return S16(kMusicId); }

bool MusicPlays(int id) { return !g_stopped && !JingleUp() && Music() == id; }

bool JinglePlays(int id) { return S16(kJingleId) == id; }

void StopJingle(Calls* calls) {
    if (!JingleUp()) return;
    // The game's cancel starts the music again and leaves the step as it was,
    // which would go on to play a jingle with no id.
    calls->push_back({kFnCancelJingle, kPlayer, 0, 0, [calls](uint32_t) {
        bus_write_u8(kJingleStep, 0u);
        bus_write_u8(kFlags, static_cast<uint8_t>(bus_read_u8(kFlags) & ~1u));
        if (g_stopped) calls->push_front({kFnFadeMusic, kPlayer, 0, 0, {}});
    }});
}

void PlayMusic(int id, Calls* calls) {
    StopJingle(calls);
    // The game ignores a request for the current id, even once it was stopped:
    // it is forgotten first, after the jingle's cancel, which still needs it.
    calls->push_back({kFnFadeMusic, kPlayer, 0, 0, [id, calls](uint32_t) {
        if (Music() == id) bus_write_u16(kMusicId, 0xFFFFu);
        g_stopped = false;
        calls->push_front({kFnPlayMusic, kPlayer, static_cast<uint32_t>(id), 0, {}});
    }});
}

void StopMusic(Calls* calls) {
    StopJingle(calls);
    g_stopped = true;
    calls->push_back({kFnFadeMusic, kPlayer, kFadeFrames, 0, {}});
}

void PlayJingle(int id, Calls* calls) {
    // The music is stopped for good, not paused, so the game has none to
    // bring back when the jingle ends. The jingle that plays is stopped by its
    // handle: the game's cancel would start the music.
    g_stopped = true;
    calls->push_back({kFnFadeMusic, kPlayer, 0, 0, {}});
    if (JingleUp()) calls->push_back({kFnStopHandle, kPlayer, kJingleHandle, 0, {}});
    calls->push_back({kFnAskJingle, kPlayer, static_cast<uint32_t>(id), 0, [](uint32_t) {
        bus_write_u8(kFlags, static_cast<uint8_t>(bus_read_u8(kFlags) & ~1u));
    }});
}

}  // namespace sound_player
