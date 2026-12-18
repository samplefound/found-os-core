// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include "melodee/model/scales.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

// Found OS 0.10.33, a sample's key (roadmap item 8; Worn PK, 2026-12-11 and 12, mockups/sample-key). A sample's key
// and tempo are set from its file name or by his press, never by Found OS on its own. Found OS 0.10.39 REVERSES "never
// from its sound" (Worn PK, 2026-12-13: "yes, it is a reversal"): TUNE shows the keys its chords fit and a tempo for his
// ear (engine/chord_find.h), set only by his press. Pure: the shell, the project file and the host checks read it.
//
// The name is cut into tokens at '-' and '_' (spaces at a token's ends dropped). A tempo token is digits with a
// decimal part or none, then "bpm" in any case ("93.00bpm", "137BPM"); "xxxbpm" is one waiting to be filled in. A key
// token is a capital note letter, '#' or 'b', a space or none, then a mode: none, "maj", "major" or "M" for major,
// "m", "min" or "minor" for minor ("Gm", "Bbm", "Dminor", "D major", "G minor", "E", "F#m"). A key token counts when it
// sits next to a tempo token, after it or before it; with no tempo token, when it is the last token and names its mode.
// "yy" is a key waiting to be filled in. A tuning is "434hz": its cents off A440, 1200 log2(hz / 440).
namespace melodee {

constexpr int8_t make_key(unsigned pitch_class, bool minor) { return int8_t(pitch_class % 12 + (minor ? 12 : 0)); }
constexpr unsigned key_pitch(int key) { return unsigned(key) % 12; }
constexpr bool key_minor(int key) { return key >= 12; }
constexpr uint16_t key_tempo_low = 300, key_tempo_high = 3000; // tenths of a BPM a name or a hand may set: 30 to 300

// What a name says.
struct NameKey {
    int8_t key = key_none;
    uint16_t tempo = 0;        // tenths of a BPM, 0 none
    int8_t cents = 0;          // its tuning off A440, when `tuned`
    bool tuned = false;
    bool key_waits = false;    // a "yy" to fill in
    bool tempo_waits = false;  // an "xxxbpm" to fill in
};

namespace key_names {
inline std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && s[a] == ' ') ++a;
    while (b > a && s[b - 1] == ' ') --b;
    return s.substr(a, b - a);
}
inline std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
// Digits, a decimal part or none, then `tail` in any case: the number, else -1.
inline double number_then(const std::string& t, const char* tail) {
    const std::string end = tail;
    if (t.size() <= end.size() || lower(t.substr(t.size() - end.size())) != end) return -1;
    const std::string n = t.substr(0, t.size() - end.size());
    size_t digits = 0, dots = 0;
    for (size_t k = 0; k < n.size(); ++k) {
        if (n[k] >= '0' && n[k] <= '9') ++digits;
        else if (n[k] == '.' && k > 0 && k + 1 < n.size() && !dots) ++dots;
        else return -1;
    }
    return digits ? std::atof(n.c_str()) : -1;
}
inline bool tempo_waits(const std::string& t) { // "xxxbpm"
    if (t.size() < 4 || lower(t.substr(t.size() - 3)) != "bpm") return false;
    for (size_t k = 0; k + 3 < t.size(); ++k) if (t[k] != 'x' && t[k] != 'X') return false;
    return true;
}
inline bool key_waits(const std::string& t) { return lower(t) == "yy"; }
// A key token: its key and whether it names its mode.
inline bool key_token(const std::string& t, int8_t& key, bool& named) {
    if (t.empty() || t[0] < 'A' || t[0] > 'G') return false;
    static const int letters[] {9, 11, 0, 2, 4, 5, 7}; // A .. G
    int pitch = letters[t[0] - 'A'];
    size_t at = 1;
    if (at < t.size() && t[at] == '#') { ++pitch; ++at; }
    else if (at < t.size() && t[at] == 'b') { --pitch; ++at; }
    const bool spaced = at < t.size() && t[at] == ' ';
    if (spaced) ++at;
    const std::string mode = t.substr(at);
    bool minor = false;
    if (mode.empty()) { if (spaced) return false; named = false; }
    else if (mode == "M") named = true;
    else if (mode == "m") { named = true; minor = true; }
    else if (lower(mode) == "maj" || lower(mode) == "major") named = true;
    else if (lower(mode) == "min" || lower(mode) == "minor") { named = true; minor = true; }
    else return false;
    key = make_key(unsigned((pitch + 12) % 12), minor);
    return true;
}
// The tokens, each with where it starts and ends in the name (spaces at its ends left out). Empty ones are dropped.
struct Token { std::string text; size_t from = 0, to = 0; };
inline std::vector<Token> tokens(const std::string& name) {
    std::vector<Token> out;
    size_t start = 0;
    for (size_t k = 0; k <= name.size(); ++k) {
        if (k < name.size() && name[k] != '-' && name[k] != '_') continue;
        size_t a = start, b = k;
        while (a < b && name[a] == ' ') ++a;
        while (b > a && name[b - 1] == ' ') --b;
        if (b > a) out.push_back({name.substr(a, b - a), a, b});
        start = k + 1;
    }
    return out;
}
} // namespace key_names

