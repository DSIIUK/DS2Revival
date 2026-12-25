// Uncompressed BGRA8 DDS support for the game's image reader.
#pragma once
#include "../common/patch.h"

namespace linear_dds {

// Install once, before mounting mods. Use the compressed cache format on failure.
bool Install(ds2::Exe exe);

}  // namespace linear_dds
