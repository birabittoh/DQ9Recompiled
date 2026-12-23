// Entries the game's Defeated Monster List does not have, one per file of
// res/monsters (embedded by scripts/gen-monsters.py; monster_report.h sends
// them to the companion). Nothing here is about one monster. The entry's
// own data is the cartridge's for its ids; the file adds the number, the
// descriptions, and a list record when the cartridge has none.
//
// The numbers follow the game's 307. The save has room for 308, so what the
// game keeps for a number (kills, Eye for Trouble, drops: bestiary words) is
// kept for these by name in a block after the save's own bytes
// (title_save.h). The game reads and writes the words through two functions,
// which the hooks take over for these numbers; the list's own copy of the
// words gets a view in title RAM. The totals and percentages out of 307 stay
// the game's: these entries do not count. See config/hooks/dq9_arm9.toml and
// dq9_arm9_ov014.toml for the guest code.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "io.h"
#include "lang.h"
#include "monsters.generated.h"
#include "options_model.h"
#include "title_hooks.h"
#include "title_save.h"

namespace {

using dq9::ExtraMonster;
using dq9::kExtraMonsters;

constexpr int kGameNumbers = 307;
constexpr char kBlock[] = "dq9.bestiary";
constexpr uint32_t kWords = 0x020F33D8u + 30192u;  // the game's, from number 1

// mon_data and mon_list records, and the list screen's object.
constexpr uint32_t kDataId = 8, kDataNumber = 16;
constexpr uint32_t kListModel = 4, kListName = 8, kListId = 12, kListRank = 14,
                   kListFamily = 18, kListNumber = 26, kListSize = 32;
constexpr uint32_t kPageRecord = 72, kPageText = 104, kPageIndex = 128;
constexpr uint32_t kPageTextSize = 256;
constexpr uint32_t kInfoPlace = 16;  // mons_info2

// Title RAM, in what inn_guests.cpp leaves (mapped with the same base and
// size): per entry the word the list's page points at, then its model code
// and name; and after the guests' records, the list with entries added.
constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kView = kRam + 0x1400u;
constexpr uint32_t kViewEnd = kRam + 0x2000u;
constexpr uint32_t kTexts = kView + 4u * kExtraMonsters.size();
constexpr uint32_t kModelSize = 8u, kNameSize = 48u;
constexpr uint32_t kList = kRam + 0xC800u;
constexpr uint32_t kListRoom = (0x10000u - 0xC800u) / kListSize;
static_assert(kTexts + (kModelSize + kNameSize) * kExtraMonsters.size() <= kViewEnd,
              "res/monsters has more files than the list has room for");
// The cartridge's records are ranked by name from 1 to 437; spread apart, an
// added one fits between two.
constexpr int kRankStep = 64;
static_assert(kExtraMonsters.size() < kRankStep);

const ExtraMonster* ByNumber(int number) {
    if (number <= kGameNumbers) return nullptr;
    for (const ExtraMonster& m : kExtraMonsters)
        if (m.number == number) return &m;
    return nullptr;
}

uint32_t Index(const ExtraMonster& m) {
    return static_cast<uint32_t>(&m - kExtraMonsters.data());
}

// The text in the language the game shows, else the English one, else null.
const char* InLanguage(const char* const (&texts)[6]) {
    const uint32_t language = dq9::TextLanguage();
    if (language >= 1u && language <= 6u && texts[language - 1u])
        return texts[language - 1u];
    return texts[0];
}

std::string GuestString(uint32_t address) {
    std::string out;
    for (uint32_t i = 0; address && i < 128u; ++i) {
        const char c = static_cast<char>(bus_read_u8(address + i));
        if (!c) break;
        out += c;
    }
    return out;
}

int S16(uint32_t value) { return static_cast<int16_t>(value); }

// The block: per entry u8 name bytes, the name, u32 word. Names not known
// here stay.
using Words = std::map<std::string, uint32_t>;

Words ReadWords() {
    Words words;
    std::vector<uint8_t> b;
    if (!nds_title_save_block_get(kBlock, &b)) return words;
    for (size_t at = 0; at < b.size();) {
        const size_t name = b[at++];
        if (name + 4u > b.size() - at) break;
        const uint8_t* w = b.data() + at + name;
        words[std::string(b.begin() + at, b.begin() + at + name)] =
            w[0] | (w[1] << 8) | (w[2] << 16) | (static_cast<uint32_t>(w[3]) << 24);
        at += name + 4u;
    }
    return words;
}

uint32_t Word(const ExtraMonster& m) {
    const Words words = ReadWords();
    const auto it = words.find(m.key);
    return it == words.end() ? 0u : it->second;
}

void SetWord(const ExtraMonster& m, uint32_t word) {
    Words words = ReadWords();
    words[m.key] = word;
    std::vector<uint8_t> b;
    for (const auto& [name, value] : words) {
        b.push_back(static_cast<uint8_t>(name.size()));
        b.insert(b.end(), name.begin(), name.end());
        for (int shift = 0; shift < 32; shift += 8)
            b.push_back(static_cast<uint8_t>(value >> shift));
    }
    nds_title_save_block_set(kBlock, b);
}

}  // namespace

