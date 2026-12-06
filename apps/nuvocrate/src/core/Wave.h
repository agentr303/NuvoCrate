#pragma once

#include <array>
#include <cstdint>

namespace nuvocrate
{
// A sample's waveform: the peak (0..255, sqrt scale) and the colour (where the sound sits, 1 low .. 255 high; 0 = no
// reading) per 1/256 of it. See nuvo::analysis::makeOverview and makeTone.
struct Wave
{
    std::array<std::uint8_t, 256> overview {}, tone {};
};
} // namespace nuvocrate
