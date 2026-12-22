// detailed_characters.h — the party with the equipment screen's models, in the
// field and in battle (detailed_characters.cpp), for outfit_figures.cpp, whose
// hooks load and draw the characters.
#pragma once

#include <cstdint>

namespace detailed {

// Title RAM (mapped by whoever comes first, always all of it): the monsters'
// files (detailed_models.cpp) end where the party's models start.
constexpr uint32_t kPartyArea = 0x0838C000u;
constexpr uint32_t kPartyAreaEnd = 0x083D8000u;

// How much farther than a field character's its joints are.
extern const double kReach;

// Quality of life > Detailed models is on (detailed_models.cpp).
bool SettingOn();

// Whether an address is in the area; a model file there is used where it is.
bool InArea(uint32_t addr);

// Whether an object (a character's part) is drawn with one of these models.
bool IsDetailed(uint32_t object);

// A character's parts are about to be compared with what is worn: the torso and
// the legs, which have the hands and feet in them, are loaded again for those.
void MarkHandsAndFeet(int id);

// A part's file is loaded (*data, *size) and about to become its model: this
// one's instead.
void SwapPart(int id, uint32_t part, uint32_t* data, uint32_t* size);

}  // namespace detailed
