#pragma once

#include <stdint.h>

struct ClaudeUsage {
    float    h5;            // 5-hour utilization %
    float    d7;            // 7-day utilization %
    uint32_t h5ResetEpoch;
    uint32_t d7ResetEpoch;
    bool     ok;
    char     error[64];
};

// Kimi For Coding subscription quota, from GET /coding/v1/usages.
//
// The API reports two windows:
//   limits[0] -> rolling short window (duration/timeUnit, currently 300 min = 5h)
//   usage     -> overall subscription window (resets ~weekly)
//
// Counters arrive as JSON *strings* ("100", "34"), not numbers.
struct KimiUsage {
    float    h5;              // short-window utilization %
    float    total;           // overall-window utilization %
    uint32_t h5ResetEpoch;
    uint32_t totalResetEpoch;
    int      h5Used, h5Limit;
    int      totalUsed, totalLimit;
    int      windowMinutes;   // short-window length, for the on-screen label
    char     tier[24];        // membership level, e.g. "INTERMEDIATE"
    bool     ok;
    char     error[64];
};

bool fetchClaudeUsage(const char* token, ClaudeUsage& out);

// Uses the access token held by kimi_auth; refreshes it first if stale.
bool fetchKimiUsage(KimiUsage& out);