// 0x0206F3BC in the mon_data loader, r4 = a monster's record just copied: the
// battle takes the list number to count for from it.
NDS_TITLE_HOOK void Dq9ExtraMonsterData(uint32_t* r4) {
    const uint16_t id = bus_read_u16(*r4 + kDataId);
    if (!id) return;
    for (const ExtraMonster& m : kExtraMonsters)
        if (std::find(std::begin(m.ids), std::end(m.ids), id) != std::end(m.ids))
            bus_write_u16(*r4 + kDataNumber, m.number);
}

// 0x020AC030 (r1 = s16 list numbers, r2 = u32 words to fill, r3 = how many):
// done here when one is ours.
NDS_TITLE_HOOK bool Dq9ExtraMonsterRead(uint32_t* r0, uint32_t* r1,
                                        uint32_t* r2, uint32_t* r3) {
    const int count = static_cast<int>(*r3);
    bool ours = false;
    for (int i = 0; i < count && !ours; ++i)
        ours = ByNumber(S16(bus_read_u16(*r1 + 2u * i))) != nullptr;
    if (!ours) return false;
    for (int i = 0; i < count; ++i) {
        const int number = S16(bus_read_u16(*r1 + 2u * i));
        if (const ExtraMonster* m = ByNumber(number))
            bus_write_u32(*r2 + 4u * i, Word(*m));
        else if (number >= 1 && number <= kGameNumbers)
            bus_write_u32(*r2 + 4u * i, bus_read_u32(kWords + 4u * (number - 1)));
    }
    *r0 = 1u;
    return true;
}

// 0x020ABE94, the same for writing. The game always writes one; it also
// counts a first kill for the battle records, which these are not part of.
NDS_TITLE_HOOK bool Dq9ExtraMonsterWrite(uint32_t* r0, uint32_t* r1,
                                         uint32_t* r2, uint32_t* r3) {
    if (*r3 != 1u) return false;
    const ExtraMonster* m = ByNumber(S16(bus_read_u16(*r1)));
    if (!m) return false;
    SetWord(*m, bus_read_u32(*r2));
    *r0 = 1u;
    return true;
}

// 0x0209740C, mon_list just loaded (r8 = {first, u12 count, records}), before
// the entries without a number are taken out of the list. An entry the
// cartridge has a record for gets its number; the others get a record, in a
// copy of the list with room for them.
NDS_TITLE_HOOK void Dq9ExtraMonsterList(uint32_t* r8) {
    uint32_t records = bus_read_u32(*r8 + 8u);
    if (!records) return;
    const uint32_t info = bus_read_u32(*r8 + 4u);
    uint32_t count = info & 0xFFFu;
    std::vector<const ExtraMonster*> missing;
    for (const ExtraMonster& m : kExtraMonsters) {
        bool found = false;
        for (uint32_t i = 0; i < count && !found; ++i) {
            const uint32_t record = records + i * kListSize;
            found = bus_read_u16(record + kListId) == m.ids[0];
            if (found) bus_write_u16(record + kListNumber, m.number);
        }
        if (found) continue;
        if (m.family < 0 || !m.model || !InLanguage(m.name))
            std::fprintf(stderr,
                         "[monsters] %s not listed: the cartridge has no list "
                         "record of %u, it needs a name, model and family\n",
                         m.key, m.ids[0]);
        else
            missing.push_back(&m);
    }
    if (missing.empty() || !nds_bus_map_title_ram(kRam, kRamSize)) return;
    if (count + missing.size() > kListRoom) {
        std::fprintf(stderr, "[monsters] no room for %zu more entries\n",
                     missing.size());
        return;
    }
    std::vector<std::pair<std::string, int>> ranks;  // name, rank
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t from = records + i * kListSize, to = kList + i * kListSize;
        for (uint32_t at = 0; at < kListSize; at += 4u)
            bus_write_u32(to + at, bus_read_u32(from + at));
        const int rank = S16(bus_read_u16(from + kListRank));
        ranks.emplace_back(GuestString(bus_read_u32(from + kListName)), rank);
        bus_write_u16(to + kListRank, static_cast<uint16_t>(rank * kRankStep));
    }
    for (const ExtraMonster* m : missing) {
        const char* name = InLanguage(m->name);
        const uint32_t model = kTexts + Index(*m) * (kModelSize + kNameSize);
        dq9::options::WriteString(model, kModelSize, m->model);
        dq9::options::WriteString(model + kModelSize, kNameSize, name);
        int after = 0;  // the last name before it
        for (const auto& [other, rank] : ranks)
            if (other < name) after = std::max(after, rank);
        const uint32_t record = kList + count * kListSize;
        for (uint32_t at = 0; at < kListSize; at += 4u) bus_write_u32(record + at, 0u);
        bus_write_u32(record + kListModel, model);
        bus_write_u32(record + kListName, model + kModelSize);
        bus_write_u16(record + kListId, m->ids[0]);
        bus_write_u16(record + kListRank,
                      static_cast<uint16_t>(after * kRankStep + 1 + Index(*m)));
        bus_write_u8(record + kListFamily, static_cast<uint8_t>(m->family));
        bus_write_u16(record + kListNumber, m->number);
        ++count;
    }
    bus_write_u32(*r8, kList);
    bus_write_u32(*r8 + 4u, (info & ~0xFFFu) | count);
    bus_write_u32(*r8 + 8u, kList);
}

