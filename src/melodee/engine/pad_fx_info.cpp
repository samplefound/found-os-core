// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/engine/pad_fx_info.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace melodee {
namespace {
const char* const speeds[] {"2 bars", "1 bar", "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64"};
const char* const divisions[] {"1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64"};
const char* const delay_times[] {"1/1", "1/2", "1/4D", "1/4", "1/4T", "1/8D", "1/8", "1/8T", "1/16D", "1/16", "1/16T",
                                 "1/32D", "1/32", "1/32T", "1/64D", "1/64", "1/64T"};
const char* const half_speeds[] {"x1.5", "x2", "x4"};
const char* const colors[] {"Cassette", "Flutter", "Tube Amp", "Vinyl", "Saturation", "Radio"};
const char* const delay_ranges[] {"Normal", "X-Feedback", "Ping-Pong"};
constexpr ParamInfo P(const char* label, int min, int max, int initial, Format format = Format::Percent, const char* const* choices = nullptr) {
    return {label, int16_t(min), int16_t(max), int16_t(initial), format, choices};
}
constexpr ParamInfo none {nullptr, 0, 0, 0, Format::Number, nullptr};
using K = PunchKind;
const PadFxInfo mpc[16] {
    {K::HalfSpeed, "Half Speed", {P("SPEED", 0, 2, 1, Format::Choice, half_speeds), P("MIX", 0, 100, 100), none}},
    {K::Chorus, "Chorus", {P("RATE", 40, 320, 120, Format::CentiHz), P("DEPTH", 0, 100, 60), P("FEEDBACK", 0, 100, 20)}},
    {K::Flanger, "Flanger", {P("RATE", 2, 1000, 50, Format::CentiHz), P("DEPTH", 0, 100, 70), P("FEEDBACK", 0, 100, 60)}},
    {K::Phaser, "Phaser", {P("FEEDBACK", 0, 100, 50), P("SPEED", 0, 10, 3, Format::Choice, speeds), P("RANGE", 0, 100, 70)}},
    {K::Comb, "Comb Filter", {P("SPEED", 0, 10, 2, Format::Choice, speeds), none, none}},
    {K::LpLfo, "LP Filter", {P("RESONANCE", 0, 100, 50), P("SPEED", 0, 10, 3, Format::Choice, speeds), P("RANGE", 0, 100, 70)}},
    {K::HpLfo, "HP Filter", {P("RESONANCE", 0, 100, 50), P("SPEED", 0, 10, 3, Format::Choice, speeds), P("RANGE", 0, 100, 70)}},
    {K::BpLfo, "BP Filter", {P("RESONANCE", 0, 100, 50), P("SPEED", 0, 10, 3, Format::Choice, speeds), P("RANGE", 0, 100, 70)}},
    {K::RingMod, "Ring Mod", {P("MAX FREQ", 40, 400, 180, Format::Hertz), none, none}},
    {K::LoFi, "LoFi", {P("BITCRUSH", 2, 24, 8, Format::Number), P("DECIMATOR", 0, 100, 40), none}},
    {K::Color, "Color", {P("MODE", 0, 5, 0, Format::Choice, colors), none, none}},
    {K::Granulator, "Granulator", {P("DENSITY", 1, 300, 40, Format::Number), P("FEEDBACK", 0, 100, 20), P("GRAIN LEN", 10, 200, 60, Format::Ms)}},
    {K::BeatRepeat, "Beat Repeat", {P("DIVISION", 0, 7, 4, Format::Choice, divisions), P("REVERSE", 0, 1, 0, Format::Switch), P("RESONANCE", 0, 100, 0)}},
    {K::RevStepper, "Rev Stepper", {P("DELAY TIME", 0, 7, 2, Format::Choice, divisions), P("REPEATS", 2, 8, 4, Format::Number), none}},
    {K::Delay, "Delay", {P("TIME", 0, 16, 6, Format::Choice, delay_times), P("FEEDBACK", 0, 100, 45), P("RANGE", 0, 2, 0, Format::Choice, delay_ranges)}},
    {K::Reverb, "Reverb", {P("PRE-DELAY", 0, 250, 20, Format::Ms), P("DECAY", 0, 100, 60), P("DIFFUSION", 0, 100, 70)}},
};
const PadFxInfo plain {K::Loop4, "", {none, none, none}};

// Found OS 0.9.2: the 24, as the Pad FX mockup's knobs.json lists them (mockups/pad-fx/make/knobs.json, Worn PK's picks
// of 2026-11-29). A Choice text's unit follows a '|'.
constexpr const char* const sizes[] {"1/16", "1/32", "1/64"};
constexpr const char* const letters[] {"A", "B", "C", "D"};
constexpr const char* const lengths[] {"1/8|bar", "1/4|bar", "1/2|bar"};
constexpr const char* const turns[] {"1/4", "1/8", "1/16", "1/32", "1/64"};
constexpr const char* const bars3[] {"1|beat", "1|bar", "2|bars"};
constexpr const char* const semis[] {"1|st", "2|st", "3|st", "4|st", "5|st", "6|st", "7|st", "8|st", "9|st", "10|st", "11|st", "12|st"};
constexpr const char* const overs[] {"At once", "1|bar", "2|bars", "4|bars"};
constexpr const char* const echo_times[] {"1/8", "1/8D", "1/4"};
constexpr const char* const resos[] {"Soft", "Peaky", "Screaming"};
constexpr const char* const drives[] {"Soft", "Tube"};
constexpr const char* const grits[] {"Light", "Medium", "Heavy"};
constexpr const char* const warbles[] {"Tape", "Seasick", "Flutter"};
constexpr const char* const phaser_speeds[] {"2|bars", "1|bar", "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64"};
constexpr const char* const delay_times2[] {"1/1", "1/2", "1/4D", "1/4", "1/4T", "1/8D", "1/8", "1/8T", "1/16D", "1/16", "1/16T",
                                            "1/32D", "1/32", "1/32T", "1/64D", "1/64", "1/64T"};
constexpr const char* const characters[] {"Tape", "Dub", "Ping-pong", "Lo-fi"};
constexpr const char* const tones[] {"Dark", "Warm", "Bright"};
constexpr ParamInfo mix(int initial = 100) { return P("MIX", 0, 100, initial); }
constexpr ParamInfo pick(const char* label, const char* const* choices, int count, int initial) {
    return P(label, 0, count - 1, initial, Format::Choice, choices);
}
constexpr PadFxInfo found[pad_fx_count] {
    // TIME: repeats; rhythm and place; speed and pitch, and Echo
    {K::Loop4, "Loop 1/4", {none, none, mix()}},
    {K::Loop8, "Loop 1/8", {none, none, mix()}},
    {K::Loop16, "Loop 1/16", {none, none, mix()}},
    {K::Stutter, "Stutter", {pick("SIZE", sizes, 3, 1), P("GAP", 0, 100, 100), mix()}},
    {K::TranceGate, "Trance Gate", {pick("PATTERN", letters, 4, 0), none, mix()}},
    {K::Shuffle, "Shuffle", {pick("ORDER", letters, 4, 0), none, mix()}},
    {K::Reverse, "Reverse", {pick("LENGTH", lengths, 3, 2), none, mix()}},
    {K::Spin, "Spin", {pick("TURN", turns, 5, 2), none, mix()}},
    {K::TapeStop, "Tape stop", {pick("LENGTH", bars3, 3, 2), none, none}},
    {K::PitchDown, "Pitch down", {P("HOW FAR", 1, 12, 12, Format::Choice, semis), pick("OVER", overs, 4, 2), mix()}},
    {K::PitchUp, "Pitch up", {P("HOW FAR", 1, 12, 12, Format::Choice, semis), pick("OVER", overs, 4, 2), mix()}},
    {K::PadEcho, "Echo", {pick("TIME", echo_times, 3, 1), P("REPEATS", 0, 90, 55), P("SEND", 0, 100, 100)}},
    // TONE: filters; dirt; movement, and Delay
    {K::SweepDown, "Sweep down", {pick("SWEEP", bars3, 3, 1), pick("RESO", resos, 3, 0), mix()}},
    {K::SweepUp, "Sweep up", {pick("SWEEP", bars3, 3, 1), pick("RESO", resos, 3, 0), mix()}},
    {K::Low, "Low", {P("CUTOFF", 0, 100, 46, Format::Hertz), pick("RESO", resos, 3, 0), mix()}},
    {K::Phone, "Phone", {P("BAND", 0, 100, 65, Format::Hertz), none, mix()}},
    {K::Drive, "Drive", {P("DRIVE", 0, 24, 12, Format::Decibels), pick("TYPE", drives, 2, 0), mix()}},
    {K::PadLoFi, "LoFi", {P("BITS", 2, 24, 8, Format::Number), P("RATE", 0, 100, 40, Format::Hertz), mix()}},
    {K::Bitcrush, "Bitcrush", {pick("GRIT", grits, 3, 1), none, mix(75)}},
    {K::Cassette, "Cassette", {pick("WARBLE", warbles, 3, 0), P("WOBBLE", 0, 100, 67), P("WEAR", 0, 100, 100)}},
    {K::PadChorus, "Chorus", {P("SPEED", 40, 320, 120, Format::CentiHz), P("WIDTH", 0, 100, 60), mix()}},
    {K::PadPhaser, "Phaser", {pick("SPEED", phaser_speeds, 11, 1), P("WIDTH", 0, 100, 70), mix()}},
    {K::PadReverb, "Reverb", {P("DECAY", 5, 60, 20, Format::Seconds), pick("TONE", tones, 3, 1), P("SEND", 0, 100, 60)}},
    {K::PadDelay, "Delay", {pick("TIME", delay_times2, 17, 5), pick("CHARACTER", characters, 4, 0), P("SEND", 0, 100, 100)}},
};
// Found OS 0.9.3: Vinyl left TONE (Worn PK, 2026-11-29: "Vinyl sounds too digital"). Its knobs stay its own, so it
// plays as it did wherever it still plays (a song's punch written before), at 0.9.2's start values.
constexpr PadFxInfo vinyl {K::Vinyl, "Vinyl", {P("CRACKLE", 0, 100, 100), P("TOP", 0, 100, 51, Format::Hertz), mix()}};
// One table: the model's kinds and start values (model/pad_fx.h) are these.
constexpr bool found_matches_model() {
    for (unsigned n = 0; n < pad_fx_count; ++n) {
        if (unsigned(found[n].kind) != pad_fx_kinds[n]) return false;
        for (unsigned q = 0; q < punch_params; ++q)
            if ((found[n].params[q].label ? found[n].params[q].initial : 0) != pad_fx_starts[n][q]) return false;
    }
    return true;
}
static_assert(found_matches_model(), "model/pad_fx.h's kinds and start values are pad_fx_info.cpp's");
const char* const bank_names[punch_banks] {"TIME", "TONE"};

const FlexInfo flex[flex_pads] {
    {"Empty", K::Loop4, 0},
    {"Tape Stop", K::Stop, 1}, {"Backspin", K::Backspin, 1}, {"Half Speed", K::Half, 2}, {"Reverse", K::Reverse, 2},
    {"Scratch", K::Scratch, 2}, {"Stutter", K::Stutter, 2}, {"Repeat 1/4", K::Loop4, 0}, {"Repeat 1/8", K::Loop8, 1},
    {"Repeat 1/16", K::Loop16, 2}, {"Gate 1/16", K::Gate, 2}, {"Trance Gate", K::TranceGate, 2}, {"Shuffle", K::Shuffle, 2},
    {"Pitch Down", K::Downer, 1}, {"Pitch Up", K::Upper, 2}, {"Pump", K::Pump, 0},
};
} // namespace

