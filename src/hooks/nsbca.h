// nsbca.h: reading a joint animation (NSBCA) in guest memory, as the game does
// (0x020B7BB0). `Mem` has U16(address) and U32(address).
#pragma once

#include <cmath>
#include <cstdint>

#include "figure_model.h"

namespace nsbca {

using figure::Matrix;

// Rows 0 and 1 to unit length, row 2 square to them.
inline void Square(double* t) {
    for (int r = 0; r < 6; r += 3) {
        const double n = std::sqrt(t[r] * t[r] + t[r + 1] * t[r + 1] + t[r + 2] * t[r + 2]);
        if (n > 0.0)
            for (int c = 0; c < 3; ++c) t[r + c] /= n;
    }
    for (int c = 0; c < 3; ++c) {
        const int a = (c + 1) % 3, b = (c + 2) % 3;
        t[6 + c] = t[a] * t[3 + b] - t[b] * t[3 + a];
    }
}

// The turn a reference stands for: bit 15 set, a pivot (one +-1 and two
// values), else rows 0 and 1 packed in five words.
template <class Mem>
void Turn(const Mem& m, uint32_t anim, uint32_t ref, double* t) {
    const auto s16 = [&](uint32_t at) { return int16_t(m.U16(at)); };
    if (ref & 0x8000u) {
        const uint32_t at = anim + m.U32(anim + 12) + 6 * (ref & 0x7FFFu);
        const uint32_t how = m.U16(at), pivot = how & 15u;
        const double a = s16(at + 2) / 4096.0, b = s16(at + 4) / 4096.0;
        const double four[4] = {a, b, (how & 0x20u) ? -b : b, (how & 0x40u) ? -a : a};
        int k = 0;
        for (uint32_t i = 0; i < 9; ++i) {
            if (i == pivot) t[i] = (how & 0x10u) ? -1.0 : 1.0;
            else if (i / 3 == pivot / 3 || i % 3 == pivot % 3) t[i] = 0.0;
            else t[i] = k < 4 ? four[k++] : 0.0;
        }
        return;
    }
    const uint32_t at = anim + m.U32(anim + 16) + 10 * (ref & 0x7FFFu);
    uint32_t low = m.U16(at + 8) & 7u;
    for (uint32_t i = 0; i < 4; ++i) low = low << 3 | (m.U16(at + 2 * i) & 7u);
    for (uint32_t i = 0; i < 5; ++i) t[i] = (s16(at + 2 * i) >> 3) / 4096.0;
    t[5] = (int32_t(low << 19) >> 19) / 4096.0;
    Square(t);
}

// The two samples around `frame` of a curve and the second one's part: a
// sample every 1, 2 or 4 frames, then one a frame past the last multiple.
inline double Samples(uint32_t info, double frame, uint32_t frames, uint32_t* a, uint32_t* b) {
    const uint32_t step = info >> 30, last = info >> 16 & 0xFFFu, f = uint32_t(frame);
    const uint32_t part = f & ((1u << step) - 1);
    if (part && f > last) {
        *a = *b = (last >> step) + part;
        return 0.0;
    }
    *a = f >> step;
    *b = *a + 1;
    const double g = (part + (frame - f)) / double(1u << step);
    if (g == 0.0 || f + 1 >= frames) {
        if (!part) *b = *a;
        return part ? double(part) / double(1u << step) : 0.0;
    }
    return g;
}

// Joint `index` of the animation at `anim` ("J", 0, "AC") at `frame`: its move
// from its parent and its turn. False for what comes from the model instead.
template <class Mem>
bool Joint(const Mem& m, uint32_t anim, uint32_t index, double frame, Matrix* out) {
    const uint32_t frames = m.U16(anim + 4);
    if (index >= m.U16(anim + 6) || !frames) return false;
    uint32_t p = anim + m.U16(anim + 20 + 2 * index);
    const uint32_t flags = m.U32(p);
    p += 4;
    *out = Matrix{};
    if (flags & 1u) return true;
    if (frame < 0.0) frame = 0.0;
    if (frame > frames - 1) frame = frames - 1;
    if (!(m.U32(anim + 8) & 1u)) frame = std::floor(frame);  // not smoothed
    uint32_t a, b;
    if (flags & 6u) {
        if (!(flags & 2u)) return false;
    } else {
        for (int k = 0; k < 3; ++k) {
            const uint32_t info = m.U32(p);
            if (flags & (8u << k)) {
                out->move[k] = int32_t(info) / 4096.0;
                p += 4;
                continue;
            }
            const uint32_t at = anim + m.U32(p + 4);
            const auto get = [&](uint32_t i) {
                return ((info & 0x20000000u) ? int16_t(m.U16(at + 2 * i)) : int32_t(m.U32(at + 4 * i))) /
                       4096.0;
            };
            const double g = Samples(info, frame, frames, &a, &b);
            out->move[k] = get(a) * (1.0 - g) + (g > 0.0 ? get(b) * g : 0.0);
            p += 8;
        }
    }
    if (flags & 0xC0u) return (flags & 0x40u) != 0;
    const uint32_t info = m.U32(p);
    if (flags & 0x100u) {
        Turn(m, anim, info & 0xFFFFu, out->turn);
        return true;
    }
    const uint32_t at = anim + m.U32(p + 4);
    const double g = Samples(info, frame, frames, &a, &b);
    Turn(m, anim, m.U16(at + 2 * a), out->turn);
    if (g > 0.0) {
        double t[9];
        Turn(m, anim, m.U16(at + 2 * b), t);
        for (int k = 0; k < 6; ++k) out->turn[k] = out->turn[k] * (1.0 - g) + t[k] * g;
        Square(out->turn);
    }
    return true;
}

}  // namespace nsbca
