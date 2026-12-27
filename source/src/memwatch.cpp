#include "memwatch.h"
#include <Windows.h>
#include <TlHelp32.h>
#include <atomic>

namespace memwatch
{
	namespace {
		constexpr unsigned kRing = 4096;
		struct Cell { std::atomic<unsigned> ready{ 0 }; Hit hit; };
		Cell g_ring[kRing];
		std::atomic<unsigned> g_head{ 0 }, g_tail{ 0 }, g_applied{ 0 };
		std::atomic<std::uint64_t> g_dropped{ 0 };
		std::atomic<std::uintptr_t> g_want[kSlots];
		std::atomic<bool> g_ever{ false };
		HANDLE g_changed = nullptr, g_thread = nullptr;

		// In the exception handler: no locks, no allocation, no file.
		void Record(int slot, const CONTEXT& from) {
			const std::uintptr_t address = g_want[slot].load(std::memory_order_relaxed);
			if (!address) return;
			unsigned head = g_head.load(std::memory_order_relaxed);
			do { if (head - g_tail.load(std::memory_order_acquire) >= kRing) { g_dropped.fetch_add(1); return; } }
			while (!g_head.compare_exchange_weak(head, head + 1, std::memory_order_acq_rel));
			Cell& cell = g_ring[head % kRing];
			Hit h; h.address = address; h.thread = GetCurrentThreadId();
			__try { h.value = *reinterpret_cast<const std::uint32_t*>(address); } __except (EXCEPTION_EXECUTE_HANDLER) {}
			__try {
				CONTEXT at = from;
				for (int i = 0; i < kFrames && at.Rip; ++i) {
					h.frames[i] = at.Rip;
					DWORD64 base = 0;
					if (auto* entry = RtlLookupFunctionEntry(at.Rip, &base, nullptr)) {
						void* data = nullptr; DWORD64 frame = 0;
						RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, at.Rip, entry, &at, &data, &frame, nullptr);
					} else { at.Rip = *reinterpret_cast<const DWORD64*>(at.Rsp); at.Rsp += 8; }
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {}
			cell.hit = h; cell.ready.store(1, std::memory_order_release);
		}
		LONG CALLBACK OnStep(EXCEPTION_POINTERS* e) {
			if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !g_ever.load()) return EXCEPTION_CONTINUE_SEARCH;
			CONTEXT& c = *e->ContextRecord;
			const DWORD64 which = c.Dr6 & 0xF;
			// 2026-12-25 23:30 crash (0x80000004 at game+30816A9, a watched write): a trap can arrive with its DR6 bits already
			// cleared (Apply() sets Dr6 = 0 on a thread whose trap is still on its way). Passed on, nothing handles it and the game dies.
			// Once a watch has been armed every single step here is ours: a data trap is reported after the write, so it just goes on.
			for (int i = 0; i < kSlots; ++i) if (which & (1ull << i)) Record(i, c);
			c.Dr6 = 0;
			return EXCEPTION_CONTINUE_EXECUTION;
		}
		// Every other thread of the process gets the same four addresses. Nothing is allocated while a thread is stopped.
		void Apply() {
			std::uintptr_t a[kSlots]; DWORD64 control = 0;
			for (int i = 0; i < kSlots; ++i) {
				a[i] = g_want[i].load();
				if (a[i]) control |= (1ull << (2 * i)) | (0x1ull << (16 + 4 * i)) | (0x3ull << (18 + 4 * i));  // on, writes, 4 bytes
			}
			const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			if (list == INVALID_HANDLE_VALUE) return;
			THREADENTRY32 entry{ sizeof entry };
			const DWORD self = GetCurrentThreadId(), process = GetCurrentProcessId();
			for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry)) {
				if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) continue;
				const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, entry.th32ThreadID);
				if (!thread) continue;
				if (SuspendThread(thread) != DWORD(-1)) {
					CONTEXT c{}; c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
					if (GetThreadContext(thread, &c) && (c.Dr0 != a[0] || c.Dr1 != a[1] || c.Dr2 != a[2] || c.Dr3 != a[3] || (c.Dr7 & 0xFFFF00FF) != control)) {
						c.Dr0 = a[0]; c.Dr1 = a[1]; c.Dr2 = a[2]; c.Dr3 = a[3]; c.Dr6 = 0; c.Dr7 = control;
						c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
						SetThreadContext(thread, &c);
					}
					ResumeThread(thread);
				}
				CloseHandle(thread);
			}
			CloseHandle(list);
			g_applied.fetch_add(1);
		}
		DWORD WINAPI Run(void*) {
			for (;;) { WaitForSingleObject(g_changed, 1000); Apply(); }  // each second too: new threads
		}
	}

	bool Start() {
		static const bool ok = [] {
			g_changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			if (!g_changed || !AddVectoredExceptionHandler(1, &OnStep)) return false;
			g_thread = CreateThread(nullptr, 0, &Run, nullptr, 0, nullptr);
			return g_thread != nullptr;
		}();
		return ok;
	}
	void Watch(const std::uintptr_t (&address)[kSlots]) {
		bool changed = false;
		for (int i = 0; i < kSlots; ++i) {
			const std::uintptr_t a = address[i] & 3 ? 0 : address[i];
			if (g_want[i].exchange(a) != a) changed = true;
			if (a) g_ever.store(true);
		}
		if (changed && g_changed) SetEvent(g_changed);
	}
	bool Pop(Hit& out) {
		const unsigned tail = g_tail.load(std::memory_order_relaxed);
		Cell& cell = g_ring[tail % kRing];
		if (tail == g_head.load(std::memory_order_acquire) || !cell.ready.load(std::memory_order_acquire)) return false;
		out = cell.hit; cell.ready.store(0, std::memory_order_relaxed);
		g_tail.store(tail + 1, std::memory_order_release);
		return true;
	}
	std::uint64_t Dropped() { return g_dropped.load(); }
	unsigned Applied() { return g_applied.load(); }
}
