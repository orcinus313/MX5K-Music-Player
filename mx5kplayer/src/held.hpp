#pragma once
// Some firmware stops the whole player with SIGSTOP while it shows a menu of its own, as plumOS does for
// the power button, and lets it go on with SIGCONT. main() counts how often it went on.
#include <atomic>

inline std::atomic<int> continued{0};
