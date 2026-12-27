#include "routeprobes.h"
#include "addresses.h"
#include "fvopaths.h"
#include "game.h"
#include "log.h"
#include "runtimeforms.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

// Route lights were deleted (user, 2026-12-27). Older saves still hold the light references this made, listed per world in
// routeprobes.ini: they are hidden here when that world is entered. Nothing is placed, moved or shown any more.
namespace routeprobes
{
	namespace
	{
		using uptr = std::uintptr_t;
		template <class T> T& At(uptr p, std::uint32_t o) { return *reinterpret_cast<T*>(p + o); }
		uptr Ptr(std::uint32_t rva) { return *reinterpret_cast<uptr*>(game::Base() + rva); }
		template <class F> F EngineFn(std::uint32_t rva) { return reinterpret_cast<F>(game::Base() + rva); }
		constexpr std::uint32_t kFormId = 0x28, kFormFlags = 0x20, kDisabledFlag = 0x800, kBaseForm = 0x98;
		std::string g_world;                 // the world the probes below belong to
		std::vector<std::uint32_t> g_ids;  // light form ids (routeprobes.ini, one line per world)
		ULONGLONG g_doneAt = 0;
		bool g_told = false;
		uptr Lookup(std::uint32_t id)
		{
			if (!id) return 0;
			__try {
				const uptr f = runtimeforms::LookupChecked(id);
				return f && At<std::uint32_t>(f, kFormId) == id ? f : 0;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
		void Hide(uptr ref)
		{
			__try {
				if (!(At<std::uint32_t>(ref, kFormFlags) & kDisabledFlag)) EngineFn<void (*)(uptr, char)>(addr::kDisableReference)(ref, 0);
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {}
		}
		bool PlayerWorld(uptr& cell, uptr& ws, char (&name)[201])
		{
			name[0] = 0;
			__try {
				const uptr player = Ptr(addr::kPlayerCharacterPtr);
				cell = player ? At<uptr>(player, off::kRefParentCell) : 0;
				ws = cell ? At<uptr>(cell, off::kCellWorldspace) : 0;
				if (!ws) return false;
				auto** vt = *reinterpret_cast<void***>(ws);
				const char* n = reinterpret_cast<const char* (*)(uptr)>(vt[0x4D])(ws);
				int i = 0;
				for (; n && n[i] && i < 200; ++i) name[i] = n[i];
				name[i] = 0;
				return i > 0;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		const std::wstring& Ini() { static const std::wstring p = fvopaths::File(L"routeprobes.ini"); return p; }

		// The light's model: routeprobes.ini [look] model as older builds wrote it, else the small puck, else the outpost beacon.
		constexpr std::uint32_t kPuck = 0x00190DBD;
		uptr ProbeBase()
		{
			static uptr base = 0;
			if (base) return base;
			wchar_t text[32]{};
			GetPrivateProfileStringW(L"look", L"model", L"", text, 32, Ini().c_str());
			unsigned id = 0;
			if (std::swscanf(text, L"%x", &id) != 1 || !id) id = kPuck;
			base = Lookup(id);
			if (!base) base = Ptr(addr::kBeaconBaseObject);
			return base;
		}
		std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
		// A remembered probe id is ours only while it is a reference of our probe model (or the old beacon). Ids are kept across
		// saves (routeprobes.ini), and in another save the game gives the same id to anything else (2026-10-29: two crashes,
		// FF02350A was an actor being deleted; we hid it as a "probe", the game's queued disable then ran on the freed actor).
		// Anything else is never shown, hidden or moved: its id is just forgotten.
		bool Ours(uptr ref)
		{
			if (!ref) return false;
			__try {
				const uptr b = At<uptr>(ref, kBaseForm);
				return b && (b == ProbeBase() || b == Ptr(addr::kBeaconBaseObject));
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		uptr OurProbe(std::uint32_t id) { const uptr r = Lookup(id); return Ours(r) ? r : 0; }
		void ReadIds(const std::string& world)
		{
			std::vector<wchar_t> w(4096);
			GetPrivateProfileStringW(L"probes", Wide(world).c_str(), L"", w.data(), DWORD(w.size()), Ini().c_str());
			std::string text;
			for (const wchar_t* c = w.data(); *c; ++c) text.push_back(char(*c));
			std::size_t at = 0;
			unsigned id = 0; int used = 0;
			while (std::sscanf(text.c_str() + at, "%x%n", &id, &used) == 1) { g_ids.push_back(id); at += used; }
		}
		void HideAll()
		{
			int n = 0;
			for (const auto id : g_ids) if (const uptr ref = OurProbe(id)) { Hide(ref); ++n; }
			if (n && !g_told) { g_told = true; logger::Write("Route lights: %d left by an older version hidden (%s)", n, g_world.c_str()); }
			g_doneAt = GetTickCount64();
		}
	}

	void Reset() { g_world.clear(); g_ids.clear(); g_told = false; }

	void Tick()
	{
		uptr cell = 0, ws = 0;
		char name[201];
		if (!PlayerWorld(cell, ws, name)) return;
		if (g_world != name) { g_world = name; g_ids.clear(); g_told = false; ReadIds(g_world); HideAll(); }
		else if (!g_ids.empty() && GetTickCount64() - g_doneAt >= 10000) HideAll();  // references that were not loaded on entry
	}
}
