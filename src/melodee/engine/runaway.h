// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Sample Found
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

// The runaway guard (Found OS 0.8.1, Worn PK, 2026-11-27). Melodee's Shimmer fed back on itself on the unit with
// nothing playing until the output sat pinned at full scale; no effect may ever do that on its own again.
//
// After each effect, wherever effects run (an Effect anywhere, a plug-in in a chain, a punch, a mixer strip, the
// master compressor), what it gave is looked at. A sample that is not a number, or a level over +12 dBFS (4.0) held
// for about 50 ms, and the effect ran away: that block becomes silence, its owner clears everything it holds (delay
// lines, filters, reverb tanks), and the log below names it for the screen and counts it for `status`. Loud is
// measured against what the effect heard lately and the gain its own settings give (an EQ's boost, a compressor's
// makeup): a hot mix through a bus reverb, or a +12 dB boost the knob asked for, is not a runaway. After it trips it
// is silent whenever it is over full scale, or over twice what it is given if that is more, until it has been under
// that for a second: one that cannot be cleared (a plug-in) never gets another burst up to +12 dBFS, and a hot sound
// passed through as it is comes back (Found OS 1.0.1: until then it was held to full scale alone, and a hot sound
// stayed silent for as long as it was hot). That is for one catch. Caught again within 5 minutes (a slow climb takes that long), or over that line again
// once it had come back under it, it is running away still, so from then on it is held to full scale alone, and the
// second it must stay under it doubles each time, to 32 s. 5 minutes without another and it starts over.
//
// Growing (Found OS 0.8.2, Worn PK, 2026-11-27): a slow climb, as the unit's Shimmer made (0.13 dB a second there),
// takes minutes to reach +12 dBFS and sits at full scale at the jacks all that while. So the guard also looks at what
// an effect gives with almost nothing going in, a second at a time: the level (RMS) it gave in each second, and its
// input's peak over the same second. A second is measured when the input stayed under -60 dBFS, and rising when its
// level is higher than the second's before. It trips, as Loud does, when the second just ended is over -50 dBFS and
// over its input by more than any of Melodee's own effects gains on a tiny input (growing_over: the stress test found
// +46 dB at most, a Soft clipper's 40 dB of drive, among those not making a sound of their own), and either
//   it has been rising for 30 s on end (seconds under -50 dBFS count), and its last 8 s rose by 0.4 dB or more, the
//   last 4 s of them by 0.9 to 1.5 times as much as the first 4 s; or
//   it has been rising for 8 s on end, and its last 4 s rose by 6 dB or more, as steadily over their 2 s halves.
// A runaway's level climbs at a steady rate in dB for as long as it runs. A reverb or echo filling up slows down (a 20
// s time constant rises about 0.82 as much in each next 4 s; one that rises 6 dB in 4 s is still slowing hard). A
// swing of its own (an auto-pan, a slow tremolo) rises for half its cycle at most: 5 s for Melodee's slowest auto-pan,
// under 30 s for any cycle up to a minute. A climb from far below has been rising all the way up, so it is caught
// within a second or so of passing -50 dBFS. Strips and the master compressor hold no loop and are left out.
//
// Instruments (Found OS 0.8.6, Worn PK, 2026-11-27: "Yes, guard them"): a PLUGIN track's plug-in is watched too, the
// moment it renders (engine/plugin_engine.h), by the same rules, and reset (all sound off) when it trips. It has no
// input, so for Growing a quiet input means nothing playing into it: no key down at it (a pad, a keyboard, the
// sequencer, the arp, Note Repeat, Render: every note reaches it through the track's engine), no note struck in the
// second, and no sustain pedal held. A second with any of those is not measured, so a swell under a held key is music
// however long it climbs; with every key up, a release tail falls and is never rising, and a climb that keeps going
// for the rule's length (30 s at 0.1 dB a second) is a runaway. Loud and not a number hold whatever is playing.
// Cost: a pass over the block after the effect (NEON, four samples at a time); before it, a pass over the input only
// until the input's first loud block in each second (one block in 345 while music plays), or while what came out was
// over full scale or it is held after a trip; and the output's energy only while its second is still measured.
namespace melodee {

// Where an effect runs, for the notice. Chain: chain * max_slots + slot (model/project.h numbers the chains); Pad:
// (track * sampler_pads + pad) * pad_slots + slot; Macro: track * 3 + slot; Punch: 0 the held one, 1-4 the live
// slots, 5-8 the kept ones; Strip: the strip's number (model/project.h strip numbers); Instrument: the track (Found OS
// 0.8.6: its plug-in instrument, engine/plugin_engine.h).
enum class RunawayPlace : uint8_t { None, Chain, Pad, Knob, KnobIn, Macro, Punch, Flex, Strip, Compressor, Instrument };
constexpr uint32_t runaway_site(RunawayPlace place, unsigned index) { return uint32_t(place) << 16 | (index & 0xffffu); }
constexpr RunawayPlace runaway_place(uint32_t site) { return RunawayPlace(site >> 16 & 15); }
constexpr unsigned runaway_index(uint32_t site) { return site & 0xffffu; }

// The loudest sample of a block of both sides: not a number when one is, infinite when one is. NEON's FMAX passes a
// NaN on, so one pass finds both, four samples at a time.
inline float block_peak(const float* l, const float* r, unsigned frames) {
    unsigned f = 0;
    float most = 0;
#if defined(__ARM_NEON)
    float32x4_t m = vdupq_n_f32(0);
    for (; f + 4 <= frames; f += 4) m = vmaxq_f32(m, vmaxq_f32(vabsq_f32(vld1q_f32(l + f)), vabsq_f32(vld1q_f32(r + f))));
    most = vmaxvq_f32(m);
#endif
    for (; f < frames; ++f) {
        const float a = std::fabs(l[f]), b = std::fabs(r[f]);
        if (most != most) return most; // a NaN found already stays: nothing compares greater than it
        if (!(a <= most)) most = a;    // a NaN too
        if (most == most && !(b <= most)) most = b;
    }
    return most;
}

// The energy of a block of both sides (the sum of their squares).
inline float block_energy(const float* l, const float* r, unsigned frames) {
    unsigned f = 0;
    float sum = 0;
#if defined(__ARM_NEON)
    float32x4_t m = vdupq_n_f32(0);
    for (; f + 4 <= frames; f += 4) {
        const float32x4_t a = vld1q_f32(l + f), b = vld1q_f32(r + f);
        m = vfmaq_f32(vfmaq_f32(m, a, a), b, b);
    }
    sum = vaddvq_f32(m);
#endif
    for (; f < frames; ++f) sum += l[f] * l[f] + r[f] * r[f];
    return sum;
}

// One effect's guard.
class RunawayWatch {
public:
    static constexpr float loud = 4.0f;           // +12 dBFS
    static constexpr float hold_seconds = 0.05f;  // held over it that long
    static constexpr float calm_seconds = 1.0f;   // under it that long after a trip: heard again
    static constexpr float heard_seconds = 1.0f;  // a hot input counts that long
    static constexpr float again_seconds = 300.0f; // caught again within it: still running away (Found OS 1.0.1)
    static constexpr unsigned most_again = 5;     // calm_seconds doubled so often at most: 32 s
    // Growing (above).
    static constexpr float window_seconds = 1.0f;
    static constexpr float quiet_input = 1e-3f;          // -60 dBFS
    static constexpr float growing_floor = 3.1623e-3f;   // -50 dBFS
    static constexpr float growing_over = 316.23f;       // +50 dB over its input
    static constexpr unsigned growing_windows = 8;       // the seconds whose shape is looked at
    static constexpr float growing_least_db = 0.4f;      // in all, over them
    static constexpr unsigned growing_rising = 30;       // and rising seconds on end, until then
    static constexpr unsigned fast_windows = 4;          // a fast climb: the seconds whose shape is looked at
    static constexpr float fast_least_db = 6.0f;         // in all, over them
    static constexpr unsigned fast_rising = 8;           // and rising seconds on end, until then
    static constexpr float slowing = 0.9f, speeding = 1.5f; // the last half's rise against the first half's
    enum class Verdict : uint8_t { Calm, Tripped, Silenced }; // Tripped: this block, first; Silenced: held after it
    enum class Why : uint8_t { Loud, NotANumber, Growing };

