// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/model/tempo_lane.h"
#include "melodee/model/chop_slices.h"
#include "melodee/model/compressor.h"
#include "melodee/model/knob_fx.h"
#include "melodee/model/limits.h"
#include "melodee/model/looper.h"
#include "melodee/model/midi_config.h"
#include "melodee/model/midi_track.h"
#include "melodee/model/modulators.h"
#include "melodee/model/pad_fx.h"
#include "melodee/model/progression_data.h"
#include "melodee/model/pattern.h"
#include "melodee/model/sampler.h"
#include "melodee/model/slot_table.h"
#include "melodee/model/strip.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <iterator>
#include <cstdint>
#include <cstring>

// A Melodee project as plain data: sixteen tracks, each with an engine and
// its sound, a mix strip and sixteen patterns. No threads, no I/O; the shell
// owns one copy on the MIDI thread and the engine host mirrors the patterns.
namespace melodee {

// The engines a track can load. Only those with `available` set in their
// EngineInfo can be picked yet.
// Midi plays an external instrument (docs/MIDI_TRACKS.md); files keep it in
// MIDT, TRAK says None, so older builds load the track empty.
// The numbers are what project files keep. 1-5 were the built-in synths and
// drum kit (PROPHET, FM6, CZ, SID, the 909), gone since the synths became
// plug-ins of their own: a file's track of one opens as that plug-in or empty
// (legacy_engine below, model/project_file.cpp).
// Keygroup: one sampled instrument (an .sfz, an MPC keygroup, an .exs, a
// DecentSampler preset, an .sf2 preset, or one WAV across the keys) on pad 1 of
// the sampler, its notes MIDI notes (engine/sampler.h keyed); files keep it in
// KGRP, TRAK says None, so older builds load the track empty.
// Audio (freeze plan F3, model/audio_track.h): records its input into its patterns and plays their takes; files keep
// it in AUDT, TRAK says None.
enum class EngineKind : uint8_t { None = 0, Sampler = 6, Midi = 7, Plugin = 8, Keygroup = 9, Audio = 10, Count = 11 };

// What TRAK's engine number meant before the synths left Melodee. PROPHET,
// CZ and SID tracks open as PLUGIN tracks on Melodee Poly, PD and Chip (the
// same voices, now Open MPC plug-ins of their own), their values as the
// plug-in's state; FM6 and 909 tracks open empty, their patterns kept.
namespace legacy_engine {
constexpr uint8_t prophet = 1, fm6 = 2, cz = 3, sid = 4, kit909 = 5;
}

// Every pattern of every track (their events on the heap).
struct PatternBank {
    std::array<std::array<Pattern, pattern_count>, track_count> at;
    // Every pattern empty again (project.cpp), as `bank = PatternBank {}` was, on which GCC 11 spent minutes at -O2
    // inline.
    void clear();
};

struct ModRoute {
    uint8_t source = 0, destination = 0; // ModSource, ModDest (model/mod_matrix.h); 0: none
    int8_t amount = 0;                   // -100..100
    bool used() const { return source && destination; }
};

// One effect in a chain: its kind (EffectKind; 0 none) and its six values. Roadmap P4: a Compressor or Gate may be
// keyed by another track or bus (`key`, fx_key_*), kept in the file's FXKY.
struct EffectSlot {
    constexpr EffectSlot(uint8_t kind = 0, bool bypass = false, std::array<int16_t, 6> params = {}, uint8_t key = 0)
        : kind(kind), bypass(bypass), params(params), key(key) {}
    uint8_t kind = 0;
    bool bypass = false;
    std::array<int16_t, 6> params {};
    uint8_t key = 0; // 0 itself; else fx_key_track(t), fx_key_bus(b) or fx_key_sub(s)
    bool used() const { return kind != 0; }
};
// What keys a Compressor or Gate (roadmap P4) or a mixer strip's compressor: itself (0), a track (1-16), a bus (17-20)
// or a submix (21-28). fx_keys: the keys a page offers so far (none, the tracks and the buses); fx_key_count: every
// key a file or the engine takes.
constexpr uint8_t fx_key_track(unsigned track) { return uint8_t(1 + track % 16); }
constexpr uint8_t fx_key_bus(unsigned bus) { return uint8_t(17 + bus % 4); }
constexpr unsigned fx_keys = 21;
constexpr uint8_t fx_key_sub(unsigned sub) { return uint8_t(fx_keys + sub % sub_count); }
constexpr unsigned fx_key_count = fx_keys + sub_count;
constexpr bool fx_key_is_track(unsigned key) { return key >= 1 && key <= 16; }
constexpr bool fx_key_is_bus(unsigned key) { return key >= 17 && key < fx_keys; }
constexpr bool fx_key_is_sub(unsigned key) { return key >= fx_keys && key < fx_key_count; }
static_assert(fx_key_count - 1 == strip_key_most, "model/strip.h strip_set() takes the same keys");
constexpr bool fx_keyable(uint8_t kind) { return kind == 25 || kind == 26; } // EffectKind::Compressor, Gate (engine/effect_info.h checks)
// A chain's slots stay packed from the front; `size` of them may be used.
struct Chain {
    std::array<EffectSlot, max_slots> slots {};
    uint8_t size = max_slots;
    unsigned count() const { unsigned n = 0; while (n < size && slots[n].used()) ++n; return n; }
};
struct Bus {
    Chain fx;
    uint8_t level = 70; // the return, 0..100
    Strip strip;        // after its chain (model/strip.h)
    bool mute = false;  // the mixer: its return silent
};
// Chains are numbered for commands: tracks 0-15, buses 16-19, master 20, the Looper's L1-L4 21-24, the submixes
// 25-32 (sub_chain; past chain_count, which counts the chains as they were before the mixer), then each kit pad's.
constexpr unsigned bus_chain(unsigned bus) { return track_count + bus; }
constexpr unsigned master_chain = track_count + bus_count;
// The mixer's strips are numbered for files and commands: tracks 0-15, buses 16-19 and the master 20 as their
// chains, then the input and the submixes (not chain numbers: those go on to the Looper's).
constexpr unsigned strip_input = master_chain + 1;
constexpr unsigned strip_sub(unsigned sub) { return strip_input + 1 + sub % sub_count; }
constexpr unsigned strip_channels = strip_input + 1 + sub_count;
constexpr unsigned loop_chain(unsigned loop) { return master_chain + 1 + loop; }
constexpr bool is_loop_chain(unsigned n) { return n > master_chain && n < master_chain + 1 + loop_tracks; }
constexpr unsigned sub_chain(unsigned sub) { return chain_count + sub % sub_count; }
constexpr bool is_sub_chain(unsigned n) { return n >= chain_count && n < chain_count + sub_count; }
constexpr unsigned mix_chain_count = chain_count + sub_count; // every chain but the kit pads'
// Each sampler pad's own chain follows: pad_chain(track, pad).
constexpr unsigned pad_chain_base = mix_chain_count;
constexpr unsigned pad_chain(unsigned track, unsigned pad) { return pad_chain_base + track * sampler_pads + pad; }
// The kit's pad chains, four slots each.
struct PadChains {
    std::array<Chain, sampler_pads> at;
    PadChains() { for (auto& c : at) c.size = pad_slots; }
};

struct Mix {
    uint8_t level = 100; // 0..127, 100 is unity
    int8_t pan = 0;      // -50 (left) .. 50 (right)
    uint8_t send = 0;    // a loop track's one send, 0..100, into `bus` (a track has one into each bus: `sends`)
    uint8_t bus = 0;     // 0..3: A-D
    bool mute = false, solo = false;
    std::array<uint8_t, 4> sends {}; // a track's send into each bus A-D, 0..100 (round 2: four sends a track)
    uint8_t out = 0; // a track's output: 0 the master, out_sub(s) submix s (a submix itself plays into the master)
};
constexpr uint8_t out_master = 0;
constexpr uint8_t out_sub(unsigned sub) { return uint8_t(1 + sub % sub_count); }

// A submix (melodee-sample docs/MIXER_PLAN.md): a stereo group that tracks play into in place of the master
// (Mix::out). Like a track it has a strip, a chain, a level, pan, mute, solo and four sends; it plays into the master.
struct Submix {
    char name[name_length] {};
    Mix mix;
    Strip strip;
    Chain fx {{}, track_slots};
    // As it comes: the file leaves it out (its strip is the file's STRP, as every strip).
    bool plain() const {
        const Mix m;
        return !name[0] && mix.level == m.level && mix.pan == m.pan && !mix.mute && !mix.solo && mix.sends == m.sends
            && fx.count() == 0 && fx.size == track_slots;
    }
};

// The arrange view: clips of patterns on track lanes over bars, named
// markers, and a loop brace.
struct Clip {
    uint8_t track = 0, pattern = 0;
    uint16_t bar = 0, bars = 1; // from `bar`, for `bars` bars; the pattern repeats inside
    bool muted = false;
    uint16_t end() const { return uint16_t(bar + bars); }
};
struct Marker {
    uint16_t bar = 0;
    char name[12] {};
};
// A punch written into the song: where (a bar and its sixteenth), for how
// many sixteenths, which punch (PunchKind), on what (255 the master, else a
// track) and how deep.
struct SongPunch {
    uint16_t bar = 0;
    uint8_t step = 0, length = 1, kind = 0, target = 255, depth = 100;
};
// Found OS 0.10.10 (Stage 3a; Worn PK, 2026-11-29: "the repeat matches the old MPC workflow"): a block of the song, one
// sequence and how many times it plays (model/song_blocks.h). No padding in it: a song is compared byte for byte.
struct SongBlock {
    uint8_t sequence = 0;
    uint8_t spare = 0;
    uint16_t repeats = 1;
};
static_assert(sizeof(SongBlock) == 4, "a block holds no padding");
// Found OS 0.10.21 (Stage 3b; Worn PK, 2026-12-02: "any punch-in FX that is recorded should stay with the block that it
// was recorded to"): a punch-in played while the song ran (SEQ RECORD on), kept with the block it started in (`block`,
// its place in Song::blocks) and timed from that block's first bar (`bar` counts on through its repeats), so it moves
// with the block. The song's punches (Song::punches, which the engine plays) are laid out from these
// (model/song_blocks.h). No padding in it: a song is compared byte for byte.
struct BlockPunch {
    uint16_t block = 0;
    uint16_t bar = 0; // from the block's first bar
    uint8_t step = 0, length = 1, kind = 0, target = 255, depth = 100, spare = 0;
    SongPunch at(unsigned first_bar) const { return SongPunch {uint16_t(first_bar + bar), step, length, kind, target, depth}; }
};
static_assert(sizeof(BlockPunch) == 10, "a block's punch holds no padding");
struct Song {
    TempoLane tempo; // roadmap P5: tempo changes over the song, stepped or ramped (TMPL)
    std::array<Clip, song_clips> clips {};
    uint16_t count = 0;
    std::array<Marker, song_markers> markers {};
    uint8_t marker_count = 0;
    uint16_t loop_start = 0, loop_end = 0; // bars; no loop when equal
    std::array<SongPunch, song_punches> punches {};
    uint16_t punch_count = 0;
    // Found OS 0.10.10: the song as blocks, end to end from bar 1. With `blocks_on` the clips, markers, tempo lane and
    // loop above are laid out from them (model/song_blocks.h lay_out_blocks()) and never edited apart; off only for a
    // song not read as blocks yet (an older file before the shell opens it) or one a project too big to convert keeps.
    std::array<SongBlock, song_blocks> blocks {};
    uint16_t block_count = 0;
    int16_t loop_block = -1; // LOOP: the first block whose bars loop, -1 none
    // Found OS 0.10.21 (Stage 3b; Worn PK, 2026-12-06: LOOP held and the encoder turned loops several blocks): how many
    // blocks from loop_block the loop runs over, 1 or more.
    uint16_t loop_blocks = 1;
    bool blocks_on = false;
    // Found OS 0.10.21: the punch-ins played while the song ran, each with its block (BlockPunch); with `blocks_on`,
    // `punches` above is laid out from them.
    std::array<BlockPunch, song_punches> block_fx {};
    uint16_t block_fx_count = 0;
    bool add_punch(const SongPunch& p) { if (punch_count == punches.size()) return false; punches[punch_count++] = p; return true; }
    bool add_block_fx(const BlockPunch& p) { if (block_fx_count == block_fx.size()) return false; block_fx[block_fx_count++] = p; return true; }
    // Whether block b carries punch-in FX (the Song page's FX tag and outline).
    bool block_has_fx(unsigned b) const { for (unsigned n = 0; n < block_fx_count; ++n) if (block_fx[n].block == b) return true; return false; }
    // The loop's last block (loop_block when it loops one), or -1 with no loop.
    int loop_last() const { return loop_block < 0 ? -1 : loop_block + int(std::max<uint16_t>(loop_blocks, 1)) - 1; }
    bool block_looped(unsigned b) const { return loop_block >= 0 && int(b) >= loop_block && int(b) <= loop_last(); }
    int clip_at(unsigned track, unsigned bar) const {
        for (unsigned n = 0; n < count; ++n)
            if (clips[n].track == track && bar >= clips[n].bar && bar < clips[n].end()) return int(n);
        return -1;
    }
    // Adds a clip, first cutting away whatever it covers on its lane; false when full.
    bool place(const Clip& c) {
        cut(c.track, c.bar, c.end());
        if (count == clips.size()) return false;
        clips[count++] = c;
        return true;
    }
    void erase(unsigned index) {
        if (index >= count) return;
        for (unsigned n = index + 1; n < count; ++n) clips[n - 1] = clips[n];
        --count;
    }
    // Clears bars [from, to) on a lane, shortening or splitting the clips there.
    void cut(unsigned track, unsigned from, unsigned to) {
        for (unsigned n = 0; n < count;) {
            Clip c = clips[n];
            if (c.track != track || c.end() <= from || c.bar >= to) { ++n; continue; }
            erase(n);
            if (c.bar < from) { Clip head = c; head.bars = uint16_t(from - c.bar); clips[count++] = head; }
            if (c.end() > to && count < clips.size()) { Clip tail = c; tail.bar = uint16_t(to); tail.bars = uint16_t(c.end() - to); clips[count++] = tail; }
        }
    }
    unsigned length() const { unsigned end = 0; for (unsigned n = 0; n < count; ++n) end = std::max<unsigned>(end, clips[n].end()); return end; }
    bool looping() const { return loop_end > loop_start; }

