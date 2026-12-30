// The game's loading animation, three slimes that pop up, shake and shrink
// away, in the progress window (ndsrecomp runner/src/title_progress.h).
//
// The pictures come from the player's ROM: data/ani/obj_loading.pac holds
// three 16 x 16 sprites, a blue, an orange and a grey slime, and their
// palette. The movement is code (the slime's update 0x020DDEB0, called for
// each of the three by 0x020DB778 once per frame), done again here:
//   - a counter runs over 190 frames; slime i appears at 30 * i and starts to
//     leave at 100 + 30 * i (0x020EE698);
//   - it grows by 901 + 40 * i of 4096 a frame (0x020DE00C), swings sideways
//     by sin(t) * (12.5 - t) / 3 pixels with t up by 0.5 a frame, for 25 frames
//     (0x020DE048), stands still, then shrinks by 819 a frame (0x020DE0D8);
//   - each time one appears it draws a number from 0 to 32767, modulo 10000:
//     under 25 it is grey, under 200 orange, else blue (0x020DE0FC).
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "title_progress.h"

namespace {

constexpr int kSlimes = 3, kSprite = 16, kColours = 3;
constexpr int kLoop = 190;
constexpr int kOne = 4096;  // full size
// What is shown of the DS screen: its bottom right corner, up to the edges.
constexpr int kLeft = 176, kTop = 164, kWidth = 256 - kLeft,
              kHeight = 192 - kTop;
constexpr size_t kTileBytes = kColours * kSprite * kSprite / 2;

enum class State { Away, Growing, Swinging, Still, Shrinking };

struct Slime {
    State state;
    int scale, x, colour;
    double t;
};

uint8_t g_tiles[kTileBytes];
uint32_t g_palette[16];
Slime g_slimes[kSlimes];
int g_counter;
uint32_t g_random;

uint32_t U32(const uint8_t* p) {
    return p[0] | p[1] << 8 | p[2] << 16 | uint32_t{p[3]} << 24;
}

// The `length` bytes of the Nitro block tagged `tag` whose data offset is at
// +`field`, or nullptr.
const uint8_t* Block(const uint8_t* data, size_t size, const char* tag,
                     size_t field, size_t length) {
    for (size_t at = 0; at + field + 4 <= size; at += 4) {
        if (std::memcmp(data + at, tag, 4) != 0) continue;
        const uint64_t start = uint64_t{at} + 8 + U32(data + at + field);
        return start + length <= size ? data + start : nullptr;
    }
    return nullptr;
}

// The game's generator (0x02003D14), 0 to 32767.
int Random() {
    g_random = g_random * 0x41C64E6Du + 12345u;
    return g_random >> 16 & 0x7FFF;
}

bool Open(const uint8_t* data, size_t size) {
    const uint8_t* tiles = Block(data, size, "RAHC", 28, kTileBytes);
    const uint8_t* colours = Block(data, size, "TTLP", 20, 32);
    if (!tiles || !colours) return false;
    std::memcpy(g_tiles, tiles, kTileBytes);
    for (int i = 0; i < 16; ++i) {
        const uint32_t c = colours[2 * i] | colours[2 * i + 1] << 8;
        auto channel = [c](int shift) { return (c >> shift & 31) * 255 / 31; };
        g_palette[i] = channel(0) | channel(5) << 8 | channel(10) << 16 |
                       0xFF000000u;
    }
    for (Slime& s : g_slimes) s = {};
    g_counter = 0;
    g_random = uint32_t(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return true;
}

void Step() {
    g_counter = (g_counter + 1) % kLoop;
    for (int i = 0; i < kSlimes; ++i) {
        Slime& s = g_slimes[i];
        const int begin = 30 * i, end = 100 + 30 * i;
        if (s.state == State::Away) {
            if (g_counter >= begin && g_counter < end) {
                const int n = Random() % 10000;
                s = {State::Growing, 0, 0, n < 25 ? 2 : n < 200 ? 1 : 0, 0};
            }
            continue;
        }
        if (g_counter >= end) s.state = State::Shrinking;
        switch (s.state) {
        case State::Growing:
            s.scale += 901 + 40 * i;
            if (s.scale >= kOne) {
                s.scale = kOne;
                s.state = State::Swinging;
            }
            break;
        case State::Swinging:
            s.t += 0.5;
            s.x = int(std::sin(s.t) * (12.5 - s.t) / 3);
            if (s.t >= 12.5) s.state = State::Still;
            break;
        case State::Shrinking:
            s.scale -= 819;
            if (s.scale <= 0) s = {};
            break;
        default:
            break;
        }
    }
}

void Draw(uint32_t* pixels) {
    // The first slime is on top.
    for (int i = kSlimes - 1; i >= 0; --i) {
        const Slime& s = g_slimes[i];
        if (s.scale <= 1) continue;
        // An affine sprite in a box of twice its size.
        // The DS divides to the nearest.
        const int inverse = (kOne * kOne + s.scale / 2) / s.scale >> 4;
        const int left = 188 + 18 * i + s.x - kLeft;
        for (int y = 0; y < 2 * kSprite && y < kHeight; ++y) {
            const int v = ((y - kSprite) * inverse >> 8) + kSprite / 2;
            if (v < 0 || v >= kSprite) continue;
            for (int x = 0; x < 2 * kSprite; ++x) {
                const int u = ((x - kSprite) * inverse >> 8) + kSprite / 2;
                const int to = left + x;
                if (u < 0 || u >= kSprite || to < 0 || to >= kWidth) continue;
                // 8 x 8 tiles of 4 bits a pixel, two by two.
                const int tile = 4 * s.colour + 2 * (v / 8) + u / 8;
                const uint8_t two = g_tiles[32 * tile + 4 * (v % 8) + u % 8 / 2];
                const int colour = u & 1 ? two >> 4 : two & 15;
                if (colour) pixels[y * kWidth + to] = g_palette[colour];
            }
        }
    }
}

constexpr NdsTitleProgressAnimation kAnimation{
    "data/ani/obj_loading.pac", kWidth, kHeight, Open, Step, Draw};

[[maybe_unused]] const bool g_registered = [] {
    nds_title_set_progress_animation(&kAnimation);
    return true;
}();

}  // namespace
