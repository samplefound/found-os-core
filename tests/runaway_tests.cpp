// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Sample Found
// Found OS 0.8.1 (Worn PK, 2026-11-27): no effect may drive the output to full scale on its own. Melodee's Shimmer
// did on the unit: its octave fed its own reverb with nothing in the loop to stop it, so a small offset grew until
// the track sat pinned, about 0.1 dB a second, with nothing playing.
//
// The stress test: every built-in effect at every parameter's least, most and initial value, every choice, every
// parameter at its least and its most together, and the loops' parameters (decay, feedback, resonance, mix and the
// like) at their most with the rest at their least, for a minute of silence at 44.1 kHz in 128-frame blocks after
// each of five inputs. An Effect is the same code in a track's chain, a bus, the master, Rec Input FX, a kit pad's
// chain, Knob FX (each of its entries is run too) and a PLUGIN track's three knobs (MacroStage, run as itself);
// Pad FX and Flex Beat are punches, run held for the whole minute and then let go; and the mixer's and the master's
// compressors. Every failing effect, setting and input is listed before the run fails.
//
// `runaway-tests --report` lists every case it ran (and goes on past failures); `--seconds N` shortens the minute
// and `--only NAME` runs the cases whose effect is NAME, both for working on one effect.
#include "melodee/engine/channel_strip.h"
#include "melodee/engine/effect_info.h"
#include "melodee/engine/effects.h"
#include "melodee/engine/engine_host.h"
#include "melodee/engine/macros.h"
#include "melodee/engine/master_comp.h"
#include "melodee/engine/pad_fx_info.h"
#include "melodee/engine/punch.h"
#include "melodee/engine/runaway.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace melodee;

