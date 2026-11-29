// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/engine/engine_info.h"
#include "melodee/engine/punch.h"
#include <array>

// Parity phase 7b: what the user interface knows about the MPC's Pad FX
// (its sixteen, in pad order, with their K1-K3 as Akai's guide lists them)
// and Flex Beat's pads (pad 1 Empty, then fifteen time effects).
namespace melodee {

struct PadFxInfo {
    PunchKind kind;
    const char* name;
    std::array<ParamInfo, punch_params> params; // label nullptr: none there
};
const PadFxInfo& mpc_pad_fx(unsigned pad);          // pads 0..15
// A kind's K1-K3: Pad FX's 24 their own (Found OS 0.9.2), the MPC's sixteen as Akai's guide lists them; others none.
const PadFxInfo& pad_fx_of(PunchKind kind);
// Found OS 0.9.2 (Worn PK, 2026-11-29): Pad FX's two banks, TIME and TONE (Project::pad_fx_bank), twelve punch-ins
// each on pads 1-12 by job, the top row (13-16) dark. Which punch a pad plays, -1 none; and the 24 in the project's
// order (model/pad_fx.h): TIME's pads 1-12, then TONE's.
constexpr unsigned punch_banks = 2;
const char* punch_bank_name(unsigned bank); // "TIME", "TONE"
int punch_on_pad(unsigned bank, unsigned pad);
const PadFxInfo& pad_fx_at(unsigned slot);   // slot 0..23
// A knob's value as its card shows it (its number or choice and its unit): Choice texts carry their unit after a
// '|' ("2|bars"); a few are shown their own way (a filter's cutoff on a log scale, LoFi's RATE as the rate held).
Shown pad_fx_show(PunchKind kind, unsigned knob, int value);
// K1-K3 held to their ranges (a value from a file).
std::array<int16_t, punch_params> pad_fx_clamped(PunchKind kind, const std::array<int16_t, punch_params>& values);
// The log scales of Low's CUTOFF, Phone's BAND and Vinyl's TOP: 0..100 to Hz.
float pad_fx_hertz(PunchKind kind, unsigned knob, int value);
// The sync speeds of Phaser, Comb and the filters' LFO, in bars; Beat Repeat's and Rev Stepper's divisions; Delay's times.
extern const double pad_fx_speeds[11];
extern const double pad_fx_divisions[8];
extern const double pad_fx_delay_times[17];

struct FlexInfo { const char* name; PunchKind kind; uint8_t grid; }; // grid: 0 1/4 .. 3 1/32 of a bar
constexpr unsigned flex_pads = 16;
const FlexInfo& flex_beat(unsigned pad); // pad 0 is Empty (its kind unused)

} // namespace melodee
