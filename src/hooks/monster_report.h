// monster_report.h — the monsters this game adds to the Defeated Monster List
// (res/monsters, extra_monsters.cpp) with their data, for the companion, but
// those of the original game (base), which it has for everybody: what
// their files say, and the rest from the cartridge's own files, so data
// changed there is what the app shows.
//
// JSON, UTF-8: {"v": 1, "monsters": [{
//   "number", "key" (its name in the save), "beside", "haunts" (list numbers),
//   "family", "model",
//   "name", "page1", "page2": {language: text},
//   "records": [per id {"id", "hp", "mp", "atk", "def", "agi", "exp", "gold",
//     "elements": [7], "ailments": [14], "moves": [action ids], "metal",
//     "common", "rare": [item, one in how many]}]}]}
// What is missing or 0 is left out.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "dq9_text.h"
#include "io.h"
#include "l5_archive.h"
#include "monsters.generated.h"
#include "sjis.h"

namespace dq9 {
namespace report {

// A .nat: u32 records (12 bits) | string bytes << 12, the records, the strings.
struct Nat {
    l5::Bytes data;
    size_t count = 0, size = 0, pool = 0;

    bool Read(l5::Bytes bytes) {
        data = std::move(bytes);
        if (data.size() < 4u) return false;
        const uint32_t head = l5::U32(data.data());
        count = head & 0xFFFu;
        const size_t strings = head >> 12;
        if (!count || data.size() < 4u + strings) return false;
        size = (data.size() - 4u - strings) / count;
        pool = 4u + count * size;
        return true;
    }
    const uint8_t* Record(size_t i) const { return data.data() + 4u + i * size; }
    // The record with this u16 at `at`; a record holds at least `need` bytes.
    const uint8_t* Find(size_t at, uint32_t id, size_t need, uint32_t mask = 0xFFFFu) const {
        if (size < need) return nullptr;
        for (size_t i = 0; i < count; ++i)
            if ((l5::U16(Record(i) + at) & mask) == id) return Record(i);
        return nullptr;
    }
    std::string Raw(uint32_t offset) const {
        std::string out;
        for (size_t i = pool + offset; i < data.size() && data[i]; ++i)
            out += static_cast<char>(data[i]);
        return out;
    }
};

inline bool CardFile(const char* path, l5::Bytes* out) {
    const uint8_t* d = nullptr;
    uint32_t size = 0;
    if (!nds_io_cartridge_file(path, &d, &size)) return false;
    out->assign(d, d + size);
    return true;
}

inline bool ArchiveNat(const l5::Archive& a, const std::string& name, Nat* out) {
    const auto it = a.members.find(name);
    if (it == a.members.end()) return false;
    const l5::Member& m = it->second;
    l5::Bytes bytes;
    if (m.block) {
        if (!l5::Decompress(a.data, m.offset, &bytes, nullptr)) return false;
    } else {
        bytes.assign(a.data.begin() + m.offset, a.data.begin() + m.offset + m.size);
    }
    return out->Read(std::move(bytes));
}

// The Japanese release's names are Shift JIS, the others' ASCII with tags.
inline bool IsJapanese(const std::string& raw) {
    for (const char c : raw)
        if (static_cast<uint8_t>(c) >= 0x80u) return true;
    return false;
}

// Without the grammar marks some names have ("Linke[adjf] Klaue").
inline std::string Name(const std::string& raw) {
    std::string out;
    bool mark = false;
    for (const char c : DecodeText(reinterpret_cast<const uint8_t*>(raw.data()), raw.size())) {
        if (c == '[') mark = true;
        if (!mark) out += c;
        if (c == ']') mark = false;
    }
    return out;
}

inline std::string Quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<uint8_t>(c) >= 0x20u) out += c;
    }
    return out + "\"";
}

template <typename Get>
std::string List(size_t count, Get get) {
    std::string out = "[";
    for (size_t i = 0; i < count; ++i)
        out += (i ? "," : "") + std::to_string(get(i));
    return out + "]";
}

