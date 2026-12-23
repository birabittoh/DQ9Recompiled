// outfit_figures.h — see outfit_figures.cpp.
#pragma once

#include <cstdint>

namespace outfit {

// Reloads the party's models when the settings they are built from change.
// `field` is 0x0218CBD4's.
void ApplySettings(uint32_t field);

}  // namespace outfit