const double pad_fx_speeds[11] {2, 1, 0.5, 0.25, 1.0 / 6, 0.125, 1.0 / 12, 1.0 / 16, 1.0 / 24, 1.0 / 32, 1.0 / 64};
const double pad_fx_divisions[8] {0.25, 1.0 / 6, 0.125, 1.0 / 12, 1.0 / 16, 1.0 / 24, 1.0 / 32, 1.0 / 64};
const double pad_fx_delay_times[17] {1, 0.5, 0.375, 0.25, 1.0 / 6, 0.1875, 0.125, 1.0 / 12, 0.09375, 0.0625, 1.0 / 24,
                                     0.046875, 0.03125, 1.0 / 48, 0.0234375, 0.015625, 1.0 / 96};

const PadFxInfo& mpc_pad_fx(unsigned pad) { return mpc[pad % 16]; }
const PadFxInfo& pad_fx_of(PunchKind kind) {
    if (int n = pad_fx_slot(unsigned(kind)); n >= 0) return found[n];
    if (kind == K::Vinyl) return vinyl;
    return punch_is_mpc(kind) ? mpc[unsigned(kind) - punch_mpc_first] : plain;
}
const PadFxInfo& pad_fx_at(unsigned slot) { return found[slot % pad_fx_count]; }
const char* punch_bank_name(unsigned bank) { return bank_names[bank % punch_banks]; }

