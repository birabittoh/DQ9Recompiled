// Shift JIS, the Japanese release's text (ja_font.cpp), as Unicode: for the
// runner's own overlays, which take UTF-8.
#pragma once

#include <cstdint>
#include <string>

#include "dq9_text.h"
#include "sjis.generated.h"

namespace dq9 {

inline bool IsSjisLead(uint8_t c) {
    return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC);
}

// The code point of a two-byte character, 0 for none.
inline uint32_t SjisToUnicode(uint8_t lead, uint8_t trail) {
    if (!IsSjisLead(lead) || trail < 0x40 || trail > 0xFC) return 0;
    return kSjisToUnicode[lead < 0xA0 ? lead - 0x81 : lead - 0xC1][trail - 0x40];
}

// `text` as UTF-8, its game tags and unknown bytes as DecodeText's.
inline std::string SjisToUtf8(const uint8_t* bytes, size_t size) {
    std::string out;
    size_t from = 0, i = 0;
    while (i < size && bytes[i]) {
        const uint32_t cp = i + 1 < size ? SjisToUnicode(bytes[i], bytes[i + 1]) : 0;
        if (!cp) {
            ++i;
            continue;
        }
        out += DecodeText(bytes + from, i - from);
        out += CodePointToUtf8(cp);
        from = i += 2;
    }
    return out + DecodeText(bytes + from, i - from);
}

inline std::string SjisToUtf8(const std::string& text) {
    return SjisToUtf8(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

}  // namespace dq9