    // Before the effect runs: what it is given, while it matters (what came out last was over full scale, this
    // second's input has been quiet so far, or it is held after a trip).
    bool wants_input() const { return hot || heard > 0 || open || holding; }
    // An instrument's instead of hear() (Found OS 0.8.6, above): before each block, whether anything plays into it. A
    // second with something playing at any time in it is not measured for Growing.
    void hear_notes(bool playing) { if (playing) open = false; }
    void hear(const float* l, const float* r, unsigned frames, float rate) {
        float most = block_peak(l, r, frames);
        if (!(most <= std::numeric_limits<float>::max())) { open = false; most = 0; } // not a number, or infinite: no measure of what may come out
        if (open) { if (most < quiet_input) in_most = std::max(in_most, most); else open = false; }
        const float least = (holding ? 1.0f : loud) / 2; // where twice it passes check()'s line
        if (most > least && most >= heard) { heard = most; heard_left = uint32_t(heard_seconds * rate); }
        else if (heard_left > frames) heard_left -= frames;
        else { heard = most > least ? most : 0.0f; heard_left = heard > 0 ? uint32_t(heard_seconds * rate) : 0; }
    }
    // After: what it gave. `gain`: the most its own settings raise a sound by; infinite where it holds no loop (a
    // strip: not a number is all it is held to). Silenced or tripped, the block is silence when this returns; the
    // caller clears the effect (and on Tripped, notes it).
    Verdict check(float* l, float* r, unsigned frames, float rate, float gain = 1.0f) {
        const float most = block_peak(l, r, frames);
        const bool odd = !(most <= std::numeric_limits<float>::max()); // not a number, or infinite
        const bool grown = !odd && gain <= std::numeric_limits<float>::max() && grows(l, r, frames, rate, most, std::max(gain, 1.0f));
        // Tripped, it is held to full scale (or twice what it is given, the first time) until it is calm: one that
        // climbs again, cleared or not, gets no more bursts up to +12 dBFS meanwhile.
        const float line = (holding ? (again ? 1.0f : std::max(1.0f, 2.0f * heard)) : std::max(loud, 2.0f * heard)) * std::max(gain, 1.0f);
        const bool over = odd || most > line;
        hot = !odd && most > 1.0f;
        if (holding) {
            if (over || grown) {
                silence(l, r, frames);
                if (calm > 0 && again < most_again) ++again; // it had come back under, and went over again
                calm = 0;
                return Verdict::Silenced;
            }
            if ((calm += frames) >= uint32_t(calm_seconds * rate) << again) { holding = false; calm = 0; recent = uint32_t(again_seconds * rate); }
            return Verdict::Calm;
        }
        if (recent > frames) recent -= frames;
        else recent = again = 0;
        if (odd) { trip(l, r, frames, Why::NotANumber); return Verdict::Tripped; }
        if (grown) { trip(l, r, frames, Why::Growing); ++grown_trips; return Verdict::Tripped; }
        if (!over) { loud_for = loud_for > frames ? loud_for - frames : 0; return Verdict::Calm; } // a short dip under it is not calm yet
        if ((loud_for += 2 * frames) < uint32_t(2 * hold_seconds * rate)) return Verdict::Calm; // over twice as fast as under
        trip(l, r, frames, Why::Loud);
        return Verdict::Tripped;
    }
    Why why_now() const { return why; }
    bool held() const { return holding; }
    uint32_t growing_trips() const { return grown_trips; } // for the tests
    void reset() { *this = RunawayWatch {}; }

private:
    static void silence(float* l, float* r, unsigned frames) { std::fill(l, l + frames, 0.0f); std::fill(r, r + frames, 0.0f); }
    void trip(float* l, float* r, unsigned frames, Why w) {
        silence(l, r, frames);
        if (recent && again < most_again) ++again;
        holding = true; calm = 0; loud_for = 0; hot = false; heard = 0; heard_left = 0; why = w;
        run = 0; rising_for = 0; measured = false;
    }
    // Growing: this block into its second; at the second's end, whether the last growing_windows of them rose as a
    // runaway does (above).
    bool grows(const float* l, const float* r, unsigned frames, float rate, float most, float gain) {
        if (open) energy += double(block_energy(l, r, frames));
        win_most = std::max(win_most, most);
        if ((win_frames += frames) < uint32_t(window_seconds * rate)) return false;
        const bool was_measured = measured;
        measured = open;
        const bool counts = open && win_most > std::max(growing_floor, growing_over * in_most) * gain;
        const float level = open ? float(10 * std::log10(std::max(energy / (2.0 * win_frames), 1e-30))) : 0.0f;
        const bool rising = measured && was_measured && level > levels[run];
        win_frames = 0; win_most = 0; in_most = 0; energy = 0; open = true; // the next second
        if (!rising) { run = 0; rising_for = 0; levels[0] = level; return false; }
        if (rising_for < 0xffff) ++rising_for;
        if (run < growing_windows) levels[++run] = level;
        else { std::copy(levels.begin() + 1, levels.end(), levels.begin()); levels[growing_windows] = level; }
        if (!counts) return false;
        auto steady = [&](unsigned n, float least, unsigned on_end) { // the last n rises: enough in all, the halves alike
            if (run < n || rising_for < on_end) return false;
            const float from = levels[run - n], half = levels[run - n / 2], to = levels[run];
            const float first = half - from, last = to - half;
            return to - from >= least && last >= slowing * first && last <= speeding * first;
        };
        return steady(growing_windows, growing_least_db, growing_rising) || steady(fast_windows, fast_least_db, fast_rising);
    }
    float heard = 0;          // the loudest it was given lately, where twice it passes check()'s line
    uint32_t heard_left = 0;  // frames that counts for still
    uint32_t loud_for = 0;    // frames it has been over the line lately, twice over (under counts it down once)
    uint32_t calm = 0;        // after a trip: frames under the line since
    uint32_t recent = 0;      // frames after that in which another trip counts as the same runaway
    uint32_t again = 0;       // how often it has come back (most_again at most)
    bool holding = false;     // tripped and not calm yet
    bool hot = false;         // the last block it gave was over full scale
    Why why = Why::Loud;
    // Growing: this second so far (its input's peak while it stays quiet, its output's peak and energy), and the
    // levels (dB) of the run of rising ones before it, levels[0] the one the run rose from.
    bool open = true, measured = false;
    float in_most = 0, win_most = 0;
    double energy = 0;
    uint32_t win_frames = 0;
    uint8_t run = 0;
    uint16_t rising_for = 0; // rising seconds on end
    std::array<float, growing_windows + 1> levels {};
    uint32_t grown_trips = 0;
};

// Every reset, for the screen and `status`. Audio threads note; the screen reads. `last`: the site, why, and the
// effect's kind (EffectKind or PunchKind), packed so it is read whole.
struct RunawayLog {
    std::atomic<uint32_t> resets {0};
    std::atomic<uint32_t> last {0};
    void note(uint32_t site, RunawayWatch::Why why, uint8_t kind) {
        last.store(site << 10 | uint32_t(why) << 8 | kind, std::memory_order_relaxed);
        resets.fetch_add(1, std::memory_order_release);
    }
    static uint32_t site_of(uint32_t packed) { return packed >> 10; }
    static RunawayWatch::Why why_of(uint32_t packed) { return RunawayWatch::Why(packed >> 8 & 3); }
    static bool not_a_number(uint32_t packed) { return why_of(packed) == RunawayWatch::Why::NotANumber; }
    static uint8_t kind_of(uint32_t packed) { return uint8_t(packed); }
};
inline RunawayLog runaway_log;
// Off only where a test listens to an effect's own sound (the stress test); on everywhere else.
inline std::atomic<bool> runaway_guard_on {true};

} // namespace melodee