// A file name (its stem, without the folder or ".wav") read for its key, tempo and tuning.
inline NameKey read_name_key(const std::string& stem) {
    using namespace key_names;
    NameKey out;
    const auto parts = tokens(stem);
    std::vector<size_t> tempos;
    for (size_t n = 0; n < parts.size(); ++n) {
        const auto& t = parts[n].text;
        if (tempo_waits(t)) { out.tempo_waits = true; tempos.push_back(n); continue; }
        if (number_then(t, "bpm") >= 0) { tempos.push_back(n); continue; }
        if (key_waits(t)) out.key_waits = true;
        const double hz = number_then(t, "hz");
        if (hz >= 400 && hz <= 480) { // within a semitone or so of A440, its cents as an offset from the nearest note
            double cents = 1200.0 * std::log2(hz / 440.0);
            cents -= 100.0 * std::round(cents / 100.0);
            out.cents = int8_t(std::lround(cents));
            out.tuned = true;
        }
    }
    auto tempo_of = [&](size_t n) {
        const double bpm = number_then(parts[n].text, "bpm");
        const long tenths = bpm >= 0 ? std::lround(bpm * 10) : 0;
        return uint16_t(tenths >= key_tempo_low && tenths <= key_tempo_high ? tenths : 0);
    };
    // The key beside a tempo, after it first ("-93.00bpm-Gm"), then before it ("-G minor-110bpm"), the last tempo first.
    for (size_t k = tempos.size(); k-- > 0 && out.key == key_none;) {
        const size_t n = tempos[k];
        for (size_t side : {n + 1, n - 1}) {
            int8_t key = key_none;
            bool named = false;
            if (side < parts.size() && key_token(parts[side].text, key, named)) { out.key = key; out.tempo = tempo_of(n); break; }
        }
    }
    if (out.key == key_none && !tempos.empty()) out.tempo = tempo_of(tempos.back());
    if (out.key == key_none && tempos.empty() && !parts.empty()) { // no tempo: the last token, its mode named
        int8_t key = key_none;
        bool named = false;
        if (key_token(parts.back().text, key, named) && named) out.key = key;
    }
    return out;
}

