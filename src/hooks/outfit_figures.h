// outfit_figures.h — see outfit_figures.cpp.
#pragma once

#include <cstdint>

namespace outfit {

// Reloads the party's models when the settings they are built from change.
// `field` is 0x0218CBD4's.
void ApplySettings(uint32_t field);

// The looks of a party member (its character record) changed: all its parts are
// loaded again at the field's next check (0x0218F758), which compares only
// their items' ids, not the colours, the size or the gender.
void LooksChanged(uint32_t character);

}  // namespace outfit
