// Match snapshots as text in /data/KyasHub/kyas_datalog.txt, about twice a second.
#pragma once

namespace kyas::datalog {

void tick();            // worker thread
void request_dump();    // any thread: one snapshot, also outside a match
void request_clear();   // any thread

} // namespace kyas::datalog
