// The camp menu's Quick Save in two questions, as the church's: whether to
// save, then, either way, whether to quit. Quitting without having saved is
// asked once more. The original game asks once, saves and always goes back to
// the title. See config/hooks/dq9_arm9_ov002.toml for the guest code.
//
// Every question is the game's own message (text 4700) and its own Yes/No,
// with the text replaced. No and B answer the same: to the first question they
// lead on to the second, to the others they go back to the Misc. list, through
// the game's own code for closing a question.
//
// Which question is up is kept in guest memory, so a savestate has it too.
#include <cstdint>

#include "lang.h"
#include "options_model.h"
#include "title_hooks.h"

bool Dq9FileLoadsPending();         // close_guard.cpp
void Dq9QuickSaveBadge(bool show);  // close_guard.cpp

namespace {

// The camp menu object.
constexpr uint32_t kState = 0x1BB8u;      // u32
constexpr uint32_t kNextState = 0x1BBCu;  // u32: the state after a message
constexpr uint32_t kSubState = 0x1BC0u;   // u32
constexpr uint32_t kChoice = 0x1C12u;     // s16: 0 yes, 1 no
constexpr uint32_t kText = 0x1C28u;       // s16
constexpr uint32_t kSecondText = 0x1C2Au; // s16, -1 for none
constexpr uint32_t kAsks = 0x1C2Eu;       // u8: the message is a yes/no question
constexpr uint32_t kSaved = 0x1CC2u;      // u8: a message leads on to the fade out

constexpr uint32_t kStateQuickSave = 36u;
constexpr uint32_t kStateMessage = 38u;
constexpr uint32_t kSubFadeOut = 3u;
constexpr uint16_t kQuestionText = 4700u;

// The game context: the main loop's mode, and bit 0 of the word set when the
// Game Card cannot be read (the main loop then shows its error).
constexpr uint32_t kMainMode = 0x020F33D8u + 4u;
constexpr uint32_t kCardError = 0x020F33D8u + 23756u;

// Free guest memory: the end of overlay slot 0 (0x021536E0 .. 0x021842A0),
// past camp_options.cpp's and game_chat.cpp's.
constexpr uint32_t kTextBuffer = 0x02184010u;
constexpr uint32_t kTextBufferSize = 0xF0u;
constexpr uint32_t kQuestion = 0x02184100u;  // u8: a Question
constexpr uint32_t kRefused = 0x02184101u;   // u8: the save was answered no

enum Question : uint8_t { kSave, kSavedQuit, kQuit, kUnsaved };

void Ask(uint32_t camp, Question question) {
    bus_write_u8(kQuestion, question);
    bus_write_u16(camp + kText, kQuestionText);
    bus_write_u16(camp + kSecondText, 0xFFFFu);
    bus_write_u8(camp + kAsks, 1u);
    bus_write_u32(camp + kState, kStateMessage);
    bus_write_u32(camp + kNextState, kStateQuickSave);
    bus_write_u32(camp + kSubState, 0u);
}

}  // namespace

// 0x02169F3C: Quick Save chosen, about to ask its first question.
NDS_TITLE_HOOK void Dq9QuickSaveStart() {
    bus_write_u8(kQuestion, kSave);
    bus_write_u8(kRefused, 0u);
}

// 0x021615F8: r0 = the text of the message being shown, r10 = the camp menu.
NDS_TITLE_HOOK void Dq9QuickSaveText(uint32_t* r0, uint32_t* r10) {
    if (bus_read_u32(*r10 + kNextState) != kStateQuickSave ||
        bus_read_u16(*r10 + kText) != kQuestionText)
        return;
    static const char* const kKeys[] = {"save", "saved_quit", "quit", "unsaved"};
    const uint8_t question = bus_read_u8(kQuestion);
    if (question > kUnsaved) return;
    dq9::options::WriteString(
        kTextBuffer, kTextBufferSize,
        dq9::Tr("quick_save", kKeys[question], dq9::TextLanguage()));
    *r0 = kTextBuffer;
}

// 0x0216A7FC and 0x0216AA68: a question answered with No, or B; r5 = the camp
// menu. True for the first question: on as if answered yes, which comes back
// to Dq9QuickSaveAnswered (r3 is what that code expects). False closes it.
NDS_TITLE_HOOK bool Dq9QuickSaveNo(uint32_t* r3, uint32_t* r5) {
    if (bus_read_u32(*r5 + kNextState) != kStateQuickSave ||
        bus_read_u8(kQuestion) != kSave)
        return false;
    bus_write_u8(kRefused, 1u);
    bus_write_u16(*r5 + kChoice, 0u);
    *r3 = *r5 + 0x1C00u;
    return true;
}

// 0x02169FD4, sub-state 1: a question answered yes, or the first one with no;
// r8 = the camp menu. False goes on to save.
NDS_TITLE_HOOK bool Dq9QuickSaveAnswered(uint32_t* r8) {
    switch (bus_read_u8(kQuestion)) {
        case kSave:
            if (bus_read_u8(kRefused) == 0u) return false;
            Ask(*r8, kQuit);
            return true;
        case kQuit:
            Ask(*r8, kUnsaved);
            return true;
        default:
            // As before a save, no file may still be loading: here again next
            // frame until then.
            if (Dq9FileLoadsPending()) return true;
            bus_write_u8(kMainMode, 0u);  // as the game does once it has saved
            bus_write_u32(*r8 + kSubState, kSubFadeOut);
            return true;
    }
}

// 0x0216A028: "recording" is about to show.
NDS_TITLE_HOOK void Dq9QuickSaveRecording() { Dq9QuickSaveBadge(true); }

// 0x0216A04C and 0x0216A18C, which only jump over the quill.
NDS_TITLE_HOOK void Dq9QuickSaveNoQuill() {}

// 0x0216A25C, the end of sub-state 101: saved, r8 = the camp menu. Asks
// whether to quit in place of "returning to the title", and leaves the main
// loop's mode alone (true) until the answer. After a card error the game goes
// its own way.
NDS_TITLE_HOOK bool Dq9QuickSaveDone(uint32_t* r8) {
    Dq9QuickSaveBadge(false);
    if (bus_read_u32(kCardError) & 1u) return false;
    bus_write_u8(*r8 + kSaved, 0u);
    Ask(*r8, kSavedQuit);
    return true;
}
