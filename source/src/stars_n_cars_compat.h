#pragma once
#include "runtimeforms.h"
#include "addresses.h"
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <string>

// Compatibility guard for Stars N' Cars (StarsNCars.esm / legacy DrivingEnemies.esm).
// Activated when the Stars N' Cars FOMOD/standalone patch file (compat.starsncars.ini) is installed.
// Keeps FVO's NPC and traffic scanners from claiming Stars N' Cars' MiniBot creature-rovers, wrecks,
// or hijackable vehicles while still allowing the player to hover-fly a hijacked vehicle.
namespace stars_n_cars_compat
{
	namespace detail
	{
		struct Prefix
		{
			std::uint32_t mask = 0;
			std::uint32_t value = 0;
		};

		inline bool PatchFileInstalled()
		{
			wchar_t exe[32768]{};
			const DWORD len = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
			if (!len || len >= std::size(exe)) return false;
			std::wstring path(exe, len);
			const auto slash = path.find_last_of(L"\\/");
			if (slash == std::wstring::npos) return false;
			path.resize(slash);
			path += L"\\Data\\SFSE\\Plugins\\FlyingVehicleOverhaul.features\\compat.starsncars.ini";
			const DWORD attr = GetFileAttributesW(path.c_str());
			return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
		}

		inline Prefix ResolvePrefix()
		{
			const std::uintptr_t file = runtimeforms::LoadedPlugin("StarsNCars.esm")
				? runtimeforms::LoadedPlugin("StarsNCars.esm")
				: runtimeforms::LoadedPlugin("DrivingEnemies.esm");
			if (!file) return {};
			const std::uint32_t sample = runtimeforms::RuntimeId(file, 1);
			if (!sample) return {};
			if ((sample & 0xFF000000u) == 0xFE000000u) return { 0xFFFFF000u, sample & 0xFFFFF000u };
			return { 0xFF000000u, sample & 0xFF000000u };
		}

		inline Prefix CachedPrefix()
		{
			static std::atomic<int> state{ 0 };  // 0 unchecked, 1 inactive, 2 active
			static std::atomic<std::uint32_t> mask{ 0 }, value{ 0 };
			const int s = state.load(std::memory_order_acquire);
			if (s == 1) return {};
			if (s == 2) return { mask.load(std::memory_order_relaxed), value.load(std::memory_order_relaxed) };
			if (!PatchFileInstalled()) {
				state.store(1, std::memory_order_release);
				return {};
			}
			const Prefix p = ResolvePrefix();
			if (!p.mask) return {};  // data handler may not be ready yet; retry lazily
			mask.store(p.mask, std::memory_order_relaxed);
			value.store(p.value, std::memory_order_relaxed);
			state.store(2, std::memory_order_release);
			return p;
		}
	}

	inline bool IsOwnBaseId(std::uint32_t baseId)
	{
		if (!baseId) return false;
		const auto p = detail::CachedPrefix();
		return p.mask != 0 && (baseId & p.mask) == p.value;
	}

	inline bool IsOwnRef(std::uintptr_t ref)
	{
		if (!ref) return false;
		const auto p = detail::CachedPrefix();
		if (!p.mask) return false;
		__try {
			const std::uintptr_t base = *reinterpret_cast<const std::uintptr_t*>(ref + 0x98);
			if (!base) return false;
			const std::uint32_t baseId = *reinterpret_cast<const std::uint32_t*>(base + off::kFormId);
			return (baseId & p.mask) == p.value;
		}
		__except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}
}
