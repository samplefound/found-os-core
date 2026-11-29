// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/model/project.h"
#include "melodee/model/project_file.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>

// The project Melodee starts with, and Load Kit (parity phase 10): a
// project's kit onto the selected track, its pads, their samples and effects,
// no patterns; a bank file takes one bank of it. Pure.
namespace melodee {

// The project Melodee starts with: every track empty, C Chromatic.
void starting_project(Project& project, PatternBank& patterns);

// Load Kit: the track of `from` whose kit is taken (the first kit with a sample on a pad), -1 none.
int kit_track(const Project& from);
// That kit onto `into`, which becomes a kit track with its pads, their effects, the kit's own values and its pad note
// map (Found OS 0.9); its patterns, mix, track chain and layout are its own still. Found OS 0.9.1: a Drum track
// (Track::kit_kind), as a kit loaded whole is, with found_kit_rules() (model/project_file.h) after. `slot_for` gives this
// project's sample slot for a file (-1: none free, the pad stays empty).
struct KitImport { unsigned pads = 0, missing = 0, replaced = 0; };
KitImport import_kit(const Project& from, unsigned track, Track& into, const std::function<int(const SampleRef&)>& slot_for);
// A bank file onto bank `bank` (0-7) of the kit `into`: its sixteen pads and their chains replace that
// bank's, their mutes cleared; the other banks, the kit's own values and its patterns stay.
KitImport import_bank(const BankFile& from, unsigned bank, Track& into, const std::function<int(const SampleRef&)>& slot_for);

} // namespace melodee