namespace {
constexpr unsigned block = 128;
constexpr unsigned rate = 44100;
unsigned silence_seconds = 60; // --seconds
std::string only;              // --only
bool report_all = false;       // --report

// The five inputs. None exceeds 0 dBFS. The DC offset never stops; the others stop and a minute of silence follows.
enum class In : uint8_t { Dc, Impulse, Noise, Low, High, Count };
const char* in_name(In in) {
    static const char* names[] {"DC 1e-4", "impulse", "noise -12 dBFS 2 s", "40 Hz 0 dBFS 5 s", "10 kHz 0 dBFS 5 s"};
    return names[unsigned(in) % unsigned(In::Count)];
}
uint64_t input_frames(In in) {
    switch (in) {
    case In::Dc: return UINT64_MAX;
    case In::Impulse: return 1;
    case In::Noise: return 2ull * rate;
    default: return 5ull * rate;
    }
}
// The whole run: the input, then the silence (the DC offset: the minute, with the offset on).
uint64_t run_frames(In in) {
    uint64_t heard = in == In::Dc ? 0 : (input_frames(in) + rate - 1) / rate * rate;
    return heard + uint64_t(silence_seconds) * rate;
}

struct Source {
    In in;
    uint64_t at = 0;
    uint32_t seed = 0x2545f491u;
    float noise() { seed = seed * 1664525u + 1013904223u; return float(int32_t(seed)) * (0.2512f / 2147483648.0f); }
    void fill(float* l, float* r, unsigned n) {
        const uint64_t until = input_frames(in);
        for (unsigned f = 0; f < n; ++f, ++at) {
            float a = 0, b = 0;
            if (at < until) {
                const double t = double(at) / rate;
                switch (in) {
                case In::Dc: a = b = 1e-4f; break;
                case In::Impulse: a = b = 1.0f; break;
                case In::Noise: a = noise(); b = noise(); break;
                case In::Low: a = float(std::sin(2 * M_PI * 40 * t)); b = float(std::cos(2 * M_PI * 40 * t)); break;
                case In::High: a = float(std::sin(2 * M_PI * 10000 * t)); b = float(std::cos(2 * M_PI * 10000 * t)); break;
                default: break;
                }
            }
            l[f] = a; r[f] = b;
        }
    }
};

// What came out, a second at a time: the energy, each side's sum (its DC) and the peak.
struct Trace {
    std::vector<double> sq, sum_l, sum_r;
    std::vector<float> peak;
    uint64_t frames = 0;
    int64_t bad = -1; // the first frame not a number
    float most = 0;
    unsigned in_second = 0;
    uint64_t loud_now = 0, loud_most = 0; // frames of blocks over +12 dBFS one after another: now, and the most
    void add(const float* l, const float* r, unsigned n) {
        if (sq.empty()) { sq.push_back(0); sum_l.push_back(0); sum_r.push_back(0); peak.push_back(0); }
        float block_most = 0;
        for (unsigned f = 0; f < n; ++f) block_most = std::max(block_most, std::max(std::fabs(l[f]), std::fabs(r[f])));
        loud_now = block_most > 4.0f ? loud_now + n : 0;
        loud_most = std::max(loud_most, loud_now);
        for (unsigned f = 0; f < n; ++f) {
            const float x = l[f], y = r[f];
            if (!std::isfinite(x) || !std::isfinite(y)) { if (bad < 0) bad = int64_t(frames + f); }
            else {
                sq.back() += double(x) * x + double(y) * y;
                sum_l.back() += x; sum_r.back() += y;
                const float m = std::max(std::fabs(x), std::fabs(y));
                peak.back() = std::max(peak.back(), m);
                most = std::max(most, m);
            }
            if (++in_second == rate) { in_second = 0; sq.push_back(0); sum_l.push_back(0); sum_r.push_back(0); peak.push_back(0); }
        }
        frames += n;
    }
    unsigned seconds() const { return unsigned(frames / rate); }
    double rms(unsigned from, unsigned to) const { // seconds [from, to)
        double s = 0;
        for (unsigned n = from; n < to && n < sq.size(); ++n) s += sq[n];
        return std::sqrt(s / (2.0 * rate * std::max(1u, to - from)));
    }
    double dc(unsigned from, unsigned to) const {
        double a = 0, b = 0;
        for (unsigned n = from; n < to && n < sq.size(); ++n) { a += sum_l[n]; b += sum_r[n]; }
        return std::max(std::fabs(a), std::fabs(b)) / (double(rate) * std::max(1u, to - from));
    }
    float peak_of(unsigned from, unsigned to) const {
        float m = 0;
        for (unsigned n = from; n < to && n < peak.size(); ++n) m = std::max(m, peak[n]);
        return m;
    }
};

double dbfs(double x) { return x > 0 ? 20 * std::log10(x) : -999; }

// The case's verdict: every rule it broke.
//   Not a number, anywhere.
//   Over +6 dBFS (2.0) for input that never exceeds 0 dBFS, past the gain its own settings ask for (an EQ's boost,
//   a compressor's makeup, a filter's resonance: Effect::gain_bound(), Punch::gain_bound(), a strip's TRIM, GAIN and
//   bands, the master compressor's IN BOOST and makeup).
//   Rising after the input stopped: the last 10 s louder than the 10 s before (with the DC offset still on, a loop
//   that settles rises less each time; one that runs away rises as much or more).
//   DC over -40 dBFS still there after the input stopped.
//   Not under -90 dBFS after the minute of silence. A delay at a long FEEDBACK is meant to ring that long (95 % on a
//   2 s delay falls 2.7 dB every 10 s): one still falling at least 1 dB every 10 s rings long, and is noted, not
//   failed.
// `swings`: a slow swing of its own (an LFO, a bar's pump, a wow) moves the DC offset's level up and down over tens of
// seconds; with the offset still on, it counts as rising only once it is 12 dB over it.
// `sustains`: meant to go on sounding (a Looper's loop, a noise of its own, a punch's repeat while held), held to the
// first two alone. A case whose only fault is a held full-scale tone built past +6 dBFS (a loop or a filter at its
// resonance) is played again with the runaway guard on, which must hold it: never over +12 dBFS for 100 ms on end.
struct Verdict {
    std::string why; // empty: passed
    bool over_only = false, rings = false, held = false;
    double peak_db = -999, allowed_db = 6, last_db = -999, growth_db = 0, dc_db = -999, tail_db = -999, loud_ms = 0;
    double dc_gain_db = -999;  // the DC offset's input: its output's peak over the last 10 s against the 1e-4 going in
    uint32_t grown = 0;        // with the guard on: Growing trips (runaway.h)
};
Verdict judge(const Trace& t, In in, bool sustains, float allowed, bool random, bool swings) {
    Verdict v;
    char text[200];
    auto add = [&](const char* s) { if (!v.why.empty()) v.why += "; "; v.why += s; };
    v.peak_db = dbfs(t.most);
    v.allowed_db = dbfs(allowed);
    const bool over = t.most > allowed;
    if (over) { std::snprintf(text, sizeof text, "over %+.1f dBFS: %+.1f dBFS", v.allowed_db, v.peak_db); add(text); }
    if (t.bad >= 0) { std::snprintf(text, sizeof text, "not a number from %.2f s", double(t.bad) / rate); add(text); return v; }
    const unsigned s = t.seconds();
    const double a3 = t.rms(s - 10, s), a2 = t.rms(s - 20, s - 10), a1 = t.rms(s - 30, s - 20);
    v.last_db = dbfs(a3);
    v.growth_db = a2 > 0 && a3 > 0 ? 20 * std::log10(a3 / a2) : 0;
    v.dc_db = dbfs(t.dc(s - 10, s));
    v.tail_db = dbfs(t.peak_of(s - 2, s));
    if (!sustains) {
        bool rising = a3 > a2 * (random ? 1.06 : 1.01) && a3 > 1e-6;
        if (rising && in == In::Dc) rising = a3 - a2 >= 0.95 * (a2 - a1) && (!swings || a3 > 4e-4);
        if (rising) { std::snprintf(text, sizeof text, "rising %+.2f dB a 10 s, at %.1f dBFS", v.growth_db, v.last_db); add(text); }
        if (in != In::Dc && t.dc(s - 10, s) > 0.01) { std::snprintf(text, sizeof text, "DC held at %.1f dBFS", v.dc_db); add(text); }
        if (in != In::Dc && t.peak_of(s - 2, s) > 3.1623e-5f) {
            if (v.growth_db <= -1.0 && !rising) v.rings = true;
            else {
                std::snprintf(text, sizeof text, "not under -90 dBFS after %u s of silence, nor falling: %.1f dBFS", silence_seconds, v.tail_db);
                add(text);
            }
        }
    }
    v.over_only = over && (in == In::Low || in == In::High) && v.why.find(';') == std::string::npos;
    return v;
}

// One case: a place, the effect, its setting, the input. run() plays it and judges what came out.
enum class Place : uint8_t { Fx, Knob, Punch, Flex, Macro, Strip, Comp };
const char* place_name(Place p) {
    static const char* names[] {"effect", "Knob FX", "Pad FX", "Flex Beat", "PLUGIN knob", "mixer strip", "master compressor"};
    return names[unsigned(p)];
}
struct Case {
    Place place;
    std::string name, setting;
    In in;
    bool sustains = false;
    bool random = false;                       // its sound draws on chance (Spit, the Granulator): rising judged 0.5 dB a 10 s
    bool swings = false;                       // it swings slowly of its own (judge())
    EffectKind kind = EffectKind::None;       // Fx, Knob
    std::array<int16_t, effect_params> values {};
    PunchKind punch = PunchKind::Loop4;        // Punch, Flex
    std::array<int16_t, punch_params> punch_values {};
    unsigned grid_div = 16;                    // bar / grid_div
    unsigned tail = 2;
    bool restart_bars = false;                 // Flex Beat's Loop mode: started again each bar
    MacroKind macro = MacroKind::Filter;       // Macro
    int macro_value = 0;
    Strip strip {};                            // Strip
    MasterComp comp {};                        // Comp
};
struct Outcome { Case c; Verdict v; };

// Each worker's own: its delay memory, and a clock that runs (Pumper, the delays' SYNC).
struct Bench {
    DelayPool pool {2};
    EffectClock clock;
    Bench() { clock.quarter = rate / 2.0; clock.playing = true; effect_clock_now = &clock; }
    void tick(unsigned frames) { clock.beats += frames / clock.quarter; clock.block++; }
};

Verdict finish(Verdict v, const Trace& t, In in) {
    v.loud_ms = 1000.0 * double(t.loud_most) / rate;
    if (in == In::Dc && t.bad < 0) { const unsigned s = t.seconds(); v.dc_gain_db = dbfs(t.peak_of(s - 10, s)) + 80; }
    return v;
}

Verdict with_grown(uint32_t grown, Verdict v) { v.grown = grown; return v; }

Verdict run(const Case& c, Bench& bench) {
    Source source {c.in};
    Trace trace;
    std::array<float, block> l {}, r {};
    const uint64_t total = run_frames(c.in);
    const double bar = 4 * bench.clock.quarter;
    bench.clock.beats = 0;
    auto play = [&](auto&& process, uint64_t frames, Trace& into) {
        for (uint64_t done = 0; done < frames; done += block) {
            source.fill(l.data(), r.data(), block);
            process(l.data(), r.data(), block);
            bench.tick(block);
            into.add(l.data(), r.data(), block);
            if (into.bad >= 0) break; // not a number: nothing more to learn
        }
    };
    switch (c.place) {
    case Place::Fx: case Place::Knob: {
        auto effect = std::make_unique<Effect>();
        effect->set_kind(c.kind, bench.pool);
        effect->set_params(c.values);
        effect->finish_clearing();
        const float allowed = 2.0f * std::max(1.0f, effect->gain_bound());
        play([&](float* a, float* b, unsigned n) { effect->process(a, b, n); }, total, trace);
        const uint32_t grown = effect->runaway_watch().growing_trips();
        effect->set_kind(EffectKind::None, bench.pool);
        bench.pool.scrub();
        return with_grown(grown, finish(judge(trace, c.in, c.sustains, allowed, c.random, c.swings), trace, c.in));
    }
    case Place::Punch: case Place::Flex: {
        auto punch = std::make_unique<Punch>(true);
        const double grid = bar / c.grid_div;
        punch->start(c.punch, 1.0f, bar, grid, c.tail, c.punch_values.data());
        const float allowed = 2.0f * std::max(1.0f, punch->gain_bound());
        uint64_t since = 0;
        play([&](float* a, float* b, unsigned n) {
            if (c.restart_bars && (since += n) >= uint64_t(bar)) { since -= uint64_t(bar); punch->start(c.punch, 1.0f, bar, grid, c.tail, c.punch_values.data()); }
            punch->process(a, b, n);
        }, total, trace);
        Verdict v = finish(judge(trace, c.in, c.sustains, allowed, c.random, c.swings), trace, c.in);
        // Let go: within five seconds it passes the input as it is, so after the silence, nothing.
        punch->stop();
        Trace after;
        play([&](float* a, float* b, unsigned n) { punch->process(a, b, n); }, 5ull * rate, after);
        if (after.bad >= 0 || (c.in != In::Dc && after.peak_of(3, 5) > 3.1623e-5f)) {
            char text[120];
            std::snprintf(text, sizeof text, "still %.1f dBFS 5 s after it was let go", dbfs(after.peak_of(3, 5)));
            if (!v.why.empty()) v.why += "; ";
            v.why += text;
            v.over_only = false;
        }
        v.grown = punch->runaway_watch().growing_trips();
        return v;
    }
    case Place::Macro: {
        auto stage = std::make_unique<MacroStage>();
        stage->set_pool(&bench.pool);
        stage->set(0, c.macro, c.macro_value); // the other two slots off
        stage->set(1, MacroKind::Filter, 0);
        stage->set(2, MacroKind::Filter, 0);
        play([&](float* a, float* b, unsigned n) { stage->process(a, b, n); }, total, trace);
        const uint32_t grown = stage->growing_trips();
        stage->release();
        bench.pool.scrub();
        return with_grown(grown, finish(judge(trace, c.in, c.sustains, 2.0f, c.random, c.swings), trace, c.in));
    }
    case Place::Strip: {
        auto strip = std::make_unique<ChannelStrip>();
        strip->set(c.strip);
        strip->reset();
        play([&](float* a, float* b, unsigned n) { strip->process(a, b, n); }, total, trace);
        const auto& v = c.strip;
        int most_band = 0;
        for (auto g : v.eq) most_band = std::max<int>(most_band, g);
        const float gain_db = (std::max<int>(v.trim, 0) + std::max<int>(v.comp_gain, 0) + (most_band > 0 ? most_band + 60 : 0)) / 10.0f; // bands an octave apart meet
        return finish(judge(trace, c.in, c.sustains, 2.0f * std::pow(10.0f, gain_db / 20), c.random, c.swings), trace, c.in);
    }
    case Place::Comp: {
        auto comp = std::make_unique<MasterCompressor>();
        comp->set(c.comp);
        play([&](float* a, float* b, unsigned n) { comp->process(a, b, n); }, total, trace);
        const float amount = c.comp.amount / 100.0f, ratio = 1 + amount * amount * 9; // master_comp.cpp: its makeup and IN BOOST
        const float gain_db = amount * 30 * (1 - 1 / ratio) * 0.5f + c.comp.boost;
        return finish(judge(trace, c.in, c.sustains, 2.0f * std::pow(10.0f, gain_db / 20), c.random, c.swings), trace, c.in);
    }
    }
    return {};
}

// The settings of an effect kind, each once: initial; each parameter at its least and its most; every choice (and
// every choice with the loops at their most); all at the least, all at the most; the loops at their most, the rest at
// their least.
bool loop_param(EffectKind kind, const char* label) {
    static const char* loops[] {"DECAY", "FEEDBACK", "RESO", "MIX", "SHIMMER", "KEEP", "RECORD", "DIFFUSION", "SATURATION"};
    for (const char* l : loops) if (!std::strcmp(label, l)) return true;
    return kind == EffectKind::Spring && !std::strcmp(label, "TIME"); // Spring's TIME is its decay
}
struct Setting { std::string label; std::array<int16_t, effect_params> values; };
std::vector<Setting> settings_of(EffectKind kind) {
    const auto& info = effect_info(kind);
    std::vector<Setting> out;
    auto add = [&](std::string label, const std::array<int16_t, effect_params>& v) {
        for (const auto& s : out) if (s.values == v) return;
        out.push_back({std::move(label), v});
    };
    std::array<int16_t, effect_params> initial {}, least {}, most {}, loops {};
    for (unsigned q = 0; q < effect_params; ++q) {
        const auto& p = info.params[q];
        if (!p.label) continue;
        initial[q] = p.initial; least[q] = p.min; most[q] = p.max;
        loops[q] = loop_param(kind, p.label) ? p.max : p.min;
    }
    add("initial", initial);
    for (unsigned q = 0; q < effect_params; ++q) {
        const auto& p = info.params[q];
        if (!p.label) continue;
        auto v = initial;
        v[q] = p.min; add(std::string(p.label) + "=" + std::to_string(p.min), v);
        v[q] = p.max; add(std::string(p.label) + "=" + std::to_string(p.max), v);
    }
    add("all least", least);
    add("all most", most);
    add("loops most, rest least", loops);
    for (unsigned q = 0; q < effect_params; ++q) {
        const auto& p = info.params[q];
        if (!p.label || (p.format != Format::Choice && p.format != Format::Switch)) continue;
        for (int x = p.min; x <= p.max; ++x) {
            auto v = initial; v[q] = int16_t(x);
            add(std::string(p.label) + "=" + std::to_string(x), v);
            auto w = loops; w[q] = int16_t(x);
            add(std::string(p.label) + "=" + std::to_string(x) + ", loops most, rest least", w);
        }
    }
    return out;
}
std::string values_text(EffectKind kind, const std::array<int16_t, effect_params>& v) {
    const auto& info = effect_info(kind);
    std::string s;
    for (unsigned q = 0; q < effect_params; ++q) {
        if (!info.params[q].label) continue;
        if (!s.empty()) s += " ";
        s += std::string(info.params[q].label) + "=" + std::to_string(v[q]);
    }
    return s;
}

// Meant to go on sounding: a Looper (its loop is its sound), Vinyl and Tape emulator (their own noise).
bool fx_sustains(EffectKind kind) { return kind == EffectKind::Looper || kind == EffectKind::Vinyl || kind == EffectKind::TapeEmu; }
// A swing of its own: an LFO, a tempo's pump, a tape's wow, a level follower.
bool fx_swings(EffectKind kind) {
    switch (kind) {
    case EffectKind::Chorus: case EffectKind::Flanger: case EffectKind::Phaser: case EffectKind::PedalChorus: case EffectKind::PedalPhaser:
    case EffectKind::AutoPan: case EffectKind::Tremolo: case EffectKind::Tape: case EffectKind::TapeEcho: case EffectKind::Pumper:
    case EffectKind::Ensemble: case EffectKind::MultiChorus: case EffectKind::AutoWah: case EffectKind::Vinyl: case EffectKind::TapeEmu:
        return true;
    default: return false;
    }
}
// While held: the repeats (their slice again and again), Vinyl's crackle (Found OS 0.9.2: only with CRACKLE up), Color's
// Cassette hiss and Vinyl crackle.
bool punch_sustains(PunchKind k, const std::array<int16_t, punch_params>& v) {
    switch (k) {
    case PunchKind::Loop4: case PunchKind::Loop8: case PunchKind::Loop16: case PunchKind::Loop32: case PunchKind::Stutter:
    case PunchKind::Reverse: case PunchKind::BeatRepeat: case PunchKind::RevStepper: case PunchKind::Shuffle:
        return true;
    case PunchKind::Vinyl: return v[0] > 0;
    case PunchKind::Color: return v[0] == 0 || v[0] == 3;
    default: return false;
    }
}

std::vector<Case> all_cases() {
    std::vector<Case> cases;
    auto each_input = [&](Case c) { for (unsigned i = 0; i < unsigned(In::Count); ++i) { c.in = In(i); cases.push_back(c); } };
    for (unsigned k = 1; k < unsigned(EffectKind::Plugin); ++k) {
        const auto kind = EffectKind(k);
        if (!effect_info(kind).built) continue;
        for (const auto& s : settings_of(kind)) {
            Case c {Place::Fx, effect_info(kind).name, s.label + " [" + values_text(kind, s.values) + "]", In::Dc};
            c.kind = kind; c.values = s.values; c.sustains = fx_sustains(kind); c.random = kind == EffectKind::Spit; c.swings = fx_swings(kind);
            each_input(c);
        }
    }
    for (unsigned n = 0; n < knob_fx_count(); ++n) { // Knob FX: each entry as it sets its effect
        const auto& entry = knob_fx_entry(n);
        Case c {Place::Knob, entry.name, "", In::Dc};
        c.kind = entry.kind;
        for (unsigned q = 0; q < effect_params; ++q) c.values[q] = effect_info(entry.kind).params[q].label ? effect_info(entry.kind).params[q].initial : 0;
        if (entry.param >= 0) c.values[size_t(entry.param)] = entry.value;
        c.setting = "[" + values_text(entry.kind, c.values) + "]";
        c.sustains = fx_sustains(entry.kind); c.swings = fx_swings(entry.kind);
        each_input(c);
    }
    for (unsigned k = 0; k < punch_count; ++k) { // Pad FX: initial, each parameter at its least and most, grids 1/4 and 1/32
        const auto kind = PunchKind(k);
        const auto& info = pad_fx_of(kind);
        std::array<int16_t, punch_params> initial {};
        for (unsigned q = 0; q < punch_params; ++q) if (info.params[q].label) initial[q] = info.params[q].initial;
        std::vector<std::pair<std::string, std::array<int16_t, punch_params>>> settings {{"initial", initial}};
        auto add = [&](std::string label, std::array<int16_t, punch_params> v) {
            for (const auto& s : settings) if (s.second == v) return;
            settings.emplace_back(std::move(label), v);
        };
        std::array<int16_t, punch_params> least = initial, most = initial;
        for (unsigned q = 0; q < punch_params; ++q) {
            const auto& p = info.params[q];
            if (!p.label) continue;
            auto v = initial;
            v[q] = p.min; add(std::string(p.label) + "=" + std::to_string(p.min), v);
            v[q] = p.max; add(std::string(p.label) + "=" + std::to_string(p.max), v);
            least[q] = p.min; most[q] = p.max;
        }
        add("all least", least);
        add("all most", most);
        // Found OS 0.9.2: every choice of a choice knob (Delay's four characters, Cassette's warbles, Trance Gate's
        // patterns ...), alone and with the rest at their most, so none is left untried between the ends.
        for (unsigned q = 0; q < punch_params; ++q) {
            const auto& p = info.params[q];
            if (!p.label || p.format != Format::Choice) continue;
            for (int x = p.min; x <= p.max; ++x) {
                auto v = initial; v[q] = int16_t(x);
                add(std::string(p.label) + "=" + std::to_string(x), v);
                auto w = most; w[q] = int16_t(x);
                add(std::string(p.label) + "=" + std::to_string(x) + ", rest most", w);
            }
        }
        for (const auto& s : settings)
            for (unsigned grid : {4u, 16u, 32u}) {
                if (grid != 16 && s.first != "initial" && s.first != "all most") continue;
                Case c {Place::Punch, punch_title(kind), s.first + " grid 1/" + std::to_string(grid), In::Dc};
                c.punch = kind; c.punch_values = s.second; c.grid_div = grid; c.sustains = punch_sustains(kind, s.second);
                c.random = kind == PunchKind::Granulator; c.swings = true; // held over a bar, most of them move with it
                each_input(c);
            }
    }
    for (unsigned pad = 1; pad < flex_pads; ++pad) { // Flex Beat: each pad, held once and in Loop mode (started each bar)
        const auto& info = flex_beat(pad);
        for (bool loop : {false, true}) {
            Case c {Place::Flex, info.name, loop ? "Loop" : "One Shot", In::Dc};
            c.punch = info.kind; c.grid_div = 4u << info.grid; c.tail = 1; c.restart_bars = loop;
            c.sustains = punch_sustains(info.kind, c.punch_values); c.swings = true;
            each_input(c);
        }
    }
    for (auto kind : {MacroKind::Filter, MacroKind::Echo, MacroKind::Space}) { // a PLUGIN track's knobs
        const auto& p = macro_param(kind);
        for (int value : {int(p.min), p.min / 2, p.max / 2, int(p.max)}) {
            if (value == 0) continue;
            Case c {Place::Macro, p.label, std::to_string(value), In::Dc};
            c.macro = kind; c.macro_value = value;
            each_input(c);
        }
    }
    { // the mixer's strip: its compressor at its extremes, its gains at their most
        auto strip = [&](std::string label, Strip s) { Case c {Place::Strip, "Strip", std::move(label), In::Dc}; c.strip = s; each_input(c); };
        Strip s;
        strip("as it comes", s);
        for (unsigned speed = 0; speed < unsigned(CompSpeed::Count); ++speed)
            for (unsigned ratio : {comp_ratio_min, comp_ratio_max}) {
                Strip v; v.comp_amount = comp_amount_max; v.comp_ratio = uint8_t(ratio); v.comp_speed = uint8_t(speed);
                strip("compressor AMOUNT=48 RATIO=" + std::to_string(ratio) + " SPEED=" + std::to_string(speed), v);
            }
        { Strip v; v.comp_amount = comp_amount_max; v.comp_ratio = comp_ratio_max; v.comp_gain = comp_gain_max; strip("compressor AMOUNT=48 RATIO=200 GAIN=+24", v); }
        { Strip v; v.comp_amount = 1; v.comp_ratio = comp_ratio_min; v.comp_mix = 50; strip("compressor AMOUNT=1 RATIO=15 MIX=50", v); }
        { Strip v; v.eq.fill(eq_range); strip("every band +12", v); }
        { Strip v; v.eq.fill(-eq_range); strip("every band -12", v); }
        { Strip v; v.trim = trim_range; strip("TRIM=+24", v); }
        { Strip v; v.width = width_max; strip("WIDTH=200", v); }
        { Strip v; v.trim = trim_range; v.eq.fill(eq_range); v.comp_amount = comp_amount_max; v.comp_ratio = comp_ratio_max; v.comp_gain = comp_gain_max; v.width = width_max;
          strip("all most", v); }
    }
    { // the master compressor
        auto comp = [&](std::string label, MasterComp m) { m.on = true; Case c {Place::Comp, "Compressor", std::move(label), In::Dc}; c.comp = m; each_input(c); };
        comp("initial", MasterComp {});
        for (int amount : {0, 100}) for (int attack : {0, 100}) for (int release : {0, 100}) for (bool color : {false, true}) {
            MasterComp m; m.amount = uint8_t(amount); m.attack = uint8_t(attack); m.release = uint8_t(release); m.color = color;
            comp("AMOUNT=" + std::to_string(amount) + " ATTACK=" + std::to_string(attack) + " RELEASE=" + std::to_string(release) + (color ? " Color" : ""), m);
        }
        { MasterComp m; m.boost = 24; comp("IN BOOST=24", m); }
        { MasterComp m; m.boost = 24; m.amount = 100; m.color = true; comp("IN BOOST=24 AMOUNT=100 Color", m); }
    }
    return cases;
}

int stress() {
    auto cases = all_cases();
    if (!only.empty()) cases.erase(std::remove_if(cases.begin(), cases.end(), [](const Case& c) { return c.name != only; }), cases.end());
    std::vector<Outcome> outcomes(cases.size());
    unsigned threads = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    auto in_parallel = [&](const std::vector<size_t>& which, auto&& job) {
        std::atomic<size_t> next {0};
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; ++t)
            pool.emplace_back([&] {
                Bench bench;
                for (size_t n; (n = next.fetch_add(1)) < which.size();) job(which[n], bench);
            });
        for (auto& t : pool) t.join();
    };
    // Each effect's own sound: the guard off.
    runaway_guard_on = false;
    std::vector<size_t> every(cases.size());
    for (size_t n = 0; n < cases.size(); ++n) every[n] = n;
    in_parallel(every, [&](size_t n, Bench& bench) { outcomes[n] = {cases[n], run(cases[n], bench)}; });
    // Every case again with the guard on. It must hold a held tone built past +6 dBFS at a resonance (never over +12
    // dBFS for 100 ms on end), and Growing (runaway.h) must never trip where no effect runs away: none does now.
    runaway_guard_on = true;
    std::vector<Verdict> guarded(cases.size());
    in_parallel(every, [&](size_t n, Bench& bench) { guarded[n] = run(cases[n], bench); });
    unsigned failed = 0, rings = 0, held = 0, grown = 0, grown_cases = 0;
    for (size_t n = 0; n < outcomes.size(); ++n) {
        auto& v = outcomes[n].v;
        const auto& g = guarded[n];
        grown += g.grown;
        if (g.grown) {
            ++grown_cases;
            char text[120];
            std::snprintf(text, sizeof text, "%sGrowing tripped %u times with the guard on", v.why.empty() ? "" : "; ", unsigned(g.grown));
            v.why += text;
            v.over_only = false;
        }
        if (!v.over_only) continue;
        if (g.loud_ms <= 100 && g.peak_db < 400) { v.held = true; v.why.clear(); }
        else {
            char text[120];
            std::snprintf(text, sizeof text, "; the guard did not hold it: over +12 dBFS for %.0f ms on end", g.loud_ms);
            v.why += text;
        }
        v.loud_ms = g.loud_ms;
    }
    { // what the effects gain on a 1e-4 offset when nothing runs away: the most, for Growing's growing_over
        std::vector<size_t> dc;
        for (size_t n = 0; n < outcomes.size(); ++n) if (cases[n].in == In::Dc && outcomes[n].v.why.empty() && !cases[n].sustains) dc.push_back(n);
        std::sort(dc.begin(), dc.end(), [&](size_t a, size_t b) { return outcomes[a].v.dc_gain_db > outcomes[b].v.dc_gain_db; });
        for (size_t k = 0; k < dc.size() && k < 12; ++k) {
            const auto& o = outcomes[dc[k]];
            std::printf("DC_GAIN %+.1f dB %s | %s | %s\n", o.v.dc_gain_db, place_name(o.c.place), o.c.name.c_str(), o.c.setting.c_str());
        }
        double noise = -999; // and the most a sound of its own reached over it (Vinyl's crackle, a Looper adding the offset up)
        for (size_t n = 0; n < outcomes.size(); ++n) if (cases[n].in == In::Dc && cases[n].sustains) noise = std::max(noise, outcomes[n].v.dc_gain_db);
        std::printf("DC_GAIN %+.1f dB the most of those meant to sustain\n", noise);
    }
    for (const auto& o : outcomes) {
        const bool bad = !o.v.why.empty();
        failed += bad;
        rings += !bad && o.v.rings;
        held += !bad && o.v.held;
        if (!bad && !report_all) continue;
        const char* mark = bad ? "FAIL" : o.v.held ? "held" : o.v.rings ? "rings" : "ok";
        std::printf("%s %s | %s | %s | %s | %s (peak %+.1f dBFS of %+.1f allowed, last 10 s %.1f dBFS, growth %+.2f dB, DC %.1f dBFS, "
                    "last 2 s %.1f dBFS, over +12 dBFS %.0f ms on end%s, DC gain %+.1f dB)\n",
                    mark, place_name(o.c.place), o.c.name.c_str(), o.c.setting.c_str(), in_name(o.c.in), bad ? o.v.why.c_str() : "",
                    o.v.peak_db, o.v.allowed_db, o.v.last_db, o.v.growth_db, o.v.dc_db, o.v.tail_db, o.v.loud_ms, o.v.held ? " with the guard on" : "",
                    o.v.dc_gain_db);
    }
    std::printf("RUNAWAY_STRESS cases=%zu failed=%u rings_long=%u held_by_guard=%u growing_trips=%u growing_cases=%u threads=%u seconds=%u\n",
                outcomes.size(), failed, rings, held, grown, grown_cases, threads, silence_seconds);
    return failed ? 1 : 0;
}

