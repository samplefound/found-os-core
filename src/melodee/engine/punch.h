// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/engine/dsp.h"
#include "melodee/engine/runaway.h"
#include "melodee/model/pad_fx.h"
#include "melodee/model/sampler.h"
#include <array>
#include <cstdint>
#include <memory>

// Punch: a performance effect held on a pad over the master, one track or
// one pad, written for sample-base. It keeps the last two seconds of what
// passes through. Repeats (loops, stutter, reverse) let one slice through,
// then freeze the history and play that slice again; tape kinds (stop, half, downer, upper,
// scratch) read it behind the live sound; the rest work on the sound as it
// comes. Audio thread only; the history is made up front.
namespace melodee {

enum class PunchKind : uint8_t {
    Loop4, Loop8, Loop16, Loop32, Stutter, Reverse, Stop, Half, Low, High, Phone, Crush, Alias, Gate, Echo, Wobble, // bank 1
    SweepDown, SweepUp, Ring, Flange, Drive, Pan, Tremolo, Downer, Upper, Scratch, Vinyl,                           // bank 2
    // Parity phase 7b: the MPC's Pad FX, pads 1-16 (punch_mpc.cpp), each with up to three parameters.
    HalfSpeed, Chorus, Flanger, Phaser, Comb, LpLfo, HpLfo, BpLfo, RingMod, LoFi, Color, Granulator, BeatRepeat, RevStepper, Delay, Reverb,
    // and Flex Beat's time effects Melodee had none of (also on bank 2 after Vinyl).
    Backspin, TranceGate, Shuffle, Pump,
    // Found OS 0.9.2 (Worn PK, 2026-11-29), Pad FX's TIME and TONE: the punch-ins that are new, or whose knobs are
    // new (the MPC's Chorus, Phaser, LoFi and Delay with MIX or SEND on K3). Spin, Tape stop, the two Pitches, Echo,
    // Bitcrush, Cassette and Delay's characters come from Sample Found's FM-1 punch-ins (punch_fm1.cpp).
    Spin, TapeStop, PitchDown, PitchUp, PadEcho, Bitcrush, Cassette, PadChorus, PadPhaser, PadLoFi, PadDelay,
    // Found OS 0.9.3 (Worn PK, 2026-11-29): Reverb on TONE in Vinyl's place, the MPC's Reverb (punch_mpc.cpp) as a wash
    // with DECAY, TONE and SEND that rings on after the key.
    PadReverb,
    Count
};
constexpr unsigned punch_mpc_first = unsigned(PunchKind::HalfSpeed); // the MPC's sixteen, in pad order
constexpr unsigned punch_params = 3;
inline bool punch_is_mpc(PunchKind k) { return unsigned(k) >= punch_mpc_first && unsigned(k) < punch_mpc_first + 16; }
constexpr unsigned punch_count = unsigned(PunchKind::Count);
static_assert(punch_count == punch_kinds, "the model's count of punches");
static_assert(pad_fx_kinds[0] == unsigned(PunchKind::Loop4) && pad_fx_kinds[3] == unsigned(PunchKind::Stutter) &&
              pad_fx_kinds[4] == unsigned(PunchKind::TranceGate) && pad_fx_kinds[5] == unsigned(PunchKind::Shuffle) &&
              pad_fx_kinds[6] == unsigned(PunchKind::Reverse) && pad_fx_kinds[7] == unsigned(PunchKind::Spin) &&
              pad_fx_kinds[11] == unsigned(PunchKind::PadEcho) && pad_fx_kinds[12] == unsigned(PunchKind::SweepDown) &&
              pad_fx_kinds[14] == unsigned(PunchKind::Low) && pad_fx_kinds[15] == unsigned(PunchKind::Phone) &&
              pad_fx_kinds[16] == unsigned(PunchKind::Drive) && pad_fx_kinds[17] == unsigned(PunchKind::PadLoFi) &&
              pad_fx_kinds[19] == unsigned(PunchKind::Cassette) && pad_fx_kinds[22] == unsigned(PunchKind::PadReverb) &&
              pad_fx_kinds[23] == unsigned(PunchKind::PadDelay),
              "the model's Pad FX kinds (model/pad_fx.h)");
const char* punch_name(PunchKind kind);      // as on the pads: "LOOP 4"
const char* punch_title(PunchKind kind);     // as in a sentence: "Loop 4"
// Found OS 0.9.2 (punch_fm1.cpp): RESO's damping (1 / Q: Soft, Peaky, Screaming) and SWEEP's bars (a beat, 1, 2).
float punch_reso_k(unsigned choice);
double punch_sweep_bars(unsigned choice);
constexpr const char* punch_tails[] {"Cut", "Fade", "Ring"};
constexpr const char* punch_snaps[] {"1/4", "1/8", "1/16", "1/32"};
constexpr unsigned punch_snap_count = 4;

class Punch {
public:
    static constexpr unsigned history = 192000; // two seconds at 96 kHz
    // Every edge a punch makes (its start, Cut, a repeat's turn, a gate's) is faded over this long, so none clicks.
    static constexpr double seam_seconds = 0.002;
    // `buffer` false: no history made (a print host's punches, never started): start() and process() do nothing.
    explicit Punch(bool buffer = true) : left(buffer ? new float[history]() : nullptr), right(buffer ? new float[history]() : nullptr) {}
    // `bar` and `grid` in samples (the song's bar and the snap grid); depth
    // 0..1; tail 0 cut (over seam_seconds), 1 fade (60 ms), 2 ring (a second and a half).
    // Found OS 0.9.2: a punch-in with a MIX on K3 is heard at depth times its MIX; Echo and Delay (rings()) ring on
    // after stop() whatever the tail, their repeats dying away by themselves (punch_fm1.cpp).
    void start(PunchKind kind, float depth, double bar, double grid, unsigned tail, const int16_t* params = nullptr);
    void set_params(const int16_t* values); // K1-K3 (pad_fx_info.h ranges, clamped); nullptr: their initial values
    void stop();
    void set_depth(float d) { depth = d; }
    bool on() const { return held; }
    bool active() const { return held || fading > 0 || ringing; }
    bool rings() const { return kind == PunchKind::PadEcho || kind == PunchKind::PadDelay || kind == PunchKind::PadReverb; }
    bool ringing_now() const { return ringing; } // let go, its repeats still sounding
    const std::array<int16_t, punch_params>& params_now() const { return param; }
    PunchKind kind_now() const { return kind; }
    // Run while it is off too: the history then always holds what just played, for the next start.
    void process(float* l, float* r, unsigned frames);
    // Forget the history (a project switch): what came before reads as silence from here, without wiping its
    // 1.5 MB on the audio thread (a project load clears ten of them).
    void clear();
    // The frames a repeat's turn crossfades over at the device's rate now (the frames a slice is long),
    // shorter for a short slice; for tests.
    static double seam_frames(double slice) { return std::max(1.0, std::min(seam_seconds * dsp::sample_rate(), slice / 4)); }
    // The runaway guard (engine/runaway.h; Found OS 0.8.1, Worn PK): process() looks at what it gave; one that ran
    // away is silenced and let go (clear()) there, and noted under `site` (the host sets it). gain_bound(): the most
    // its own settings raise a sound by (a filter's resonance).
    void set_site(uint32_t where) { site = where; }
    float gain_bound() const;
    const RunawayWatch& runaway_watch() const { return watch; } // for the tests

private:
    bool repeats() const {
        return kind <= PunchKind::Reverse || kind == PunchKind::BeatRepeat || kind == PunchKind::RevStepper || kind == PunchKind::Shuffle;
    }
    // Uses the history as its own delay lines: not written meanwhile (the Reverbs).
    bool own_lines() const { return kind == PunchKind::Reverb || kind == PunchKind::PadReverb; }
    // A repeat's slice again (`since`: frames since the start): forwards, each turn's end crossfaded into what
    // came a loop before the slice's start (the first pass's too); or backwards, each turn faded out and each
    // but the first in (the first goes on from where the sound was).
    void forwards(double since, float& wet_l, float& wet_r) const;
    void backwards(double since, float& wet_l, float& wet_r) const;
    void begin_mpc();                                            // the MPC kinds' running state, at start
    void mpc(float dry_l, float dry_r, float& wet_l, float& wet_r, double since); // one sample of an MPC or Flex Beat kind
    // Found OS 0.9.2: the FM-1's punch-ins (punch_fm1.cpp): their running state at start and on stop(), one sample.
    void begin_fm1();
    void stop_fm1();
    void fm1(float dry_l, float dry_r, float& wet_l, float& wet_r, double since);
    bool fm1_kind() const { return (kind >= PunchKind::Spin && kind <= PunchKind::Cassette) || kind == PunchKind::PadDelay; }
    bool pad_kind() const { return kind >= PunchKind::PadChorus && kind <= PunchKind::PadLoFi; } // the MPC's, given MIX (punch_mpc.cpp)
    float mix_target() const;   // K3's MIX on a punch-in that has one (0..1), else 1
    float mix_now = 1;          // smoothed toward mix_target(), so K3 turned while held does not step
    float level() const { return depth * mix_now; }
    // Echo and Delay let go: `ringing` while their repeats die away. `feed` (0..1) the sound going in, ramped on and off
    // over 64 frames; `ring_gain` the tail's floor (punch_fm1.cpp: they fall at least ring_floor_db a second).
    bool ringing = false;
    float feed = 0, ring_gain = 1, ring_fall = 1;
    uint32_t ring_quiet = 0; // frames its repeats have been under -120 dBFS with nothing going in
    float fm[16] {};         // the FM-1 kinds' filters and holds
    double ring_time = 0;    // Echo's and Delay's time, taken at the press (frames)
    unsigned character = 0;  // Delay's character, taken at the press
    uint32_t hold_n = 0;     // Bitcrush's and Lo-fi's hold count
    std::array<float, 128> ear {}; // Spin's far ear: a short line of its turned mono
    // Found OS 0.9.3, Reverb: each comb's feedback for DECAY and the damping for TONE, worked out when they change.
    std::array<float, 4> comb_g {};
    float tone_damp = 0.4f, tone_in = 0.6f;
    int comb_for = -1;
    void ring_frame(float heard, double quiet_after); // Echo, Delay, Reverb let go: the tail's floor, and its end
    unsigned ear_at = 0;
    double spin_catch = -1;  // Spin: where this 8th's 1/64 was caught (frames since start), -1 none yet
    std::array<int16_t, punch_params> param {};
    RunawayWatch watch;
    uint32_t site = 0;
    // Their running state: phases, filter and allpass stages, grains, the reverb's lines.
    double phase = 0, phase2 = 0;
    std::array<float, 16> st {};
    std::array<float, 12> ap {};
    struct Grain { double back = 0; uint32_t age = 0, length = 0; };
    std::array<Grain, 8> grains {};
    double next_grain = 0;
    uint32_t seed = 0x1234567u;
    std::array<unsigned, 12> at {}, len {};
    float read(const float* line, double back) const;
    std::unique_ptr<float[]> left, right;
    unsigned write = 0;
    unsigned fresh = 0; // frames written into the history since clear() (at most `history`): older ones read as 0
    bool held = false, frozen = false;
    bool relive = false; // Rev Stepper: a new slice let through after its turns, faded in
    PunchKind kind = PunchKind::Loop4;
    float depth = 1, fading = 0, fade_step = 0;
    double loop = 0, grid = 0, bar = 0, lag = 0, speed = 1;
    double seam = 1, ease_in = 1; // a repeat's turn crossfade (seam_frames, room allowing) and the start's fade, frames
    // The wet sound faded by `gain` (0..1) toward silence.
    static void fade(float& l, float& r, double gain) { l *= float(gain); r *= float(gain); }
    uint64_t age = 0;    // samples since it began (Rev Stepper starts it again with each new slice)
    uint64_t begun = 0;  // samples since start(), for its fade in
    float s1[2] {}, s2[2] {}, hold[2] {};
    // Per-frame constants written for 44.1 kHz frames, at the device's rate (start(); dsp.h; the same at 44.1 kHz).
    struct PerFrame {
        double stretch = 1;                    // device frames in a 44.1 kHz frame: lengths written in 44.1 kHz frames
        float noise = 1, click = 1, keep = 1;  // white noise's level, a one-sample click's, the share of a chance kept
        float dc = 0.002f, rumble = 0.004f, crackle = 0.9f, gate = 0.02f; // Color's Tube Amp and Vinyl, Trance Gate
        float damp = 0.4f, damp_in = 0.6f;     // Reverb's damping
        dsp::RateRatio ratio {};               // for counts of 44.1 kHz frames (Alias, LoFi)
    } per_frame;
};

} // namespace melodee
