// Status text for diagnosis, and sending it to the log collector.
// Nothing is sent unless the player asks for it (L3 + D-pad down, or the menu switch).
#pragma once
#include <cstddef>

namespace kyas::report {

void init();
void tick();              // worker thread: history, status.txt, uploads
void request_send();      // any thread
void write_status();
void shutdown();          // waits for a running upload

} // namespace kyas::report