// mon_btldata, 132 bytes: u16 id, u8 common and rare drop rate, u16 common and
// rare item, u32 exp, u16 gold; +24 six move ids; +92 u16 HP, MP, attack,
// defence, agility; +108 the elements' and +116 the ailments' percentages.
// mon_data +10 bit 12: a metal body.
inline std::string Record(uint32_t id, const uint8_t* r, bool metal) {
    std::string out = "{\"id\":" + std::to_string(id);
    if (!r) return out + "}";
    static const char* const kStats[] = {"hp", "mp", "atk", "def", "agi"};
    for (size_t i = 0; i < 5u; ++i)
        out += std::string(",\"") + kStats[i] + "\":" + std::to_string(l5::U16(r + 92 + 2 * i));
    out += ",\"exp\":" + std::to_string(l5::U32(r + 8));
    out += ",\"gold\":" + std::to_string(l5::U16(r + 12));
    out += ",\"elements\":" + List(7, [r](size_t i) { return int{r[108 + i]}; });
    out += ",\"ailments\":" + List(14, [r](size_t i) { return int{r[116 + i]}; });
    out += ",\"moves\":" + List(6, [r](size_t i) { return int{l5::U16(r + 24 + 2 * i)}; });
    if (metal) out += ",\"metal\":true";
    static constexpr int kOdds[] = {1, 8, 16, 32, 64, 128, 256, 0};  // 0x021FD888
    for (size_t i = 0; i < 2u; ++i) {
        const uint32_t item = l5::U16(r + 4 + 2 * i), rate = r[2 + i];
        if (item && rate < 7u)
            out += std::string(i ? ",\"rare\":[" : ",\"common\":[") + std::to_string(item) +
                   "," + std::to_string(kOdds[rate]) + "]";
    }
    return out + "}";
}

}  // namespace report

// Empty when the game adds none. Stops before `most` bytes.
inline std::string MonsterReport(size_t most) {
    using namespace report;
    if (std::all_of(kExtraMonsters.begin(), kExtraMonsters.end(),
                    [](const ExtraMonster& m) { return m.base; }))
        return "";
    Nat battle;
    l5::Bytes bytes;
    const bool fights = CardFile("data/prm/mon_btldata.nat", &bytes) &&
                        battle.Read(std::move(bytes));
    l5::Archive data, list;
    if (CardFile("data/prm/mon_data.gp2", &data.data) && !l5::ReadGpc2(&data))
        data.members.clear();
    if (CardFile("data/prm/mon_list.gp2", &list.data) && !l5::ReadGpc2(&list))
        list.members.clear();
    static const char* const kLanguages[] = {"en", "fr", "de", "it", "es"};
    Nat names[5], listed;
    for (size_t i = 0; i < 5u; ++i)
        if (!ArchiveNat(data, std::string("mon_data_") + kLanguages[i] + ".nat", &names[i]))
            names[i] = Nat{};
    if (!ArchiveNat(list, "mon_list_en.nat", &listed)) listed = Nat{};

    std::string out = "{\"v\":1,\"monsters\":[";
    bool first = true;
    for (const ExtraMonster& m : kExtraMonsters) {
        if (m.base) continue;
        std::string row = "{\"number\":" + std::to_string(m.number) + ",\"key\":" + Quoted(m.key);
        if (m.beside) row += ",\"beside\":" + std::to_string(m.beside);
        if (m.haunts) row += ",\"haunts\":" + std::to_string(m.haunts);
        const uint8_t* in_list = listed.Find(12, m.ids[0], 32);
        const int family = m.family >= 0 ? m.family : in_list ? in_list[18] : -1;
        if (family >= 0) row += ",\"family\":" + std::to_string(family);
        const uint8_t* in_data = names[0].Find(8, m.ids[0], 12);
        const std::string model = m.model ? m.model
                                  : in_data ? names[0].Raw(l5::U32(in_data + 4)) : "";
        if (!model.empty()) row += ",\"model\":" + Quoted(model);
        if (!m.name[0]) {
            std::string all;
            for (size_t i = 0; i < 5u; ++i) {
                const uint8_t* r = names[i].Find(8, m.ids[0], 12);
                const std::string raw = r ? names[i].Raw(l5::U32(r)) : "";
                if (raw.empty()) continue;
                const bool japanese = IsJapanese(raw);
                all += (all.empty() ? "\"" : ",\"") +
                       std::string(japanese ? "ja" : kLanguages[i]) + "\":" +
                       Quoted(japanese ? SjisToUtf8(raw) : Name(raw));
                if (japanese) break;  // the same in all five
            }
            if (!all.empty()) row += ",\"name\":{" + all + "}";
        }
        row += std::string(",") + m.report + ",\"records\":[";
        bool more = false;
        for (const uint16_t id : m.ids) {
            if (!id) continue;
            const uint8_t* r = fights ? battle.Find(0, id, 132, 0x7FFFu) : nullptr;
            const uint8_t* d = names[0].Find(8, id, 12);
            row += (more ? "," : "") + Record(id, r, d && (l5::U16(d + 10) & 0x1000u));
            more = true;
        }
        row += "]}";
        if (out.size() + row.size() + 3u > most) {
            std::fprintf(stderr, "[companion] no room for the monsters from %s on\n", m.key);
            break;
        }
        out += (first ? "" : ",") + row;
        first = false;
    }
    return out + "]}";
}

}  // namespace dq9
