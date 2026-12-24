// Multiplayer: a line in the chat when another player leaves with Zoom or a
// chimaera wing, and where to, or with Evac or an Evac-u-bell.
//
// Every player walks alone, so the others see somebody vanish at most. When one
// takes off, the flight (0x021ACDF4) sends everybody message 17 with kind 3
// (0x021CE014: +4 the kind, +6 the direction, +8 who flies), which the game does
// nothing with (0x021CE054 takes kind 1 alone). All 20 bytes of a message are
// sent and nothing is written past +9, so the destination goes there; a machine
// without this ignores it, and what one sends lacks kMagic.
//
// The camp menu knows which destination was chosen (0x02165B44). Its number
// goes out, not its map, which some share, and each machine shows the name in
// its own language, from the list the menu reads (data/map/loola.gp2).
//
// Evac (0x021AB860) sends nobody anything, so the same message is put in the
// game's queue from here once it has worked.
// See config/hooks/dq9_arm9_ov002.toml and dq9_arm9_ov017.toml.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "dq9_text.h"
#include "io.h"
#include "l5_archive.h"
#include "lang.h"
#include "net/netplay_chat.h"
#include "sjis.h"
#include "title_hooks.h"

namespace {

constexpr uint32_t kSession = 0x020FEFECu;
constexpr uint32_t kActors = 0x020F33D8u + 8u;
constexpr uint32_t kOwnIndex = 0x020F33D8u + 940u;
constexpr uint32_t kPlayers = 4;
constexpr uint32_t kActorStats = 308;  // the name is the first thing there
constexpr uint32_t kNameBytes = 33;

constexpr uint32_t kCampItem = 0x1C22;  // the item used, for a wing
constexpr uint16_t kChimaeraWing = 22019;

// The message: the game's part, then ours.
constexpr uint32_t kKind = 4, kFlight = 3;
constexpr uint32_t kMagicAt = 10, kPlaceAt = 12, kPlayerAt = 14, kHowAt = 15;
constexpr uint16_t kMagic = 0x5A6D;

enum How : uint8_t { kZoom, kWing, kEvac, kBell, kHows };
constexpr const char* kTexts[kHows] = {"zoom", "wing", "evac", "bell"};

// The game's messages (0x0202AE34): a list of free ones and one of those to
// send, each the first, the last and the count. A message in them has whom it
// is for at +22 (0 everybody) and the next at +24.
constexpr uint32_t kMessages = 0x02100044u;
constexpr uint32_t kFree = kMessages + 5376u, kToSend = kMessages + 5388u;
constexpr uint32_t kMessageBytes = 20, kFor = 22, kNext = 24;
constexpr uint8_t kMessageId = 17;

constexpr uint32_t kNowhere = 0xFFFFFFFFu;
// What was chosen in the menu, until the flight's message goes out.
uint32_t g_place = kNowhere;
How g_how = kZoom;

bool InMainRam(uint32_t at, uint32_t size) {
    return at >= 0x02000000u && at + size <= 0x02400000u;
}

// The game's text, Shift JIS in the Japanese release.
std::string Utf8(const uint8_t* bytes, size_t size) {
    for (size_t i = 0; i < size && bytes[i]; ++i)
        if (bytes[i] >= 0x80) return dq9::SjisToUtf8(bytes, size);
    return dq9::DecodeText(bytes, size);
}

std::string PlayerName(uint32_t player) {
    const uint32_t actor = bus_read_u32(kActors + 4 * player);
    if (!InMainRam(actor, kActorStats + 4)) return {};
    const uint32_t stats = bus_read_u32(actor + kActorStats);
    if (!InMainRam(stats, kNameBytes)) return {};
    uint8_t bytes[kNameBytes];
    for (uint32_t i = 0; i < kNameBytes; ++i) bytes[i] = bus_read_u8(stats + i);
    return Utf8(bytes, kNameBytes);
}

// The list of destinations in a language, or empty.
l5::Bytes Destinations(uint32_t language) {
    const uint8_t* file = nullptr;
    uint32_t size = 0;
    if (!nds_io_cartridge_file("data/map/loola.gp2", &file, &size)) return {};
    l5::Archive archive;
    archive.data.assign(file, file + size);
    if (!l5::ReadGpc2(&archive)) return {};
    // The Japanese release's are all the same.
    static constexpr const char* kFiles[] = {"loola_en.bin", "loola_fr.bin", "loola_de.bin",
                                             "loola_it.bin", "loola_es.bin"};
    auto it = archive.members.find(kFiles[language >= 1 && language <= 5 ? language - 1 : 0]);
    if (it == archive.members.end()) it = archive.members.find(kFiles[0]);
    if (it == archive.members.end()) return {};
    const l5::Member& m = it->second;
    if (!m.block)
        return l5::Bytes(archive.data.begin() + m.offset,
                         archive.data.begin() + m.offset + m.size);
    l5::Bytes out;
    return l5::Decompress(archive.data, m.offset, &out, nullptr) ? out : l5::Bytes{};
}

// The name of destination `place`. The list is a text table
// (scripts/dq9_text_table.py) whose records of kind 103 are the destinations:
// argument 0 the number, 2 the name.
std::string PlaceName(uint32_t place, uint32_t language) {
    const l5::Bytes d = Destinations(language);
    if (d.size() < 16) return {};
    const uint32_t count = l5::U32(&d[0]), pool = l5::U32(&d[4]);
    size_t at = 16;
    for (uint32_t i = 0; i < count && at + 4 <= d.size(); ++i) {
        const uint32_t kind = l5::U16(&d[at]), args = d[at + 2];
        const size_t types = args ? (args + 3u) / 4u : 1u;
        const size_t first = at + ((3 + types + 3) & ~size_t{3});
        at = first + 4 * args;
        if (at > d.size()) break;
        if (kind != 103 || args < 3 || l5::U32(&d[first]) != place) continue;
        const size_t name = size_t{pool} + l5::U32(&d[first + 8]);
        return name < d.size() ? Utf8(&d[name], d.size() - name) : std::string();
    }
    return {};
}

void Replace(std::string* text, const std::string& what, const std::string& with) {
    const size_t at = text->find(what);
    if (at != std::string::npos) text->replace(at, what.size(), with);
}

// Our part of a message.
void Fill(uint32_t message, uint32_t place, How how) {
    bus_write_u16(message + kMagicAt, kMagic);
    bus_write_u16(message + kPlaceAt, static_cast<uint16_t>(place));
    bus_write_u8(message + kPlayerAt, static_cast<uint8_t>(bus_read_u32(kOwnIndex)));
    bus_write_u8(message + kHowAt, how);
    std::fprintf(stderr, "[dq9-zoom] told the others: %s, destination %u\n", kTexts[how], place);
}

// Sends a message of our own, as 0x0205E340 does. Nothing with none free.
void SendEvac(How how) {
    if (!bus_read_u32(kSession)) return;
    const uint32_t message = bus_read_u32(kFree);
    if (!InMainRam(message, kNext + 4)) return;
    bus_write_u32(kFree, bus_read_u32(message + kNext));
    bus_write_u32(kFree + 8, bus_read_u32(kFree + 8) - 1);

    for (uint32_t i = 0; i < kMessageBytes; i += 4) bus_write_u32(message + i, 0);
    bus_write_u8(message, kMessageId);
    bus_write_u16(message + kKind, kFlight);
    Fill(message, 0, how);
    bus_write_u16(message + kFor, 0);

    bus_write_u32(message + kNext, 0);
    if (bus_read_u32(kToSend))
        bus_write_u32(bus_read_u32(kToSend + 4) + kNext, message);
    else
        bus_write_u32(kToSend, message);
    bus_write_u32(kToSend + 4, message);
    bus_write_u32(kToSend + 8, bus_read_u32(kToSend + 8) + 1);
}

}  // namespace