// 0x02187450 in the list (r1 = a mon_list record): the address of its word.
NDS_TITLE_HOOK bool Dq9ExtraMonsterWord(uint32_t* r0, uint32_t* r1) {
    if (!*r1) return false;
    const ExtraMonster* m = ByNumber(S16(bus_read_u16(*r1 + kListNumber)));
    if (!m) return false;
    if (!nds_bus_map_title_ram(kRam, kRamSize)) {
        *r0 = 0u;  // as for no monster
        return true;
    }
    const uint32_t at = kView + 4u * Index(*m);
    bus_write_u32(at, Word(*m));
    *r0 = at;
    return true;
}

// 0x02188E64, before the haunts of list number r1 are looked up.
NDS_TITLE_HOOK void Dq9ExtraMonsterHaunts(uint32_t* r1) {
    const ExtraMonster* m = ByNumber(S16(*r1));
    if (m && m->haunts) *r1 = m->haunts;
}

// 0x02184C34, r4 = the page's own copy of the monster's mons_info2 record,
// r5 = the list screen: the model is about to be placed from it.
NDS_TITLE_HOOK void Dq9ExtraMonsterPlace(uint32_t* r4, uint32_t* r5) {
    const uint32_t record = bus_read_u32(*r5 + kPageRecord);
    if (!record) return;
    const ExtraMonster* m = ByNumber(S16(bus_read_u16(record + kListNumber)));
    if (!m || !m->placed) return;
    for (uint32_t i = 0; i < 3u; ++i) {
        uint32_t bits;
        std::memcpy(&bits, &m->place[i], sizeof bits);
        bus_write_u32(*r4 + kInfoPlace + 4u * i, bits);
    }
}

// 0x02185518, r4 = the list screen: the page's description was looked up in
// mon_trv1 or mon_trv2, which have none for these.
NDS_TITLE_HOOK void Dq9ExtraMonsterText(uint32_t* r4) {
    const uint32_t record = bus_read_u32(*r4 + kPageRecord);
    const uint32_t text = bus_read_u32(*r4 + kPageText);
    if (!record || !text) return;
    const ExtraMonster* m = ByNumber(S16(bus_read_u16(record + kListNumber)));
    if (!m) return;
    const char* page = InLanguage(m->page[bus_read_u8(*r4 + kPageIndex) ? 1 : 0]);
    dq9::options::WriteString(text, kPageTextSize, page ? page : "");
}

// 0x0200F9B8, the game has just zeroed its own words: as it starts, and
// before a new game.
NDS_TITLE_HOOK void Dq9SaveBlocksClear() { nds_title_save_blocks_clear(); }

// While the game builds its save image (0x020AA930), and after a load copied
// the save into the game (0x020AB108, 0x020AB4C4): all the blocks, not only
// this file's.
NDS_TITLE_HOOK void Dq9SaveBlocksStore() { nds_title_save_blocks_store(); }
NDS_TITLE_HOOK void Dq9SaveBlocksLoad() { nds_title_save_blocks_load(); }