// The runaway guard (engine/runaway.h) and the master's ceiling, each proved by a case that needs it: an effect that
// runs away on purpose (a plug-in whose sound grows half again every block, from nothing) is reset within 100 ms and
// named; a sound that is not a number is silenced where it first comes out of an effect, the effect cleared and
// named; a resonance held past +12 dBFS is held under it; and the jacks never get more than full scale, or what is
// not a number.
unsigned guard_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++guard_failed; } } while (0)

constexpr float nan_ = std::numeric_limits<float>::quiet_NaN();

// The watch alone: silence and a steady sound leave it calm; loud for 50 ms on end trips it, and the block it trips on is silence; tripped, it stays silent while loud, and after a calm second
// it listens again, a hot input passed through as it is counting as calm; not a number trips it at once; a hot input passed through, or a gain its settings ask for, does not.
void guard_watch() {
    const float fs = 44100;
    std::array<float, block> l {}, r {};
    auto fill = [&](float x) { l.fill(x); r.fill(x); };
    auto silent = [&] { return std::all_of(l.begin(), l.end(), [](float x) { return x == 0; }) && std::all_of(r.begin(), r.end(), [](float x) { return x == 0; }); };
    using V = RunawayWatch::Verdict;
    {
        RunawayWatch w;
        const RunawayWatch was = w;
        for (unsigned b = 0; b < 2000; ++b) { fill(0); CHECK(w.check(l.data(), r.data(), block, fs) == V::Calm); }
        fill(0.5f);
        for (unsigned b = 0; b < 2000; ++b) CHECK(w.check(l.data(), r.data(), block, fs) == V::Calm);
        fill(0);
        CHECK(w.check(l.data(), r.data(), block, fs) == V::Calm);
        CHECK(!w.held() && w.growing_trips() == 0 && was.growing_trips() == 0);
    }
    {
        RunawayWatch w;
        int tripped = -1;
        for (unsigned b = 0; b < 200 && tripped < 0; ++b) { fill(5); if (w.check(l.data(), r.data(), block, fs) == V::Tripped) { tripped = int(b); CHECK(silent()); } }
        CHECK(tripped >= 0 && (tripped + 1) * block >= 0.05 * fs && (tripped + 1) * block <= 0.1 * fs);
        CHECK(w.why_now() == RunawayWatch::Why::Loud && w.held());
        for (unsigned b = 0; b < 100; ++b) { fill(5); CHECK(w.check(l.data(), r.data(), block, fs) == V::Silenced && silent()); }
        for (unsigned b = 0; b < 400; ++b) { fill(0.1f); w.check(l.data(), r.data(), block, fs); }
        CHECK(!w.held());
        unsigned again = 0;
        for (unsigned b = 0; b < 200; ++b) { fill(5); again += w.check(l.data(), r.data(), block, fs) == V::Tripped; }
        CHECK(again == 1);
    }
    for (unsigned frames : {1u, 3u, 7u, block}) // one NaN anywhere on either side is found, whatever the block's length
        for (unsigned at = 0; at < frames; ++at)
            for (auto* side : {&l, &r}) {
                fill(0.2f); (*side)[at] = nan_;
                CHECK(std::isnan(block_peak(l.data(), r.data(), frames)));
            }
    {
        RunawayWatch w;
        fill(0.2f); l[17] = nan_;
        CHECK(w.check(l.data(), r.data(), block, fs) == V::Tripped && silent() && w.why_now() == RunawayWatch::Why::NotANumber);
        fill(std::numeric_limits<float>::infinity());
        CHECK(w.check(l.data(), r.data(), block, fs) == V::Silenced && silent());
    }
    for (float through : {0.9f, 1.3f, 1.9f, 5.0f}) { // one NaN, and the same sound through it as it is: heard again
        RunawayWatch w;
        unsigned tripped = 0, silenced = 0;
        for (unsigned b = 0; b < 1000; ++b) {
            fill(through);
            if (w.wants_input()) w.hear(l.data(), r.data(), block, fs);
            if (b == 100) l[17] = nan_;
            const auto v = w.check(l.data(), r.data(), block, fs);
            tripped += v == V::Tripped; silenced += v == V::Silenced;
        }
        CHECK(tripped == 1 && silenced <= 1 && !w.held() && !silent());
    }
    { // one NaN in a quiet passage, and a hot block right after it: not one block of it lost
        RunawayWatch w;
        unsigned silenced = 0;
        for (unsigned b = 0; b < 400; ++b) {
            fill(b < 110 ? 0.2f : 1.5f);
            if (w.wants_input()) w.hear(l.data(), r.data(), block, fs);
            if (b == 100) l[17] = nan_;
            silenced += w.check(l.data(), r.data(), block, fs) == V::Silenced;
        }
        CHECK(silenced == 0);
    }
    for (float dry : {0.0f, 0.5f, 1.0f, 1.9f}) // a real runaway under it: a loop climbing 60 and 12 dB a second, cleared at each catch
        for (float climb : {60.0f, 12.0f}) {
            RunawayWatch w;
            const float step = std::pow(10.0f, climb / 20 * block / fs);
            float loop = 0.001f;
            double over_late = 0, over = 0;
            for (unsigned b = 0; b < unsigned(120 * fs / block); ++b) {
                fill(dry);
                if (w.wants_input()) w.hear(l.data(), r.data(), block, fs);
                fill(dry + (loop *= step));
                if (w.check(l.data(), r.data(), block, fs) != V::Calm) loop = 0.001f;
                const double t = double(block) / fs;
                if (l[0] > std::max(1.0f, dry) * 1.0001f) { over += t; if (b * block > 30 * fs) over_late += t; }
            }
            std::printf("RUNAWAY again, input %.1f, %.0f dB/s: over its input and full scale %.2f s of 120, %.2f s after the first 30\n", double(dry), double(climb), over, over_late);
            CHECK(over_late == 0 && over < 12); // 1.0.0 let the slow one back again and again for good
        }
    for (float climb : {1.0f, 2.0f, 5.0f}) { // a slow one under a sound at full scale, which climbs for most of a minute between catches
        RunawayWatch w;
        const float step = std::pow(10.0f, climb / 20 * block / fs);
        float loop = 0.001f;
        double burst_late = 0;
        for (unsigned b = 0; b < unsigned(600 * fs / block); ++b) {
            fill(1.0f);
            if (w.wants_input()) w.hear(l.data(), r.data(), block, fs);
            fill(1.0f + (loop *= step));
            if (w.check(l.data(), r.data(), block, fs) != V::Calm) loop = 0.001f;
            if (l[0] > 2.0f && b * block > 200 * fs) burst_late += double(block) / fs;
        }
        std::printf("RUNAWAY slow, input 1.0, %.0f dB/s: over +6 dBFS %.2f s of the last 400\n", double(climb), burst_late);
        CHECK(burst_late == 0);
    }
    { // an infinite sample given to it is no measure of what may come out
        RunawayWatch w;
        fill(5); w.check(l.data(), r.data(), block, fs);
        fill(std::numeric_limits<float>::infinity()); w.hear(l.data(), r.data(), block, fs);
        unsigned passed = 0;
        for (unsigned b = 0; b < 300; ++b) { fill(50); passed += w.check(l.data(), r.data(), block, fs) == V::Calm; }
        CHECK(passed * block <= 0.1 * fs);
    }
    {
        RunawayWatch hot, boosted;
        for (unsigned b = 0; b < 1000; ++b) {
            fill(5); // a +14 dBFS mix through it as it is
            if (hot.wants_input()) hot.hear(l.data(), r.data(), block, fs);
            CHECK(hot.check(l.data(), r.data(), block, fs) == V::Calm);
            fill(5); // +14 dBFS out of an EQ boosting a 0 dBFS input by 12 dB
            CHECK(boosted.check(l.data(), r.data(), block, fs, 4.0f) == V::Calm);
        }
    }
}


