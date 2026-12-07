// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#include "melodee/model/sequence_columns.h"
#include "melodee/model/scales.h"
#include "melodee/model/scene_links.h"
#include <algorithm>
#include <bitset>
#include <cstdio>
#include <memory>
#include <vector>

namespace melodee {

bool pattern_holds(const Pattern& p) { return !p.empty() || !p.motion.empty() || !p.punches.empty(); }

bool sequence_holds(const PatternBank& bank, unsigned n) {
    n %= pattern_count;
    for (unsigned t = 0; t < track_count; ++t) if (pattern_holds(bank.at[t][n])) return true;
    return false;
}

bool sequence_used(const Project& project, const PatternBank& bank, unsigned n) {
    return !project.scenes[n % pattern_count].plain() || sequence_holds(bank, n);
}

bool sequence_blank(const Project& project, const PatternBank& bank, unsigned n) { return !sequence_used(project, bank, n); }

uint32_t sequence_ticks(const PatternBank& bank, unsigned n) {
    uint32_t most = 1;
    for (unsigned t = 0; t < track_count; ++t) most = std::max(most, bank.at[t][n % pattern_count].length);
    return most;
}

uint32_t whole_bars(uint32_t ticks, uint32_t bar, uint32_t most) {
    bar = std::max(bar, 1u);
    const uint64_t bars = (uint64_t(std::max(ticks, 1u)) + bar - 1) / bar;
    return uint32_t(std::min<uint64_t>(bars * bar, std::max(most, bar)));
}

bool write_out(Pattern& p, uint32_t length, unsigned* hidden, unsigned* dropped) {
    const uint32_t own = std::max<uint32_t>(p.length, 1);
    if (length < own) return false;
    if (length == own) return true;
    unsigned lost = 0;
    const size_t past = p.events.size() - p.lower(own); // hidden past its end: never heard
    if (hidden) *hidden += unsigned(past);
    p.cut(own);
    const std::vector<Event> events = p.events;
    const std::vector<MotionPoint> points = p.motion;
    const std::vector<PatternPunch> punches = p.punches;
    uint16_t chords = highest_chord(p.events); // Found OS 0.10.25: each pass's chords numbered afresh
    for (uint32_t base = own; base < length; base += own) {
        std::vector<Event> pass;
        for (const auto& e : events) { // in order of tick, so each pass follows the last
            if (base + e.tick >= length) break;
            if (p.own_lane(e.key)) continue; // a kit lane of its own length loops from the top, as it did
            if (p.events.size() + pass.size() >= max_pattern_events) { ++lost; continue; }
            Event copy = e;
            copy.tick = base + e.tick;
            pass.push_back(copy);
        }
        renumber_chords(pass, chords);
        p.events.insert(p.events.end(), pass.begin(), pass.end());
        for (const auto& m : points) {
            if (base + m.tick >= length) break;
            if (p.motion.size() >= motion_points) { ++lost; continue; }
            MotionPoint copy = m;
            copy.tick = base + m.tick;
            p.motion.push_back(copy);
        }
        for (auto e : punches) {
            if (base + e.tick >= length) continue;
            if (p.punches.size() >= max_pattern_punches) { ++lost; continue; }
            e.tick += base;
            e.length = std::min(e.length, length - e.tick); // the last pass ends at the new end
            p.punches.push_back(e);
        }
    }
    std::stable_sort(p.punches.begin(), p.punches.end(), [](const PatternPunch& a, const PatternPunch& b) { return a.tick < b.tick; });
    p.length = length;
    p.fit_lanes();
    if (dropped) *dropped += lost;
    return true;
}

void make_blank(Project& project, PatternBank& bank, unsigned n, unsigned bars) {
    n %= pattern_count;
    const uint32_t length = whole_bars(std::max(bars, 1u) * project.bar_ticks(), project.bar_ticks(), project.max_length());
    for (unsigned t = 0; t < track_count; ++t) {
        auto& p = bank.at[t][n];
        p.length = length;
        p.free = false;
        p.fit_lanes();
        // Found OS 0.10.3: a Generate kit is off in a new sequence (its notes only; B1 GROOVE turns it on there).
        if (generate_pads(project.tracks[t])) project.tracks[t].generate.printed.set(n);
    }
    auto& scene = project.scenes[n];
    scene.tempo = uint16_t(std::clamp<unsigned>(project.home_tempo, 300, 3000));
    scene.root = scene.scale = scene_home;
}

bool rotate_pattern(Pattern& p, uint32_t by) {
    const uint32_t length = p.length;
    if (!length || !(by %= length)) return false;
    const auto turn = [&](uint32_t tick) { return (tick + length - by) % length; };
    bool moved = false;
    for (auto& e : p.events)
        if (e.tick < length && !p.own_lane(e.key)) { e.tick = turn(e.tick); moved = true; }
    p.sort();
    for (auto& m : p.motion)
        if (m.tick < length) { m.tick = turn(m.tick); moved = true; }
    p.sort_motion();
    std::vector<PatternPunch> punches;
    for (auto k : p.punches) {
        if (k.tick >= length) { punches.push_back(k); continue; }
        k.tick = turn(k.tick);
        lay_punch(punches, k, length);
        moved = true;
    }
    std::stable_sort(punches.begin(), punches.end(), [](const PatternPunch& a, const PatternPunch& b) { return a.tick < b.tick; });
    p.punches = std::move(punches);
    return moved;
}

std::string SequenceOpen::notice() const {
    if (refused) return "Not converted: opened as it was"; // the screen's notice holds 31 characters
    if (song_cleared) return "Song cleared: original kept"; // Found OS 0.10.10: what goes from view first
    if (song_fx_dropped) return "Song: " + std::to_string(song_fx_dropped) + " FX dropped, no block"; // Found OS 0.10.21: at most 30
    if (!converted || columns) return {};
    if (song_inexact) return "Converted: " + std::to_string(song_inexact) + " song clips differ"; // the warning first
    std::string text = "Converted to sequences";
    if (orphans + song_own) text += ", " + std::to_string(orphans + song_own) + " new";
    return text;
}

namespace {
constexpr int16_t none = -1;
// The song's clips of one pattern (track `track`, pattern `pattern`), made a sequence of their own at `length`.
struct SongOwn { uint8_t track = 0, pattern = 0; uint32_t length = 0; int16_t at = none; };
unsigned gcd(unsigned a, unsigned b) { while (b) { unsigned r = a % b; a = b; b = r; } return a; }
} // namespace

bool own_sequences(Project& project, PatternBank& bank, PrintTable* prints, SequenceOpen& r) {
    r = SequenceOpen {};
    const uint32_t bar = std::max(project.bar_ticks(), 1u), most = project.max_length();
    // What each sequence plays on each track, as the file kept it: a pattern, or none (kept off, left to play on).
    std::array<bool, pattern_count> kept {};
    std::array<bool, pattern_count> linked {}; // it kept a pattern or off for some track (not a name or tempo alone)
    for (unsigned n = 0; n < pattern_count; ++n) {
        linked[n] = scene_kept(project, n);
        kept[n] = !project.scenes[n].plain() || linked[n];
    }
    std::array<std::array<int16_t, pattern_count>, track_count> src;
    for (auto& t : src) t.fill(none);
    std::array<bool, pattern_count> lead_kept {};
    std::array<int16_t, pattern_count> lead {}; // the pattern the last track it launches plays (BPM per pattern's lead)
    lead.fill(none);
    for (unsigned n = 0; n < pattern_count; ++n) {
        if (!kept[n]) continue;
        for (unsigned t = 0; t < track_count; ++t) {
            const auto& track = project.tracks[t];
            if (!track.used()) { src[t][n] = int16_t(n); continue; } // a track with no sound keeps its own pattern n
            const int target = scene_target(track, n);
            if (target >= 0) { src[t][n] = int16_t(target); lead[n] = int16_t(target); lead_kept[n] = true; }
            // Left to play on (a track used after the sequence kept the others): launching it left the track where it
            // was, so the pattern it was on when saved, nothing when off. Claude's call, 2026-11-29, so what launching
            // it played stays what it plays. A sequence that kept no track (a name or tempo alone) takes the loose
            // patterns of its own number below, as Melodee read a sequence without links (keep_columns).
            else if (target == scene_plays_on && linked[n] && !track.off) src[t][n] = int16_t(track.pattern % pattern_count);
        }
    }
    // Patterns that hold something no sequence keeps: a sequence of their own, those of one number together.
    std::array<std::bitset<pattern_count>, track_count> referenced;
    for (unsigned n = 0; n < pattern_count; ++n)
        for (unsigned t = 0; t < track_count; ++t) if (src[t][n] >= 0) referenced[t].set(unsigned(src[t][n]));
    std::array<uint16_t, pattern_count> orphan {}; // a bit a track
    for (unsigned t = 0; t < track_count; ++t)
        for (unsigned p = 0; p < pattern_count; ++p)
            if (!referenced[t].test(p) && pattern_holds(bank.at[t][p])) orphan[p] = uint16_t(orphan[p] | 1u << t);
    std::array<bool, pattern_count> taken = kept;
    std::array<int16_t, pattern_count> orphan_at {};
    orphan_at.fill(none);
    // Its own number where no sequence has it (Found OS's call), or where the sequence of that number kept no track,
    // keeping its name and tempo (Claude's call, 2026-11-30: a beat on pattern 1 under a sequence 1 that kept only a
    // tempo is sequence 1's, not a new one's).
    for (unsigned p = 0; p < pattern_count; ++p)
        if (orphan[p] && (!taken[p] || !linked[p])) { orphan_at[p] = int16_t(p); taken[p] = true; }
    auto first_free = [&]() -> int { for (unsigned m = 0; m < pattern_count; ++m) if (!taken[m]) return int(m); return -1; };
    for (unsigned p = 0; p < pattern_count; ++p) {
        if (!orphan[p] || orphan_at[p] >= 0) continue;
        const int m = first_free();
        if (m < 0) { r = SequenceOpen {}; r.older = true; r.refused = true; return false; } // nothing changed yet
        orphan_at[p] = int16_t(m);
        taken[unsigned(m)] = true;
    }
    std::array<bool, pattern_count> used = taken; // sequences in use after it
    for (unsigned p = 0; p < pattern_count; ++p) {
        if (orphan_at[p] < 0) continue;
        for (unsigned t = 0; t < track_count; ++t)
            if (orphan[p] >> t & 1) src[t][unsigned(orphan_at[p])] = int16_t(p);
        if (!kept[unsigned(orphan_at[p])]) ++r.orphans; // a new sequence (not one that kept a name or tempo)
    }
    // Each sequence's length: the longest pattern holding something, else the longest kept one given a length (not
    // Free), else a blank sequence's 4 bars, in whole bars.
    std::array<uint32_t, pattern_count> length {};
    auto measure = [&](unsigned m) {
        uint32_t holding = 0, set = 0;
        for (unsigned t = 0; t < track_count; ++t) {
            if (src[t][m] < 0) continue;
            const auto& p = bank.at[t][unsigned(src[t][m])];
            if (!p.free) set = std::max(set, p.length);
            if (pattern_holds(p)) holding = std::max(holding, p.length);
        }
        length[m] = whole_bars(holding ? holding : set ? set : blank_sequence_bars * bar, bar, most);
    };
    for (unsigned m = 0; m < pattern_count; ++m) if (used[m]) measure(m);
    // The song's clips: a sequence holding their pattern where it plays as it did (long enough for the clip, or a whole
    // number of the pattern's passes), else one of their own, the pattern written out to whole bars and passes.
    std::vector<SongOwn> owns;
    std::array<int16_t, song_clips> clip_to {};
    clip_to.fill(none);
    for (unsigned c = 0; c < project.song.count; ++c) {
        const auto& clip = project.song.clips[c];
        const unsigned t = clip.track % track_count, p = clip.pattern % pattern_count;
        const auto& source = bank.at[t][p];
        if (!pattern_holds(source)) continue; // an empty pattern's clip: below
        const uint32_t own = std::max<uint32_t>(source.length, 1), span = uint32_t(clip.bars) * bar;
        int exact = -1;
        for (unsigned m = 0; m < pattern_count && exact < 0; ++m)
            if (used[m] && src[t][m] == int16_t(p) && (span <= length[m] || length[m] % own == 0)) exact = int(m);
        if (exact >= 0) { clip_to[c] = int16_t(exact); continue; }
        const uint64_t passes = uint64_t(own) / gcd(own, bar) * bar; // the shortest whole bars of whole passes
        SongOwn* made = nullptr;
        for (auto& o : owns) if (o.track == t && o.pattern == p) made = &o;
        if (!made && passes <= most) {
            int at = -1; // with the same pattern number and length, one sequence for the tracks (Found OS's call)
            for (const auto& o : owns) if (o.pattern == p && o.length == passes && src[t][unsigned(o.at)] < 0) at = o.at;
            if (at < 0 && (at = first_free()) >= 0) {
                taken[unsigned(at)] = used[unsigned(at)] = true;
                length[unsigned(at)] = uint32_t(passes);
                ++r.song_own;
            }
            if (at >= 0) {
                src[t][unsigned(at)] = int16_t(p);
                owns.push_back({uint8_t(t), uint8_t(p), uint32_t(passes), int16_t(at)});
                made = &owns.back();
            }
        }
        if (made) { clip_to[c] = made->at; continue; }
        for (unsigned m = 0; m < pattern_count && clip_to[c] < 0; ++m) if (used[m] && src[t][m] == int16_t(p)) clip_to[c] = int16_t(m);
        ++r.song_inexact;
    }
    // The new patterns.
    auto fresh = std::make_unique<PatternBank>();
    std::array<std::bitset<pattern_count>, track_count> filled; // a sequence's pattern holding something now
    for (unsigned m = 0; m < pattern_count; ++m) {
        if (!used[m]) continue;
        for (unsigned t = 0; t < track_count; ++t) {
            auto& into = fresh->at[t][m];
            if (src[t][m] < 0) { into.length = length[m]; into.free = false; continue; }
            const auto& from = bank.at[t][unsigned(src[t][m])];
            into = from;
            if (from.follow.on()) r.follows = true;
            into.follow = PatternFollow {}; // follow actions: cut (Worn PK, 2026-11-27)
            const bool full = pattern_holds(from);
            if (into.length != length[m]) {
                if (full) {
                    ++r.written;
                    for (const auto& e : from.events) if (e.tick < from.length && e.condition != trig_always) { ++r.conditions; break; }
                    if (from.audio.used()) ++r.audio;
                    write_out(into, length[m], &r.hidden, &r.dropped);
                } else { // nothing heard in it: its sequence's length, what sat hidden past its end left out
                    const uint32_t own = std::min(std::max<uint32_t>(into.length, 1), length[m]);
                    r.hidden += unsigned(into.events.size() - into.lower(own));
                    into.cut(own);
                    into.length = length[m];
                    into.fit_lanes();
                }
            }
            into.free = false; // one length a sequence, a blank one's 4 bars included, never a Free take's
            if (full) filled[t].set(m);
        }
    }
    // Patterns copied elsewhere or twice; where each old pattern went.
    for (auto& t : r.moved_to) t.fill(none);
    for (unsigned t = 0; t < track_count; ++t) {
        std::array<uint8_t, pattern_count> times {};
        for (unsigned m = 0; m < pattern_count; ++m) {
            if (!used[m] || src[t][m] < 0) continue;
            const unsigned p = unsigned(src[t][m]);
            if (r.moved_to[t][p] < 0) r.moved_to[t][p] = int16_t(m);
            if (pattern_holds(bank.at[t][p]) && (p != m || times[p]++)) ++r.copied;
        }
    }
    // An empty pattern's clips: a sequence whose pattern on that track is empty (its own number first), else none.
    for (unsigned c = 0; c < project.song.count; ++c) {
        if (clip_to[c] >= 0) continue;
        const unsigned t = project.song.clips[c].track % track_count, p = project.song.clips[c].pattern % pattern_count;
        if (!filled[t].test(p)) { clip_to[c] = int16_t(p); continue; }
        for (unsigned m = 0; m < pattern_count && clip_to[c] < 0; ++m) if (!filled[t].test(m)) clip_to[c] = int16_t(m);
    }
    // The scenes: names, colors and mutes stay; each its tempo; the new ones named for their pattern.
    const uint16_t file_tempo = uint16_t(std::clamp<unsigned>(project.tempo, 300, 3000));
    auto per_pattern = [&](int p) -> uint16_t { return project.seq_tempo && p >= 0 && project.pattern_tempo[unsigned(p)] ? project.pattern_tempo[unsigned(p)] : 0; };
    std::array<Scene, pattern_count> scenes {};
    std::array<std::array<bool, pattern_count>, track_count> muted {};
    for (unsigned m = 0; m < pattern_count; ++m) {
        if (!used[m]) continue;
        Scene s;
        if (kept[m]) {
            s = project.scenes[m];
            if (!s.tempo) s.tempo = per_pattern(lead_kept[m] ? lead[m] : none);
            for (unsigned t = 0; t < track_count; ++t) {
                const auto& track = project.tracks[t];
                muted[t][m] = track.in_scene[m] ? scene_muted(track, m) : track.mix.mute; // left to play on: as saved
            }
        } else {
            int p = -1; // the pattern it was made for
            for (unsigned t = 0; t < track_count && p < 0; ++t) if (src[t][m] >= 0) p = src[t][m];
            bool song = true;
            for (unsigned q = 0; q < pattern_count; ++q) if (orphan_at[q] == int16_t(m)) song = false;
            char name[sizeof(s.name)];
            std::snprintf(name, sizeof(name), "%s P%d", song ? "Song" : "From", p + 1);
            s.set_name(name);
            s.tempo = per_pattern(p);
        }
        if (!s.tempo) s.tempo = file_tempo;
        scenes[m] = s;
    }
    // Generate's printed patterns and a groove's source follow their patterns.
    std::array<std::bitset<pattern_count>, track_count> printed {};
    for (unsigned t = 0; t < track_count; ++t)
        for (unsigned m = 0; m < pattern_count; ++m)
            if (used[m] && src[t][m] >= 0 && project.tracks[t].generate.printed.test(unsigned(src[t][m]))) printed[t].set(m);
    for (unsigned t = 0; t < track_count; ++t)
        for (unsigned m = 0; m < pattern_count; ++m) {
            auto& feel = fresh->at[t][m].feel;
            if (!feel.groove_from) continue;
            const int to = r.moved_to[groove_track(feel.groove_from) % track_count][groove_pattern(feel.groove_from)];
            feel.groove_from = to >= 0 ? groove_source(groove_track(feel.groove_from), unsigned(to)) : uint16_t(0);
        }
    // The song's clips at their new numbers.
    for (unsigned c = 0; c < project.song.count; ++c) {
        auto& clip = project.song.clips[c];
        if (clip_to[c] < 0) { ++r.song_dropped; clip.muted = true; continue; } // silent, as an empty pattern was
        if (unsigned(clip_to[c]) != clip.pattern) ++r.song_moved;
        clip.pattern = uint8_t(clip_to[c]);
    }
    // In place.
    bank = *fresh;
    project.scenes = scenes;
    for (unsigned t = 0; t < track_count; ++t) {
        auto& track = project.tracks[t];
        if (track.chain_count) r.chains = true;
        track.chain = {}; track.chain_count = 0; track.chain_at = 0;
        track.in_scene = {};
        track.scene_mutes = {};
        for (unsigned m = 0; m < pattern_count; ++m) if (used[m]) set_scene_muted(track, m, muted[t][m]);
        track.off = false;
        track.pattern = uint8_t(project.scene % pattern_count);
        track.generate.printed = printed[t];
    }
    if (prints) {
        for (auto& f : prints->freeze) { if (f.frozen()) r.freeze_off = true; f = TrackFreeze {}; }
        prints->records.clear(); // they name the old patterns: a track frozen again prints anew
    }
    project.seq_tempo = false;
    project.pattern_tempo = {};
    project.home_tempo = file_tempo;
    project.home_root = uint8_t(project.root % 12);
    project.home_scale = project.scale;
    project.owned = true;
    r.sequences = 0;
    for (bool u : used) r.sequences += u;
    r.older = r.converted = true;
    r.columns = !r.copied && !r.written && !r.orphans && !r.song_own && !r.song_moved && !r.song_inexact && !r.chains && !r.follows;
    return true;
}

} // namespace melodee