    // Markers: names come from a fixed list until there is a way to type
    // one (open question 9). step_marker() adds one at `bar`, or moves an
    // existing one to the next name; after the last name it goes.
    static constexpr const char* marker_names[] {"INTRO", "VERSE", "CHORUS", "BRIDGE", "DROP", "BREAK", "OUTRO"};
    static constexpr unsigned marker_name_count = sizeof(marker_names) / sizeof(marker_names[0]);
    // The first marker after `bar`, or 0 (no marker can come after a bar and sit at bar 0).
    unsigned next_marker(unsigned bar) const {
        unsigned next = 0;
        for (unsigned m = 0; m < marker_count; ++m)
            if (markers[m].bar > bar && (!next || markers[m].bar < next)) next = markers[m].bar;
        return next;
    }
    int marker_at(unsigned bar) const {
        for (unsigned m = 0; m < marker_count; ++m) if (markers[m].bar == bar) return int(m);
        return -1;
    }
    bool step_marker(unsigned bar) {
        auto set = [](Marker& m, unsigned name) {
            std::fill(std::begin(m.name), std::end(m.name), '\0');
            for (unsigned k = 0; k + 1 < sizeof(m.name) && marker_names[name][k]; ++k) m.name[k] = marker_names[name][k];
        };
        auto name_of = [](const Marker& m) {
            for (unsigned n = 0; n < marker_name_count; ++n) {
                const char* a = marker_names[n]; const char* b = m.name;
                while (*a && *a == *b) { ++a; ++b; }
                if (!*a && !*b) return int(n);
            }
            return -1;
        };
        int at = marker_at(bar);
        if (at >= 0) {
            int next = name_of(markers[size_t(at)]) + 1;
            if (next >= int(marker_name_count)) { // past the last name: the marker goes
                for (unsigned m = unsigned(at) + 1; m < marker_count; ++m) markers[m - 1] = markers[m];
                --marker_count;
            } else {
                set(markers[size_t(at)], unsigned(next));
            }
            return true;
        }
        if (marker_count == markers.size()) return false;
        // A new marker takes the name after the marker before it, or the first.
        int before = -1;
        for (unsigned m = 0; m < marker_count; ++m)
            if (markers[m].bar < bar && (before < 0 || markers[m].bar > markers[size_t(before)].bar)) before = int(m);
        int name = before >= 0 ? name_of(markers[size_t(before)]) + 1 : 0;
        Marker added;
        added.bar = uint16_t(bar);
        set(added, unsigned(std::clamp(name, 0, int(marker_name_count) - 1)));
        markers[marker_count++] = added;
        return true;
    }
};

// Roadmap P5: a scene (a sequence on screen) launches a pattern on each track together on the next bar, with a name
// and a tempo of its own (0: none; tenths of a BPM) taking over on that bar, and a colour (issue 19) its cell and pad
// show (0: none; 1-16 a track colour, ui/shades.h). Which pattern each track plays in it, and whether the track is
// muted in it, is the track's (Track::in_scene and scene_mutes, model/scene_links.h).
// Found OS 0.10 (Worn PK, 2026-11-29: "Once these are set, the user can change the tempo ... for each sequence. they can
// also change the key/scale for a sequence"): a sequence owns its notes (model/sequence_columns.h), and has its own
// tempo (set from the project's home tempo when it is first made; 0 only on one never made, which plays at the home
// tempo), key and scale (scene_home: the project's home key or scale, which it follows). SCNE keeps the key and scale
// after the color, where older builds stop reading.
constexpr uint8_t scene_home = 255;
struct Scene {
    char name[12] {};
    uint16_t tempo = 0;
    uint8_t colour = 0;
    uint8_t root = scene_home, scale = scene_home; // Found OS 0.10: its own key (0 C .. 11 B) and scale, or the project's
    bool own_key() const { return root != scene_home || scale != scene_home; }
    bool plain() const { return !name[0] && !tempo && !colour && !own_key(); }
    void set_name(const char* text) {
        unsigned n = 0;
        for (; n + 1 < sizeof(name) && text[n]; ++n) name[n] = text[n];
        std::fill(name + n, name + sizeof(name), '\0');
    }
};

// Drums: a drum plug-in's or drum machine's pads, as a kit's (model/scales.h pad_note()). Prog: each pad one chord
// of the track's progression (model/progression.h). Files keep the number: new layouts go on the end.
// Render (Found OS): each pad one of Render's chords, made by Render's engine in the project's key (src/melodee/render,
// shell/render_pads.h), on a keygroup or synth track. An older build opens a Render track in Prog (TRAK's clamp).
// Generate (Found OS 0.9, Worn PK 2026-11-28): a kit's, its pads still playing the kit while the product's live source
// (engine/live_source.h; Found OS's Generate, src/melodee/generate) plays the kit's groove on the bar. An older build
// opens a Generate kit in Render (TRAK's clamp), which a kit never plays (model/scales.h render_pads()): a plain kit.
enum class PadLayout : uint8_t { Scale, Chromatic, Chords, Levels, Drums, Prog, Render, Generate, Count };

// Found OS: a track's Render layout, Render for MPC's own controls at Render's own starting values: Lo-fi / Boom Bap
// (genre 3) with Lo-fi's 7th chords (size 1) and Root bass (bass 1), Balanced (dev 1), Humanize Mechanical, Strum Off,
// Direction Up, every row on its first take and every pad as made. The numbers are Render's (render_chords.h's
// words): genre 0..6, size, dev and bass 0..2, hum, strum and dir 0..4, a row's take 0..19, a voicing -50..50.
// Octave and Voice-lead are not kept: they stay at Render's defaults (Worn PK, 2026-11-26). The key and the scale
// are the project's. Saved (RNDR) only where a track's differ from these.
struct RenderSettings {
    std::array<uint8_t, 4> rows {};  // each row of pads' take, the top row (pads 13-16) first, as Render's dials
    uint8_t genre = 3, size = 1, dev = 1, bass = 1, hum = 0, strum = 0, dir = 0;
    std::array<int8_t, 16> voice {}; // each pad's voicing, in steps from the chord as made, pad 1 first
    bool size_touched = false, bass_touched = false; // set by hand: Genre no longer moves it (Render's own picker)
    // Found OS 0.10.31, Render versions (src/melodee/render/versions.h): each pad's, pad 1 first, 0 the chord as dealt,
    // else 1 + family * 4 + step (SUS, COLOR, FLIP). Saved after the fields above, so an older build plays it as dealt.
    static constexpr uint8_t version_codes = 13;
    std::array<uint8_t, 16> version {};
    bool operator==(const RenderSettings& o) const {
        return rows == o.rows && genre == o.genre && size == o.size && dev == o.dev && bass == o.bass && hum == o.hum && strum == o.strum
            && dir == o.dir && voice == o.voice && size_touched == o.size_touched && bass_touched == o.bass_touched && version == o.version;
    }
    bool operator!=(const RenderSettings& o) const { return !(*this == o); }
};

// Found OS 0.9: a kit track's Generate layout, the numbers Generate's own controls keep (src/melodee/generate's
// Settings), at a new Generate's: groove 0..99 (shown + 1), Feel's stop 0..4, and for each of its four drums in its
// order a take 0..20 (0 the groove's own), a density 0..6 (3 as played) and a mute. Plain numbers: what they play is
// the product's. `printed`: the track's patterns whose notes Print or a take wrote (Claude's call for the wiring,
// 2026-11-28), a bit a pattern, where the live source is quiet; a pattern without its bit plays live. Saved (GNRT)
// only where a track's differ from these.
struct GenerateSettings {
    static constexpr unsigned drums = 4;
    static constexpr uint8_t grooves = 100, stops = 5, takes = 21, densities = 7, as_played = 3;
    static constexpr int timings = 40; // Found OS 1.0: Timing either way, in ms
    uint8_t groove = 0, stop = 0;
    std::array<uint8_t, drums> take {};
    std::array<uint8_t, drums> dens {as_played, as_played, as_played, as_played};
    std::array<bool, drums> mute {};
    std::bitset<pattern_count> printed {};
    int8_t timing = 0; // Found OS 1.0: every drum but the kick, this many ms early (-) or late
    bool operator==(const GenerateSettings& o) const {
        return groove == o.groove && stop == o.stop && take == o.take && dens == o.dens && mute == o.mute && printed == o.printed && timing == o.timing;
    }
    bool operator!=(const GenerateSettings& o) const { return !(*this == o); }
};

// Found OS 0.9.1: what a kit track is for (Worn PK, 2026-11-28: "We created Drum and Sample tracks so Drum should
// default to only loading XPM kits ... Sample will be used for building out banks of samples"). A Drum track loads MPC
// kits whole (its browser lists only kits); a Sample track builds banks of samples (its browser lists no kits), and
// keeps FOLLOW on its Stage. Saved (KITK) on every kit track; a kit from before it opens as Drum, unless the track is
// named SAMPLE (Claude's call: 0.8.6 made a Sample track a kit named so). Files keep the number: new kinds on the end.
enum class KitType : uint8_t { Drum, Sample, Count };

constexpr unsigned max_chain = 8; // a track's pattern chain (seq-sheet2 B), patterns in the order played
// A chained pattern in its last bar (`position` ticks into its `length`), when the next is queued for the bar line,
// so it starts as this one ends (a pattern of whole bars, begun on a bar).
inline bool chain_due(int position, uint32_t length, uint32_t bar) { return position >= 0 && length && uint32_t(position) + bar >= length; }

// Fader C (round 2): what the fader learned from the pot turned last on its
// track (model/fader.h). Kept in the file (FADR) by these numbers: a Motion
// lane (an engine parameter, an effect's on the track's chain, a kit pad's
// own value, the mod wheel: shell/bindings.h) or a value of the track's mix.
enum class FaderLearn : uint8_t { None, Lane, Level, Pan, Send };
struct FaderLearned {
    FaderLearn what = FaderLearn::None;
    uint16_t lane = 0;  // Lane: the Motion lane, a kit pad's value on pad 0 (it follows the last pad hit); Send: the bus
    uint8_t engine = 0; // the track's EngineKind as it learned: an engine parameter means nothing to another engine
    uint8_t pot = 0;    // the pot it came from, K1-K3 as 0..2 (the Fader page draws it in that pot's shade)
    bool learned() const { return what != FaderLearn::None; }
};

struct Track {
    EngineKind engine = EngineKind::None;
    uint16_t preset = 0;
    char name[name_length] {};
    bool named = false;   // its name given on the Name sheet (Tracks, Shift + Push): kept when its sound changes
    std::array<int16_t, max_params> params {};
    Mix mix;
    uint8_t pattern = 0;  // the pattern playing
    PadLayout layout = PadLayout::Scale;
    int8_t octave = 2;    // of the lowest pad (Found OS: an instrument's PAD BANK, 0..7 for A..H, model/scales.h); a kit: its 16 Levels in pitch, 2 as it is (-1..7)
    uint8_t last_note = 50;
    std::array<ModRoute, mod_routes> mods {};
    Chain fx {{}, track_slots};
    Strip strip;          // the mixer's strip, after `fx` (model/strip.h)
    PadChains pad_fx;     // a sampler track: each pad's chain (PadFX)
    int8_t transpose = 0; // Shift + Minus / Plus: the pads moved by semitones, -12..12
    // A sampler track's kit (unused by the synth engines).
    std::array<PadSound, sampler_pads> pads {};
    ZoneTrims zone_trims {}; // round 3 "instrument C": its pads' instruments' zones trimmed (model/sampler.h)
    // The trims whose pad holds another sample now (a kit loaded over it): let go.
    void drop_stale_trims() {
        for (auto& z : zone_trims) if (z.used() && pads[z.pad % sampler_pads].sample != z.slot) z = ZoneTrim {};
    }
    uint8_t bank = 0;     // the bank the pads play, 0..7: A-H
    uint8_t last_pad = 0; // the kit pad hit last (0..127): what the pots and Trim edit
    // Mute (mode) on a kit page: kit pads muted, a bit each. A muted pad is not
    // heard, played or sequenced, and keeps its notes.
    std::array<uint64_t, (sampler_pads + 63) / 64> pad_mutes {};
    bool pad_muted(unsigned pad) const { pad %= sampler_pads; return (pad_mutes[pad / 64] >> (pad % 64)) & 1; }
    void set_pad_muted(unsigned pad, bool on) {
        pad %= sampler_pads;
        uint64_t bit = uint64_t(1) << (pad % 64);
        pad_mutes[pad / 64] = on ? pad_mutes[pad / 64] | bit : pad_mutes[pad / 64] & ~bit;
    }
    bool any_pad_muted() const { for (auto m : pad_mutes) if (m) return true; return false; }
    // 16 Levels on a sampler track: one kit pad on all sixteen pads.
    bool levels = false;
    uint8_t levels_pad = 0;
    uint8_t levels_kind = 1; // LevelsKind (model/scales.h): Scale on a new track, as the most played (Kerem)
    // 16 Levels' two ends, pad 1's and pad 16's, for Velocity, Scale, Tune and Filter in LevelsKind's order
    // (velocity 1..127, scale steps, semitones, cutoff 0..100); the pads between go evenly from one to the other.
    // Scale's are kept for older files but unused: it goes up the key from its root.
    std::array<std::array<int8_t, 2>, 4> levels_ends {{{8, 127}, {0, 15}, {-3, 12}, {0, 100}}};
    // Chord: one pad, one chord from the scale (up to four notes).
    bool chord = false, chord_hold = false;
    uint8_t chord_type = 1, chord_voicing = 0, chord_invert = 0;
    // Prog layout: the chords of an MPC 3 progression, one a pad over banks A-C (model/progression.h), moved by
    // prog_shift semitones (K1 KEY, -6..5) and voiced by prog_voicing (K2: ProgVoicing).
    Progression prog;
    int8_t prog_shift = 0;
    uint8_t prog_voicing = 0;
    RenderSettings render; // Found OS: the Render layout's settings (above)
    GenerateSettings generate; // Found OS 0.9: a kit's Generate layout's settings (above)
    // Found OS 0.9: the kit's pad note map (model/sampler.h PadNotes), kept with the track as an MPC program brings it
    // (shell/mpc_program.cpp), so the live source's notes find the pads a fitted kit put them on, as the Live 3 plays
    // them. Akai's chromatic map until a program brings one. Saved (PNOT) only where it differs from that.
    PadNotes pad_notes = chromatic_pad_notes();
    KitType kit_kind = KitType::Drum; // Found OS 0.9.1: a kit's Drum or Sample (above); unused off a kit
    bool sample_kit() const { return engine == EngineKind::Sampler && kit_kind == KitType::Sample; }
    bool drum_kit() const { return engine == EngineKind::Sampler && kit_kind != KitType::Sample; }
    // Note Repeat: every pad held, again on each step of its rate (engine/note_repeat.h).
    bool repeat = false;
    uint8_t repeat_rate = 4; // engine/arp.h, 4 is 1/16
    // Arp: held notes in turn at a rate (Stage's ARP page).
    bool arp = false, arp_latch = false;
    uint8_t arp_mode = 0, arp_rate = 4, arp_octaves = 1, arp_gate = 60; // arp_rate: engine/arp.h, 4 is 1/16
    // The fader (Shift + Pad 9, parity phase 8): its target (model/fader.h; 255
    // until one is picked: the engine's default) and whether it has one at all.
    uint8_t fader_target = 255;
    bool fader_on = true;
    // seq-sheet2 B (round 2): a pattern chain, the patterns tapped in order while Seq is held: each plays once
    // through and the next follows at its end, round again (fewer than two: no chain). chain_at: the one playing.
    std::array<uint8_t, max_chain> chain {};
    uint8_t chain_count = 0, chain_at = 0;
    bool chained() const { return chain_count >= 2; }
    uint8_t chain_ahead(unsigned steps) const { return chain[(chain_at + steps) % std::max<unsigned>(chain_count, 1)]; } // 0: the one playing
    FaderLearned fader_learned; // fader C: the pot it follows, over the target above while there is one
    bool fader_pin = false;     // PIN: what it has stays, whatever pot turns next
    uint8_t wheel = 0;    // the mod wheel as the fader left it, 0..127 (played, not saved)
    int8_t bend = 0;      // a PLUGIN track's pitch bend as the fader left it, -64..63 (played, not saved)
    uint8_t midi_channel = 0; // MIDI Config: 0 none, 1..16 notes on it play this track; its notes go out on it (parity phase 9)
    TrackMidiIn midi_in = TrackMidiIn::Any; // the port its own channel is heard on (MIDC's third byte)
    uint8_t plugin = no_plugin; // a PLUGIN track: the entry of Project::plugins it plays
    uint8_t speed = speed_normal; // its patterns' playback speed (roadmap P1), an index into speeds: x1/2 .. x2
    MidiDevice midi;              // a MIDI track's device name, drum map and SysEx file (roadmap P4, MIDT v3)
    AudioTrackSettings audio;     // an AUDIO track's source and monitor (freeze plan F3, AUDT)
    // Its pattern in each scene (model/scene_links.h): 0 none (the track plays on when the scene launches), n + 1
    // pattern n, scene_off: the track stops. Kept with the track, so a move, copy or clear takes them along.
    std::array<uint8_t, pattern_count> in_scene {};
    // Its mute in each scene, a bit a scene (model/scene_links.h scene_muted): where a scene keeps a pattern or off
    // for the track, launching it sets the mixer mute to the bit. Kept with the track, as in_scene (SEQL v2).
    std::array<uint64_t, (pattern_count + 63) / 64> scene_mutes {};
    bool off = false; // stopped by its scene or SEQ + STOP: its pattern does not play until a launch (SEQL)
    bool used() const { return engine != EngineKind::None; }
    bool is_audio() const { return engine == EngineKind::Audio; }
    // Plays samples off its pads: a kit, or a keygroup (its one sound on pad 1, always its last pad), whose sound
    // pages (trim or zones, tune, envelopes, filter, play) are the same.
    bool sampled() const { return engine == EngineKind::Sampler || engine == EngineKind::Keygroup; }
    // The note a new step gets on Steps: on a kit the pad hit last, else the last note played.
    uint8_t step_note() const { return engine == EngineKind::Sampler ? uint8_t(sampler_first_note + last_pad % sampler_pads) : last_note; }
    void set_name(const char* text) {
        unsigned n = 0;
        for (; n + 1 < name_length && text[n]; ++n) name[n] = text[n];
        std::fill(name + n, name + name_length, '\0');
    }
    // The name of its sound, plug-in or kit, unless it has one of its own (named).
    void name_from(const char* text) { if (!named) set_name(text); }
};

// Time signatures the project can take (Shift + K2 on Patterns), as on the
// MPC: every pattern shares it.
struct TimeSignature { uint8_t beats = 4, unit = 4; };
constexpr TimeSignature time_signatures[] {
    {1, 4}, {2, 4}, {3, 4}, {4, 4}, {5, 4}, {6, 4}, {7, 4}, {8, 4}, {9, 4},
    {3, 8}, {5, 8}, {6, 8}, {7, 8}, {9, 8}, {11, 8}, {12, 8}, {13, 8}, {15, 8},
    {5, 16}, {7, 16}, {9, 16}, {11, 16}, {13, 16}, {15, 16},
};
constexpr unsigned time_signature_count = sizeof(time_signatures) / sizeof(time_signatures[0]);
constexpr unsigned common_time = 3; // 4/4
constexpr unsigned bar_ticks_of(TimeSignature t) { return t.beats * ticks_per_quarter * 4 / t.unit; }

// A plug-in a project uses (Project::plugins): where it is on the card. Its
// state (what the plug-in saves of itself) travels beside the project, in the
// file's PLUG section and the rack (plugin/plugin_rack.h), not in here.
struct PluginRef {
    char path[plugin_path_length] {}; // a .vst3 bundle, a VST2 .so, or an Open MPC plug-in folder; empty: free
    int32_t id = 0;                   // which plug-in of a bundle holding several (its JUCE unique id); 0: its first
    char name[40] {};                 // as the picker named it, for the cards while it is not open
    // TRANSPORT: it hears Play and Stop. Off, it is always told the song is stopped (still the tempo and the place),
    // so a plug-in with a sequencer of its own plays only the notes it is sent.
    bool transport = true;
    // PRESETS: the preset picked last, as "folder/name" ("" none), so its name shows again once the project is opened.
    // Its sound comes back with the plug-in's state; this only finds the row for it.
    char preset[128] {};
    bool used() const { return path[0] != 0; }
};

static_assert(sample_slots >= track_count * sampler_pads * pad_layers, "a sample slot for every layer of every pad");

struct Project {
    // Made in project.cpp alone: inline, GCC 11 spent minutes at -O2 on a Project's construction in each file that
    // made one. Every member is {} or its own default, so a new Project is zeros but for those, as before.
    Project();
    char name[32] = "Untitled";
    // tenths of a BPM. Found OS 0.10: the live tempo, the sequence in hand's (Scene::tempo); root and scale below are
    // its key and scale. The project's own ("home") ones are home_tempo, home_root and home_scale, at the end.
    uint16_t tempo = 1200;
    // BPM per pattern (B2 on Patterns): with seq_tempo on, launching pattern n
    // (any track, or the column) plays at pattern_tempo[n]; 0 is not set yet,
    // which plays at the global tempo. Found OS 0.10: no longer used (each sequence has its own tempo); an older file's
    // are read so its conversion can give them to its sequences (model/sequence_columns.h), then cleared.
    bool seq_tempo = false;
    std::array<uint16_t, pattern_count> pattern_tempo {};
    uint8_t signature = common_time; // index into time_signatures
    uint8_t swing = 50;     // percent, 50 is straight
    uint8_t root = 2;       // 0 C .. 11 B
    uint8_t scale = 0;      // index into scales()
    // Punch (Pad FX): what the punches hit (0 the master, 1 the selected track).
    // Found OS 0.9.2 (Worn PK, 2026-11-29): the bank in view, 0 TIME or 1 TONE (a new project opens on TIME), and each
    // of the 24 punch-ins' own K1-K3 (model/pad_fx.h). Melodee's bank (0 and 1 its own, 2 the MPC's), depth, snap
    // grid and tail are no longer used: they stay as an older file had them and are written back as they were.
    uint8_t punch_target = 0, punch_bank = 2, punch_depth = 100, punch_snap = 2, punch_tail = 0;
    bool punch_quantize = true; // Shift + B3 on Pad FX: while playing, a punch-in starts on the next 16th; off, at once
    PadFxParams pad_fx_params = pad_fx_defaults; // the MPC's Pad FX, K1-K3 each (parity phase 7b; kept as read since 0.9.2)
    uint8_t pad_fx_bank = 0;
    PadFxSettings pad_fx_settings = pad_fx_starts;
    FlexSettings flex {};                        // Flex Beat (Shift + Pad FX)
    std::array<Track, track_count> tracks {};
    KnobFx knob_fx {};         // Knob FX (parity phase 7)
    MasterComp compressor {};  // Shift + Pad 5 (parity phase 7)
    Song song {};              // (Motion is each pattern's own since roadmap P1: Pattern::motion)
    std::array<Bus, bus_count> buses {};
    // Its samples, a slot each (PadSound::sample), in tables that keep only the slots written (model/slot_table.h):
    // samples[n] reads slot n, samples.edit(n) is the slot to write.
    SlotTable<SampleRef> samples {};
    SlotTable<SampleChop> chops {}; // roadmap P3: each sample's chop, as Chop left it (CHOP)
    std::array<PluginRef, max_plugins> plugins {};
    Chain master {{}, master_slots};
    // The Looper (docs/LOOPER.md): its settings, and its four tracks' strips and chains.
    LooperSettings looper {};
    std::array<Mix, loop_tracks> loop_mix {};
    std::array<Chain, loop_tracks> loop_fx = [] { std::array<Chain, loop_tracks> c {}; for (auto& x : c) x.size = track_slots; return c; }();
    // Roadmap P4: LFOs and followers on any lane (MODS), and macros turning several at once (MACR); model/modulators.h.
    std::array<Modulator, modulator_count> modulators {};
    std::array<Macro, macro_count> macros {};
    std::array<Scene, pattern_count> scenes {}; // roadmap P5: each scene's name, tempo and colour (SCNE)
    uint8_t scene = 0; // the scene in hand: launched last; a pattern picked by hand is kept in it (SEQL)
    // The mixer (melodee-sample docs/MIXER_PLAN.md): the submixes, and the strips of the master (after its chain,
    // before the Compressor) and of the input (where the monitored sound joins the mix). Tracks' and buses' strips
    // are their own.
    std::array<Submix, sub_count> subs {};
    Strip master_strip, input_strip;
    bool input_wet = false; // the mixer's input: takes, Audio Recall and the input meter after its strip (else before)
    // Found OS 0.10 (Worn PK, 2026-11-29: "when you start a project a couple of questions pop up. Project Tempo? Project
    // Key? Project Scale?"): the project's own tempo, key and scale, where every sequence starts (HOME in the file).
    uint16_t home_tempo = 1200;
    uint8_t home_root = 2, home_scale = 0;
    // Whether its sequences own their notes (sequence n is pattern n on every track, one length a sequence): every
    // project here, and an older file once converted; false only for an older file that could not be (it is played
    // and written back as it came, model/sequence_columns.h).
    bool owned = true;
    // Found OS 0.10.32 (Worn PK, 2026-12-11): made from his track template (Found OS's shell/track_template.h): tracks
    // 1 to 14 named as his Live 3 and Logic template, each empty until its type is picked (TPLT in the file). False for
    // a project made before, which keeps every older behavior.
    bool templated = false;
    // Found OS 0.10: sequence n's tempo, key and scale as it plays them (its own, else the project's home ones).
    unsigned scene_tempo(unsigned n) const { const unsigned own = scenes[n % pattern_count].tempo; return own ? own : home_tempo; }
    unsigned scene_root(unsigned n) const { const unsigned own = scenes[n % pattern_count].root; return own == scene_home ? home_root : own; }
    unsigned scene_scale(unsigned n) const { const unsigned own = scenes[n % pattern_count].scale; return own == scene_home ? home_scale : own; }
    // A strip by its number (strip_input, strip_sub; tracks, buses and the master as their chains).
    Strip& strip(unsigned n) {
        if (n < track_count) return tracks[n].strip;
        if (n < master_chain) return buses[n - track_count].strip;
        if (n == master_chain) return master_strip;
        if (n == strip_input) return input_strip;
        return subs[(n - strip_sub(0)) % sub_count].strip;
    }
    const Strip& strip(unsigned n) const { return const_cast<Project*>(this)->strip(n); }
    Chain& chain(unsigned n) {
        if (n >= pad_chain_base) { n -= pad_chain_base; return tracks[(n / sampler_pads) % track_count].pad_fx.at[n % sampler_pads]; }
        if (is_sub_chain(n)) return subs[n - chain_count].fx;
        if (is_loop_chain(n)) return loop_fx[n - loop_chain(0)];
        return n < track_count ? tracks[n].fx : n < master_chain ? buses[n - track_count].fx : master;
    }
    const Chain& chain(unsigned n) const { return const_cast<Project*>(this)->chain(n); }
    unsigned used_tracks() const { unsigned n = 0; for (auto& t : tracks) n += t.used(); return n; }
    TimeSignature time_signature() const { return time_signatures[signature % time_signature_count]; }
    unsigned bar_ticks() const { return bar_ticks_of(time_signature()); }
    unsigned beat_ticks() const { return ticks_per_quarter * 4 / time_signature().unit; }
    uint32_t max_length() const { return max_bars * bar_ticks(); }
    // The tempo pattern n plays at (tenths of a BPM). Found OS 0.10: the live tempo (BPM per pattern is gone; each
    // sequence's own tempo goes live as it takes over).
    unsigned tempo_of(unsigned) const { return tempo; }
};

// Whether entry `entry` of Project::plugins is played by a PLUGIN track or sits in a chain (a sampler pad's own chain
// takes none: plugin effects go on tracks, buses, the master and the loop tracks).
// The mixer's settings in `project` that an export to another product's project does not carry: each strip that is
// not flat, each used track sent to a submix, each submix with something of its own (a name, its mix or chain), each
// bus muted. `routes`: the export carries the tracks' outputs and the submixes' level, pan, mute and solo (MPC 3), so
// only a submix's name, sends or chain count. 0: the export plays as Melodee does.
inline unsigned mixer_left_out(const Project& project, bool routes = false) {
    unsigned n = 0;
    for (unsigned c = 0; c < strip_channels; ++c) n += !project.strip(c).flat();
    for (const auto& t : project.tracks) n += !routes && t.used() && t.mix.out != out_master;
    for (const auto& sub : project.subs) {
        if (!routes) { n += !sub.plain(); continue; }
        const Mix m;
        n += sub.name[0] || sub.mix.sends != m.sends || sub.fx.count() > 0;
    }
    for (const auto& bus : project.buses) n += bus.mute;
    if (!routes) // a kit's pads sent to submixes (MPC 3 sends them to its own)
        for (const auto& t : project.tracks)
            if (t.engine == EngineKind::Sampler) for (const auto& pad : t.pads) n += pad.used() && pad.out;
    return n;
}

inline bool plugin_used_by(const Project& project, unsigned entry) {
    for (const auto& t : project.tracks)
        if (t.engine == EngineKind::Plugin && t.plugin == entry) return true;
    for (unsigned n = 0; n < mix_chain_count; ++n)
        for (const auto& s : project.chain(n).slots)
            if (s.kind == plugin_effect_kind && unsigned(s.params[0]) == entry) return true;
    return false;
}

} // namespace melodee
