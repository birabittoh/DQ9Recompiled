// The game's own text about hardware it no longer runs on (the console, its
// power switch, the Game Card, Nintendo Wi-Fi Connection) says what is true
// here instead. The lines are res/game_text/*.toml, embedded by
// scripts/gen-game-text.py.
//
// Every text table is a member of a GPC2 archive, and every member is
// extracted by 0x020D9590, whoever asks. Once a table with lines to replace is
// in memory, each new text is written over the old one, which is never
// shorter: the records' offsets stay as they are. See
// config/hooks/dq9_arm9.toml.
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>

#include "game_text.generated.h"
#include "title_hooks.h"

namespace {

// 0x020D9590's stack argument: the member's name hash (its frame is 32 bytes).
constexpr uint32_t kNameHash = 32u + 4u;

const dq9::GameTextFile* Find(uint32_t hash) {
    const auto* end = std::end(dq9::kGameTextFiles);
    const auto* it = std::lower_bound(
        std::begin(dq9::kGameTextFiles), end, hash,
        [](const dq9::GameTextFile& f, uint32_t h) { return f.hash < h; });
    return it != end && it->hash == hash ? it : nullptr;
}

}  // namespace

// `add sp, sp, #8` at 0x020D9600, a member extracted: r0 = whether it was,
// r5 = where its size is, r6 = its bytes.
NDS_TITLE_HOOK void Dq9GameText(uint32_t* r0, uint32_t* r5, uint32_t* r6, uint32_t* sp) {
    if (!*r0) return;
    const dq9::GameTextFile* file = Find(bus_read_u32(*sp + kNameHash));
    if (!file) return;
    const uint32_t data = *r6, size = bus_read_u32(*r5);
    if (size < 16u || size > 0x100000u) return;

    // The string pool (scripts/dq9_text_table.py): at the end of a .nat table,
    // where the header says in the others.
    uint32_t pool, pool_size;
    if (file->nat) {
        pool_size = (bus_read_u32(data) & 0x7FFFFFFFu) >> 12;
        if (pool_size > size - 4u) return;
        pool = size - pool_size;
    } else {
        pool = bus_read_u32(data + 4u);
        pool_size = bus_read_u32(data + 8u);
        if (pool > size || pool_size > size - pool) return;
    }

    std::string text;
    uint32_t start = data + pool;
    const uint32_t end = start + pool_size;
    for (uint32_t at = start; at < end; ++at) {
        const uint8_t c = bus_read_u8(at);
        if (c) {
            text += static_cast<char>(c);
            continue;
        }
        for (int i = 0; i < file->count; ++i) {
            if (text != file->texts[i].from) continue;
            const char* to = file->texts[i].to;
            for (uint32_t p = start; p < at; ++p)
                bus_write_u8(p, *to ? static_cast<uint8_t>(*to++) : 0u);
            break;
        }
        text.clear();
        start = at + 1u;
    }
}
