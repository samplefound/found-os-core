// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include "melodee/model/print.h"
#include "melodee/model/project.h"
#include <array>
#include <cstdint>
#include <string>

// Found OS 0.10, Stage 1: a sequence owns its notes (Worn PK, 2026-11-29: "A Sequence has the same number of bars for
// all 16 tracks within along with the same tempo. You then either copy one Sequence to the next and edit it or you get
// a blank Sequence to start fresh. A new Sequence can have a different length and tempo."). Sequence n is pattern n on
// every track, for good, Melodee's own older columns (keep_columns, model/scene_links.h): its notes are each track's
// pattern n; its name, tempo, key, scale and color are Project::scenes[n]; its mutes each track's scene_mutes bit n.
// No track plays another sequence's pattern, and every track's pattern n is one length, in whole bars. A project here
// keeps Track::in_scene empty (every export then reads columns, export_pattern()); its file says each used sequence
// keeps its own number on every used track (SEQL), so an older build plays the same columns. A file from before
// (no HOME section) converts as it opens (own_sequences()); nothing in it is lost.
namespace melodee {

// A blank sequence (Worn PK, 2026-11-29: "a new sequence uses the project tempo and 4 bars").
constexpr unsigned blank_sequence_bars = 4;

// Whether a pattern holds anything: notes inside its length, an audio take, Motion or kept punches.
bool pattern_holds(const Pattern& p);
// Whether any track's pattern n holds anything.
bool sequence_holds(const PatternBank& bank, unsigned n);
// Whether sequence n is in use: something on a track, or a Scene of its own (a name, tempo, key or color).
bool sequence_used(const Project& project, const PatternBank& bank, unsigned n);
// Whether sequence n is blank: never made (its Scene plain) and nothing on any track. Picking one makes it.
bool sequence_blank(const Project& project, const PatternBank& bank, unsigned n);
// Sequence n's length in ticks: its patterns' (the longest, should one differ).
uint32_t sequence_ticks(const PatternBank& bank, unsigned n);
// `ticks` rounded up to whole bars of `bar` ticks, one bar at least, `most` at most.
uint32_t whole_bars(uint32_t ticks, uint32_t bar, uint32_t most);
// `p` written out to `length` (its own or longer): its notes, Motion and kept punches again every pass of its own
// length from the top, the last pass cut at the new end; a kit lane of its own length loops as it did. What sat hidden
// past its old end (never heard) goes, counted in `hidden`; what finds no room is counted in `dropped`. False (and
// `p` left as it was) when `length` is shorter than its own.
bool write_out(Pattern& p, uint32_t length, unsigned* hidden = nullptr, unsigned* dropped = nullptr);
// Sequence n made blank (picked while blank, or a new project's first): every track's pattern n empty at `bars` bars,
// not Free; its tempo the project's home tempo, its key and scale the project's (scene_home); Generate off on every
// Generate kit (Found OS 0.10.3: GenerateSettings::printed set).
void make_blank(Project& project, PatternBank& bank, unsigned n, unsigned bars = blank_sequence_bars);
// Found OS 0.10.4, START (shell/scene_jobs.cpp): `p` turned `by` ticks earlier round its length, so what was at `by`
// is at its top and what lay before it follows at the end: its notes, Motion points and kept punch-ins (one reaching
// past the end then in two parts, as lay_punch() lays it). A key looping on a length of its own, and anything past the
// end, stay as they are. False when nothing moved.
bool rotate_pattern(Pattern& p, uint32_t by);

// What opening a file did to its sequences (load_project(), own_sequences()).
struct SequenceOpen {
    bool as_was = false;     // asked by a tool (--sequence-convert): an older file read as its build kept it, not converted
    bool older = false;      // a file from before Found OS 0.10 (no HOME): kept byte for byte before its first save
    bool converted = false;  // its sequences own their notes now
    bool refused = false;    // they could not (more than 128 sequences needed): opened as it was
    bool columns = false;    // it was plain columns already (every sequence its own number on every track, one length)
    unsigned sequences = 0;  // sequences in use after it
    unsigned copied = 0;     // patterns copied into a sequence of another number, or into a second one
    unsigned written = 0;    // patterns written out to their sequence's length
    unsigned orphans = 0;    // sequences made for patterns no sequence kept ("From P12")
    unsigned song_moved = 0; // song clips pointed at a new number
    unsigned song_own = 0;   // sequences made for song clips, so each plays as it did ("Song P12")
    unsigned song_inexact = 0; // song clips that could not play exactly as before (no room for a sequence of their own)
    unsigned song_dropped = 0; // song clips of an empty pattern with no empty one left to point at
    unsigned hidden = 0;     // notes past a written-out pattern's old end (never heard) left out
    unsigned dropped = 0;    // notes, Motion points or punches with no room in a written-out pattern
    unsigned conditions = 0; // written-out patterns with trig conditions (their passes now count the longer pattern's)
    unsigned audio = 0;      // written-out patterns with an audio take (it plays once a pass, from the top)
    bool chains = false;     // pattern chains, dropped (each chained pattern has a sequence)
    bool follows = false;    // follow actions, dropped (cut by Worn PK, 2026-11-27)
    bool freeze_off = false; // frozen tracks unfrozen (their prints named the old patterns)
    // Found OS 0.10.10 (model/song_blocks.h open_song_blocks()): the song read as so many blocks, or its clips not read
    // as blocks: it opens empty, and the file as it was is kept beside it before its first save.
    unsigned song_blocks = 0;
    bool song_cleared = false;
    // Found OS 0.10.21 (model/song_blocks.h punches_onto_blocks()): an older file's song punches (at their bars) given to
    // the blocks they fall in, and those that fall in none, dropped (the file as it was is kept beside it before its first
    // save, as for song_cleared).
    unsigned song_fx = 0, song_fx_dropped = 0;
    // Where each of the file's patterns went: the first sequence that holds it now, or -1.
    std::array<std::array<int16_t, pattern_count>, track_count> moved_to {};
    std::string notice() const; // one line for the screen, empty when there is nothing to say
};

// The conversion, Found OS 0.10 (Claude's plan, settled with Worn PK's "Yes, start Stage 1", 2026-11-29: "each
// sequence taking its own copies of the patterns it pointed at, at the length of its longest, with shorter ones
// written out to fill, so nothing he made is lost"). For each sequence the file keeps anything in (a pattern or off for
// a used track, or a name, tempo or color): track t's new pattern n is a copy of the one it kept for t (kept off:
// empty; left to play on, in a sequence that kept other tracks: the one the track was on when saved, empty when it was
// off), every one written out to the longest that holds something, in whole bars; a track with no sound keeps its own
// pattern n. Its name, color and mutes stay (a track it left to play on keeps the mute it was saved with), its tempo
// is its own, else its lead pattern's BPM per pattern where that was on, else the file's. Every pattern holding
// something that no sequence keeps goes to a sequence, those of one number together: its own number when no sequence
// has it, or when the sequence there kept no track (a name or tempo alone, which it keeps, as Melodee read a sequence
// without links), else the first free one, named for it ("From P12"). A sequence with nothing in it is a blank one's
// 4 bars, not Free. The song's clips then point at a
// sequence holding their pattern where it plays exactly as before (it is long enough, or a whole number of its
// passes), else at a sequence made for them ("Song P12", the pattern written out to whole bars and passes). Generate's
// printed patterns, a groove's source and the jams' patterns (moved_to) follow; frozen tracks are unfrozen; chains,
// follow actions and BPM per pattern go. The project's home tempo, key and scale are the file's. Refused (nothing
// changed, `report.refused`) when 128 sequences cannot hold it all.
bool own_sequences(Project& project, PatternBank& bank, PrintTable* prints, SequenceOpen& report);

} // namespace melodee
