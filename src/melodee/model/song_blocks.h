// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include "melodee/model/project.h"
#include "melodee/model/scales.h"
#include "melodee/model/scene_links.h"
#include "melodee/model/sequence_columns.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

// Found OS 0.10.10, Stage 3a: the Song as blocks (the Sequences and Song mockup's screen 6, settled by Worn PK on
// 2026-11-29: "All picks are fine"). The song is a list of blocks, each one sequence and its repeats (a 4-bar sequence
// played 4 times is one 16-bar block), end to end from bar 1, as on the old MPC's Song mode. The blocks are what the
// project keeps (SBLK); the clips, markers and tempo lane Melodee's Song plays, mixes down, exports as stems and as an
// MPC 3 project are laid out from them (lay_out_blocks()) on every edit and on open, so all of that works as it did:
// - a track gets a clip in a block's bars where its pattern of that sequence has something to play (notes, an audio
//   take, or Generate live there); a track muted in the sequence gets a muted clip; one with nothing there, none;
// - the tempo lane steps to each block's sequence's tempo on its first bar (a point on bar 1 always, so the song never
//   plays at the tempo of whatever sequence is in hand);
// - a marker on each block's first bar, the sequence's name or SEQ n;
// - LOOP loops the bars of a run of blocks (Song::loop_block and loop_blocks; Found OS 0.10.21, Stage 3b);
// - the punch-ins played while the song ran, each kept with its block (Song::block_fx), at their bars from its first bar
//   (Found OS 0.10.21, Stage 3b).
// A clip is at most 16 bars where a pass of its sequence fits in 16 (older builds read a clip as 16 bars at most), whole
// passes each, so a file saved here plays the same in Found OS 0.10.9.
namespace melodee {

// K2 REPEATS: how many times a block plays at most. Found OS 0.10.21 (Worn PK on the unit, 2026-12-06: "K2 has too many
// repeats so it was tough to dial in 2. Let's keep the max to 10"); 0.10.10's helper had x99. A block saved with more
// keeps its number until K2 is turned (Claude's call): the file reads up to song_bars.
constexpr unsigned block_repeats_most = 10;

// What a block of sequence n lays out (sequence_facts()): its length in whole bars, the tracks with something to play
// there and those of them muted there (a bit a track), its tempo (tenths of a BPM) and its name.
struct SequenceFacts {
    uint16_t bars = blank_sequence_bars;
    uint16_t plays = 0, muted = 0;
    uint16_t tempo = 1200;
    char name[sizeof(Scene::name)] {};
};
static_assert(track_count <= 16, "a bit a track");

// Whether track t plays something in sequence n: notes or an audio take in its pattern n, or Generate live there.
inline bool sequence_plays(const Project& project, const PatternBank& bank, unsigned t, unsigned n) {
    const auto& track = project.tracks[t % track_count];
    if (!track.used()) return false;
    if (!bank.at[t % track_count][n % pattern_count].empty()) return true;
    return generate_pads(track) && !track.generate.printed.test(n % pattern_count);
}

// Sequence n as a block lays it out. One never made (sequence_blank()) is what picking it makes: 4 bars at the home
// tempo with nothing in them.
inline SequenceFacts sequence_facts(const Project& project, const PatternBank& bank, unsigned n) {
    n %= pattern_count;
    SequenceFacts f;
    std::memcpy(f.name, project.scenes[n].name, sizeof f.name);
    f.name[sizeof f.name - 1] = 0;
    f.tempo = uint16_t(std::clamp(project.scene_tempo(n), 300u, 3000u));
    if (sequence_blank(project, bank, n)) return f;
    const uint32_t bar = std::max(project.bar_ticks(), 1u);
    f.bars = uint16_t(std::max<uint32_t>(whole_bars(sequence_ticks(bank, n), bar, project.max_length()) / bar, 1));
    for (unsigned t = 0; t < track_count; ++t) {
        if (!sequence_plays(project, bank, t, n)) continue;
        f.plays = uint16_t(f.plays | 1u << t);
        if (scene_muted(project.tracks[t], n)) f.muted = uint16_t(f.muted | 1u << t);
    }
    return f;
}

// Every sequence's facts, worked out once each as they are asked for.
struct FactsCache {
    const Project& project;
    const PatternBank& bank;
    std::array<SequenceFacts, pattern_count> facts {};
    std::array<bool, pattern_count> known {};
    FactsCache(const Project& p, const PatternBank& b) : project(p), bank(b) {}
    const SequenceFacts& operator()(unsigned n) {
        n %= pattern_count;
        if (!known[n]) { facts[n] = sequence_facts(project, bank, n); known[n] = true; }
        return facts[n];
    }
};

// The song's length in bars and block b's first bar, by the blocks.
template <class Facts> unsigned block_bars(const SongBlock& block, Facts&& facts_of) {
    return unsigned(std::max<uint16_t>(facts_of(block.sequence).bars, 1)) * std::max<uint16_t>(block.repeats, 1);
}
template <class Facts> unsigned block_start(const Song& song, unsigned b, Facts&& facts_of) {
    unsigned bar = 0;
    for (unsigned k = 0; k < b && k < song.block_count; ++k) bar += block_bars(song.blocks[k], facts_of);
    return bar;
}
template <class Facts> unsigned blocks_length(const Song& song, Facts&& facts_of) { return block_start(song, song.block_count, facts_of); }

// What lay_out_blocks() found no room for.
enum class SongRoom : uint8_t { Fits, Bars, Clips, Tempos };

// The lanes alone (clips, markers, tempo lane, loop, the song's punches), field by field: whether two songs play and show
// the same.
inline bool same_lanes(const Song& a, const Song& b) {
    if (a.count != b.count || a.marker_count != b.marker_count || !(a.tempo == b.tempo) || a.loop_start != b.loop_start || a.loop_end != b.loop_end
        || a.punch_count != b.punch_count)
        return false;
    for (unsigned n = 0; n < a.count; ++n) {
        const auto &x = a.clips[n], &y = b.clips[n];
        if (x.track != y.track || x.pattern != y.pattern || x.bar != y.bar || x.bars != y.bars || x.muted != y.muted) return false;
    }
    for (unsigned n = 0; n < a.marker_count; ++n)
        if (a.markers[n].bar != b.markers[n].bar || std::strncmp(a.markers[n].name, b.markers[n].name, sizeof(Marker::name))) return false;
    for (unsigned n = 0; n < a.punch_count; ++n) {
        const auto &x = a.punches[n], &y = b.punches[n];
        if (x.bar != y.bar || x.step != y.step || x.length != y.length || x.kind != y.kind || x.target != y.target || x.depth != y.depth) return false;
    }
    return true;
}

// The song's lanes laid out from its blocks into `song` (its blocks, their punch-ins and the rest as they are). Where
// they do not fit (past song_bars, song_clips or the tempo lane's points) what ran out is returned, and nothing changes;
// with `partial` the lanes are laid out as far as they fit (the blocks after are silent; none is taken out), as a
// sequence lengthened under the song, or a file, leaves them. Markers past song_markers are left out (they only name
// the place bar's bars). Found OS 0.10.21: the loop runs from loop_block's first bar to the end of its last block (as
// far as they are laid out), and each block's punch-ins go into the song's punches at their bars from its first bar; one
// past the block's end (its repeats or its sequence made shorter since) stays with the block, unplayed, until the block
// is long enough again (Claude's call: nothing recorded is lost to an edit).
template <class Facts> SongRoom lay_out_blocks(Song& song, Facts&& facts_of, bool partial = false) {
    Song out = song;
    SongRoom room = SongRoom::Fits;
    out.count = 0;
    out.marker_count = 0;
    out.tempo = TempoLane {};
    out.loop_start = out.loop_end = 0;
    out.punch_count = 0;
    if (out.loop_block >= int(out.block_count)) out.loop_block = -1;
    if (out.loop_block < 0) out.loop_blocks = 1;
    else out.loop_blocks = uint16_t(std::clamp<int>(out.loop_blocks, 1, int(out.block_count) - out.loop_block));
    const int loop_last = out.loop_last();
    unsigned bar = 0, last_tempo = 0;
    for (unsigned b = 0; b < song.block_count && room == SongRoom::Fits; ++b) {
        const auto& block = song.blocks[b];
        const SequenceFacts f = facts_of(block.sequence);
        const unsigned pass = std::max<unsigned>(f.bars, 1), repeats = std::max<unsigned>(block.repeats, 1), bars = pass * repeats;
        if (bar + bars > song_bars) { room = SongRoom::Bars; break; }
        // Its room first, so a block is laid out whole or not at all.
        unsigned clips = 0;
        const unsigned per_clip = pass <= 16 ? std::max(1u, 16 / pass) : 1; // whole passes, 16 bars at most where one fits
        for (unsigned t = 0; t < track_count; ++t) clips += (f.plays >> t & 1u) ? (repeats + per_clip - 1) / per_clip : 0;
        if (out.count + clips > song_clips) { room = SongRoom::Clips; break; }
        if ((!b || f.tempo != last_tempo) && out.tempo.at_bar(bar) < 0 && out.tempo.count >= song_tempo_points) { room = SongRoom::Tempos; break; }
        for (unsigned t = 0; t < track_count; ++t) {
            if (!(f.plays >> t & 1u)) continue;
            for (unsigned r = 0; r < repeats; r += per_clip) {
                Clip& c = out.clips[out.count++];
                c.track = uint8_t(t);
                c.pattern = uint8_t(block.sequence % pattern_count);
                c.bar = uint16_t(bar + r * pass);
                c.bars = uint16_t(std::min(per_clip, repeats - r) * pass);
                c.muted = (f.muted >> t & 1u) != 0;
            }
        }
        if (out.marker_count < out.markers.size()) {
            Marker& m = out.markers[out.marker_count++];
            std::memset(m.name, 0, sizeof m.name);
            m.bar = uint16_t(bar);
            if (f.name[0]) std::memcpy(m.name, f.name, std::min(sizeof m.name, sizeof f.name) - 1);
            else std::snprintf(m.name, sizeof m.name, "SEQ %u", unsigned(block.sequence % pattern_count) + 1);
        }
        if (!b || f.tempo != last_tempo) out.tempo.set(bar, f.tempo, false);
        last_tempo = f.tempo;
        if (int(b) == out.loop_block) out.loop_start = uint16_t(bar);
        if (out.loop_block >= 0 && int(b) >= out.loop_block && int(b) <= loop_last) out.loop_end = uint16_t(bar + bars);
        for (unsigned n = 0; n < song.block_fx_count; ++n) { // its punch-ins, from its first bar
            const auto& fx = song.block_fx[n];
            if (fx.block == b && fx.bar < bars && out.punch_count < out.punches.size()) out.punches[out.punch_count++] = fx.at(bar);
        }
        bar += bars;
    }
    if (room != SongRoom::Fits && !partial) return room;
    if (out.loop_end <= out.loop_start) out.loop_start = out.loop_end = 0; // its first block not laid out: no loop heard
    song.count = out.count; song.clips = out.clips;
    song.marker_count = out.marker_count; song.markers = out.markers;
    song.tempo = out.tempo;
    song.loop_start = out.loop_start; song.loop_end = out.loop_end; song.loop_block = out.loop_block; song.loop_blocks = out.loop_blocks;
    song.punch_count = out.punch_count; song.punches = out.punches;
    return room;
}
inline SongRoom lay_out_blocks(Project& project, const PatternBank& bank, bool partial = false) {
    FactsCache facts(project, bank);
    return lay_out_blocks(project.song, facts, partial);
}

// What track t hears in song bar b as the engine plays the lanes (EngineHost::clips_at_bar): the clip there, unmuted
// and of a pattern with something to play, as (its pattern, where in it the bar starts); {-1, 0} nothing.
template <class Facts> std::pair<int, uint32_t> lane_heard(const Song& song, const PatternBank& bank, unsigned t, unsigned b, unsigned bar_ticks, Facts&& facts_of) {
    const int c = song.clip_at(t, b);
    if (c < 0) return {-1, 0};
    const auto& clip = song.clips[size_t(c)];
    if (clip.muted || !(facts_of(clip.pattern).plays >> t & 1u)) return {-1, 0};
    const uint32_t length = std::max<uint32_t>(bank.at[t % track_count][clip.pattern % pattern_count].length, 1);
    return {int(clip.pattern), uint32_t((uint64_t(b - clip.bar) * bar_ticks) % length)};
}

// An older song's clips as blocks (Stage 3a: an old clip-lane song that reads as blocks becomes blocks): from bar 1, runs
// of bars where every clip heard is one sequence's pattern (a bar with none heard: every clip there), each a whole
// number of that sequence's passes, consecutive passes of one sequence one block. True, with the blocks in `out`, when
// they lay out (lay_out_blocks()) to play what the clips played, every track bar by bar, each from the same place in its
// pattern; an empty song is no blocks. False (a gap, two sequences at once, a run that is not whole passes, a track
// heard where its sequence keeps it silent or muted, or the other way round): it does not read as blocks. Tempo and
// markers are not compared (each block plays at its sequence's tempo, and is named by it).
inline bool blocks_from_lanes(const Project& project, const PatternBank& bank, std::vector<SongBlock>& out) {
    out.clear();
    const Song& song = project.song;
    if (!song.count) return true;
    FactsCache facts(project, bank);
    const unsigned end = song.length(), bar_ticks = std::max(project.bar_ticks(), 1u);
    auto heard_pattern = [&](const Clip& c) { return !c.muted && (facts(c.pattern).plays >> c.track & 1u); };
    // The sequence bar b belongs to: its heard clips', else its clips'; -1 when they disagree, -2 when there are none.
    auto sequence_at = [&](unsigned b) {
        int heard = -2, any = -2;
        for (unsigned n = 0; n < song.count; ++n) {
            const auto& c = song.clips[n];
            if (b < c.bar || b >= c.end()) continue;
            int& into = heard_pattern(c) ? heard : any;
            if (into == -2) into = c.pattern;
            else if (into != c.pattern) into = -1;
        }
        if (heard != -2) return heard;
        return any;
    };
    for (unsigned bar = 0; bar < end;) {
        const int n = sequence_at(bar);
        if (n < 0) return false; // two at once, or a gap
        const unsigned pass = std::max<unsigned>(facts(unsigned(n)).bars, 1);
        if (bar + pass > end) return false;
        for (unsigned b = bar + 1; b < bar + pass; ++b) {
            const int m = sequence_at(b);
            if (m != n && m != -2) return false;
        }
        if (!out.empty() && out.back().sequence == unsigned(n) && out.back().repeats < song_bars) ++out.back().repeats;
        else {
            if (out.size() == song_blocks) return false;
            SongBlock block;
            block.sequence = uint8_t(n);
            out.push_back(block);
        }
        bar += pass;
    }
    Song laid = song;
    laid.block_count = uint16_t(out.size());
    std::copy(out.begin(), out.end(), laid.blocks.begin());
    laid.loop_block = -1;
    if (lay_out_blocks(laid, facts) != SongRoom::Fits) return false;
    const unsigned bars = std::max(end, laid.length());
    for (unsigned t = 0; t < track_count; ++t)
        for (unsigned b = 0; b < bars; ++b)
            if (lane_heard(song, bank, t, b, bar_ticks, facts) != lane_heard(laid, bank, t, b, bar_ticks, facts)) return false;
    return true;
}

// Found OS 0.10.21 (Stage 3b): the song's punches as an older build kept them (Song::punches, at their bars) given to
// the blocks they fall in now: each to the block whose bars hold its start, timed from that block's first bar. One that
// falls in no block (past the song's end) is dropped. The block FX there before are replaced. Returns how many dropped.
template <class Facts> unsigned punches_onto_blocks(Song& song, Facts&& facts_of) {
    song.block_fx_count = 0;
    unsigned dropped = 0;
    for (unsigned n = 0; n < song.punch_count; ++n) {
        const auto& e = song.punches[n];
        unsigned first = 0;
        int holds = -1;
        for (unsigned b = 0; b < song.block_count && holds < 0; ++b) {
            const unsigned bars = block_bars(song.blocks[b], facts_of);
            if (e.bar >= first && e.bar < first + bars) holds = int(b);
            else first += bars;
        }
        if (holds < 0) { ++dropped; continue; }
        BlockPunch fx;
        fx.block = uint16_t(holds);
        fx.bar = uint16_t(e.bar - first);
        fx.step = e.step; fx.length = e.length; fx.kind = e.kind; fx.target = e.target; fx.depth = e.depth;
        if (!song.add_block_fx(fx)) ++dropped;
    }
    return dropped;
}

// Found OS 0.10.21 (Stage 3b; Claude's calls of 2026-12-02 for the block FX, Worn PK's "Yes" to keeping them with the
// block): the block FX as the blocks change (shell/song_jobs.cpp). A block put in at `at` (those from it on one place
// later); block b taken out, its FX with it (ERASE); the block at `from` moved to `to` (MOVE); block `from`'s FX copied
// onto block `to` (COPY: false, and nothing copied, with no room for them all).
inline void fx_block_in(Song& song, unsigned at) {
    for (unsigned n = 0; n < song.block_fx_count; ++n) if (song.block_fx[n].block >= at) ++song.block_fx[n].block;
}
inline void fx_block_out(Song& song, unsigned b) {
    unsigned kept = 0;
    for (unsigned n = 0; n < song.block_fx_count; ++n) {
        BlockPunch fx = song.block_fx[n];
        if (fx.block == b) continue;
        if (fx.block > b) --fx.block;
        song.block_fx[kept++] = fx;
    }
    for (unsigned n = kept; n < song.block_fx_count; ++n) song.block_fx[n] = BlockPunch {};
    song.block_fx_count = uint16_t(kept);
}
inline void fx_block_moved(Song& song, unsigned from, unsigned to) {
    for (unsigned n = 0; n < song.block_fx_count; ++n) {
        auto& b = song.block_fx[n].block;
        if (b == from) b = uint16_t(to);
        else if (from < to && b > from && b <= to) --b;
        else if (to < from && b >= to && b < from) ++b;
    }
}
inline unsigned fx_on_block(const Song& song, unsigned b) {
    unsigned k = 0;
    for (unsigned n = 0; n < song.block_fx_count; ++n) k += song.block_fx[n].block == b;
    return k;
}
inline bool fx_block_copied(Song& song, unsigned from, unsigned to) {
    if (song.block_fx_count + fx_on_block(song, from) > song.block_fx.size()) return false;
    const unsigned count = song.block_fx_count;
    for (unsigned n = 0; n < count; ++n)
        if (song.block_fx[n].block == from) { BlockPunch fx = song.block_fx[n]; fx.block = uint16_t(to); song.add_block_fx(fx); }
    return true;
}

// Found OS 0.10.21 (Stage 3b; Claude's calls, open to Worn PK's review): LOOP over a run of blocks as the blocks change.
// The loop keeps its number of blocks and slides along with the pick, so the picked block is always in it (as 0.10.10's
// one-block loop followed the pick). A block put in inside the run joins it, one put in before it moves it on; a block
// taken out of it leaves it (shell/song_jobs.cpp moves a loop left with none to the block picked then).
inline void loop_block_in(Song& song, unsigned at) {
    if (song.loop_block < 0) return;
    if (int(at) <= song.loop_block) ++song.loop_block;
    else if (int(at) <= song.loop_last()) ++song.loop_blocks;
}
// False when block b was the loop's only one (the caller moves it on).
inline bool loop_block_out(Song& song, unsigned b) {
    if (song.loop_block < 0) return true;
    if (int(b) < song.loop_block) { --song.loop_block; return true; }
    if (int(b) > song.loop_last()) return true;
    if (song.loop_blocks > 1) { --song.loop_blocks; return true; }
    return false;
}
inline void loop_follow(Song& song, unsigned pick) {
    if (song.loop_block < 0 || !song.block_count) return;
    const int n = std::clamp<int>(song.loop_blocks, 1, int(song.block_count));
    int first = song.loop_block;
    if (int(pick) < first) first = int(pick);
    else if (int(pick) > first + n - 1) first = int(pick) - n + 1;
    song.loop_block = int16_t(std::clamp(first, 0, int(song.block_count) - n));
    song.loop_blocks = uint16_t(n);
}
// LOOP held and the encoder turned (Worn PK, 2026-12-06: the mockup's question 3, "interface makes sense"): the loop
// stretched from the picked block over the next blocks (`way` > 0) or the previous ones (< 0), a block a detent. The
// picked block is one end and the other moves, past the picked block to its other side if turned on. With no loop, or
// one the picked block is not an end of, it starts as the picked block alone.
inline void loop_stretch(Song& song, unsigned pick, int way) {
    if (!song.block_count) return;
    pick = std::min<unsigned>(pick, song.block_count - 1u);
    int far = int(pick);
    if (song.loop_block == int(pick)) far = song.loop_last();
    else if (song.loop_block >= 0 && song.loop_last() == int(pick)) far = song.loop_block;
    far = std::clamp(far + way, 0, int(song.block_count) - 1);
    song.loop_block = int16_t(std::min(far, int(pick)));
    song.loop_blocks = uint16_t(std::abs(far - int(pick)) + 1);
}

// Found OS 0.10.10: an opened project's song as blocks (the shell's open, Shell::lights(); --sequence-convert). A song
// already blocks (SBLK) is as it is; an older one (clips, no blocks) that reads as blocks becomes them, its loop kept
// where it is one block's bars; one that does not opens empty (`opened.song_cleared`: the shell keeps the file as it
// was beside it before its first save, ProjectStore::keep_original). Found OS 0.10.21: its punches go to the blocks
// they fall in (punches_onto_blocks(); one in no block is dropped, `opened.song_fx_dropped`).
// A project too big to convert (not `owned`) keeps its song as it came.
inline void open_song_blocks(Project& project, const PatternBank& bank, SequenceOpen& opened) {
    auto& song = project.song;
    if (!project.owned || song.blocks_on) return;
    std::vector<SongBlock> blocks;
    const bool reads = blocks_from_lanes(project, bank, blocks);
    const bool had = song.count > 0;
    Song next = song;
    next.blocks_on = true;
    next.block_count = 0;
    next.loop_block = -1;
    if (reads) {
        next.block_count = uint16_t(blocks.size());
        std::copy(blocks.begin(), blocks.end(), next.blocks.begin());
        FactsCache facts(project, bank);
        int first = -1; // Found OS 0.10.21: a loop over several whole blocks is kept too
        for (unsigned b = 0, from = 0; b < next.block_count && song.looping(); ++b) {
            const unsigned end = from + block_bars(next.blocks[b], facts);
            if (from == song.loop_start) first = int(b);
            if (first >= 0 && end == song.loop_end) { next.loop_block = int16_t(first); next.loop_blocks = uint16_t(int(b) - first + 1); break; }
            from = end;
        }
    }
    FactsCache facts(project, bank);
    const unsigned punches = next.punch_count;
    unsigned dropped = punches_onto_blocks(next, facts);
    if (lay_out_blocks(next, facts) != SongRoom::Fits) {
        next.block_count = 0; next.loop_block = -1; next.block_fx_count = 0; dropped = punches;
        lay_out_blocks(next, facts);
    }
    song = next;
    opened.song_blocks = song.block_count;
    opened.song_cleared = had && !reads;
    opened.song_fx = punches - dropped;
    opened.song_fx_dropped = dropped;
}

} // namespace melodee