// The key as the screen names it: Found OS's sharps (model/scales.h), "G Minor", "A# Major".
inline std::string key_name(int key) {
    if (key < 0) return "Not set";
    return std::string(note_letter(key_pitch(key))) + (key_minor(key) ? " Minor" : " Major");
}
// The key as a file name holds it: flats, as his files are ("Bbm", "Eb", F# as "Gb"; Worn PK, 2026-12-12, pick 4).
inline std::string key_file_text(int key) {
    static const char* const flats[] {"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"};
    return key < 0 ? std::string("yy") : std::string(flats[key_pitch(key)]) + (key_minor(key) ? "m" : "");
}
// A tempo in tenths of a BPM as a name holds it: whole when it is whole, else to a tenth ("74", "92.5").
inline std::string tempo_text(unsigned tenths) {
    return std::to_string(tenths / 10) + (tenths % 10 ? "." + std::to_string(tenths % 10) : std::string());
}

// The name with its placeholders filled in: "xxxbpm" with the tempo, "yy" with the key, each only where it is set.
// The same name back when there is nothing to fill.
inline std::string filled_name(const std::string& stem, int key, unsigned tempo) {
    using namespace key_names;
    std::string out = stem;
    const auto parts = tokens(stem);
    for (size_t n = parts.size(); n-- > 0;) { // from the end, so the places before stay where they are
        std::string with;
        if (tempo && tempo_waits(parts[n].text)) with = tempo_text(tempo) + "bpm";
        else if (key >= 0 && key_waits(parts[n].text)) with = key_file_text(key);
        if (!with.empty()) out.replace(parts[n].from, parts[n].to - parts[n].from, with);
    }
    return out;
}

// Found OS 0.10.34, a take's name following later changes (Worn PK, 2026-12-12: "yes, follow changes"): its tempo part
// (a tempo or "xxxbpm") and its key part (the key beside it, or "yy") rewritten to what a hand set, a value set back
// to Not set putting the placeholder back; a value not set by hand, and a part the name has none of, left as they are.
// "261212-1-114.6bpm-Gbm" with 115 set by hand: "261212-1-115bpm-Gbm". The same name back when nothing changes.
inline std::string take_name_with(const std::string& stem, int key, bool key_hand, unsigned tempo, bool tempo_hand) {
    using namespace key_names;
    const auto parts = tokens(stem);
    size_t at_tempo = parts.size(), at_key = parts.size();
    for (size_t n = 0; n < parts.size() && at_tempo == parts.size(); ++n)
        if (tempo_waits(parts[n].text) || number_then(parts[n].text, "bpm") >= 0) at_tempo = n;
    auto key_part = [&](size_t n) {
        int8_t k = key_none;
        bool named = false;
        return n < parts.size() && n != at_tempo && (key_waits(parts[n].text) || key_token(parts[n].text, k, named));
    };
    if (at_tempo < parts.size()) { if (key_part(at_tempo + 1)) at_key = at_tempo + 1; else if (at_tempo && key_part(at_tempo - 1)) at_key = at_tempo - 1; }
    for (size_t n = 0; n < parts.size() && at_key == parts.size(); ++n) if (key_waits(parts[n].text)) at_key = n;
    std::string out = stem;
    for (size_t n = parts.size(); n-- > 0;) { // from the end, so the places before stay where they are
        std::string with;
        if (n == at_tempo && tempo_hand) with = tempo ? tempo_text(tempo) + "bpm" : std::string("xxxbpm");
        else if (n == at_key && key_hand) with = key_file_text(key);
        else continue;
        out.replace(parts[n].from, parts[n].to - parts[n].from, with);
    }
    return out;
}

