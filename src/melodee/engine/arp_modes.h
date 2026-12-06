// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include "melodee/engine/arp.h"

// Found OS 0.10.18: the runs of MPC 3's arp modes (engine/arp.h ArpMode), at Worn PK's "add all 20 arp patterns"
// (2026-12-05). Each is an order through the held keys, lowest first, stacked over the octaves, as Melodee's Up and
// Down were; mockups/arp-modes/make/arp.js draws and plays the same runs, and core_tests' arp_modes() holds them.
// arp.h includes this file after its ArpMode; include arp.h, not this.
namespace melodee {

// One time round a mode: positions in the run (the held keys lowest first, stacked over the octaves, `span` of them),
// written into `out`, how many returned. Random and the As Played two are not runs through that list: 0.
// At most 16 keys over 4 octaves (64): the longest round, Thumb or Pinky Up Down, is 248. No allocation.
constexpr unsigned arp_round_max = 256;
using ArpRound = std::array<uint8_t, arp_round_max>;
namespace arp_detail {
struct Run { // a short list of positions, built by appending
    std::array<uint8_t, arp_round_max> at {}; unsigned n = 0;
    void add(unsigned v) { if (n < at.size()) at[n++] = uint8_t(v); }
    void range(int from, int to) { if (from <= to) for (int i = from; i <= to; ++i) add(unsigned(i)); else for (int i = from; i >= to; --i) add(unsigned(i)); }
};
// a then b; without `ends`, b loses its first note where a ended on it and its last where a began on it (a turn played once)
inline Run join(const Run& a, const Run& b, bool ends) {
    Run out = a; unsigned first = 0, last = b.n;
    if (!ends && a.n) {
        if (last > first && b.at[first] == a.at[a.n - 1]) ++first;
        if (last > first && b.at[last - 1] == a.at[0]) --last;
    }
    for (unsigned i = first; i < last; ++i) out.add(b.at[i]);
    return out;
}
// `fixed` between each of `others`: before each (a thumb) or after each (a pinky)
inline Run between(unsigned fixed, const Run& others, bool before) {
    Run out;
    if (!others.n) { out.add(fixed); return out; }
    for (unsigned i = 0; i < others.n; ++i) { if (before) out.add(fixed); out.add(others.at[i]); if (!before) out.add(fixed); }
    return out;
}
// Skip Up, reading A: two up, one back (0 2 1 3 2 4 ...), until every note has played and the top is reached or the
// next step would pass it. Two notes or fewer: plain up.
inline Run skip_up(unsigned m) {
    Run out;
    if (m <= 2) { out.range(0, int(m) - 1); return out; }
    std::array<bool, 64> seen {}; unsigned heard = 1; int at = 0; bool up = true;
    out.add(0); seen[0] = true;
    for (;;) {
        int next = at + (up ? 2 : -1);
        if (next >= int(m) || (heard == m && at == int(m) - 1)) break;
        out.add(unsigned(next)); if (!seen[size_t(next)]) { seen[size_t(next)] = true; ++heard; }
        at = next; up = !up;
    }
    return out;
}
inline Run mirror(const Run& r, unsigned m) { Run out; for (unsigned i = 0; i < r.n; ++i) out.add(m - 1 - r.at[i]); return out; }
inline Run converge(unsigned m) { Run out; for (int lo = 0, hi = int(m) - 1; lo <= hi; ++lo, --hi) { out.add(unsigned(lo)); if (hi != lo) out.add(unsigned(hi)); } return out; }
inline Run reversed(const Run& r) { Run out; for (unsigned i = r.n; i-- > 0;) out.add(r.at[i]); return out; }
} // namespace arp_detail

inline unsigned arp_round(ArpMode mode, unsigned span, ArpRound& out) {
    using namespace arp_detail;
    span = std::min(span, 64u);
    if (!span || mode == ArpMode::Random || mode == ArpMode::Order || mode == ArpMode::OrderReverse) return 0;
    Run up, down, r;
    up.range(0, int(span) - 1); down.range(int(span) - 1, 0);
    if (span == 1) r.add(0);
    else switch (mode) {
    case ArpMode::Up: r = up; break;
    case ArpMode::Down: r = down; break;
    case ArpMode::UpDown: r = join(up, down, false); break;
    case ArpMode::DownUp: r = join(down, up, false); break;
    case ArpMode::UpDownEnds: r = join(up, down, true); break;
    case ArpMode::DownUpEnds: r = join(down, up, true); break;
    case ArpMode::ThumbUp: case ArpMode::ThumbDown: case ArpMode::ThumbUpDown: case ArpMode::ThumbDownUp: {
        Run rise, fall; rise.range(1, int(span) - 1); fall.range(int(span) - 1, 1);
        r = between(0, mode == ArpMode::ThumbUp ? rise : mode == ArpMode::ThumbDown ? fall
                       : mode == ArpMode::ThumbUpDown ? join(rise, fall, false) : join(fall, rise, false), true);
        break;
    }
    case ArpMode::PinkyUp: case ArpMode::PinkyDown: case ArpMode::PinkyUpDown: case ArpMode::PinkyDownUp: {
        Run rise, fall; rise.range(0, int(span) - 2); fall.range(int(span) - 2, 0);
        r = between(span - 1, mode == ArpMode::PinkyUp ? rise : mode == ArpMode::PinkyDown ? fall
                              : mode == ArpMode::PinkyUpDown ? join(rise, fall, false) : join(fall, rise, false), false);
        break;
    }
    case ArpMode::SkipUp: r = skip_up(span); break;
    case ArpMode::SkipDown: r = mirror(skip_up(span), span); break;
    case ArpMode::SkipUpDown: r = join(skip_up(span), mirror(skip_up(span), span), false); break;
    case ArpMode::SkipDownUp: r = join(mirror(skip_up(span), span), skip_up(span), false); break;
    case ArpMode::Converge: r = converge(span); break;
    case ArpMode::Diverge: r = reversed(converge(span)); break;
    case ArpMode::ConvergeDiverge: r = join(converge(span), reversed(converge(span)), false); break;
    case ArpMode::DivergeConverge: r = join(reversed(converge(span)), converge(span), false); break;
    default: r = up; break;
    }
    out = r.at;
    return r.n;
}

} // namespace melodee