int punch_on_pad(unsigned bank, unsigned pad) {
    pad %= 16;
    if (pad >= pad_fx_bank_pads) return -1; // the top row, dark
    return int(found[(bank % punch_banks) * pad_fx_bank_pads + pad].kind);
}

float pad_fx_hertz(PunchKind kind, unsigned knob, int value) {
    const float u = float(std::clamp(value, 0, 100)) / 100;
    if (kind == K::Low && knob == 0) return 100 * std::pow(20.0f, u);          // 100 Hz .. 2 kHz
    if (kind == K::Phone && knob == 0) return 500 * std::pow(6.0f, u);         // 500 Hz .. 3 kHz
    if (kind == K::Vinyl && knob == 1) return 1500 * std::pow(16.0f / 3, u);   // 1.5 .. 8 kHz
    return 0;
}

Shown pad_fx_show(PunchKind kind, unsigned knob, int value) {
    const auto& pi = pad_fx_of(kind).params[knob % punch_params];
    if (!pi.label) return {"", ""};
    const int v = std::clamp<int>(value, pi.min, pi.max);
    char text[32];
    auto one = [&](double x) { // a tenth at most, none when whole: "1.6", "2", "44.1"
        std::snprintf(text, sizeof text, "%.1f", x);
        std::string out = text;
        if (out.size() > 2 && out.compare(out.size() - 2, 2, ".0") == 0) out.erase(out.size() - 2);
        return out;
    };
    if (pi.format == Format::Choice && pi.choices) {
        std::string t = pi.choices[v - pi.min];
        auto bar = t.find('|');
        return bar == std::string::npos ? Shown {t, ""} : Shown {t.substr(0, bar), t.substr(bar + 1)};
    }
    if (kind == K::PadLoFi && knob == 1) { // the rate each sample is held at: punch_mpc.cpp's every 1-40 frames
        const unsigned every = 1 + unsigned(v / 100.0f * 39);
        return {one(44.1 / every), "kHz"};
    }
    if (pi.format == Format::Hertz) { // a log scale, two figures: "400" Hz, "1.6" kHz
        const double hz = pad_fx_hertz(kind, knob, v);
        if (hz < 999.5) {
            const double step = hz < 99.5 ? 1 : 10;
            std::snprintf(text, sizeof text, "%.0f", std::round(hz / step) * step);
            return {text, "Hz"};
        }
        return {one(std::round(hz / 100) / 10), "kHz"};
    }
    if (kind == K::Vinyl && knob == 0 && v == 0) return {"None", ""};
    if (pi.format == Format::CentiHz) return {one(v / 100.0), "Hz"};
    if (pi.format == Format::Seconds) return {one(v / 10.0), "s"}; // Reverb's DECAY: "2" s, "0.5" s
    return show(pi, v);
}

std::array<int16_t, punch_params> pad_fx_clamped(PunchKind kind, const std::array<int16_t, punch_params>& values) {
    const auto& info = pad_fx_of(kind);
    std::array<int16_t, punch_params> out {};
    for (unsigned q = 0; q < punch_params; ++q)
        if (info.params[q].label) out[q] = int16_t(std::clamp<int>(values[q], info.params[q].min, info.params[q].max));
    return out;
}

const FlexInfo& flex_beat(unsigned pad) { return flex[pad % flex_pads]; }

} // namespace melodee
