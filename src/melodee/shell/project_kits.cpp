// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/shell/project_kits.h"
#include "melodee/engine/engine_info.h"
#include "melodee/model/scales.h"
#include "melodee/model/sequence_columns.h"
#include <cstdio>

namespace melodee {
// A new project: no tracks (the track types open on track 1), every note in reach.
void starting_project(Project& project, PatternBank& patterns) {
    project = Project {};
    std::snprintf(project.name, sizeof(project.name), "Untitled");
    project.tempo = 1200;
    project.root = 0; project.scale = chromatic_scale; // C Chromatic
    patterns.clear();
    // Found OS 0.10: its home tempo, key and scale are these, and sequence 1, in hand, a blank one made (4 bars at the
    // home tempo, model/sequence_columns.h).
    project.home_tempo = project.tempo; project.home_root = project.root; project.home_scale = project.scale;
    make_blank(project, patterns, 0);
    project.song.blocks_on = true; // Found OS 0.10.10: its song is blocks (model/song_blocks.h), none yet
}

int kit_track(const Project& from) {
    for (unsigned t = 0; t < track_count; ++t) {
        const auto& tr = from.tracks[t];
        if (tr.engine != EngineKind::Sampler) continue;
        for (const auto& pad : tr.pads) if (pad.used()) return int(t);
    }
    return -1;
}

KitImport import_kit(const Project& from, unsigned track, Track& into, const std::function<int(const SampleRef&)>& slot_for) {
    KitImport result;
    const auto& src = from.tracks[track % track_count];
    into.engine = EngineKind::Sampler;
    into.preset = src.preset;
    into.params = src.params;
    into.name_from(src.name);
    into.pad_fx = src.pad_fx;
    into.pad_notes = src.pad_notes; // Found OS 0.9: a kit loaded takes the kit's pad note map (an MPC program's, as imported)
    into.kit_kind = KitType::Drum;  // Found OS 0.9.1: a kit loaded whole makes the track a Drum track (model/project.h)
    into.pad_mutes = {};
    into.bank = 0; into.last_pad = 0; into.levels = false;
    std::array<int, sample_slots> mapped;
    mapped.fill(-2); // -2 not asked yet
    for (unsigned n = 0; n < sampler_pads; ++n) {
        PadSound pad = src.pads[n];
        if (pad.used()) {
            unsigned s = pad.sample % sample_slots;
            if (mapped[s] == -2) mapped[s] = from.samples[s].used() ? slot_for(from.samples[s]) : -1;
            if (mapped[s] < 0) { pad = PadSound {}; into.pad_fx.at[n] = Chain {{}, pad_slots}; ++result.missing; }
            else { pad.sample = uint16_t(mapped[s]); ++result.pads; }
        }
        for (auto& l : pad.layers) { // its layers' files too (roadmap P3); a layer without a slot is left out
            if (!l.used()) continue;
            unsigned s = l.sample % sample_slots;
            if (mapped[s] == -2) mapped[s] = from.samples[s].used() ? slot_for(from.samples[s]) : -1;
            if (mapped[s] < 0 || !pad.used()) l = PadLayer {};
            else l.sample = uint16_t(mapped[s]);
        }
        into.pads[n] = pad;
    }
    found_kit_rules(into); // Found OS 0.9.1: what a kit's Stage no longer reaches does not sound (model/project_file.h)
    return result;
}

KitImport import_bank(const BankFile& from, unsigned bank, Track& into, const std::function<int(const SampleRef&)>& slot_for) {
    // Found OS 0.9: a bank leaves the kit's pad note map (Track::pad_notes) as it is: the map is the whole kit's, all
    // 128 pads, and a bank file keeps none.
    KitImport result;
    std::array<int, std::tuple_size_v<decltype(from.samples)>> mapped;
    mapped.fill(-2); // -2 not asked yet
    for (unsigned k = 0; k < bank_pads; ++k) {
        unsigned n = (bank % sampler_banks) * bank_pads + k;
        PadSound pad = from.pads[k];
        Chain chain = from.chains[k];
        if (pad.used()) {
            unsigned s = pad.sample % mapped.size();
            if (mapped[s] == -2) mapped[s] = from.samples[s].used() ? slot_for(from.samples[s]) : -1;
            if (mapped[s] < 0) { pad = PadSound {}; ++result.missing; }
            else { pad.sample = uint16_t(mapped[s]); ++result.pads; }
        }
        for (auto& l : pad.layers) { // layers (roadmap P3)
            if (!l.used()) continue;
            unsigned s = l.sample % mapped.size();
            if (mapped[s] == -2) mapped[s] = from.samples[s].used() ? slot_for(from.samples[s]) : -1;
            if (mapped[s] < 0 || !pad.used()) l = PadLayer {};
            else l.sample = uint16_t(mapped[s]);
        }
        if (!pad.used()) chain = Chain {{}, pad_slots};
        pad.cloud = false; // Found OS 0.9.1: a kit's Stage has no CLOUD (found_kit_rules())
        into.pads[n] = pad;
        into.pad_fx.at[n] = chain;
        into.set_pad_muted(n, false);
    }
    return result;
}

} // namespace melodee
