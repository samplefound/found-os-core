// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include <vector>

// Found OS 0.10.33, a sample's tuning off A440 (roadmap item 8; Worn PK, 2026-12-12: "agree that fine tuning needs to
// be available to dial it in"), the one thing about its key read from its sound: Stage's TUNE press sets FINE to take
// it off. Found when the sample is read, beside its note (engine/root_find.h), on the service thread.
namespace melodee {

struct SampleTuning {
    float cents = 0;   // -50 .. 50: how far its notes sit off A440's
    float clarity = 0; // 0 .. 1: how well its notes agree on that (the mean's length over its weight)
    bool known = false; // clear enough to set FINE from (tuning_clear)
};
// The clarity a tuning counts at. Measured 2026-12-12 (core/tests: tuning_find()) and on his samples: see the .cpp.
constexpr float tuning_clear = 0.3f;

// From the sample's sides summed at 44.1 kHz (model_mono(), engine/onsets.h); its first minute is read.
SampleTuning find_tuning(const std::vector<float>& model_mono);

} // namespace melodee
