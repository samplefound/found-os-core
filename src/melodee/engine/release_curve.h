// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include <algorithm>
#include <cmath>

namespace melodee {

// A pad's RELEASE, the amp envelope's and the filter envelope's, 0..100 as seconds: 3 ms to 20 s along x^4, so
// 50 ms is at 22%, 1 s at 47%, 5 s at 71% and 10 s at 84%. The sampler's release falls 26 dB in these seconds
// (dsp::Envelope), so 20 s takes about a minute to silence.
// Found OS 0.10.13, settled 2026-12-05 by Worn PK ("Yes, build it"): playing V Collection keygroups through Render,
// he needed all of K2 to let them ring out. Melodee's curve (release_seconds_v1) ran 3.5 ms to 5.0 s on a log
// scale, half its travel under 53 ms and 18% of it over 1 s.
inline float release_seconds(int value) {
    const float x = float(std::clamp(value, 0, 100)) / 100.0f;
    return 0.003f + 20.0f * x * x * x * x;
}
// The nearest step for `seconds` (an instrument's or a program's release): past 20 s, 100.
inline int release_step(double seconds) {
    const double x = std::sqrt(std::sqrt(std::max(seconds - 0.003, 0.0) / 20.0));
    return int(std::lround(std::clamp(x * 100.0, 0.0, 100.0)));
}

// Melodee's curve (time_seconds * 0.5 + 3 ms), which files saved before Found OS 0.10.13 hold their steps on.
inline double release_seconds_v1(int value) { return 0.0005 * std::pow(10000.0, std::clamp(value, 0, 100) / 100.0) + 0.003; }
// A step saved on Melodee's curve, as the step that plays the nearest seconds on this one.
inline int release_from_v1(int value) { return release_step(release_seconds_v1(value)); }
// `seconds` as a step on Melodee's curve, unrounded, 0..100 (past 5 s, 100): what an MPC 3 project's kit pad was
// given before 0.10.13 (shell/mpc3_export.cpp), so a kit goes out to the MPC as it did.
inline double release_v1_step(double seconds) {
    return std::clamp(25.0 * std::log10(std::max(seconds - 0.003, 0.0005) / 0.0005), 0.0, 100.0);
}

} // namespace melodee
