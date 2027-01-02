// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Sample Found
#pragma once
#include <cstdint>

// A live note source (Found OS 0.9, Worn PK 2026-11-28): something a product runs on the audio thread to play a kit
// track's pads as the song goes, locked to the track's own clock, beside the notes of its pattern. Found OS's is
// Generate (src/melodee/generate, the app's); nothing here knows what a source plays.
//
// The engine host (engine/engine_host.h set_live_source()) asks the source, track by track, for the hits in each run
// of frames it renders, just before it renders them: a span of the track's clock that starts where the last one
// ended, so nothing is asked twice or skipped (`moved` says when the clock does not carry on). It hands the source
// its own pads as they landed (Command::LivePad, timed as a pad's note is), and plays each hit on the kit pad that
// answers the hit's note (Track::pad_notes, the lowest pad that holds it), on its frame, as it plays a sequenced hit.
//
// Lookahead is the source's own. The engine never asks for frames it is not about to render, so a press counts up to
// the last moment; a source that plays a hit before its grid line (a groove's early feel) works its grid out ahead
// and keeps the early hit until the span it falls in comes, as Generate works each 32nd out a 16th before it is due.
// What makes that safe is the promise above: spans follow on, and a start or a jump is said.
namespace melodee {

// A punch kept with a pattern (model/pattern.h PatternPunch, pad-fx C) whose kind is live_punch_base + p is the
// source's own pad p held for the punch's length, not one of the engine's punches (Found OS 0.9: Generate's punch-ins
// kept with KEEP, Worn PK 2026-11-28). While the track's pattern plays live, the engine presses that pad on the punch's
// tick and lets it go after its length, each pass, as a hand on the pad would (LivePad below). Never a PunchKind: the
// engine's punch_count stays well under it.
constexpr uint8_t live_punch_base = 0xC0;
constexpr bool is_live_punch(uint8_t kind) { return kind >= live_punch_base && kind < live_punch_base + 16; }

// One of the source's pads pressed or let go: where it landed on the track's clock (at or before the start of the span
// it comes with) and in its block.
struct LivePad {
    double at = 0;      // quarter notes on the track's clock
    uint32_t frame = 0; // frames into the block it landed in
    uint8_t pad = 0;    // the source's own pad, 0..15
    bool down = false;
};

// A stretch of one track's clock. The clock is the track's own: quarter notes since its pattern began playing (the
// sequencer's 96 ticks a quarter, swing and all, so a hit lands where a pattern's note on the same tick would), running
// on through the pattern's loops, so a groove of two bars repeats through a pattern of four. A new pattern, Play,
// Locate or a song clip starts it again, which the span after says (`moved`).
struct LiveSpan {
    unsigned track = 0;
    double start = 0, end = 0;       // [start, end), quarter notes; end >= start
    double tempo = 120;              // beats a minute
    double length = 0;               // the pattern playing, quarter notes on this clock; 0: not said
    bool running = false;            // the transport plays, any count-in over; false: it stopped (said once)
    bool moved = false;              // running, and the clock does not carry on from the last span: a start or a jump
    const LivePad* pads = nullptr;   // the source's pads since the last span, in the order they landed
    unsigned pad_count = 0;
};

// Where the source's hits go: `at` in [start, end) of the span asked for, `note` a MIDI note the kit's pad note map
// finds a pad for (none, or an empty pad: silent, as on the Live 3), velocity 1..127, `length` in quarter notes.
class LiveOut {
public:
    virtual void hit(double at, int note, int velocity, double length) = 0;
protected:
    ~LiveOut() = default;
};

class LiveSource {
public:
    virtual ~LiveSource() = default;
    // Audio thread, never allocating, locking or waiting. True where every hit the source sounded on this track must
    // end now (it stopped, or jumped): the hits it gives in this same call are kept.
    virtual bool run(const LiveSpan& span, LiveOut& out) = 0;
};

} // namespace melodee
