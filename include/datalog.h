// ============================================================================
//  Kyas Hub — Data Logger
//  Writes structured MatchState snapshots to /data/KyasHub/kyas_datalog.txt
//  User grabs the file and sends it for analysis.
// ============================================================================
#pragma once

namespace kyas::datalog {

void init();
void shutdown();

// Called from worker loop — rate-limited internally
void tick();

// Manual dump trigger (e.g. from menu button)
void dump_now();

// Clear the log file
void clear();

// Returns current log file size in bytes (0 if not open)
int64_t file_size();

} // namespace kyas::datalog
