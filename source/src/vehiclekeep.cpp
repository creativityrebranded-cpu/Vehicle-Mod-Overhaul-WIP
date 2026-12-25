#include "cartrack.h"
#include "vehiclekeep.h"
#include "pairlease.h"
#include "pairpass.h"
#include "passscene.h"
#include "roadtrial.h"
#include "renderwatch.h"
#include "addresses.h"
#include "fvopaths.h"
#include "game.h"
#include "log.h"
#include "realvehicles.h"
#include "runtimeforms.h"
#include "runtimecells.h"
#include "vehicleflight.h"
#include "framework.h"
#include "npcvehicles.h"
#include "trafficpair.h"
#include "fvolimits.h"
#include "trafficlod.h"
#include "residency.h"
#include "vehiclediag.h"
#include "lifecycle.h"
#include "probeguard.h"
#include "mapguard.h"
#include "trafficpool.h"
#include "cameraahead.h"
#include "environment.h"
#include "inputgate.h"
#include "playclock.h"
#include "relocationconsumers.h"  // the relocation receipt: a held vehicle is re-evaluated once per applied serial

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vehiclekeep
{
	namespace
	{
		using uptr = std::uintptr_t;

		// FUN_140b36640 (TESObjectREFR::SetFullLOD-like, vtable entry): exteriors only; for furniture it sets ref flag
		// 0x10000 and calls FUN_140b36c40(ref, 1) which sets 0x400 and moves the ref into the worldspace's persistent cell.
		// Clearing (ref, 0) only clears 0x10000; persistence is undone with FUN_140b36c40(ref, 0, 1) (content.cpp uses it).
		constexpr std::uint32_t kSetFullLod = 0x00B36640;
		constexpr std::uint32_t kFullLodFlag = 0x10000, kPersistentFlag = 0x400, kDisabledFlag = 0x800, kDeletedFlag = 0x20;
		constexpr ULONGLONG kEvalMs = 250, kReleaseOutOfSightMs = 10000, kForgetMs = 120000, kSettleMs = 10000, kNoCellHoldMs = 60000;  // kNoCellHoldMs: KW-1
		// Where holding starts: a little inside the attached grid's half-width (grid entries, 25 for 5x5 -> 190 m).
		// A visibility estimate only, not where the game's physics stops.
		double HoldEdge(unsigned cells) { return cells ? std::max(120.0, std::sqrt(double(cells)) * 50.0 - 60.0) : 0.0; }

		struct Held { bool setLod = false, setPersist = false; ULONGLONG since = 0, seen = 0; double maxDist = 0; bool had3DFar = false; ULONGLONG noCellSince = 0, retryRelease = 0, nextResidence = 0;
            std::shared_ptr<pairpass::Recovery> recovery;bool loggedRoot=false;unsigned losses=0;ULONGLONG missingSince=0; relocrebase::Seen relocSeen; };  // noCellSince: KW-1; relocSeen: the last applied relocation this hold re-based on

		bool g_enabled = true;
		float g_coneDeg = 60.0f;
		unsigned g_max = unsigned(fvolimits::kVehicles);
		ULONGLONG g_readAt = 0, g_evalAt = 0, g_reportAt = 0, g_resetAt = 0;
		bool g_journalPending = true;  // first start or a load: release what an earlier run left held
		framework::ScanCursor g_cursor{};
		std::unordered_map<std::uint32_t, ULONGLONG> g_candidates;  // vehicle id -> last time found in an attached cell
		std::unordered_map<std::uint32_t, Held> g_held;
		std::unordered_map<std::uint32_t, ULONGLONG> g_retry;
        trafficlod::Pressure g_pressure;
        std::atomic<double> g_edge{190.};
        std::atomic<ULONGLONG> g_pauseUntil{0};

		template <class T> T At(uptr p, std::uint32_t o) { return *reinterpret_cast<const T*>(p + o); }

		struct RefView { std::uint32_t id = 0, flags = 0; game::Vec3 pos{}; uptr world = 0, cell = 0, cellWorld = 0; bool has3D = false; };

		// The worldspace's far cell (the persistence registry is +0xD8) (FUN_140BB54A0 without creating one): +0x1D8, else its parent
		// world's when the world inherits its parent's far cell (+0xF2 bit 6, parent +0x1F0).
		uptr FarCell(uptr ws)
		{
			__try {
				for (int k = 0; ws && k < 4; ++k) {
					if (const uptr c = At<uptr>(ws, 0x1D8)) return c;
					if (!At<uptr>(ws, 0x1F0) || !((At<std::uint8_t>(ws, 0xF2) >> 6) & 1)) return 0;
					ws = At<uptr>(ws, 0x1F0);
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {}
			return 0;
		}
		// Same world as the player. A persistent ref beyond the loaded cells (or one made Full LOD) may be in the far cell,
		// which on a planet world can be the PARENT world's, so its cell names the parent (2026-11-06 15:45: far traffic released
		// as 'other world' after 3 s, 11 of 14 never held; suspected, traced by keep.world).
		bool SameWorld(const RefView& v, uptr playerWorld)
		{
			if (!playerWorld) return false;
			if (v.world == playerWorld) return true;
			const uptr pc = FarCell(playerWorld);
			return pc && v.cell == pc;
		}

		bool ReadRef(uptr ref, RefView& v)
		{
			__try {
				v.flags = At<std::uint32_t>(ref, 0x20);
				v.id = At<std::uint32_t>(ref, 0x28);
				v.pos = At<game::Vec3>(ref, off::kRefPosition);
				const uptr cell = At<uptr>(ref, off::kRefParentCell);
				v.cell = cell;
				v.cellWorld = cell ? At<uptr>(cell, off::kCellWorldspace) : 0;
				v.world = cell && !(At<std::uint8_t>(cell, 0x48) & 1) ? v.cellWorld : 0;
				const uptr loaded = At<uptr>(ref, off::kRefLoadedData);
				v.has3D = loaded && At<uptr>(loaded, off::kLoadedData3D);
				return std::isfinite(v.pos.x) && std::isfinite(v.pos.y) && std::isfinite(v.pos.z);
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		uptr Player() { __try { return *reinterpret_cast<uptr*>(game::Base() + addr::kPlayerCharacterPtr); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }

		// The camera root's world transform (as scantarget reads it): forward = rotation row 1 (+0x90), position +0xB0.
		bool CameraView(float o[3], float f[3])
		{
			__try {
				const uptr cam = *reinterpret_cast<uptr*>(game::Base() + addr::kPlayerCameraPtr);
				const uptr root = cam ? At<uptr>(cam, 0x08) : 0;
				if (!root) return false;
				const float fx = At<float>(root, 0x90), fy = At<float>(root, 0x94), fz = At<float>(root, 0x98);
				const float len = std::sqrt(fx * fx + fy * fy + fz * fz);
				if (!std::isfinite(len) || len < 0.5f || len > 1.5f) return false;
				f[0] = fx / len; f[1] = fy / len; f[2] = fz / len;
				const auto p = At<game::Vec3>(root, 0xB0);
				if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
				o[0] = p.x; o[1] = p.y; o[2] = p.z;
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		bool CallSetLod(uptr ref, char on)
		{
			__try {
				const auto id = At<std::uint32_t>(ref, 0x28);
				const auto a = At<game::Vec3>(ref, off::kRefPosition);
				reinterpret_cast<void (*)(uptr, char)>(game::Base() + kSetFullLod)(ref, on);
				const auto b = At<game::Vec3>(ref, off::kRefPosition);
				cartrack::Moved(id, "view_distance");
				logger::Write("OBS system=move.watch event=lod_call vehicle=%08X on=%d before=%.1f,%.1f,%.1f after=%.1f,%.1f,%.1f moved=%.0f", id, int(on),
					a.x, a.y, a.z, b.x, b.y, b.z, std::hypot(double(b.x - a.x), double(b.y - a.y)));
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		bool CallUnpersist(uptr ref)
		{
			__try { reinterpret_cast<void (*)(uptr, char, char)>(game::Base() + addr::kMarkerPost1)(ref, 0, 1); return true; }
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		std::uint32_t FormIdOf(uptr form) { __try { return form ? At<std::uint32_t>(form, 0x28) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
		std::uint8_t CellFlagsOf(uptr cell) { __try { return cell ? At<std::uint8_t>(cell, off::kCellFlags) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
		// keep.world / keep.skip: the cell and worlds behind a world decision, once per vehicle and reason (2026-11-06 far traffic).
		std::unordered_map<std::uint32_t, const char*> g_worldLogged, g_skipLogged;
		void TraceWorld(std::uint32_t id, const RefView& v, uptr playerWorld, const char* event)
		{
			if (g_worldLogged.size() > 4096) g_worldLogged.clear();
			auto& last = g_worldLogged[id];
			if (last == event) return;
			last = event;
			const uptr pc = FarCell(playerWorld);
			logger::Write("OBS system=keep.world vehicle=%08X event=%s cell=%08X cell_flags=0x%X cell_world=%08X player_world=%08X player_far_cell=%08X in_player_far=%d",
				id, event, FormIdOf(v.cell), unsigned(CellFlagsOf(v.cell)), FormIdOf(v.cellWorld), FormIdOf(playerWorld), FormIdOf(pc), int(pc && v.cell == pc));
		}
		void TraceSkip(std::uint32_t id, const RefView& v, uptr playerWorld, const char* reason, double dPlayer, int health)
		{
			if (g_skipLogged.size() > 4096) g_skipLogged.clear();
			auto& last = g_skipLogged[id];
			if (last == reason) return;
			last = reason;
			logger::Write("OBS system=keep.skip vehicle=%08X event=not_held reason=%s distance=%.0f has_3d=%d flags=0x%X pair_health=%d",
				id, reason, dPlayer, int(v.has3D), v.flags, health);
			if (std::strcmp(reason, "other_world") == 0) TraceWorld(id, v, playerWorld, "skip_other_world");
		}

		uptr Resolve(std::uint32_t id, RefView& v)
		{
			const uptr ref = id ? runtimeforms::Lookup(id) : 0;
			if (!ref || !ReadRef(ref, v) || v.id != id) return 0;
			return ref;
		}

		std::wstring JournalPath() { return fvopaths::File(L"kept-vehicles.txt"); }

		void WriteJournal()
		{
			const auto path = JournalPath();
			if (path.empty()) return;
			FILE* f = nullptr;
			if (_wfopen_s(&f, path.c_str(), L"w") || !f) return;
			std::fprintf(f, "# vehicles held loaded by FlyingVehicleOverhaul (form id, set Full LOD, set persistent)\n");
			for (const auto& [id, h] : g_held) std::fprintf(f, "%08X %d %d\n", id, h.setLod ? 1 : 0, h.setPersist ? 1 : 0);
			std::fclose(f);
		}

		// Undo exactly what was set. A ref whose cell is detached is handed back to the cell at its position by the native
		// (ref, 0, 1) call, which unloads it like any other reference there.
		void Undo(uptr ref, bool setLod, bool setPersist)
		{
			if (setLod) CallSetLod(ref, 0);
			if (setPersist) CallUnpersist(ref);
		}

		void Release(std::uint32_t id, const char* why, double dist)
		{
			const auto it = g_held.find(id);
			if (it == g_held.end()) return;
			const Held h = it->second;
            if(GetTickCount64()<h.retryRelease)return;
            if(h.recovery)h.recovery->current=false;
			RefView v;
			const uptr ref = Resolve(id, v);
			if (ref) Undo(ref, h.setLod && (v.flags&kFullLodFlag), h.setPersist && (v.flags&kPersistentFlag));
			RefView after;
			const bool readAfter = ref && ReadRef(ref, after) && after.id==id;
            const bool lodLeft=readAfter&&h.setLod&&(after.flags&kFullLodFlag);
            const bool persistLeft=readAfter&&h.setPersist&&(after.flags&kPersistentFlag);
            if(lodLeft||persistLeft){
                it->second.retryRelease=GetTickCount64()+3000;it->second.setLod=lodLeft;it->second.setPersist=persistLeft;
                logger::Write("OBS system=traffic.lod event=restore_pending vehicle=%08X lod=%d persist=%d",id,lodLeft,persistLeft);
                WriteJournal();return;
            }
            g_held.erase(it);
			logger::Write("Keep in sight: released %08X (%s) at %.0f m after %.1f s, farthest %.0f m, 3D beyond hold estimate: %s; flags now 0x%X",
				id, why, dist, double(GetTickCount64() - h.since) / 1000.0, h.maxDist, h.had3DFar ? "yes" : "no", readAfter ? after.flags : 0u);
			WriteJournal();
		}

		void ReleaseAll(const char* why)
		{
			std::vector<std::uint32_t> ids;
			for (const auto& [id, h] : g_held) ids.push_back(id);
			for (const auto id : ids) Release(id, why, 0.0);
		}

		// Leftovers from an earlier run or a save made while held: clear only what the journal says was set, and only
		// while the flag is still there (a ref the save no longer holds that way is left alone).
		void CleanJournal()
		{
			const auto path = JournalPath();
			FILE* f = nullptr;
			if (path.empty() || _wfopen_s(&f, path.c_str(), L"r") || !f) return;
			char line[128];
			unsigned cleaned = 0, skipped = 0;
			while (std::fgets(line, sizeof(line), f)) {
				unsigned id = 0; int lod = 0, persist = 0;
				if (line[0] == '#' || std::sscanf(line, "%x %d %d", &id, &lod, &persist) != 3 || g_held.count(id)) continue;
				RefView v;
				const uptr ref = Resolve(id, v);
				if (!ref || (!(lod&&(v.flags&kFullLodFlag)) && !(persist&&(v.flags&kPersistentFlag)))) { ++skipped; continue; }
				Undo(ref, lod != 0 && (v.flags&kFullLodFlag), persist != 0 && (v.flags & kPersistentFlag));
				++cleaned;
			}
			std::fclose(f);
			if (cleaned || skipped) logger::Write("Keep in sight: journal from the last run: %u released, %u already normal or gone", cleaned, skipped);
			WriteJournal();
		}

		constexpr unsigned g_birthMax = trafficlod::Capacity;
		void ReadSettings()
		{
			// Fixed (2026-11-05 settings strip; was settings.ini [view] keepInSight / keepCone / keepMax / holdFromBirth).
			g_enabled = true; g_coneDeg = 60.0f; g_max = unsigned(fvolimits::kVehicles);
			logger::Write("Keep in sight: on, view cone 60 deg, %u decorative; unified traffic reservation max %u", g_max, g_birthMax);
		}

		// Traffic vehicles held from birth, in view or not (2026-10-31, the foundation: 35-57 of 76-94 pairs never got a chassis because their model only loads when the player comes near,
		// and this list only saw vehicles already loaded). [view] holdFromBirth = how many at once; 0 = off. Paced like every hold: one change per evaluation.
		std::mutex g_wantedLock;
		std::unordered_set<std::uint32_t> g_wanted;
        std::unordered_map<std::uint32_t,std::uint32_t> g_roster;
        std::unordered_set<std::uint32_t> g_withdrawn;
        bool Withdrawn(std::uint32_t id) {std::lock_guard lock(g_wantedLock);return g_withdrawn.count(id)!=0;}
		bool Wanted(std::uint32_t id) { std::lock_guard lock(g_wantedLock); return g_wanted.count(id) != 0; }
		void Unwant(std::uint32_t id) { std::lock_guard lock(g_wantedLock); g_wanted.erase(id); }
		void Found(uptr ref, void*)
		{
			RefView v;
			if (ReadRef(ref, v) && v.id) g_candidates[v.id] = GetTickCount64();
		}

		// The same engine entry as the driver, now for a Full LOD non-actor.
        // Only a live birth hold may request it. Never run a private loader.
        constexpr uptr kEnter=0xBB5180,kWorld=0xB4EB40;
        bool NativeReady(){
            __try{
                constexpr unsigned char enter[]={0x48,0x85,0xd2,0x0f,0x84,0x2a,0x02,0,0,0x48,0x89,0x5c,0x24,8,0x48,0x89};
                constexpr unsigned char world[]={0x48,0x83,0xec,0x28,0x48,0x8b,0x91,0xb0,0,0,0,0x48,0x85,0xd2,0x75,0x27};
                return !std::memcmp(reinterpret_cast<void*>(game::Base()+kEnter),enter,sizeof enter)&&
                       !std::memcmp(reinterpret_cast<void*>(game::Base()+kWorld),world,sizeof world);
            }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
        }
        // Same fallback as SetFullLOD itself: an absent parent requires positive
        // world evidence from the engine's extra persistent-cell association.
        bool OrphanWorld(uptr ref,const RefView& v,uptr ws){
            if(!ref||!ws||v.cell||!(v.flags&kPersistentFlag)||!NativeReady())return false;
            __try{return reinterpret_cast<uptr(*)(uptr)>(game::Base()+kWorld)(ref)==ws;}
            __except(EXCEPTION_EXECUTE_HANDLER){return false;}
        }
        bool Managed(unsigned id){
            std::lock_guard lock(g_wantedLock);
            return g_roster.count(id)&&g_wanted.count(id)&&!g_withdrawn.count(id);
        }
        unsigned Partner(unsigned id);
        bool EligibleWorld(uptr ref,const RefView& v,uptr ws){
            return v.cell?SameWorld(v,ws):Managed(v.id)&&
                (vehiclediag::BirthCorrectionGeneration(v.id)||
                 (Partner(v.id)&&!vehiclediag::BirthHeld(v.id)&&!vehiclediag::HasLiveInstance(v.id)&&!v.has3D))&&
                OrphanWorld(ref,v,ws);
        }
        bool NativeFacts(uptr ref,const RefView& v,uptr destination,residency::Facts& facts){
            __try{
                const auto vt=At<uptr>(ref,0);
                if(!vt||At<uptr>(vt,0x388)!=game::Base()+0xB36600||At<uptr>(vt,0x830)!=game::Base()+0xB5BE30||
                    At<uptr>(vt,0x860)!=game::Base()+0xB4E4E0||!At<uptr>(ref,0x98))return false;
                facts.compatible=residency::CanQueue(v.flags,At<unsigned char>(ref,0xD3),At<unsigned char>(ref,0x2E));
                facts.pending=At<unsigned char>(ref,0xD2)!=0;
                facts.model=v.has3D;
                facts.member=destination&&v.cell==destination;
                facts.farReady=destination&&(At<unsigned>(destination,off::kCellFormFlags)&0x2000)&&
                    !(At<unsigned char>(destination,off::kCellFlags)&1)&&residency::Attached(At<unsigned char>(destination,off::kCellState));
                facts.parentActive=v.cell&&(At<unsigned char>(v.cell,off::kCellState)>=5||
                    (At<unsigned>(v.cell,off::kCellFormFlags)&0x2000));
                return true;
            }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
        }
        bool EnterOnce(uptr ws,uptr ref){
            __try{reinterpret_cast<void(*)(uptr,uptr)>(game::Base()+kEnter)(ws,ref);return true;}
            __except(EXCEPTION_EXECUTE_HANDLER){return false;}
        }
        unsigned Partner(unsigned id){
            std::lock_guard lock(g_wantedLock);
            auto it=g_roster.find(id);
            return it!=g_roster.end()&&!g_withdrawn.count(id)?it->second:0;
        }
        bool Listed(unsigned id){  // a traffic car, with or without a driver
            std::lock_guard lock(g_wantedLock);
            return g_roster.count(id)&&!g_withdrawn.count(id);
        }
        bool EligibleRecovery(unsigned id,std::uint64_t generation,const pairpass::Recovery& ticket){
            if(!ticket.current||!Managed(id)||ticket.placement!=pairlease::PlacementGen(id)||
                generation!=vehiclediag::BirthCorrectionGeneration(id))return false;
            const auto partner=Partner(id);
            return pairpass::Recoverable(generation!=0,vehiclediag::BirthHeld(id),vehiclediag::HasLiveInstance(id),
                ticket.revision!=pairpass::Revision(id),partner==ticket.driver&&(generation||Listed(id)),npcvehicles::PoseGeneration(id)!=0,
                id==vehicleflight::OwnRoverId()||trafficpool::PlayerOwnsHandoff(id));
        }
        std::uint64_t EnterHeld(uptr ref,unsigned id,unsigned worldId,std::uint64_t generation,pairpass::Recovery& ticket){
            if(!lifecycle::InService()||!NativeReady()||!Managed(id)||
               probeguard::ProcgenHold(GetTickCount64(),mapguard::LastProcgen()))return 0;
            RefView v,p;const auto pl=Player();
            if(!pl||!ReadRef(ref,v)||v.id!=id||!ReadRef(pl,p)||!p.world||
                !worldId||worldId!=FormIdOf(p.world)||!EligibleRecovery(id,generation,ticket))return 0;
            const auto destination=FarCell(p.world);
            residency::Facts facts;
            if(!NativeFacts(ref,v,destination,facts))return 0;
            facts.sameWorld=SameWorld(v,p.world)||OrphanWorld(ref,v,p.world);
            facts.current=id!=vehicleflight::OwnRoverId();
            facts.held=true;facts.liveBody=vehiclediag::HasLiveInstance(id);
            facts.covered=lifecycle::CoverOpen();
            facts.offGrid=residency::OffGrid(v.pos.x,v.pos.y,p.pos.x,p.pos.y);
            facts.distance=std::hypot(double(v.pos.x)-p.pos.x,double(v.pos.y)-p.pos.y);
            facts.pressure=GetTickCount64()<g_pauseUntil.load()&&facts.distance>350.;
            facts.edge=g_edge.load();
            if(!facts.covered){
                const auto view=RailView();
                if(!view.observed||std::hypot(view.cx-v.pos.x,view.cy-v.pos.y)<=350.||InCameraView(v.pos.x,v.pos.y,v.pos.z))return 0;
            }
            const auto decision=residency::Decide(facts);
            if(decision!=residency::State::Enter){
                logger::Observe("traffic.residency",id,unsigned(decision),"event=defer reason=%u parent=%08X far=%08X pending=%d model=%d",unsigned(decision),FormIdOf(v.cell),FormIdOf(destination),facts.pending,v.has3D);
                return 0;
            }
            // Only a missing, unbound reference may enter. No vehicle move or seat write.
            pairlease::RecoveryScope lease(id);
            if(!lease.held||!EligibleRecovery(id,generation,ticket)||!ticket.Claim())return 0;
            const auto originId=FormIdOf(v.cell);
            const auto start=GetTickCount64();
            const bool called=EnterOnce(p.world,ref);
            if(!called)ticket.attempts.store(3);
            if(GetTickCount64()-start>=16)g_pauseUntil.store(GetTickCount64()+2000);
            RefView after;residency::Facts observed;
            const bool read=called&&ReadRef(ref,after)&&after.id==id&&NativeFacts(ref,after,destination,observed);
            logger::Write("OBS system=traffic.residency event=enter offgrid_covered=%d vehicle=%08X from=%08X far=%08X member=%d pending=%d root=%d covered=%d dist=%.1f called=%d",int(facts.covered&&facts.offGrid),id,
                originId,FormIdOf(destination),read&&observed.member,observed.pending,observed.model,facts.covered,facts.distance,called);
            if(read&&observed.member){pairpass::Revoke(id);pairlease::BumpPlacement(id);}
            return read&&observed.member;
        }
        void PrepareResidence(uptr ref,const RefView& v,uptr ws,Held& h,double distance,double edge,ULONGLONG now,bool& posted){
            if(!h.setLod||!Managed(v.id))return;
            // The covered, off-grid car (see residency.h) takes the entry path below even while it still has its model.
            RefView pv;const auto pl=Player();
            const bool early=lifecycle::CoverOpen()&&pl&&ReadRef(pl,pv)&&v.cell&&v.cell!=FarCell(ws)&&
                residency::OffGrid(v.pos.x,v.pos.y,pv.pos.x,pv.pos.y);
            if(v.has3D&&!early){
                if(h.recovery){h.recovery->current=false;h.recovery.reset();}
                h.missingSince=0;
                if(!h.loggedRoot)logger::Write("OBS system=traffic.residency event=root vehicle=%08X since_hold_ms=%llu dist=%.1f far=%d",v.id,now-h.since,distance,v.cell&&v.cell==FarCell(ws));
#ifndef FVO_RELEASE
                if(!h.loggedRoot){
                    const auto scene=passscene::Inspect(ref);
                    logger::Write("OBS system=traffic.residency event=first_scene vehicle=%08X parent=%p eligible=%u unknown=%d drift=%.2f",v.id,reinterpret_cast<void*>(scene.parent),scene.eligible,scene.unknown,scene.drift);
                }
#endif
                h.loggedRoot=true;return;
            }
            if(!h.missingSince)h.missingSince=now;
            if(h.loggedRoot&&!v.has3D){
                h.loggedRoot=false;++h.losses;
                if(h.recovery)h.recovery->current=false;
                h.recovery.reset();
                pairlease::BumpPlacement(v.id);
                logger::Write("OBS system=traffic.residency event=root_lost vehicle=%08X losses=%u distance=%.1f parent=%08X",v.id,h.losses,distance,FormIdOf(v.cell));
            }
            if(posted||(!lifecycle::CoverOpen()&&distance<edge)||now<h.nextResidence||
               !(v.flags&kFullLodFlag)||!g_pressure.Allow(now,distance))return;
            const auto id=v.id;
            const auto generation=vehiclediag::BirthCorrectionGeneration(id);
            if(vehiclediag::HasLiveInstance(id)||vehicleflight::FleetRailActive(id)||!NativeReady())return;
            if(!generation&&((!early&&!h.losses&&(v.cell||now-h.missingSince<1000))||!Listed(id)||vehiclediag::BirthHeld(id)))return;
            residency::Facts facts;
            const auto destination=FarCell(ws);
            const bool supported=NativeFacts(ref,v,destination,facts);
            if(!supported||!facts.compatible||facts.member||facts.pending||(facts.parentActive&&!early)||!facts.farReady){
                const unsigned state=!supported?1:!facts.compatible?2:facts.pending?3:facts.member?4:facts.parentActive?5:6;
                logger::Observe("traffic.residency.wait",id,state,"event=wait reason=%s distance=%.1f",
                    !supported?"unsupported_reference":!facts.compatible?"ineligible":facts.pending?"model_pending":
                    facts.member?"member_awaiting_root":facts.parentActive?"native_parent_active":"far_cell_not_attached",distance);
                return;
            }
            const auto worldId=FormIdOf(ws);
            if(!worldId)return;
            const auto driver=Partner(id);
            const auto placement=pairlease::PlacementGen(id);
            if(!h.recovery||!h.recovery->current||h.recovery->driver!=driver||h.recovery->placement!=placement||h.recovery->revision!=pairpass::Revision(id)){
                if(h.recovery)h.recovery->current=false;
                h.recovery=std::make_shared<pairpass::Recovery>();
                h.recovery->driver=driver;h.recovery->placement=placement;h.recovery->revision=pairpass::Revision(id);
            }
            if(h.recovery->attempts.load()>=3)return;
            const auto ticket=h.recovery;
            posted=lifecycle::Post("vehicle-far:"+std::to_string(id),id,[=]()->lifecycle::Work{
                const auto owned=lifecycle::Keep(ref,id);if(!owned)return {};
                return [=](){return EnterHeld(reinterpret_cast<uptr>(owned.get()),id,worldId,generation,*ticket);};
            });
            if(posted)h.nextResidence=now+3000;
        }

        void Evaluate(ULONGLONG now)
		{
			const uptr player = Player();
			RefView pv;
			if (!player || !ReadRef(player, pv) || !pv.world) {  // interior, menu, no player: hold nothing
				if (!g_held.empty()) ReleaseAll("player not in an exterior");
				return;
			}
			// 2026-10-27 crash (21:18 run): on leaving a world the camera/grid checks below failed during the transition and
			// vehicles stayed held 5-19 s in the world being torn down. A world change lets go of everything at once.
			static uptr lastWorld = 0;
			if (lastWorld && pv.world != lastWorld && !g_held.empty()) ReleaseAll("player changed world");
			lastWorld = pv.world;
			float co[3], cf[3];
			if (!CameraView(co, cf)) return;
			const unsigned grid = runtimecells::GridSize();
			if (!grid) return;
			// The attached area's half-width around the player; start holding a little inside it so nothing pops out.
			const double edge = HoldEdge(grid);
            g_edge.store(edge);
			const double cosCone = std::cos(double(g_coneDeg) * 3.14159265358979 / 180.0);
			const std::uint32_t own = vehicleflight::OwnRoverId();

			{
				std::lock_guard lock(g_wantedLock);
				for (const auto id : g_wanted) g_candidates[id] = now;  // not loaded yet, so the scan will not find them
			}
			unsigned heldFromBirth = 0;
			for (const auto& [id, h] : g_held) if (Wanted(id)) ++heldFromBirth;
			std::vector<std::uint32_t> ids;
			ids.reserve(g_candidates.size() + g_held.size());
			for (const auto& [id, t] : g_candidates) ids.push_back(id);
			for (const auto& [id, h] : g_held) if (!g_candidates.count(id)) ids.push_back(id);

			// 2026-10-29 (the user: stutter and freezes around New Atlantis): each hold or release moves a reference into or out of
			// the world's persistent cell, and a batch of them in one frame cost 13-21 ms (7 holds at once at 13:06:26). One change per
			// evaluation (250 ms); the rest wait for the next one.
			int changes = 0;bool residencePosted=false;
			std::size_t decorative=0;
            std::unordered_map<std::uint32_t,bool> occupied;
            std::unordered_map<std::uint32_t,double> distances;
            std::vector<trafficlod::Demand> demand;
            MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
            if(GlobalMemoryStatusEx(&mem))g_pressure.Sample(now,std::min(mem.ullAvailPhys>>20,mem.ullAvailPageFile>>20),0);
            // One conservative all-direction view. Native local and foreign Full
            // LOD cost no new slot. Held traffic is protected, even over budget.
            unsigned protectedCount=0;
            for(const auto id:ids){
                const bool busy=npcvehicles::UsesVehicle(id)||npcvehicles::VehicleDriverId(id)!=0;
                occupied[id]=busy;
                const bool managed=Wanted(id)||busy;
                if(g_held.count(id)){if(managed)++protectedCount;else ++decorative;continue;}
                if(!managed||id==own||Withdrawn(id))continue;
                RefView v;
                const auto candidate=Resolve(id,v);if(!candidate||(v.flags&(kDisabledFlag|kDeletedFlag|kFullLodFlag)))continue;
                const double d=std::hypot(double(v.pos.x)-pv.pos.x,double(v.pos.y)-pv.pos.y);
                if(d<edge||(v.cell&&!SameWorld(v,pv.world))||vehicleflight::CensusBroken(id))continue;
                const auto health=trafficpair::PairHealth(trafficpool::PairHealth(id));
                if(health==trafficpair::PairHealth::Broken)continue;
                distances.emplace(id,d);
                demand.push_back({id,d,EligibleWorld(candidate,v,pv.world)&&trafficlod::PairAllowed(health,false,false)&&
                    g_pressure.Allow(now,d)&&(!g_retry.count(id)||now>=g_retry.at(id))});
            }
            trafficlod::Reserve(demand,protectedCount,g_birthMax);
            std::sort(ids.begin(),ids.end(),[&](auto a,auto b){
                const auto ia=distances.find(a),ib=distances.find(b);
                if((ia==distances.end())!=(ib==distances.end()))return ia!=distances.end();
                if(ia!=distances.end()&&ia->second!=ib->second)return ia->second<ib->second;
                return a<b;
            });
            for (const auto id : ids) {
				RefView v;
				const uptr ref = Resolve(id, v);
				const bool held = g_held.count(id) != 0;
				if (!ref && Wanted(id)) continue; // transient lookup loss cannot revoke a live census entry
                if (!ref || (v.flags & (kDisabledFlag | kDeletedFlag))) {
					if (held) Release(id, ref ? "disabled" : "gone", 0.0);
					g_candidates.erase(id);
					Unwant(id);
					continue;
				}
				const double dx = double(v.pos.x) - pv.pos.x, dy = double(v.pos.y) - pv.pos.y;
				const double dPlayer = std::sqrt(dx * dx + dy * dy);
				const double cx = double(v.pos.x) - co[0], cy = double(v.pos.y) - co[1], cz = double(v.pos.z) - co[2];
				const double dCam = std::sqrt(cx * cx + cy * cy + cz * cz);
				const bool inSight = dCam > 1.0 && (cx * cf[0] + cy * cf[1] + cz * cf[2]) / dCam >= cosCone;
				// 2026-10-24 (23:11 run): releasing a vehicle hands it back to its cell, which reloads it and drops whoever sits in
				// it. A vehicle with a driver, or one of the scheduled-traffic vehicles, is held regardless of view past the edge
				// and never released for distance or view while that lasts.
				const bool wanted = Wanted(id);
				const bool busy = occupied[id] || wanted;
				if (held) {
					Held& h = g_held[id];
                    if(wanted&&id!=own)PrepareResidence(ref,v,pv.world,h,dPlayer,edge,now,residencePosted);
					// Relocation receipt (applied, once per serial): the view, distance and cell facts of the old place no longer hold. The out-of-sight clock, the
					// no-cell clock and the farthest distance restart from the destination; the release rules below then judge fresh facts. Nothing is released here.
					if (relocrebase::Take(h.relocSeen, relocconsumers::Poll(id), id)) {
						h.seen = now; h.noCellSince = 0; h.maxDist = dPlayer; h.had3DFar = false;
						logger::Write("OBS system=keep.rebased vehicle=%08X event=rebased serial=%llu distance=%.0f reason=relocation_receipt_applied_hold_clocks_restarted", id, static_cast<unsigned long long>(relocconsumers::Peek(id).serial), dPlayer);
					}
					// KW-1 (2026-11-07, user: "build it"): past the loaded cells the game can report no parent cell at all (16:11 run: 6 held vehicles
						// released as "other world" at ~510 m with cell=00000000 while the player's world was FF013B0E). No cell says nothing about the
						// world: the hold stays, still bound by view, distance and every other release; a real cell in another world still releases.
						// Only an unseen unoccupied decorative hold may time out on missing cell evidence.
						if (!v.cell) {
							if (!h.noCellSince) { h.noCellSince = now; TraceWorld(id, v, pv.world, "held_no_cell_world_unknown"); }
							else if (now - h.noCellSince > kNoCellHoldMs && !changes && trafficlod::TimeoutSafe(wanted,inSight,busy,id==own)) { TraceWorld(id, v, pv.world, "release_no_cell_too_long"); Release(id, "no cell for too long", dPlayer); ++changes; continue; }
						}
						else { h.noCellSince = 0; if (!SameWorld(v, pv.world)) { TraceWorld(id, v, pv.world, "release_other_world"); Release(id, "other world", dPlayer); continue; } }
					if (v.cell && v.world != pv.world) TraceWorld(id, v, pv.world, "held_in_far_cell");  // KW-1: not for no cell
					// H1: Health's verdict through the Census copy (was the core's own pair health record, a second judge): a broken pair loses the far pass where nobody can see it go, and its model unloads; the removal rule can then take it.
					if (!changes && !inSight && vehicleflight::CensusBroken(id) && dPlayer >= edge && trafficpool::WellHiddenFar(id, dPlayer)) { Release(id, "its pair is broken", dPlayer); ++changes; continue; }
					if (busy&&id!=own&&!Withdrawn(id)&&v.cell&&!changes&&!(v.flags&kFullLodFlag)&&
                        !vehicleflight::CensusBroken(id)&&trafficlod::PairAllowed(trafficpair::PairHealth(trafficpool::PairHealth(id)),false,false)&&
                        (!g_retry.count(id)||now>=g_retry.at(id))){
                        ++changes;g_retry[id]=now+3000;
                        RefView repaired;
                        if(CallSetLod(ref,1)&&ReadRef(ref,repaired)&&repaired.id==id&&(repaired.flags&kFullLodFlag)){
                            h.setLod=true;h.setPersist|=!(v.flags&kPersistentFlag)&&(repaired.flags&kPersistentFlag);
                            g_retry.erase(id);WriteJournal();
                        }
                    }
                    if (inSight || busy) h.seen = now;
					if (busy && id != own) { if (dPlayer > h.maxDist) h.maxDist = dPlayer; if (dPlayer > edge + 150.0 && v.has3D) h.had3DFar = true; continue; }
					if (dPlayer > h.maxDist) h.maxDist = dPlayer;
					if (dPlayer > edge + 150.0 && v.has3D) h.had3DFar = true;
					if (id == own) { Release(id, "player's own vehicle", dPlayer); ++changes; }
					else if (changes) continue;
					else if (dPlayer < edge - 50.0) { Release(id, "back inside the loaded area", dPlayer); ++changes; }
					else if (now - h.seen > kReleaseOutOfSightMs) { Release(id, "out of sight", dPlayer); ++changes; }
					continue;
				}
				if (now - g_candidates[id] > kForgetMs) { g_candidates.erase(id); continue; }
				// Wanted (traffic from birth) but not held: the reason is traced once per change (keep.skip), never silent.
				if (!(inSight || busy) || dPlayer < edge || id == own) continue;
                const auto health=trafficpair::PairHealth(trafficpool::PairHealth(id));
                const char* skip=Withdrawn(id)?"withdrawn":!EligibleWorld(ref,v,pv.world)?(v.cell?"other_world":"cell_unknown"):
                    (v.flags&kFullLodFlag)?"native_full_lod":
                    !trafficlod::PairAllowed(health,vehicleflight::CensusBroken(id),false)?"pair_unavailable":
                    busy&&!trafficlod::Admitted(demand,id)?"band_pending":
                    !trafficpair::MayHold(busy,decorative,g_max)?"budget":
                    g_retry.count(id)&&now<g_retry.at(id)?"retry_wait":nullptr;
                if(skip){if(wanted)TraceSkip(id,v,pv.world,skip,dPlayer,int(health));continue;}
                if(busy&&(!distances.count(id)||!trafficlod::FinalSite(distances.at(id),dPlayer,edge)))continue;
                if (v.world != pv.world) TraceWorld(id, v, pv.world, "hold_in_far_cell");
                if (changes) continue;
				++changes;
				if (!CallSetLod(ref, 1)) {g_retry[id]=now+3000;continue;}
				RefView after;
				if (!ReadRef(ref, after) || after.id!=id || !(after.flags & kFullLodFlag)) {
					logger::Write("Keep in sight: %08X refused Full LOD (flags 0x%X)", id, after.flags);
					g_retry[id]=now+3000;  // a refusal is not a foreign-owned flag
					continue;
				}
				Held h;
				h.setLod = true;
				h.setPersist = !(v.flags & kPersistentFlag) && (after.flags & kPersistentFlag);
				h.since = h.seen = now;
				h.maxDist = dPlayer;
				g_held[id] = h;
                if(wanted)PrepareResidence(ref,after,pv.world,g_held.at(id),dPlayer,edge,now,residencePosted);
                g_skipLogged.erase(id);g_retry.erase(id);
				if(wanted)++heldFromBirth;
				else if(!busy)++decorative;
				logger::Write("Keep in sight: holding %08X at %.0f m (visibility hold estimate %.0f m)%s, 3D %s, flags 0x%X -> 0x%X",
					id, dPlayer, edge, inSight ? "" : " (occupied / traffic, out of view)", after.has3D ? "loaded" : "none", v.flags, after.flags);
				WriteJournal();
			}

			g_pressure.Sample(now,~std::uint64_t(0),GetTickCount64()-now);
            if(g_pressure.until>g_pauseUntil.load())g_pauseUntil.store(g_pressure.until);
            if (now - g_reportAt >= 5000 && (!g_held.empty()||!demand.empty())) {
                logger::Write("OBS system=traffic.lod event=plan protected=%u reserved=%zu candidates=%zu pressure=%d",protectedCount,demand.size(),distances.size(),now<g_pressure.until);
				g_reportAt = now;
				unsigned with3D = 0; double farthest = 0;
				for (const auto& [id, h] : g_held) {
					RefView v;
					if (Resolve(id, v)) {
						if (v.has3D) ++with3D;
						farthest = std::max(farthest, std::hypot(double(v.pos.x) - pv.pos.x, double(v.pos.y) - pv.pos.y));
					}
				}
				logger::Write("Keep in sight: %zu held, %u with 3D loaded, farthest %.0f m (visibility hold estimate %.0f m)", g_held.size(), with3D, farthest, edge);
				std::size_t wantedCount = 0;
				{ std::lock_guard lock(g_wantedLock); wantedCount = g_wanted.size(); }
				logger::Write("OBS system=keep.birth vehicle=00000000 event=state wanted=%zu held_from_birth=%u max=%u held=%zu with_model=%u", wantedCount, heldFromBirth, g_birthMax, g_held.size(), with3D);
			}
		}
	}

	railguard::View RailView(){
        RefView p;float origin[3]{},forward[3]{};
        const auto player=Player();
        if(!player||!ReadRef(player,p)||!CameraView(origin,forward))return {};
        return {p.pos.x,p.pos.y,origin[0],origin[1],GetTickCount64()};
    }
    bool RoadPair(unsigned id,unsigned driver){
        std::lock_guard lock(g_wantedLock);
        const auto it=g_roster.find(id);
        return driver&&it!=g_roster.end()&&it->second==driver&&!g_withdrawn.count(id);
    }
#ifndef FVO_RELEASE
    void RoadFrame(){
        RefView v;const auto player=Player();
        const unsigned world=player&&ReadRef(player,v)&&v.world?FormIdOf(v.world):0;
        const bool allow=g_enabled&&GetTickCount64()>=g_pauseUntil.load()&&!lifecycle::InCover();
        roadtrial::Frame(world,allow);
        if(renderwatch::Enabled()){
            renderwatch::Roster roster{};
            if(world&&allow){
                std::lock_guard lock(g_wantedLock);
                for(const auto& [id,driver]:g_roster){
                    if(!id||g_withdrawn.count(id)||!g_wanted.count(id))continue;
                    if(roster.size==roster.rows.size())break;
                    roster.rows[roster.size++]={id,driver};
                }
            }
            renderwatch::Frame(world,roster);
        }
    }
#endif
    void Tick()
    {
		const ULONGLONG now = GetTickCount64();
		static fvopaths::Watch watch;  // re-read only when settings.ini changed (2026-10-29 audit)
		if (watch.Changed(fvopaths::Settings())) { g_readAt = now; ReadSettings(); }
		if (!g_resetAt) g_resetAt = now;
		if (now - g_resetAt < kSettleMs) return;  // let a load settle before touching references
		if (g_journalPending) { g_journalPending = false; CleanJournal(); }
		if (!g_enabled) { if (!g_held.empty()) ReleaseAll("turned off"); return; }
		realvehicles::ForEachLoadedStep(Found, nullptr, g_cursor);
		if (now - g_evalAt < kEvalMs) return;
		g_evalAt = now;
		Evaluate(now);
	}

	bool Matches(std::uint32_t id,std::uint32_t driver){
        std::lock_guard lock(g_wantedLock);
        const auto it=g_roster.find(id);
        // Rail first: driver 0 is a car moving with nobody in it, never a mismatch.
        return !g_withdrawn.count(id)&&(!driver||it==g_roster.end()||!it->second||it->second==driver);
    }
    // Plain snapshot only. The addon never acquires an engine or controller lock here.
    extern "C" __declspec(dllexport) double FVO_TrafficLodWindowV1(unsigned* pressure){
        if(pressure)*pressure=GetTickCount64()<g_pauseUntil.load()?1u:0u;
        return g_edge.load();
    }

    void Census(std::uint32_t id,std::uint32_t driver,bool retired)
    {
        if(!id)return;
        std::lock_guard lock(g_wantedLock);
        if(retired){ g_withdrawn.insert(id); g_roster.erase(id); g_wanted.erase(id); }
        else { g_withdrawn.erase(id); g_roster[id]=driver; g_wanted.insert(id); }
    }

    void WantFromBirth(std::uint32_t id)
	{
		if (!id || !g_birthMax) return;
		std::lock_guard lock(g_wantedLock);
		if(!g_withdrawn.count(id))g_wanted.insert(id);
	}
#ifndef FVO_RELEASE
	bool ReadCameraPose(float origin[3], float forward[3]) { return CameraView(origin, forward); }
#endif
	bool InCameraView(double x, double y, double z)
	{
		float o[3], f[3];
		if (!CameraView(o, f)) return true;
		const double cx = x - o[0], cy = y - o[1], cz = z - o[2], d = std::sqrt(cx * cx + cy * cy + cz * cz);
		return d <= 1.0 || (cx * f[0] + cy * f[1] + cz * f[2]) / d >= std::cos(double(g_coneDeg) * 3.14159265358979 / 180.0);
	}
	// Card CP-1: camera prediction. Two camera samples at least cameraahead::rules::minGap apart give the turn; a stale pair
	// (older than maxGap) reads as "turn unknown", which counts as seen. Sampled on demand: Retirement asks every frame while a
	// broken pair waits, so the samples stay fresh exactly when they are needed. Any thread; the samples are under a lock.
	int CameraAhead(double x, double y, double z, double seconds, double* turnDegPerS)
	{
		static std::mutex lock;
		static cameraahead::Sample prev, now;
		float o[3], f[3];
		if (!CameraView(o, f)) { if (turnDegPerS) *turnDegPerS = 0; return 3; }
		const double t = GetTickCount64() / 1000.0;
		cameraahead::Sample a, b;
		{
			std::lock_guard guard(lock);
			if (now.t < 0 || t - now.t >= cameraahead::rules::minGap) { prev = now; now.t = t; for (int i = 0; i < 3; ++i) { now.o[i] = o[i]; now.f[i] = f[i]; } }
			a = prev; b = now;
		}
		// Judge against the live camera (b's forward may be up to minGap old; the live one is the truth for "in view now").
		const double od[3] = { o[0], o[1], o[2] }, fd[3] = { f[0], f[1], f[2] };
		if (cameraahead::InCone(od, fd, x, y, z, std::cos(double(g_coneDeg) * 3.14159265358979 / 180.0), 0.0)) { if (turnDegPerS) *turnDegPerS = 0; return 1; }
		return cameraahead::Judge(a, b, x, y, z, seconds, double(g_coneDeg), turnDegPerS, 0.0);
	}
	void ForEachHeld(void (*visit)(std::uint32_t))
	{
		for (const auto& [id, h] : g_held) visit(id);
	}

	void Reset()
	{
#ifndef FVO_RELEASE
        renderwatch::Reset();
        roadtrial::Reset();
#endif
		{ std::lock_guard lock(g_wantedLock); g_wanted.clear(); g_roster.clear();g_withdrawn.clear(); }
		// The held refs belong to the save being left; the loaded save decides their state, and the journal (still listing
		// them) releases any that came back held once the world settles.
		for(auto& [id,h]:g_held)if(h.recovery)h.recovery->current=false;
        g_held.clear();
		g_candidates.clear();
		g_retry.clear(); g_pressure={}; g_pauseUntil.store(0); g_edge.store(190.); g_skipLogged.clear(); g_worldLogged.clear();
		g_cursor = {};
		g_resetAt = GetTickCount64();
		g_journalPending = true;
	}
}

// Card CP-1: camera prediction for the addon's Retirement. Optional export: an older addon never calls it; an older core lacks it and
// the addon keeps its far-and-out-of-sight rule. Returns vehiclekeep::CameraAhead's code; turnDegPerS may be null.
extern "C" __declspec(dllexport) int FVO_CameraAheadV1(double x, double y, double z, double seconds, double* turnDegPerS)
{
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !(seconds >= 0) || seconds > 3) return 3;
	return vehiclekeep::CameraAhead(x, y, z, seconds, turnDegPerS);
}

// Simple traffic step 2 (2026-12-19): the camera forecasts for traffic are gone (E2, the engine's visibility mask, replaced them).
// Adapters for older add-ons: envelope 3 (unknown), look forecast/pose 0 (none). FVO_TrafficCameraEvidenceV1 lives in api_traffic.cpp.
extern "C" __declspec(dllexport) int FVO_CameraEnvelopeAheadV1(double, double, double, double, double) { return 3; }
extern "C" __declspec(dllexport) int FVO_TrafficLookForecastV1(void*) { return 0; }
extern "C" __declspec(dllexport) int FVO_TrafficLookPoseV1(void*) { return 0; }
