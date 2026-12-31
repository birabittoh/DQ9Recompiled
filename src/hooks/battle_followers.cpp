// The party after a battle: only the leader is seen, and the others appear as
// the leader walks off. The battle's end puts all of them in one place and
// hides the followers (+462 bit 2, 0x02168CE8), but leaves them the speed they
// had. A hidden character with a speed is shown again (0x02037DD8), so they
// could all stand in the leader. Here they are hidden and stopped, as the game
// does when it gathers the party elsewhere (0x021921FC).
// See config/hooks/dq9_arm9_ov017.toml.
#include <cstdint>

#include "io.h"
#include "title_hooks.h"

// 0x021B7E04, a battle is over and the party's order is set.
NDS_TITLE_HOOK void Dq9BattleFollowers() {
    constexpr uint32_t kSlotTable = 0x020F33D8u;  // object by id at +8+4*id
    constexpr uint32_t kSpeed = 178, kInLine = 457, kFlags = 462;
    constexpr uint8_t kHidden = 4;
    for (uint32_t id = 0; id < 4; ++id) {
        const uint32_t chr = bus_read_u32(kSlotTable + 8 + 4 * id);
        // Its place in the line: 0 the leader, below 0 not in it.
        if (!chr || static_cast<int8_t>(bus_read_u8(chr + kInLine)) <= 0) continue;
        bus_write_u8(chr + kFlags, uint8_t(bus_read_u8(chr + kFlags) | kHidden));
        bus_write_u16(chr + kSpeed, 0);
    }
}