// Found OS 0.10.35 (Worn PK, 2026-12-12: "Yes, fix the names"; his 0.10.34 note 9: a trimmed copy's name did not
// follow), the name of a file Found OS made (a take, a resample, a trimmed, extracted or saved sample): its tempo and
// key parts rewritten to what a hand set, as take_name_with() does; where a hand set a value the name has no part for
// ("Lantern-120.00bpm--trimmed 2" with a key set), the name rebuilt as "<title>-<tempo>bpm-<key>[-<rest>]" ("Lantern-
// 120.00bpm-Cm-trimmed 2"), a part not set by hand kept as the name has it (or its placeholder). Then `tail` after it
// ("-Trimmed", "-Slice 3"), and past `most` characters (0: any) the title cut, never the tempo, key or tail.
inline std::string made_name_with(const std::string& stem, int key, bool key_hand, unsigned tempo, bool tempo_hand,
                                  const std::string& tail = "", size_t most = 0) {
    using namespace key_names;
    const auto parts = tokens(stem);
    const size_t none = parts.size();
    size_t at_tempo = none, at_key = none;
    for (size_t n = 0; n < parts.size() && at_tempo == none; ++n)
        if (tempo_waits(parts[n].text) || number_then(parts[n].text, "bpm") >= 0) at_tempo = n;
    auto key_part = [&](size_t n, bool named_only) {
        int8_t k = key_none;
        bool named = false;
        return n < parts.size() && n != at_tempo && (key_waits(parts[n].text) || (key_token(parts[n].text, k, named) && (named || !named_only)));
    };
    if (at_tempo < none) { if (key_part(at_tempo + 1, false)) at_key = at_tempo + 1; else if (at_tempo && key_part(at_tempo - 1, false)) at_key = at_tempo - 1; }
    else for (size_t n = parts.size(); n-- > 1 && at_key == none;) if (key_part(n, true)) at_key = n; // no tempo: a key, its mode named, after the title
    for (size_t n = 0; n < parts.size() && at_key == none; ++n) if (key_waits(parts[n].text)) at_key = n;
    const bool tempo_missing = tempo_hand && tempo && at_tempo == none, key_missing = key_hand && key >= 0 && at_key == none;
    std::string title, after;
    if (!tempo_missing && !key_missing) { // every value set by hand has its part: rewritten where it is
        const std::string out = take_name_with(stem, key, key_hand, tempo, tempo_hand);
        const size_t first = std::min(at_tempo, at_key);
        const size_t cut = first < none ? parts[first].from : out.size(); // the parts' place stays where it was
        title = out.substr(0, cut);
        after = out.substr(cut);
    } else { // rebuilt: the title, the tempo, the key, then the rest
        const size_t first = std::min(at_tempo, at_key), last = std::max(at_tempo == none ? 0 : at_tempo, at_key == none ? 0 : at_key);
        // No part at all: the title is the whole name but the word Found OS put after it, if that is last ("-Trimmed",
        // "-Slice 3", either with a free name's number, " 2").
        auto made_tail = [&](const std::string& t) { const std::string w = lower(t); return w.rfind("trimmed", 0) == 0 || w.rfind("slice ", 0) == 0; };
        const size_t title_end = first < none ? first : parts.size() > 1 && made_tail(parts.back().text) ? parts.size() - 1 : parts.size();
        title = title_end ? stem.substr(0, parts[title_end - 1].to) : std::string();
        const size_t rest_from = first < none ? last + 1 : title_end;
        const std::string tempo_part = tempo_hand ? (tempo ? tempo_text(tempo) + "bpm" : std::string("xxxbpm"))
                                     : at_tempo < none ? parts[at_tempo].text : tempo ? tempo_text(tempo) + "bpm" : std::string("xxxbpm");
        const std::string key_part_text = key_hand ? key_file_text(key) : at_key < none ? parts[at_key].text : key_file_text(key);
        after = "-" + tempo_part + "-" + key_part_text + (rest_from < parts.size() ? "-" + stem.substr(parts[rest_from].from) : std::string());
        if (title.empty()) after = after.substr(1);
    }
    after += tail;
    const size_t joint = !after.empty() && after[0] != '-' && after[0] != '_' ? 1 : 0; // a cut title loses its separator: one put back
    if (most && title.size() + after.size() > most) { // the title cut, never the parts or the tail
        const size_t room = most > after.size() + joint ? most - after.size() - joint : 0;
        title = title.substr(0, std::max<size_t>(room, std::min<size_t>(1, title.size())));
        while (title.size() > 1 && (title.back() == ' ' || title.back() == '-' || title.back() == '_')) title.pop_back();
        if (!after.empty() && after[0] != '-' && after[0] != '_') after = "-" + after;
    }
    return title + after;
}

