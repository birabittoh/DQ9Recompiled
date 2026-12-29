// See sound_player.h. The game has two objects of one class, each with its own
// heap and one open sdat file: +0 the heap (0 = shut, every call on it does
// nothing), +156 the stream's handle, +160 the heap's empty level, +164 s16
// the stream's number.
//
// The music's: +176 state (1 field music, 2 battle music), +180 the heap level
// with the music loaded, +184 s16 the field music's id, +188 / +192 / +196 the
// field music's, battle music's and jingle's handles, +200 flags (bit 0: the
// music is paused for a jingle), +201 the jingle's step (0 none, 1 asked for, 2
// fading the music, 3 playing), +205 volume, +206 s16 the jingle's id. The
// field's main loop steps the jingle (0x0209C850).
//
// The effects': +180 s16 the bank (its system archive, always loaded), +196 s16
// the extra archive loaded over it, +200 volume.
//
// Two tracks are larger than the music's heap. For them the game has a setup
// that runs over the effects' heap: the effects are shut meanwhile, the menu's
// sounds included.
#include "sound_player.h"

#include "title_hooks.h"

namespace sound_player {
namespace {

constexpr uint32_t kPlayer = 0x02109BF4u;
constexpr uint32_t kStreamHandle = kPlayer + 156u;
constexpr uint32_t kEmptyLevel = kPlayer + 160u;
constexpr uint32_t kStreamId = kPlayer + 164u;  // s16
constexpr uint32_t kMusicLevel = kPlayer + 180u;
constexpr uint32_t kMusicId = kPlayer + 184u;  // s16
// The battle music's handle, unused in the field, holds our effect: the
// effects' own is the menu sounds' too.
constexpr uint32_t kEffectHandle = kPlayer + 192u;
constexpr uint32_t kJingleHandle = kPlayer + 196u;
constexpr uint32_t kFlags = kPlayer + 200u;        // u8
constexpr uint32_t kJingleStep = kPlayer + 201u;   // u8
constexpr uint32_t kMusicVolume = kPlayer + 205u;  // u8
constexpr uint32_t kJingleId = kPlayer + 206u;     // s16

constexpr uint32_t kEffects = 0x02108760u;
constexpr uint32_t kBank = kEffects + 180u;           // s16
constexpr uint32_t kExtraArchive = kEffects + 196u;   // s16
constexpr uint32_t kEffectsVolume = kEffects + 200u;  // u32

constexpr uint32_t kFnPlayMusic = 0x0209C3C4u;   // (player, id)
constexpr uint32_t kFnFadeMusic = 0x0209C688u;   // (player, frames)
constexpr uint32_t kFnAskJingle = 0x0209C840u;   // (player, id)
constexpr uint32_t kFnShutMusic = 0x0209C288u;   // (player)
constexpr uint32_t kFnOpenMusic = 0x0209C2A0u;   // (player)
constexpr uint32_t kFnOpenLarge = 0x0209C2C8u;   // (player): over both heaps
constexpr uint32_t kFnStopHandle = 0x0203AC20u;  // (player, handle, frames)
constexpr uint32_t kFnPlayStream = 0x0203AD24u;  // (player, id, 0, offset)
constexpr uint32_t kFnStopStream = 0x0203AD98u;  // (player, 0, frames)

constexpr uint32_t kFnShutEffects = 0x0205E93Cu;    // (effects)
constexpr uint32_t kFnOpenEffects = 0x0205EA30u;    // (effects, bank)
constexpr uint32_t kFnLoadArchive = 0x0205EB64u;    // (effects, group, archive)
constexpr uint32_t kFnEffectsVolume = 0x0205E954u;  // (effects, volume)
constexpr uint32_t kFnPlayEffect = 0x0203AC50u;  // (effects, archive, index, handle)

constexpr uint32_t kFadeFrames = 10u;
constexpr int kFirstStream = 154;

// The music was stopped here: the game still has its id as the current one.
bool g_stopped = false;
// The effects' heap is not as the field had it.
bool g_effects_changed = false;
int g_archive = -1, g_index = -1;  // the last effect played
// What the field had.
int g_music_before = 0, g_extra_before = -1;
uint32_t g_effects_volume = 127u;

int S16(uint32_t address) { return static_cast<int16_t>(bus_read_u16(address)); }

bool IsLarge(int id) { return id == 1 || id == 43; }
bool LargeSetup() { return bus_read_u32(kEffects) == 0u; }

void Silence(uint32_t frames, Calls* calls) {
    g_stopped = true;
    calls->push_back({kFnFadeMusic, kPlayer, frames, 0, {}});
    calls->push_back({kFnStopHandle, kPlayer, kEffectHandle, 0, {}});
    if (S16(kStreamId) >= 0) calls->push_back({kFnStopStream, kPlayer, 0, 0, {}});
    if (S16(kJingleId) < 0) return;
    // Not the game's cancel, which would start the music again.
    calls->push_back({kFnStopHandle, kPlayer, kJingleHandle, 0, [](uint32_t) {
        bus_write_u8(kJingleStep, 0u);
        bus_write_u16(kJingleId, 0xFFFFu);
        bus_write_u8(kFlags, static_cast<uint8_t>(bus_read_u8(kFlags) & ~1u));
    }});
}

void OpenEffects(int bank, Calls* calls) {
    g_effects_changed = true;
    calls->push_back({kFnShutEffects, kEffects, 0, 0, {}});
    calls->push_back({kFnOpenEffects, kEffects, static_cast<uint32_t>(bank), 0, {}});
}

// Shuts the music and opens it again with `open`, with no track.
void Reopen(uint32_t open, Calls* calls) {
    const uint8_t volume = bus_read_u8(kMusicVolume);
    calls->push_back({kFnShutMusic, kPlayer, 0, 0, {}});
    calls->push_back({open, kPlayer, 0, 0, [volume](uint32_t) {
        bus_write_u8(kMusicVolume, volume);  // shutting it sets 127
    }});
    // No track, as a silent map has it: a jingle needs the state it sets, and
    // the level to load itself over.
    calls->push_back({kFnPlayMusic, kPlayer, 0, 0, [](uint32_t) {
        bus_write_u32(kMusicLevel, bus_read_u32(kEmptyLevel));
    }});
}

// Back from the large setup, with the effects of `bank`.
void NormalSetup(int bank, Calls* calls) {
    if (!LargeSetup()) return;
    Reopen(kFnOpenMusic, calls);
    OpenEffects(bank, calls);
}

}  // namespace

void Enter() {
    g_stopped = false;
    g_effects_changed = false;
    g_archive = g_index = -1;
    g_music_before = S16(kMusicId);
    g_extra_before = S16(kExtraArchive);
    g_effects_volume = bus_read_u32(kEffectsVolume);
}

void Leave(Calls* calls) {
    if (!MusicPlays(g_music_before)) PlayMusic(g_music_before, calls);
    if (!g_effects_changed) return;
    OpenEffects(kFieldBank, calls);
    if (g_extra_before >= 0) {
        const uint32_t extra = static_cast<uint32_t>(g_extra_before);
        calls->push_back({kFnLoadArchive, kEffects, extra, extra, {}});
    }
    calls->push_back({kFnEffectsVolume, kEffects, g_effects_volume, 0, {}});
}

bool MusicPlays(int id) {
    if (id >= kFirstStream)
        return S16(kStreamId) == id && bus_read_u32(kStreamHandle) != 0u;
    return !g_stopped && S16(kJingleId) < 0 && S16(kMusicId) == id;
}

void PlayMusic(int id, Calls* calls) {
    Silence(0, calls);
    if (!IsLarge(id)) {
        NormalSetup(kFieldBank, calls);
    } else if (!LargeSetup()) {
        g_effects_changed = true;
        calls->push_back({kFnShutEffects, kEffects, 0, 0, {}});
        Reopen(kFnOpenLarge, calls);
    }
    if (id >= kFirstStream) {
        calls->push_back({kFnPlayStream, kPlayer, static_cast<uint32_t>(id), 0, {}});
        return;
    }
    // The game ignores a request for the current id, even once it was stopped:
    // it is forgotten first.
    calls->push_back({kFnFadeMusic, kPlayer, 0, 0, [](uint32_t) {
        bus_write_u16(kMusicId, 0xFFFFu);
        g_stopped = false;
    }});
    calls->push_back({kFnPlayMusic, kPlayer, static_cast<uint32_t>(id), 0, {}});
}

bool JinglePlays(int id) { return S16(kJingleId) == id; }

void PlayJingle(int id, Calls* calls) {
    Silence(0, calls);
    NormalSetup(kFieldBank, calls);
    calls->push_back({kFnAskJingle, kPlayer, static_cast<uint32_t>(id), 0, {}});
}

bool EffectPlays(int archive, int index) {
    return g_archive == archive && g_index == index &&
           bus_read_u32(kEffectHandle) != 0u;
}

void PlayEffect(int bank, int archive, int index, Calls* calls) {
    Silence(0, calls);
    if (LargeSetup()) NormalSetup(bank, calls);
    else if (S16(kBank) != bank) OpenEffects(bank, calls);
    const uint32_t group = static_cast<uint32_t>(archive);
    if (archive != bank) {
        g_effects_changed = true;
        calls->push_back({kFnLoadArchive, kEffects, group, group, {}});
    }
    calls->push_back({kFnPlayEffect, kEffects, group, static_cast<uint32_t>(index), {},
                      kEffectHandle});
    g_archive = archive;
    g_index = index;
}

void Stop(Calls* calls) { Silence(kFadeFrames, calls); }

}  // namespace sound_player
