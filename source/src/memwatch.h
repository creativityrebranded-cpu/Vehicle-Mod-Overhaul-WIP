// Who writes here (2026-12-24): the processor's four data breakpoints. Any write by any thread to a watched 4-byte value is
// recorded with the code that did it. Observation only.
#pragma once
#include <cstddef>
#include <cstdint>

namespace memwatch
{
	constexpr int kSlots = 4, kFrames = 6;
	struct Hit { std::uintptr_t address = 0; std::uint32_t value = 0, thread = 0; std::uint64_t frames[kFrames]{}; };  // frames[0] wrote it
	bool Start();                                        // once; false when the handler or its thread cannot be made
	void Watch(const std::uintptr_t (&address)[kSlots]);  // 4-byte aligned; 0 leaves a slot free. Applied by the watch thread.
	bool Pop(Hit& out);                                  // one reader
	std::uint64_t Dropped();                             // hits lost because the reader fell behind
	unsigned Applied();                                  // goes up each time the wanted set has been put on every thread
}
