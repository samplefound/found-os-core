// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#pragma once
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <system_error>

// Found OS 0.10.33, Sample Record's takes on the card (Worn PK, 2026-12-12: "record a sample into the Sample, it goes
// automatically into the SamplesToChop folder with this file name xxxbpm-yykey"; "they should go inside a folder that
// matches the others for consistency - yyyy_mm_dd"). A take is written to MPC-Sample/Samples/SamplesToChop/<yyyy_mm_dd>/
// as "<yymmdd>-<n>-xxxbpm-yy.wav", n the first number that day in that folder no file holds; he fills in the tempo and
// key on his Mac, or Found OS does when he sets them on TUNE (model/sample_key.h filled_name()). The date is the unit's
// battery clock, which keeps UTC (read over SSH, 2026-12-12), moved by Settings' TIME ZONE. A project names a sample by
// its whole path, so a take renamed on the Mac would empty its pad: renamed_take() finds it again by the first part of
// its name, which the Mac leaves as it was. Plain C++, no JUCE: the host checks read it too (beside
// model/card_folders.h's card_sample_path()).
namespace melodee {

// The takes' folder on a card, "<card>/MPC-Sample/Samples/SamplesToChop", as his folder was on the 11-24 card backup.
inline std::string takes_folder(const std::string& card_top) {
    return card_top.empty() ? std::string() : (std::filesystem::path(card_top) / "MPC-Sample" / "Samples" / "SamplesToChop").string();
}

// The day a take is made: its folder's name ("2026_12_12") and its file name's start ("261212"), from the clock's UTC
// moved by `zone_hours` (Settings' TIME ZONE, -12 to +14).
struct TakeDay { std::string folder, prefix; };
inline TakeDay take_day(std::time_t utc, int zone_hours) {
    const std::time_t at = utc + std::time_t(zone_hours) * 3600;
    std::tm t {};
    gmtime_r(&at, &t);
    char folder[48], prefix[40]; // room for any year the clock could give
    std::snprintf(folder, sizeof(folder), "%04d_%02d_%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    std::snprintf(prefix, sizeof(prefix), "%02d%02d%02d", (t.tm_year + 1900) % 100, t.tm_mon + 1, t.tm_mday);
    return {folder, prefix};
}

// The first number that day free in `dir`: no file there starts "<prefix>-<n>-", whatever it was renamed to after.
inline unsigned free_take_number(const std::string& dir, const std::string& prefix) {
    namespace fs = std::filesystem;
    std::error_code error;
    for (unsigned n = 1; n < 10000; ++n) {
        const std::string start = prefix + "-" + std::to_string(n) + "-";
        bool taken = false;
        for (const auto& item : fs::directory_iterator(dir, error)) {
            const auto name = item.path().filename().string();
            if (name.compare(0, start.size(), start) == 0) { taken = true; break; }
        }
        if (!taken) return n;
    }
    return 10000;
}

// The file a take made now goes to, its folder made: "<takes>/<yyyy_mm_dd>/<yymmdd>-<n>-xxxbpm-yy.wav". Empty without
// a card, or when the folder cannot be made.
inline std::string take_path(const std::string& card_top, std::time_t utc, int zone_hours) {
    namespace fs = std::filesystem;
    if (card_top.empty()) return {};
    const auto day = take_day(utc, zone_hours);
    const fs::path dir = fs::path(takes_folder(card_top)) / day.folder;
    std::error_code error;
    fs::create_directories(dir, error);
    if (!fs::is_directory(dir, error)) return {};
    const unsigned n = free_take_number(dir.string(), day.prefix);
    return (dir / (day.prefix + "-" + std::to_string(n) + "-xxxbpm-yy.wav")).string();
}

// A take's name's first part, which a rename on the Mac leaves alone: "<6 digits>-<digits>-" ("261212-1-"); empty for
// any other name.
inline std::string take_prefix(const std::string& file_name) {
    size_t k = 0;
    while (k < file_name.size() && k < 6 && file_name[k] >= '0' && file_name[k] <= '9') ++k;
    if (k != 6 || k >= file_name.size() || file_name[k] != '-') return {};
    size_t d = ++k;
    while (k < file_name.size() && file_name[k] >= '0' && file_name[k] <= '9') ++k;
    if (k == d || k >= file_name.size() || file_name[k] != '-') return {};
    return file_name.substr(0, k + 1);
}

// A project's sample that is missing where it was saved, a take renamed since (the placeholders filled in on the Mac):
// the one file in the same folder that starts with the same first part and has the same kind ("._" files the Mac
// leaves beside are passed over). Empty when the file is where it was saved, when its name is not a take's, or when
// none, or more than one, fits.
inline std::string renamed_take(const std::string& saved) {
    namespace fs = std::filesystem;
    if (saved.empty() || saved[0] != '/') return {};
    const fs::path was(saved);
    const std::string prefix = take_prefix(was.filename().string());
    std::error_code error;
    if (prefix.empty() || fs::exists(was, error)) return {};
    auto lower = [](std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a'); return s; };
    const std::string kind = lower(was.extension().string());
    std::string found;
    unsigned count = 0;
    for (const auto& item : fs::directory_iterator(was.parent_path(), error)) {
        const auto name = item.path().filename().string();
        if (name.compare(0, prefix.size(), prefix) != 0 || lower(item.path().extension().string()) != kind) continue;
        if (!item.is_regular_file(error)) continue;
        found = item.path().string();
        ++count;
    }
    return count == 1 ? found : std::string();
}

} // namespace melodee