// The notes of a key, a bit a pitch class: its major or natural minor scale from its root.
inline uint16_t key_notes(int key) {
    const uint16_t shape = key_minor(key) ? 0x5AD : 0xAB5;
    return uint16_t(((uint32_t(shape) << key_pitch(key)) | (uint32_t(shape) >> (12 - key_pitch(key)))) & 0xFFF);
}
inline uint16_t scale_notes(unsigned root, unsigned scale) {
    const uint32_t shape = scales()[scale % scales().size()].mask;
    return uint16_t(((shape << (root % 12)) | (shape >> (12 - root % 12))) & 0xFFF);
}
inline unsigned shared_notes(uint16_t a, uint16_t b) {
    unsigned n = 0;
    for (unsigned k = 0; k < 12; ++k) n += (a >> k & 1) && (b >> k & 1);
    return n;
}
// The press (SHIFT + B3 on TUNE): how far to move a sample in `key` into a sequence's key (its root and scale), by the
// notes. Every move from 6 down to 5 up is tried, and the one whose shifted major or natural minor shares the most
// notes with the sequence's scale wins; a tie goes to the smaller move, then the one down. So G Minor into C Minor is
// +5, and into C Major +2 (A Minor, its relative); a Dorian or Mixolydian sequence goes by its notes the same way.
// The key a sample sounds in on a pad pitched `semitones` (PITCH): its own key moved, mod 12.
inline int8_t key_moved(int key, int semitones) {
    if (key < 0) return key_none;
    return make_key(unsigned(((int(key_pitch(key)) + semitones) % 12 + 12) % 12), key_minor(key));
}
inline int key_move(int key, unsigned root, unsigned scale) {
    if (key < 0) return 0;
    const uint16_t want = scale_notes(root, scale);
    static const int order[] {0, -1, 1, -2, 2, -3, 3, -4, 4, -5, 5, -6}; // the smaller move first, then the one down
    int best = 0;
    unsigned most = 0;
    for (int s : order) {
        const unsigned n = shared_notes(key_notes(key_moved(key, s)), want);
        if (n > most) { most = n; best = s; } // a tie keeps the one found first
    }
    return best;
}
// Whether a sequence's scale gives it a key to move into: one that holds all 12 notes (Chromatic) has none, and the
// press changes nothing there (the coordinator's call, 2026-12-12: TO KEY, dim, and "Pick a scale for the sequence").
inline bool scale_has_key(unsigned scale) { return (scales()[scale % scales().size()].mask & 0xFFF) != 0xFFF; }
// A sequence's key as the press names it: "C MINOR", "D DORIAN".
inline std::string sequence_key_name(unsigned root, unsigned scale) {
    std::string name = scales()[scale % scales().size()].name;
    for (auto& c : name) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return std::string(note_letter(root % 12)) + " " + name;
}
// Major (0) or minor (1) by a scale's third, -1 when it has both or neither (Chromatic): how a resample names its key.
inline int scale_mode(unsigned scale) {
    const unsigned mask = scales()[scale % scales().size()].mask;
    const bool minor3 = mask >> 3 & 1, major3 = mask >> 4 & 1;
    return major3 && !minor3 ? 0 : minor3 && !major3 ? 1 : -1;
}
// Resample's file name's end (Worn PK, 2026-12-12: "a resample is named with its sequence's tempo and key"): the
// sequence's tempo exactly and its key, "-90bpm-Cm", so the name reads back as both; "yy" where its scale has no mode.
inline std::string resample_tail(unsigned tenths, unsigned root, unsigned scale) {
    const int mode = scale_mode(scale);
    return "-" + tempo_text(tenths) + "bpm-" + (mode < 0 ? std::string("yy") : key_file_text(make_key(root, mode == 1)));
}

} // namespace melodee
