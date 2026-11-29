// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <array>
#include <cstdint>

// Pad FX and Flex Beat settings kept with the project (parity phase 7b):
// K1-K3 of each of the MPC's sixteen Pad FX (their ranges and names in
// engine/pad_fx_info.cpp, whose initial values these match), and Flex Beat's
// mode, mix and quantize. The MPC's sixteen left the pads in Found OS 0.9.2:
// their values stay in the file (PFXP) as they were, read and written back.
namespace melodee {

using PadFxParams = std::array<std::array<int16_t, 3>, 16>;
constexpr PadFxParams pad_fx_defaults {{
    {1, 100, 0}, {120, 60, 20}, {50, 70, 60}, {50, 3, 70}, {2, 0, 0}, {50, 3, 70}, {50, 3, 70}, {50, 3, 70},
    {180, 0, 0}, {8, 40, 0}, {0, 0, 0}, {40, 20, 60}, {4, 0, 0}, {2, 4, 0}, {6, 45, 0}, {20, 60, 70},
}};

// Found OS 0.9.2 (Worn PK, 2026-11-29): Pad FX's two banks of twelve, TIME and TONE, each punch-in with its own
// K1-K3 (engine/pad_fx_info.cpp names them and gives their ranges). The project keeps every one's settings, in this
// order: TIME's pads 1-12, then TONE's. `pad_fx_kinds` is each one's PunchKind (engine/punch.h, which checks them);
// `pad_fx_starts` where each knob starts (engine/pad_fx_info.cpp checks them against its own table).
constexpr unsigned pad_fx_count = 24, pad_fx_bank_pads = 12, pad_fx_knobs = 3;
using PadFxSettings = std::array<std::array<int16_t, pad_fx_knobs>, pad_fx_count>;
// Found OS 0.9.3 (Worn PK, 2026-11-29): Reverb in Vinyl's place, Cassette on TONE's pad 8 with WOBBLE on K2.
constexpr uint8_t pad_fx_kinds[pad_fx_count] {
    0, 1, 2, 4, 44, 45, 5, 47, 48, 49, 50, 51,     // TIME: Loop 1/4 ... Echo
    16, 17, 8, 10, 20, 56, 52, 53, 54, 55, 58, 57, // TONE: Sweep down ... Cassette, Chorus, Phaser, Reverb, Delay
};
constexpr PadFxSettings pad_fx_starts {{
    {0, 0, 100}, {0, 0, 100}, {0, 0, 100}, {1, 100, 100}, {0, 0, 100}, {0, 0, 100},
    {2, 0, 100}, {2, 0, 100}, {2, 0, 0}, {12, 2, 100}, {12, 2, 100}, {1, 55, 100},
    {1, 0, 100}, {1, 0, 100}, {46, 0, 100}, {65, 0, 100}, {12, 0, 100}, {8, 40, 100},
    {1, 0, 75}, {0, 67, 100}, {120, 60, 100}, {1, 70, 100}, {20, 1, 60}, {5, 0, 100},
}};
// Kinds whose knobs grew since a file's settings were written (PFX2 version 1, a kept punch's settings flag 1: Found OS
// 0.9.2): Cassette had no K2, so its WOBBLE opens at its start value.
constexpr uint8_t pad_fx_cassette = 53;
// Where a kind sits among the 24, -1 for none: what a kept punch must be to play (an older project's kept punch of a
// kind no longer on the banks stays in its pattern, unplayed).
constexpr int pad_fx_slot(unsigned kind) {
    for (unsigned n = 0; n < pad_fx_count; ++n) if (pad_fx_kinds[n] == kind) return int(n);
    return -1;
}

struct FlexSettings {
    uint8_t mode = 0;       // K1: 0 One Shot, 1 Loop
    uint8_t mix = 100;      // K3: 0..100
    bool quantize = true;   // B3: effects start on the next sixteenth
};

} // namespace melodee