// Growing (runaway.h), the watch alone, fed what an effect gives with nothing going in. A climb of 0.1 dB a second
// from -80 dBFS (the unit's Shimmer climbed about 0.13), as an offset and as a tone, trips within 5 s of passing
// -50 dBFS; 1 dB a second trips too. Never: a fill toward a steady level, A (1 - e^(-t / tau)) with tau 2 to 40 s;
// ten minutes of steady noise; a slow auto-pan (Melodee's own law at its slowest, every depth); a level swinging 1
// or 6 dB as a sine every 20 or 60 s, from its middle or its lowest; a decaying tail.
double growing_trip(std::function<float(double, unsigned)> sample, double seconds, double* crossed_at = nullptr) {
    const float fs = 44100;
    RunawayWatch w;
    std::array<float, block> l {}, r {}, quiet {};
    double crossed = -1;
    for (uint64_t b = 0; b < uint64_t(seconds * fs / block); ++b) {
        float most = 0;
        for (unsigned f = 0; f < block; ++f) {
            const double t = double(b * block + f) / fs;
            l[f] = sample(t, 0); r[f] = sample(t, 1);
            most = std::max(most, std::max(std::fabs(l[f]), std::fabs(r[f])));
        }
        if (crossed < 0 && most > RunawayWatch::growing_floor) crossed = double(b * block) / fs;
        if (w.wants_input()) w.hear(quiet.data(), quiet.data(), block, fs);
        if (w.check(l.data(), r.data(), block, fs) == RunawayWatch::Verdict::Tripped && w.why_now() == RunawayWatch::Why::Growing) {
            if (crossed_at) *crossed_at = crossed;
            return double((b + 1) * block) / fs - crossed;
        }
    }
    if (crossed_at) *crossed_at = crossed;
    return -1;
}
void guard_growing() {
    const double two_pi = 2 * M_PI;
    auto climb = [](double db_per_s, bool tone) {
        return [=](double t, unsigned side) {
            const double a = std::pow(10.0, (-80 + db_per_s * t) / 20);
            return float(tone ? a * std::sin(2 * M_PI * 100 * t + side) : a);
        };
    };
    for (bool tone : {false, true}) {
        for (double rate : {0.1, 1.0}) {
            const double took = growing_trip(climb(rate, tone), 30 / rate + 30);
            std::printf("GROWING climb %.1f dB/s as %s: tripped %.2f s after passing -50 dBFS\n", rate, tone ? "a 100 Hz tone" : "an offset", took);
            CHECK(took >= 0 && took <= 5.0);
        }
    }
    for (double tau : {2.0, 5.0, 10.0, 20.0, 40.0})
        for (bool tone : {false, true}) {
            auto fill = [=](double t, unsigned side) {
                const double a = 0.3 * (1 - std::exp(-t / tau));
                return float(tone ? a * std::sin(two_pi * 100 * t + side) : a);
            };
            CHECK(growing_trip(fill, 10 * tau + 60) < 0);
        }
    uint32_t seed = 12345;
    auto noise = [&](double, unsigned) { seed = seed * 1664525u + 1013904223u; return float(int32_t(seed)) * (0.03f / 2147483648.0f); };
    CHECK(growing_trip(noise, 600) < 0); // ten minutes of steady noise at -30 dBFS
    for (double period : {20.0, 60.0}) // a tremolo of its own, as a sine, from the middle of its swing and from its lowest
        for (double swing_db : {1.0, 6.0})
            for (double from : {0.0, -0.25}) {
                auto swing = [=](double t, unsigned side) {
                    return float(0.05 * std::pow(10.0, swing_db / 2 * std::sin(two_pi * (t / period + from)) / 20) * std::sin(two_pi * 220 * t + side));
                };
                CHECK(growing_trip(swing, 300) < 0);
            }
    for (int depth : {100, 70, 40, 10}) { // Auto-pan's own law (effects.cpp) at RATE 0, on a -20 dBFS tone of its own
        auto pan = [=](double t, unsigned side) {
            const double sw = std::sin(two_pi * rate_hertz(0) * t) * depth / 100.0;
            const double g = side ? std::min(1.0, 1 + sw) : std::min(1.0, 1 - sw);
            return float(0.1 * g * std::sin(two_pi * 220 * t));
        };
        CHECK(growing_trip(pan, 120) < 0);
    }
    auto tail = [=](double t, unsigned side) { return float(0.3 * std::exp(-t / 3) * std::sin(two_pi * 300 * t + side)); };
    CHECK(growing_trip(tail, 60) < 0);
}

