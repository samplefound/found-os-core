// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include <array>
#include <cstdint>
#include <vector>

// Found OS 0.10.39, the keys a sample's chords fit (Worn PK, 2026-12-13: "it would be huge for an OS on a MPC device
// to show you the top key options along with the tempo from a recorded sample"; "the goal is to hopefully identify the
// key and at a minimum provide a small pool to review"). Shown on Stage's TUNE while a sample has no key; nothing is
// set from it until he presses (CLAUDE.md, the 12-13 REVERSAL of "never from its sound").
//
// The method is the one measured on 2026-12-13 with Essentia (MPC-WORK-TO-DATE.md, a key's "chord vote" and the
// 8-bar sections after it), written here as Found OS's own code: a 36-bin pitch-class profile a frame, averaged over 2 s
// and matched to the 24 major and minor triads; the chords as runs of one label, runs under half a second dropped;
// then for each key how many of those chords fit it. Found when the sample is read, on the service thread; counted
// over a pad's region when TUNE shows it, which needs no sound.
namespace melodee {

// A chord a frame: root pitch class (C = 0) plus 12 when minor; chord_none where the frame is silent.
constexpr int8_t chord_none = -1;
constexpr uint32_t chord_hop = 2048;  // 44.1 kHz frames between labels (46 ms)
constexpr uint32_t chord_frame = 4096; // the frame each label's spectrum is read from, starting at its hop

struct ChordFrames {
    std::vector<int8_t> label; // label n: the frame starting at n * chord_hop
    bool read = false;         // measured (a sample too short or silent has none and is still read)
};

// From the sample's sides summed at 44.1 kHz (model_mono(), engine/onsets.h), its tuning off A440 in cents (0 where
// unknown). Up to `most_seconds` of it.
ChordFrames find_chords(const std::vector<float>& model_mono, float cents, unsigned most_seconds = 600);

// One key option: the key (sample_key.h make_key(): pitch class, 12 more when minor) and how many chords fit it.
struct KeyOption {
    int8_t key = -1;
    uint16_t fit = 0;
};
// The two best options and the chords counted. A key and its relative minor are one option (the same notes, and the
// TUNE press moves them alike), named by whichever of the two more chords fit.
struct HeardKeys {
    std::array<KeyOption, 2> option {};
    uint16_t chords = 0;
    bool found() const { return chords >= heard_least && option[0].key >= 0; }
    static constexpr uint16_t heard_least = 2; // one chord says nothing of a key (a stab, a held pad)
};
// The chords whose frames center in [from, to) (44.1 kHz frames; to 0: the end), voted into keys.
HeardKeys heard_keys(const ChordFrames& chords, uint32_t from, uint32_t to);

// What the vote reads, for the checks: the chords as runs in [from, to), each a label and its length in frames.
struct ChordRun { int8_t chord; uint32_t frames; };
std::vector<ChordRun> chord_runs(const ChordFrames& chords, uint32_t from, uint32_t to);
// Whether `chord` fits `key`: a major key's six triads (I ii iii IV V vi); a minor key's natural-minor six (i iv v III
// VI VII) and a major V, as players use it.
bool chord_fits(int key, int chord);

} // namespace melodee
