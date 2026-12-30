// The Starflight Express's controls, which the game never explains. When
// Sterling hands the train over (scene 29402) he makes Stella the driving
// instructor, and she says she will not let him down: her line goes on with
// the lesson, as the one she gives for the ship (scene 28695) does.
//
// In flight (0x020AD62C) the +Control Pad or a drag of the pen steers
// (0x020ADABC); A, or the pen on the ground under a carriage, asks to land and,
// after a No or where there is no landing, to go to the Realm of the Almighty;
// B, or the pen on a carriage, asks to go inside (0x021A7378); R whistles, and
// speeds the train up (run_speed.cpp).
// See config/hooks/dq9_arm9_ov001.toml.
#include <cstdint>
#include <cstdio>
#include <string>

#include "dq9_scene.h"
#include "lang.h"
#include "title_hooks.h"

namespace {

constexpr uint32_t kScene = 29402, kMessage = 119;

constexpr uint32_t kFieldTasks = 14076;  // field+: the queue, its head first
constexpr uint32_t kTaskNext = 4;
constexpr uint8_t kSceneTask = 4;        // a task's type, its first byte
constexpr uint32_t kSceneId = 22;        // scene task+: u16

// The message manager's buffer for a text put together before it is shown,
// as 0x020D80C0 does. The window copies it on.
constexpr uint32_t kTextBuffer = 92, kTextBufferSize = 2400;

bool InMainRam(uint32_t at, uint32_t size) {
    return at >= 0x02000000u && at < 0x02400000u && size <= 0x02400000u - at;
}

// The scene being played, or 0.
uint32_t Scene() {
    const uint32_t field = dq9::FieldLoaded() ? dq9::FieldObject() : 0;
    const uint32_t queue = field ? bus_read_u32(field + kFieldTasks) : 0;
    if (!InMainRam(queue, 4)) return 0;
    uint32_t task = bus_read_u32(queue);
    for (int i = 0; i < 64 && InMainRam(task, kSceneId + 2); ++i) {
        if (bus_read_u8(task) == kSceneTask) return bus_read_u16(task + kSceneId);
        task = bus_read_u32(task + kTaskNext);
    }
    return 0;
}

}  // namespace

// Before `mov r0, r4` at 0x0215E31C, a scene's message about to be shown (r1 =
// its text, r4 = the message manager, r6 = its record: the number, the text).
NDS_TITLE_HOOK void Dq9SceneMessage(uint32_t* r1, uint32_t* r4, uint32_t* r6) {
    if (bus_read_u32(*r6) != kMessage || Scene() != kScene) return;
    const uint32_t buffer = bus_read_u32(*r4 + kTextBuffer);
    if (!InMainRam(buffer, kTextBufferSize)) return;

    std::string text;
    for (uint32_t at = *r1; text.size() < kTextBufferSize; ++at) {
        const uint8_t c = bus_read_u8(at);
        if (!c) break;
        text += static_cast<char>(c);
    }
    // "//Stella// ", in the game's language: each page starts with it.
    const size_t name = text.find("// ", 2);
    if (text.compare(0, 2, "//") != 0 || name == std::string::npos) return;
    const std::string speaker = text.substr(0, name + 3);

    const uint32_t language = dq9::TextLanguage();
    for (const char* page : {dq9::Tr("train_lesson", "steer", language),
                             dq9::Tr("train_lesson", "land", language),
                             dq9::Tr("train_lesson", "inside", language)})
        text += "<PAGE>" + speaker + page;
    if (text.size() >= kTextBufferSize) return;

    for (uint32_t i = 0; i <= text.size(); ++i)
        bus_write_u8(buffer + i, static_cast<uint8_t>(text.c_str()[i]));
    *r1 = buffer;
    std::fprintf(stderr, "[train] Stella explains the controls\n");
}