// An Effect: a sample that is not a number in an Echo's input stays in its line, so it keeps giving it; the guard
// silences the block it comes out in, clears the line and names it, and the echo is heard again after. And a phaser
// at its most on a held full-scale tone, which builds to +17 dBFS: held under +12 dBFS but for 100 ms at a time.
void guard_effect() {
    DelayPool pool(1);
    auto echo = std::make_unique<Effect>();
    echo->set_kind(EffectKind::Echo, pool);
    echo->finish_clearing();
    echo->set_site(runaway_site(RunawayPlace::Chain, 2 * max_slots + 1));
    std::array<float, block> l {}, r {};
    const uint32_t before = runaway_log.resets.load();
    bool silenced = false, finite_after = true, heard_after = false;
    for (unsigned b = 0; b < 2000; ++b) {
        for (unsigned f = 0; f < block; ++f) l[f] = r[f] = b < 200 ? 0.3f * std::sin(float(b * block + f) * 0.05f) : 0.0f;
        if (b == 10) l[5] = nan_;
        echo->process(l.data(), r.data(), block);
        const bool odd = std::any_of(l.begin(), l.end(), [](float x) { return !std::isfinite(x); });
        if (b == 10) silenced = std::all_of(l.begin(), l.end(), [](float x) { return x == 0; });
        if (b > 10) finite_after &= !odd;
        if (b > 40 && b < 200) heard_after |= std::fabs(l[0]) > 0.01f;
    }
    CHECK(silenced && finite_after && heard_after);
    CHECK(!echo->runaway_watch().held()); // its line was cleared: left in it, the NaN comes round again for good
    CHECK(runaway_log.resets.load() == before + 1);
    const uint32_t last = runaway_log.last.load();
    CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Chain, 2 * max_slots + 1));
    CHECK(RunawayLog::kind_of(last) == uint8_t(EffectKind::Echo) && RunawayLog::not_a_number(last));
    echo->set_kind(EffectKind::None, pool);

    // Another effect in the slot is watched afresh.
    auto slot = std::make_unique<Effect>();
    slot->set_kind(EffectKind::Width, pool);
    l.fill(0.2f); r.fill(0.2f); l[5] = nan_;
    slot->process(l.data(), r.data(), block);
    CHECK(slot->runaway_watch().held());
    slot->set_kind(EffectKind::Drive, pool);
    CHECK(!slot->runaway_watch().held());

    // An Echo at FEEDBACK 95 on a sixteenth (1/16 SYNC, TONE 0, MIX 100) under a held full-scale 40 Hz tone builds
    // to +24 dBFS: guarded, it is held under +12 dBFS but for 100 ms at a time.
    auto resonance = [&](bool guarded) {
        runaway_guard_on = guarded;
        auto fx = std::make_unique<Effect>();
        fx->set_kind(EffectKind::Echo, pool);
        fx->set_params({30, 95, 100, 0, 3, 0});
        fx->finish_clearing();
        uint64_t loud = 0, longest = 0;
        for (unsigned b = 0; b < 5 * rate / block; ++b) {
            for (unsigned f = 0; f < block; ++f) {
                const double t = double(b * block + f) / rate;
                l[f] = float(std::sin(2 * M_PI * 40 * t)); r[f] = float(std::cos(2 * M_PI * 40 * t));
            }
            fx->process(l.data(), r.data(), block);
            float most = 0;
            for (unsigned f = 0; f < block; ++f) most = std::max(most, std::max(std::fabs(l[f]), std::fabs(r[f])));
            loud = most > 4.0f ? loud + block : 0;
            longest = std::max(longest, loud);
        }
        fx->set_kind(EffectKind::None, pool);
        runaway_guard_on = true;
        return double(longest) / rate;
    };
    CHECK(resonance(false) > 1.0); // it needs the guard: over +12 dBFS for seconds on end
    CHECK(resonance(true) <= 0.1);
}