// Before `bl 0x0202AE28` at 0x02165D00 (overlay 2), the party about to leave (r7
// = the destination, its number at +0; r9 = the camp menu).
NDS_TITLE_HOOK void Dq9ZoomChosen(uint32_t* r7, uint32_t* r9) {
    g_place = bus_read_u32(kSession) ? bus_read_u8(*r7) : kNowhere;
    g_how = bus_read_u16(*r9 + kCampItem) == kChimaeraWing ? kWing : kZoom;
}

// After the camp menu's `bl 0x021AB860` (overlay 2), for the spell at 0x02157F58
// and the bell at 0x02157900 (r0 = 3 when the party leaves).
NDS_TITLE_HOOK void Dq9EvacCast(uint32_t* r0) {
    if (*r0 == 3) SendEvac(kEvac);
}
NDS_TITLE_HOOK void Dq9EvacBell(uint32_t* r0) {
    if (*r0 == 3) SendEvac(kBell);
}

// Before `bl 0x0205E340` at 0x021CE048, message 17 going out (r1).
NDS_TITLE_HOOK void Dq9ZoomSent(uint32_t* r1) {
    if (bus_read_u16(*r1 + kKind) != kFlight) return;
    if (g_place == kNowhere) {
        bus_write_u16(*r1 + kMagicAt, 0);
        return;
    }
    Fill(*r1, g_place, g_how);
    g_place = kNowhere;
}

// Before `push {r4-r8, lr}` at 0x021CE054, message 17 arriving (r1).
NDS_TITLE_HOOK void Dq9ZoomArrived(uint32_t* r1) {
    if (bus_read_u16(*r1 + kKind) != kFlight || bus_read_u16(*r1 + kMagicAt) != kMagic)
        return;
    const uint32_t player = bus_read_u8(*r1 + kPlayerAt);
    const uint32_t place = bus_read_u16(*r1 + kPlaceAt);
    const uint32_t how = bus_read_u8(*r1 + kHowAt);
    if (player >= kPlayers || player == bus_read_u32(kOwnIndex) || how >= kHows) return;
    const uint32_t language = dq9::TextLanguage();
    const bool flies = how == kZoom || how == kWing;
    const std::string name = PlayerName(player);
    const std::string where = flies ? PlaceName(place, language) : std::string();
    std::fprintf(stderr, "[dq9-zoom] player %u left: %s, destination %u\n", player, kTexts[how],
                 place);
    if (name.empty() || (flies && where.empty())) return;
    const char* key = kTexts[how];
    const std::string text = dq9::Tr("zoom_message", key, language);
    NdsChatLine line;
    line.source = NdsChatSource::System;
    line.text = language == 6u ? dq9::SjisToUtf8(text)
                               : dq9::DecodeText(
                                     reinterpret_cast<const uint8_t*>(text.data()), text.size());
    Replace(&line.text, "{place}", where);
    Replace(&line.text, "{name}", name);
    nds_netplay_chat_push(line);
}