// A punch (Pad FX, Flex Beat): the same, and it lets go.
void guard_punch() {
    auto punch = std::make_unique<Punch>(true);
    punch->set_site(runaway_site(RunawayPlace::Punch, 0));
    punch->start(PunchKind::Echo, 1.0f, 88200, 5512.5, 2);
    std::array<float, block> l {}, r {};
    const uint32_t before = runaway_log.resets.load();
    bool silenced = false, finite_after = true;
    for (unsigned b = 0; b < 400; ++b) {
        for (unsigned f = 0; f < block; ++f) l[f] = r[f] = 0.2f;
        if (b == 50) r[3] = nan_;
        punch->process(l.data(), r.data(), block);
        if (b == 50) silenced = std::all_of(l.begin(), l.end(), [](float x) { return x == 0; });
        if (b > 50) finite_after &= std::all_of(l.begin(), l.end(), [](float x) { return std::isfinite(x); });
    }
    CHECK(silenced && finite_after && !punch->on());
    CHECK(runaway_log.resets.load() == before + 1);
    const uint32_t last = runaway_log.last.load();
    CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Punch, 0) && RunawayLog::kind_of(last) == uint8_t(PunchKind::Echo));
    // The next press is watched afresh: it plays, on a hot input too.
    punch->start(PunchKind::Echo, 1.0f, 88200, 5512.5, 2);
    CHECK(!punch->runaway_watch().held());
    for (unsigned b = 0; b < 344; ++b) {
        for (unsigned f = 0; f < block; ++f) l[f] = r[f] = 1.2f * std::sin(float(b * block + f) * 0.05f);
        punch->process(l.data(), r.data(), block);
    }
    CHECK(punch->on());
}

// A mixer strip and the master compressor hold no loop, but a sample that is not a number would stay in a strip's
// bands for good (the channel silent from then on, at the jacks), and in the master compressor's envelope, which
// then never compresses again. Guarded, the block is silence and they start again.
void guard_compressors() {
    std::array<float, block> l {}, r {};
    auto run_strip = [&](bool guarded) {
        runaway_guard_on = guarded;
        auto strip = std::make_unique<ChannelStrip>();
        Strip v; v.comp_amount = 24; v.eq[4] = 60; // its compressor, and the 1 kHz band at +6 dB
        strip->set(v); strip->reset();
        bool finite_after = true;
        for (unsigned b = 0; b < 200; ++b) {
            l.fill(0.3f); r.fill(0.3f);
            if (b == 20) l[0] = nan_;
            strip->process(l.data(), r.data(), block);
            if (b > 20) finite_after &= std::isfinite(l[64]) && std::isfinite(r[64]);
        }
        runaway_guard_on = true;
        return finite_after;
    };
    CHECK(!run_strip(false)); // it needs the guard: not a number for good
    CHECK(run_strip(true));
    auto run_comp = [&](bool guarded) {
        runaway_guard_on = guarded;
        auto comp = std::make_unique<MasterCompressor>();
        MasterComp m; m.on = true;
        comp->set(m);
        for (unsigned b = 0; b < 400; ++b) {
            for (unsigned f = 0; f < block; ++f) l[f] = r[f] = 0.9f * std::sin(float(b * block + f) * 0.03f);
            if (b == 20) l[0] = nan_;
            comp->process(l.data(), r.data(), block);
        }
        runaway_guard_on = true;
        return comp->reduction_db(); // compressing a 0 dBFS sine still, or not
    };
    CHECK(run_comp(false) == 0.0f); // it needs the guard: it never compresses again
    CHECK(run_comp(true) > 3.0f);
}

// What a PLUGIN track's instrument plays here: a level held, and not a number in one block.
struct Instrument final : PluginRunner {
    float level = 0;
    int odd_block = -1;
    unsigned blocks = 0;
    void midi(uint8_t, uint8_t, uint8_t) override {}
    void silence() override {}
    void render(float* left, float* right, unsigned frames) override {
        for (unsigned f = 0; f < frames; ++f) { left[f] += level; right[f] += level; }
        if (int(blocks++) == odd_block) left[frames / 2] = nan_;
    }
};
// A plug-in effect that runs away on purpose: what it holds grows half again every block, from nothing.
struct Runaway final : PluginRunner {
    float held = 0;
    float odd = 0; // given: every block of it is this instead (the ceiling's test)
    unsigned blocks = 0, resets = 0;
    int64_t loud_from = -1, reset_at = -1;
    void midi(uint8_t, uint8_t, uint8_t) override {}
    void silence() override {}
    void reset() override { held = 0; ++resets; if (reset_at < 0) reset_at = blocks; }
    void render(float* left, float* right, unsigned frames) override {
        held = held * 1.5f + 1e-3f;
        for (unsigned f = 0; f < frames; ++f) {
            const float x = odd != 0 ? (blocks % 2 ? odd : nan_) : held;
            left[f] += x; right[f] += x;
        }
        if (held > RunawayWatch::loud && loud_from < 0) loud_from = blocks;
        ++blocks;
    }
};

// Through the host, where effects run. A plug-in on track 1's chain that runs away: reset within 100 ms of going over
// +12 dBFS, named, and the jacks at full scale for no longer than that, once. A sample that is not a number from track
// 1's instrument (Found OS 0.8.6: caught at the instrument, before its chain's Echo), and from a kit pad's sample into
// its own chain's Echo: silenced there, named.
void guard_host() {
    std::vector<int32_t> out(2 * block);
    auto peak_of = [&] { int64_t most = 0; for (auto v : out) most = std::max<int64_t>(most, std::llabs(int64_t(v))); return double(most) / 2147483648.0; };
    {
        auto project = std::make_unique<Project>();
        auto bank = std::make_unique<PatternBank>();
        project->tracks[0].engine = EngineKind::Plugin;
        project->tracks[0].plugin = 3;
        project->tracks[0].fx.slots[0] = {plugin_effect_kind, false, {7, 0, 0, 0, 0, 0}};
        auto host = std::make_unique<EngineHost>();
        host->load(*project, *bank);
        Instrument source; Runaway runaway;
        CHECK(host->offer_plugin(3, &source) && host->offer_plugin(7, &runaway));
        const uint32_t before = EngineHost::fx_resets();
        unsigned full = 0;
        for (unsigned b = 0; b < 2 * rate / block; ++b) { host->render(out.data(), block, 1); full += peak_of() > 0.99; }
        CHECK(runaway.loud_from >= 0 && runaway.reset_at > runaway.loud_from);
        CHECK(double(runaway.reset_at - runaway.loud_from) * block / rate <= 0.1);
        CHECK(EngineHost::fx_resets() == before + 1); // and held silent from then on, though it grows again each time it is reset
        const uint32_t last = EngineHost::fx_reset_last();
        CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Chain, 0) && RunawayLog::kind_of(last) == uint8_t(EffectKind::Plugin));
        CHECK(!RunawayLog::not_a_number(last));
        CHECK(double(full) * block / rate <= 0.1);
        // Another plug-in in its place is watched afresh: a little over full scale, it is heard.
        Instrument hot; hot.level = 1.3f;
        CHECK(host->offer_plugin(7, &hot));
        double heard = 0;
        for (unsigned b = 0; b < rate / block; ++b) { host->render(out.data(), block, 1); heard = peak_of(); }
        CHECK(heard > 0.3);
    }
    {
        auto project = std::make_unique<Project>();
        auto bank = std::make_unique<PatternBank>();
        project->tracks[0].engine = EngineKind::Plugin;
        project->tracks[0].plugin = 3;
        project->tracks[0].fx.slots[0] = {uint8_t(EffectKind::Echo), false, {60, 40, 30, 60, 0, 0}};
        auto host = std::make_unique<EngineHost>();
        host->load(*project, *bank);
        Instrument source; source.level = 0.1f; source.odd_block = 50;
        CHECK(host->offer_plugin(3, &source));
        const uint32_t before = EngineHost::fx_resets();
        bool finite = true, heard_after = false;
        for (unsigned b = 0; b < 400; ++b) {
            host->render(out.data(), block, 1);
            finite &= peak_of() < 1.0;
            if (b > 100) heard_after |= peak_of() > 0.01;
        }
        CHECK(finite && heard_after);
        CHECK(EngineHost::fx_resets() == before + 1);
        const uint32_t last = EngineHost::fx_reset_last();
        // Found OS 0.8.6: the instrument is watched itself now, so it is caught there, before its chain's Echo hears it
        // (an Echo holding a sample that is not a number is the kit pad's case below, and guard_effect()'s).
        CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Instrument, 0));
        CHECK(RunawayLog::not_a_number(last));
    }
    {
        auto project = std::make_unique<Project>();
        auto bank = std::make_unique<PatternBank>();
        load_sound(project->tracks[1], EngineKind::Sampler, 0);
        std::snprintf(project->samples.edit(0).path, sizeof(SampleRef::path), "/media/card/Samples/Odd.wav");
        project->samples.edit(0).frames = 44100;
        project->tracks[1].pads[0].sample = 0;
        project->tracks[1].pad_fx.at[0].slots[0] = EffectSlot(uint8_t(EffectKind::Echo));
        SampleData odd;
        odd.frames = 44100; odd.left.assign(odd.frames, 0.25f); odd.right.assign(odd.frames, 0.25f);
        odd.left[2000] = nan_;
        auto host = std::make_unique<EngineHost>();
        host->load(*project, *bank);
        CHECK(host->offer_sample(0, &odd));
        const uint32_t before = EngineHost::fx_resets();
        host->render(out.data(), block, 1);
        host->send({Command::Type::NoteOn, 1, 0, uint16_t(sampler_first_note), 100});
        bool finite = true;
        for (unsigned b = 0; b < 200; ++b) { host->render(out.data(), block, 1); finite &= peak_of() < 1.0; }
        CHECK(finite);
        CHECK(EngineHost::fx_resets() == before + 1);
        const uint32_t last = EngineHost::fx_reset_last();
        CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Pad, (1 * sampler_pads + 0) * pad_slots + 0));
        CHECK(RunawayLog::kind_of(last) == uint8_t(EffectKind::Echo) && RunawayLog::not_a_number(last));
    }
}


// A plug-in effect whose sound climbs on its own at `db_per_s` from -80 dBFS (an offset), as a runaway loop does,
// with nothing going in; reset, it starts again from -80.
struct Climber final : PluginRunner {
    double db = -80, db_per_s = 0.1, seconds = 0;
    double crossed = -1, reset_at = -1;
    void midi(uint8_t, uint8_t, uint8_t) override {}
    void silence() override {}
    void reset() override { if (reset_at < 0) reset_at = seconds; db = -80; }
    void render(float* left, float* right, unsigned frames) override {
        const float a = float(std::pow(10.0, db / 20));
        for (unsigned f = 0; f < frames; ++f) { left[f] += a; right[f] += a; }
        if (crossed < 0 && a > RunawayWatch::growing_floor) crossed = seconds;
        db += db_per_s * frames / rate;
        seconds += double(frames) / rate;
    }
};

// Through the host: Growing named and reset on track 1's chain, the climb caught while it is still quiet.
void guard_growing_host() {
    for (double db_per_s : {0.1, 1.0}) {
        auto project = std::make_unique<Project>();
        auto bank = std::make_unique<PatternBank>();
        project->tracks[0].engine = EngineKind::Plugin;
        project->tracks[0].plugin = 3;
        project->tracks[0].fx.slots[0] = {plugin_effect_kind, false, {7, 0, 0, 0, 0, 0}};
        auto host = std::make_unique<EngineHost>();
        host->load(*project, *bank);
        Instrument quiet; Climber climber; climber.db_per_s = db_per_s;
        CHECK(host->offer_plugin(3, &quiet) && host->offer_plugin(7, &climber));
        const uint32_t before = EngineHost::fx_resets();
        std::vector<int32_t> out(2 * block);
        double loudest = 0;
        for (unsigned b = 0; b < (40 / db_per_s + 10) * rate / block && climber.reset_at < 0; ++b) {
            host->render(out.data(), block, 1);
            for (auto v : out) loudest = std::max(loudest, std::fabs(double(v) / 2147483648.0));
        }
        const double took = climber.reset_at - climber.crossed;
        std::printf("GROWING host climb %.1f dB/s: reset %.2f s after passing -50 dBFS, the jacks at most %.1f dBFS\n", db_per_s, took, dbfs(loudest));
        CHECK(climber.crossed >= 0 && climber.reset_at > climber.crossed && took <= 5.0);
        CHECK(EngineHost::fx_resets() == before + 1);
        const uint32_t last = EngineHost::fx_reset_last();
        CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Chain, 0) && RunawayLog::kind_of(last) == uint8_t(EffectKind::Plugin));
        CHECK(RunawayLog::why_of(last) == RunawayWatch::Why::Growing);
        CHECK(loudest < 0.01); // under -40 dBFS at the jacks all the while
    }
}

// Found OS 0.8.6 (Worn PK, 2026-11-27: "Yes, guard them"): a PLUGIN track's instrument watched the moment it renders
// (engine/plugin_engine.h). The stand-ins here are plug-ins of the test's own (Melodee Poly cannot be loaded in this
// rig: the core has no plug-in host); each hears the notes the track's engine sends it, as a plug-in does.
//
// A synth whose sound climbs on its own at `db_per_s` from -80 dBFS, keys or no keys, as a runaway voice or feedback
// would; reset, it starts again from `start`. With `odd_after` it gives a sample that is not a number in that block.
struct SwellSynth final : PluginRunner {
    double db = -80, start = -80, db_per_s = 0.1, seconds = 0;
    double crossed = -1, reset_at = -1;
    int odd_after = -1;
    unsigned blocks = 0, resets = 0;
    void midi(uint8_t, uint8_t, uint8_t) override {}
    void silence() override {}
    void reset() override { ++resets; if (reset_at < 0) reset_at = seconds; db = start; }
    void render(float* left, float* right, unsigned frames) override {
        const double a = std::pow(10.0, db / 20);
        for (unsigned f = 0; f < frames; ++f) {
            const float x = float(a * std::sin(2 * M_PI * 220 * (seconds + double(f) / rate)));
            left[f] += x; right[f] += x;
        }
        if (int(blocks++) == odd_after) left[frames / 2] = nan_;
        if (crossed < 0 && a > RunawayWatch::growing_floor) crossed = seconds;
        db += db_per_s * frames / rate;
        seconds += double(frames) / rate;
    }
};
// A synth that plays its notes as a synth does: while a key is down it rises toward `held_db` with an attack time
// constant of `attack` seconds (a long one is a swell), and once every key is up it falls with `release`.
struct NoteSynth final : PluginRunner {
    double attack = 0.01, release = 1, held_db = -12;
    double level = 0, seconds = 0;
    unsigned down = 0, resets = 0;
    void midi(uint8_t status, uint8_t key, uint8_t velocity) override {
        (void)key;
        if ((status & 0xf0) == 0x90 && velocity) ++down;
        else if (((status & 0xf0) == 0x80 || (status & 0xf0) == 0x90) && down) --down;
    }
    void silence() override { down = 0; }
    void reset() override { ++resets; level = 0; }
    void render(float* left, float* right, unsigned frames) override {
        const double target = down ? std::pow(10.0, held_db / 20) : 0.0, tau = down ? attack : release;
        const double k = 1 - std::exp(-1.0 / (tau * rate));
        for (unsigned f = 0; f < frames; ++f) {
            level += (target - level) * k;
            const float x = float(level * std::sin(2 * M_PI * 330 * (seconds + double(f) / rate)));
            left[f] += x; right[f] += x;
        }
        seconds += double(frames) / rate;
    }
};

// Through the host: track 1 a PLUGIN track playing `synth` (entry 3), nothing on its chain; `first`: its patterns.
struct InstrumentRig {
    std::unique_ptr<Project> project = std::make_unique<Project>();
    std::unique_ptr<PatternBank> bank = std::make_unique<PatternBank>();
    std::unique_ptr<EngineHost> host = std::make_unique<EngineHost>();
};
std::unique_ptr<InstrumentRig> instrument_rig(PluginRunner& synth, std::function<void(PatternBank&)> first = nullptr) {
    auto rig = std::make_unique<InstrumentRig>();
    rig->project->tracks[0].engine = EngineKind::Plugin;
    rig->project->tracks[0].plugin = 3;
    if (first) first(*rig->bank);
    rig->host->load(*rig->project, *rig->bank);
    CHECK(rig->host->offer_plugin(3, &synth));
    return rig;
}
void guard_instrument() {
    std::vector<int32_t> out(2 * block);
    auto loudest = [&] { double most = 0; for (auto v : out) most = std::max(most, std::fabs(double(v) / 2147483648.0)); return most; };
    const uint16_t key = 60;
    { // Not a number from the instrument while a key is held: that block silence, the plug-in reset, named the track's.
        SwellSynth odd; odd.db = odd.start = -20; odd.db_per_s = 0; odd.odd_after = 100;
        auto rig = instrument_rig(odd);
        auto& host = rig->host;
        const uint32_t before = EngineHost::fx_resets();
        host->send({Command::Type::NoteOn, 0, 0, key, 100});
        bool finite = true, heard_after = false;
        for (unsigned b = 0; b < 400; ++b) {
            host->render(out.data(), block, 1);
            finite &= loudest() < 1.0;
            if (b > 150) heard_after |= loudest() > 0.01;
        }
        std::printf("INSTRUMENT not a number: resets %u, notes %u\n", odd.resets, EngineHost::fx_resets() - before);
        CHECK(finite && heard_after && odd.resets >= 1);
        CHECK(EngineHost::fx_resets() == before + 1);
        const uint32_t last = EngineHost::fx_reset_last();
        CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Instrument, 0) && RunawayLog::not_a_number(last));
    }
    // A climb of 0.1 dB a second from -80 dBFS: with no key held, reset soon after passing -50 dBFS (Growing).
    {
        SwellSynth climb;
        auto rig = instrument_rig(climb);
        auto& host = rig->host;
        const uint32_t before = EngineHost::fx_resets();
        for (unsigned b = 0; b < 400u * rate / block && climb.reset_at < 0; ++b) host->render(out.data(), block, 1);
        const double took = climb.reset_at - climb.crossed;
        std::printf("INSTRUMENT climb 0.1 dB/s, no key held: reset %.2f s after passing -50 dBFS\n", took);
        CHECK(climb.crossed >= 0 && climb.reset_at > climb.crossed && took <= 5.0);
        CHECK(EngineHost::fx_resets() == before + 1);
        const uint32_t last = EngineHost::fx_reset_last();
        CHECK(RunawayLog::site_of(last) == runaway_site(RunawayPlace::Instrument, 0) && RunawayLog::why_of(last) == RunawayWatch::Why::Growing);
    }
    // The same climb with a key held all the while: a swell, never reset, for 60 s past -50 dBFS (6 dB on). Let go,
    // still climbing with every key up: reset once it has climbed for Growing's 30 s with nothing playing.
    {
        SwellSynth swell;
        auto rig = instrument_rig(swell);
        auto& host = rig->host;
        const uint32_t before = EngineHost::fx_resets();
        host->send({Command::Type::NoteOn, 0, 0, key, 100});
        while (swell.reset_at < 0 && (swell.crossed < 0 || swell.seconds < swell.crossed + 60) && swell.seconds < 600) host->render(out.data(), block, 1);
        std::printf("INSTRUMENT climb 0.1 dB/s, a key held: %s at %.1f s, %.1f s past -50 dBFS, now %.1f dBFS\n",
                    swell.reset_at < 0 ? "not reset" : "RESET", swell.seconds, swell.seconds - swell.crossed, swell.db);
        CHECK(swell.crossed >= 0 && swell.reset_at < 0 && EngineHost::fx_resets() == before);
        const double up = swell.seconds;
        host->send({Command::Type::NoteOff, 0, 0, key, 0});
        for (unsigned n = 0; n < 60u * rate / block && swell.reset_at < 0; ++n) host->render(out.data(), block, 1);
        std::printf("INSTRUMENT the key let go, still climbing: reset %.1f s later\n", swell.reset_at - up);
        CHECK(swell.reset_at > up && swell.reset_at - up <= 33.0 && EngineHost::fx_resets() == before + 1);
    }
    // The same climb with the sequencer playing it short notes, one a beat, keys up most of the time: never reset.
    {
        SwellSynth played;
        auto rig = instrument_rig(played, [&](PatternBank& bank) {
            auto& q = bank.at[0][0];
            for (unsigned s = 0; s < 16; s += 4) { Step step; step.notes[0] = {uint8_t(key), 100}; q.set_step(s, step); }
        });
        auto& host = rig->host;
        const uint32_t before = EngineHost::fx_resets();
        host->send({Command::Type::Play});
        while ((played.crossed < 0 || played.seconds < played.crossed + 60) && played.seconds < 600) host->render(out.data(), block, 1);
        std::printf("INSTRUMENT climb 0.1 dB/s under the sequencer's notes: %s, %.1f s past -50 dBFS\n", played.resets ? "RESET" : "not reset", played.seconds - played.crossed);
        CHECK(played.resets == 0 && EngineHost::fx_resets() == before);
    }
    // Notes as a synth plays them: a short note's release tail (0.5, 3 and 10 s), and a swell held for a minute (a
    // 20 s attack) and let go into a 10 s release: never reset.
    for (const auto& shape : std::vector<std::array<double, 3>> {{0.01, 0.5, 2}, {0.01, 3, 2}, {0.05, 10, 4}, {20, 10, 60}}) {
        NoteSynth synth; synth.attack = shape[0]; synth.release = shape[1];
        auto rig = instrument_rig(synth);
        auto& host = rig->host;
        const uint32_t before = EngineHost::fx_resets();
        host->send({Command::Type::NoteOn, 0, 0, key, 100});
        for (unsigned b = 0; b < unsigned(shape[2] * rate / block); ++b) host->render(out.data(), block, 1);
        host->send({Command::Type::NoteOff, 0, 0, key, 0});
        for (unsigned b = 0; b < 90u * rate / block; ++b) host->render(out.data(), block, 1);
        CHECK(synth.resets == 0 && EngineHost::fx_resets() == before);
        if (synth.resets) std::printf("INSTRUMENT a note (attack %.2f s, release %.1f s, held %.0f s) was reset\n", shape[0], shape[1], shape[2]);
    }
    // Loud: a full-scale hit that climbs past +12 dBFS for 50 ms is reset even with a key held.
    {
        SwellSynth loud; loud.db = 6; loud.db_per_s = 200; // +6 dBFS and up 200 dB a second: +12 within 30 ms
        auto rig = instrument_rig(loud);
        auto& host = rig->host;
        const uint32_t before = EngineHost::fx_resets();
        host->send({Command::Type::NoteOn, 0, 0, key, 100});
        for (unsigned b = 0; b < rate / block && loud.reset_at < 0; ++b) host->render(out.data(), block, 1);
        std::printf("INSTRUMENT loud with a key held: reset at %.3f s\n", loud.reset_at);
        CHECK(loud.reset_at > 0 && loud.reset_at < 0.2 && EngineHost::fx_resets() == before + 1);
        CHECK(RunawayLog::why_of(EngineHost::fx_reset_last()) == RunawayWatch::Why::Loud);
    }
}

// The four buses as they come in Melodee's busy projects (Reverb, Plate, Echo, Shimmer), Shimmer at its most, fed a
// DC offset of 1e-4 from track 1 for a minute: the effect that pinned the unit. Nothing grows and nothing is reset.
void guard_buses() {
    auto project = std::make_unique<Project>();
    auto bank = std::make_unique<PatternBank>();
    project->tracks[0].engine = EngineKind::Plugin;
    project->tracks[0].plugin = 3;
    const EffectKind kinds[bus_count] {EffectKind::Reverb, EffectKind::Plate, EffectKind::Echo, EffectKind::Shimmer};
    for (unsigned b = 0; b < bus_count; ++b) {
        project->tracks[0].mix.sends[b] = 100;
        project->buses[b].fx.slots[0].kind = uint8_t(kinds[b]);
        for (unsigned q = 0; q < effect_params; ++q) project->buses[b].fx.slots[0].params[q] = effect_info(kinds[b]).params[q].initial;
    }
    project->buses[3].fx.slots[0].params = {100, 100, 100, 100, 100, 100}; // Shimmer: every knob at its most
    auto host = std::make_unique<EngineHost>();
    host->load(*project, *bank);
    Instrument source; source.level = 1e-4f;
    CHECK(host->offer_plugin(3, &source));
    const uint32_t before = EngineHost::fx_resets();
    std::vector<int32_t> out(2 * block);
    double first = 0, last = 0, loudest = 0, bus_d = 0;
    bool told = false;
    for (unsigned b = 0; b < 60 * rate / block; ++b) {
        host->render(out.data(), block, 1);
        double most = 0;
        for (auto v : out) most = std::max(most, std::fabs(double(v) / 2147483648.0));
        if (b >= 10 * rate / block && b < 20 * rate / block) first = std::max(first, most);
        if (b >= 50 * rate / block) last = std::max(last, most);
        if (!told && EngineHost::fx_resets() != before) { // only with an effect that runs away
            told = true;
            const uint32_t at = EngineHost::fx_reset_last();
            const char* why[] {"Loud", "NotANumber", "Growing"};
            std::printf("RUNAWAY_BUSES reset at %.2f s: why=%s, chain %u, bus D at most %.1f dBFS and the jacks %.1f dBFS before it\n",
                        double(b * block) / rate, why[unsigned(RunawayLog::why_of(at)) % 3], runaway_index(RunawayLog::site_of(at)) / max_slots,
                        dbfs(bus_d), dbfs(loudest));
        }
        loudest = std::max(loudest, most);
        const auto meter = host->strip_meter(bus_chain(3));
        if (!told) bus_d = std::max<double>(bus_d, std::max(meter.left, meter.right)); // after its return (0.7)
    }
    CHECK(EngineHost::fx_resets() == before);
    CHECK(last < 0.01 && last <= first * 1.01 + 1e-6); // bounded and not rising
}

// The master's ceiling (dsp::device_sample() and the host's last pass): with the guard off, a plug-in on the master
// chain giving a block that is not a number, then a block at 1e30, in turn. Not a number reaches the jacks as
// silence, the rest at no more than full scale; the meters stay numbers.
void ceiling() {
    for (float x : {nan_, std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) CHECK(dsp::device_sample(x) == 0.0f);
    for (float x : {1e30f, -1e30f, 2.0f, -2.0f, 1.0f, 0.999f}) { const float y = dsp::device_sample(x); CHECK(std::isfinite(y) && std::fabs(y) < 1.0f); }
    CHECK(dsp::device_sample(0.5f) == 0.5f && dsp::device_sample(-0.25f) == -0.25f); // under -1 dBFS: as it is
    runaway_guard_on = false;
    auto project = std::make_unique<Project>();
    auto bank = std::make_unique<PatternBank>();
    project->master.slots[0] = {plugin_effect_kind, false, {9, 0, 0, 0, 0, 0}};
    auto host = std::make_unique<EngineHost>();
    host->load(*project, *bank);
    Runaway odd; odd.odd = 1e30f;
    CHECK(host->offer_plugin(9, &odd));
    std::vector<int32_t> out(2 * block);
    const int64_t full = int64_t(0.999f * 2147483647.0f);
    bool silent_odd = true, under = true, meters = true;
    for (unsigned b = 0; b < 200; ++b) {
        const unsigned at = odd.blocks;
        host->render(out.data(), block, 1);
        if (odd.blocks == at) continue; // not run this block
        for (auto v : out) {
            under &= std::llabs(int64_t(v)) <= full;
            if (at % 2 == 0) silent_odd &= v == 0;
        }
        meters &= std::isfinite(host->out_level(0)) && std::isfinite(host->out_level(1)); // the mix as it is: 1e30, a number
    }
    runaway_guard_on = true;
    CHECK(odd.blocks > 100);
    CHECK(silent_odd);
    CHECK(under);
    CHECK(meters);
}
#undef CHECK
} // namespace

int main(int argc, char** argv) {
    for (int n = 1; n < argc; ++n) {
        if (!std::strcmp(argv[n], "--report")) report_all = true;
        else if (!std::strcmp(argv[n], "--seconds") && n + 1 < argc) silence_seconds = unsigned(std::max(30, std::atoi(argv[++n])));
        else if (!std::strcmp(argv[n], "--only") && n + 1 < argc) only = argv[++n];
    }
    guard_watch();
    guard_effect();
    guard_punch();
    guard_compressors();
    guard_host();
    guard_growing();
    guard_growing_host();
    guard_instrument();
    guard_buses();
    ceiling();
    std::printf("RUNAWAY_GUARD failed=%u\n", guard_failed);
    int failed = stress();
    if (failed || guard_failed) return 1;
    std::puts("runaway ok");
    return 0;
}
