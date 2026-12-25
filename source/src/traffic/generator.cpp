#include "../populationinspect.h"
#include "engineport.h"
// FVO Traffic: the Generator. Moved from core's trafficpool.cpp on 2026-10-29 (stage 1 of
// notes/TRAFFIC_ADDON_PROPOSAL_20261029.md) with the same rules, timings and "Traffic pool:" log lines; every engine step goes
// through core's API v2 (traffic_api.h).
//
// The spawn and seat steps are the ones confirmed in game on 2026-10-25 (notes/road-traffic-20261025/RESULT.md, run 02:05):
// the game's create-reference for the vehicle and the driver (the driver is seated inside its creation), then, once both have
// 3D, the driver must really sit (sit state > 0), else the instant seat every second, six tries at most.
#include "generator.h"
#include "../trafficsight.h"
#include "../trafficlod.h"
#include "../spawnrule.h"
#include "trafficprofileclient.h"
#include "admission.h"
#include "observations.h"
#include "fvolimits.h"
#include "fvopaths.h"
#include "trafficpair.h"
#include "spawnflow.h"
#include "roadclearance.h"
#include "retiringrecord.h"  // SW-1 / SW-2
#include "savedowed.h"
#include "factoryrecord.h"
#include "labpool.h"
#include "healthscore.h"
#include <cstring>
#include "../trafficcensusapi.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <limits>
#include <optional>
#include <string>
#include <functional>
#include <vector>
#include <map>
#include <set>

namespace generator
{
	namespace
	{
		const FvoTrafficApi* g_api = nullptr;
		FvoLog_t g_logFn = nullptr;
		void Log(const char* fmt, ...)
		{
			if (!g_logFn) return;
			char text[700];
			va_list args;
			va_start(args, fmt);
			std::vsnprintf(text, sizeof text, fmt, args);
			va_end(args);
			g_logFn(text);
		}

		constexpr unsigned kDriverBase = kFvoTrafficDriverBase;
        void BoundaryTrace(const engineport::Trace& event) {
#ifndef FVO_RELEASE
            static observations::Gate gate;
            const auto key=observations::Key(event.operation,event.vehicle)^observations::Key(event.caller,event.line);
            const auto state=observations::Key(event.reason,unsigned(event.event));
            if(gate.Sample(GetTickCount64(),key,state).emit)
                Log("traffic.boundary event=%s operation=%s caller=%s vehicle=%08X reason=\"%s\" request=%llu source=%s:%u",engineport::Name(event.event),event.operation,event.caller,event.vehicle,event.reason,static_cast<unsigned long long>(event.request),event.file,event.line);
#else
            (void)event;
#endif
        }
		constexpr unsigned kRev8 = 0xFE001033;        // SFBGS004.esm Rev8, as the addon matches it
		constexpr int kMaxSpots = fvolimits::kVehicles;  // cold-start spots + parking (fvolimits.h)
		constexpr ULONGLONG kCreateGapMs = 2500, kLoadWaitMs = 120000, kSeatEveryMs = 1000, kTripRetryMs = 2000, kWatchMs = 1000;
		constexpr int kRestarts = 5;          // a pair whose trip ended at its spot is started again this often
		constexpr ULONGLONG kIdleMs = 10000;  // ... after standing this long with no trip
		constexpr int kSeatTries = 6;
        // Rail-first (2026-12-24): the car is the unit, the driver is loaded onto it. A driver that fails is asked for again, later each time.
        constexpr ULONGLONG kDriverRetryMs = 5000, kDriverRetryMaxMs = 120000, kCarTripMs = 5000, kDriverGapMs = 500;
        // Drivers are asked for this far past the distance an empty seat can be noticed, plus what the player covers in kSeatLeadS.
        constexpr double kSeatLeadM = 60.0, kSeatLeadS = 6.0;
		constexpr double kSpawnNear = 350.0;  // m: a parking spot's driver only while the spot is this close (its cell is loaded)
		constexpr int kSnapMax = fvolimits::kVehicles;  // core's vehicle list capacity

		std::mutex g_lock;
		std::string g_wantWorld;
		std::vector<FvoPoolSpot> g_wantSpots;
		std::vector<int> g_wantReuse;
		std::vector<std::string> g_wantNames;
		FvoPoolTrip g_trip = nullptr;
        const char* (*g_tripRefusal)(unsigned,int*,int*) = nullptr;  // SR-1: the route side's last refusal reason (a fact)
        int (*g_routeRoom)(int,int*,int*,const char**) = nullptr;     // SR-3: trip room left on a cold-start slot's route
        SavedLaneFn g_savedLane=nullptr;
        bool (*g_savedFleetJourney)(unsigned,unsigned,const char*) = nullptr;
        unsigned long long g_revision=0,g_appliedRevision=~0ull;

		enum class St { Unknown, Empty, Created, Ready, Started, Failed };
        enum class FactoryPhase { Standby, Seating, Test, Ready, Departure, Road, Suspended, Transfer };
        std::optional<FactoryBay> g_wantFactory, g_factoryBay;
        FvoFactoryStockQueryV1 g_factoryStockQuery=nullptr;
        FvoFactorySiteFnV1 g_factorySite=nullptr;
        FvoFactoryBirthFnV1 g_factoryBirth=nullptr;
        FvoFactoryStockBindFnV1 g_factoryBind=nullptr;
        FvoFactoryStockObserveFnV1 g_factoryObserve=nullptr;
        FvoStockTransferFnV1 g_stockTransfer=nullptr;
        StockRoute g_stockRoute=nullptr;
        ULONGLONG g_stockSearchAt=0;
        unsigned g_stockInFlight=0;
        bool StockDispatchAvailable(){return g_stockTransfer&&g_stockRoute;}
        ULONGLONG g_factoryStockAt=0;
        ULONGLONG g_factorySearchAt=0;
        ULONGLONG g_factoryCandidateAt=0;
        std::size_t g_factorySearchCursor=0;
        ULONGLONG g_factoryCoverWorkUntil=0;
        std::vector<FvoPoolSpot> g_factoryAnchors;
        std::map<std::string,FactoryBay> g_belowStock;
        FactoryTrip g_factoryTrip = nullptr;
        FvoSpotMotionProofQueryV1 g_factoryProof = nullptr;
        FvoTrafficFactoryLeaseFnV1 g_factoryLease = nullptr;
        std::map<unsigned,unsigned> g_factoryArchived;
        constexpr char kFactorySlotPrefix[] = "factory:";
        constexpr char kBelowStockPrefix[] = "factory:below_world_";
        constexpr char kRuntimeStockPrefix[] = "factory:runtime_";
        constexpr wchar_t kRuntimeStockKey[] = L"factory_v2_runtime_";
        bool FactorySlotName(const std::string& name) { return name.starts_with(kFactorySlotPrefix); }
        std::string FactorySlotName(const FactoryBay& bay) { return kFactorySlotPrefix + bay.key; }
		struct Pair {
            bool handoffForeign = false;
            bool adopted = false;  // temporary driving claim; the chassis remains outside our retirement authority
            FactoryPhase factory = FactoryPhase::Standby;
            const char* factoryWhy = "factory_standby";
            std::uint64_t factoryLease = 0, factoryStarted = 0, factoryArrivalStep = 0;
            bool factoryReleased = false, factoryArrivalSample = false;
            bool factoryLoaded = false, factoryCommitted = false, factoryRevoked = false;
            bool factoryDriverUnsettled = false;
            ULONGLONG factoryDriverWriteAt = 0; // Consumed result awaits a registry write, never another create.
            bool factoryVehicleUnsettled = false;
            ULONGLONG factoryChassisWriteAt = 0;
            bool factoryPublicRecovered = false; // The public row won recovery; clear this source before creating stock.
            FvoRoadSiteV1 factoryOrigin{};
            FvoPoolSpot factoryArrival{};
            FvoStockTransferV1 stockTransfer{};
            std::string stockRoadName;
            std::size_t stockSearch=0;
            ULONGLONG stockPendingAt=0, stockTryAt=0;
            bool stockRoadWritten=false;
            // Lab pool (labpool.h): stranded = the player left this pair's cell; yields = proof deadlines missed in a row.
            bool labStranded=false;
            ULONGLONG labStrandedAt=0, labLeaseHoldUntil=0;
            int labYields=0;
            handoff::Progress handoff;
            bool handoffPending=false;
            bool handoffEligible=false, takeoverQueued=false;
            spawnflow::ObservedWait handoffWait;
			St st = St::Unknown;
			unsigned vehicle = 0, driver = 0;
			unsigned base = 0;         // the vehicle's base when the pair was made (0: an entry from before 2026-10-29)
            unsigned long long handoffLogAt = 0;  // throttles road_handoff_deferred (was ~100 lines/s per pair)
            unsigned long long handoffDeferSince = 0;  // first deferral: after 10 s the pair is released or cleaned up
			ULONGLONG missingSince = 0;  // Created: since when a half has not been answering
			ULONGLONG at = 0, seatAt = 0, tripAt = 0, watchAt = 0, idleSince = 0, askAt = 0, busySince = 0;
			bool owed = false;          // empty place held for a saved pair the game has not given back yet (HoldOwed)
			bool barred = false;        // FVO had this route in the loaded save: its cars come from the save, never from new creation
			ULONGLONG refusedAt = 0;   // last "cannot start a trip yet" line (a new reason, or every 10 min for the same one)
			unsigned refusedHash = 0;  // the reason last logged (2026-10-29: far spots waiting parked repeated it every 30 s)
			int tries = 0, restarts = 0;
			ULONGLONG no3DSince = 0, reloadAt = 0;  // the driver's 3D reload (see Started)
			int reloads = 0;
            bool observed = false, retired = false, routeWaitTold = false;
            std::wstring storedKey;     // archived row's exact original name, including legacy spot keys
            FvoPoolSpot birth{}; bool reserved = false;
            bool worldReleaseLogged = false;  /* C5 */
            FvoRoadProofV1 roadProof{};
            // Placement step 2 (2026-12-19): the stored placement state; changed only through MovePlace (spawnflow::Apply).
            spawnflow::PlaceState place{};
            bool Staged() const { return place.hold != spawnflow::Hold::Free; }
            ULONGLONG floorSampleAt = 0;
            double floorSampleGap = 0;
            bool armed = false; ULONGLONG bornAt = 0;
            ULONGLONG driverAfter = 0, railAt = 0, carTripAt = 0;  // next driver ask; the rail took a path for this car; next journey ask
            int driverFails = 0;
        healthscore::Account health;           // CH-3/CH-5: the continuous account (Health's only clock for a driving pair)
        bool brokenSticky = false; ULONGLONG brokenAt = 0;  // when Health first called it broken (Retirement reports the wait)              // CH-5: a Broken verdict not from the account's score never clears by itself
        double hx = 0, hy = 0, hz = 0; bool hHave = false;  // last judged position (moved since the last judgement)
        std::uint64_t relocSerial = 0; double relocToZ = 0; bool relocBase = false;  // the latest relocation receipt applied here: the fall baseline is its destination
        ULONGLONG hPosAt = 0;
        bool uncontrolledFall = false;
        bool fallRetirementPending = false;
        ULONGLONG spotAskAt = 0, accountLogAt = 0;          // CH-4 request pacing; the account's trace
            // Step 7, Health: the verdict, and the facts a step saw that only Health judges. faultConcealed: removal waits for Concealed, not just unseen.
            spawnflow::Verdict verdict = spawnflow::Verdict::Proving; const char* verdictWhy = ""; ULONGLONG judgedAt = 0, readyAt = 0;
            bool restorePending=false,restoreCleanup=false;
            spawnflow::BuriedRestore restoreProof{};
            const char* fault = nullptr; bool faultConcealed = false;
            ULONGLONG floatingSince = 0; // the driver seen with no vehicle around them (see Created)
            bool seatJudged = false, seatTested = false; ULONGLONG both3DSince = 0;          // per-model seat check (did its driver ever sit?)
            ULONGLONG seatPlayMs = 0, seatCheckAt = 0;                   // gameplay time both models were loaded and aboard without sitting

            // Card HR1 evidence: the pair's spot key (Demand), which stages it has reported, and where it was released (drive stage).
            std::string spotKey; bool bothLoadedOnce = false, brokenEvidenceJudged = false, bodyJudged = false, releaseAttempted = false, releaseJudged = false, driveJudged = false; double relX = 0, relY = 0;
            double radius=8,halfHeight=6;
            bool vehiclePending=false,driverPending=false; 
            bool vehicleIssued=false,driverIssued=false;
            std::uint64_t birthGrant=0;
            FvoBirthSource driverSource=FvoBirthSource::Fleet;
            FvoPoolSpot driverAt{};
            // Spawn flow step 2, Census: the pair's one state. Written only by SetLife (Census); every other step reads it.
            spawnflow::Life life = spawnflow::Life::None; const char* lifeWhy = "";
		};
		// 2026-10-29 12:29 run (the user: "vehicles flying without an NPC in it"): a driver whose vehicle flew ~430 m out lost its 3D
		// and never got it back when the vehicle returned to 130 m. A driving pair near the player whose vehicle has 3D and driver
		// none for kNo3DMs: the trip ends, the driver is disabled and enabled kReloadGapMs later (the game loads its 3D), then seated
		// again and given a new trip.
		constexpr double kDriver3DNear = trafficpair::kSeatAnimationRangeM;
		constexpr ULONGLONG kNo3DMs = 4000, kReloadGapMs = 600;
		constexpr int kMaxReloads = 3;
		constexpr ULONGLONG kNoModelMs = 3000, kApartMs = 6000;  // a driver seen with no vehicle model / still apart after being brought to it: the pair is disbanded
		std::string g_world;
		std::vector<FvoPoolSpot> g_spots;
		std::vector<int> g_reuse;  // 1: a parking spot: a parked vehicle there gets a driver when a route wants one
		std::vector<std::string> g_names;  // stable spot names (the addon's place / spawn / lane names); empty: by index
		std::vector<Pair> g_pairs;
        bool Info(unsigned id,FvoTrafficRef& r);
        bool ClearRecoveredFactorySource(int slot,Pair& p);
        bool IsFactorySlot(int slot) {
            return slot >= 0 && slot < int(g_names.size()) && FactorySlotName(g_names[std::size_t(slot)]);
        }
        bool IsRuntimeStock(int slot) {
            return slot>=0&&slot<int(g_names.size())&&g_names[std::size_t(slot)].starts_with(kRuntimeStockPrefix);
        }
        bool FactoryStock(unsigned id) {
            if (!id) return false;
            if (g_factoryBay && g_factoryBay->vehicle == id) return true;
            for(const auto& [name,stock]:g_belowStock)if(stock.vehicle==id)return true;
            if(const auto archived=g_factoryArchived.find(id);archived!=g_factoryArchived.end()){
                FvoTrafficRef ref{};
                if(Info(id,ref)&&retiringrecord::VehicleStillOurs(true,ref.isActor!=0,ref.baseId,archived->second))return true;
            }
            for (int slot = 0; slot < int(g_pairs.size()); ++slot)
                if (IsFactorySlot(slot) && g_pairs[slot].vehicle == id) return true;
            return false;
        }
		ULONGLONG g_createdAt = 0;
        ULONGLONG g_factoryCreatedAt = 0;
        // Population belongs to the world, never to the player's position or a
        // schedule evaluation. Creation is admitted at real, validated origins.
        struct WorldPool {std::vector<FvoPoolSpot> spots;std::vector<int> reuse;std::vector<std::string> names;std::vector<Pair> pairs;};
        std::map<std::string,WorldPool> g_worldPools;
        std::map<std::string,std::set<std::pair<long long,long long>>> g_observedOrigins;
        std::size_t g_observeCursor=0;
        auto OriginKey(const FvoPoolSpot& s){return std::pair{std::llround(s.x/4),std::llround(s.y/4)};}
        bool g_off = false;
        int g_admission = -1; std::size_t g_cursor = 0; ULONGLONG g_admissionAt = 0, g_lastTick = 0;
        std::vector<FvoPoolSpot> g_initialScene;std::set<int> g_initialRejected,g_modelUnavailable;
        // Every slot has one lane station. Staging never projects that station beneath the player.
        generator::FlowPose g_flowPose=nullptr;std::vector<FvoPoolSpot> g_slotPose;std::vector<char> g_slotPoseOk;
        constexpr ULONGLONG kFlowStepMs=250;
        ULONGLONG g_flowToldAt=0;
        const FvoPoolSpot& SlotPose(int i){return g_flowPose&&i>=0&&i<int(g_slotPose.size())&&g_slotPoseOk[std::size_t(i)]?g_slotPose[std::size_t(i)]:g_initialScene[std::size_t(i)];}
        std::map<int,std::vector<FvoPoolSpot>> g_initialAlternatives;std::map<int,int> g_initialAttempt,g_initialFails;int g_initialCursor=0;
        bool g_initialMap=false;
        bool g_initialClockPending=false;
        // 2026-11-06 (notes/SPAWN_DESIGN_20261106.md): spawning happens only behind the loading screen or the X panel.
        std::set<int> g_passRefused;              // refused in this window: tried again in the next one
        std::set<int> g_clearanceWaiting;
        bool g_wasCovered=false;std::atomic<ULONGLONG> g_rushAt{0};ULONGLONG g_rushSettlingAt=0;
        std::size_t g_handoffCursor=0;
        handoff::ReadFacts g_handoffFacts=nullptr;
        handoff::ReadHold g_readHold=nullptr;
        handoff::Release g_handoffRelease=nullptr;
        std::set<unsigned> g_takenRelease;  // KO-2a Handoff: taken frozen vehicles whose release is still asked for
        // Spawn flow v3 (spawnflow.h). Health's model and spot records (step 7; read by Demand and Siting), this window's Ledger tally
        // (step 10), the Siting source (step 5) and the optional Census copy for core readers (step 2).
        spawnflow::Records g_health;
        spawnflow::Tally g_tally;
        // Cards HR1/HR2: Demand's spot key per slot; Health's file (kept across loads; written by Health only); the test switch (card TS1).
        std::vector<std::string> g_spotKeys;
        FvoFleetRailAssignV1Fn g_fleetAssign=nullptr;
        FvoFleetRailReleaseV1Fn g_fleetRelease=nullptr;
        FvoFleetRailStateV1Fn g_fleetState=nullptr;
        FleetPath g_fleetPath=nullptr;
        ULONGLONG g_fleetRefreshAt=0;
        std::atomic<double> g_fleetViewerSpeed{0};
        // A refused live birth delays only its own slot. The core's own reason comes from FVO_TrafficBirthRefusalV1 and is logged in the add-on's own line.
        FvoBirthRefusalFnV1 g_birthRefusal=nullptr;
        int (*g_birthHidden)(unsigned,double,double,double)=nullptr;
        bool g_birthInSpotCell=false;  // simple traffic K6: the core creates cars in their own spot's cell (FVO_TrafficBirthInSpotCellV1)
        bool CoreRefusal(std::uint64_t grant,int slot,FvoBirthRefusalV1& out){out={};out.size=sizeof out;return g_birthRefusal&&grant&&g_birthRefusal(grant,slot,&out)==1;}
        void LogRefusal(const char* where,int slot,unsigned base,std::uint64_t grant,const FvoBirthRefusalV1* r){
            Log("OBS system=traffic.live vehicle=00000000 event=create_refused where=%s slot=%d base=%08X grant=%llu core_known=%d stage=%s reason=%s retry=this_slot_only",
                where,slot,base,static_cast<unsigned long long>(grant),int(r!=nullptr),r?r->stage:"-",r?r->reason:"core_recorded_no_reason_for_this_ticket");
        }
        FvoRelocationStatusFn g_relocation=nullptr;  // the core's relocation status (optional; null on an older core)
        int (*g_spotTest)(unsigned)=nullptr;  // ST-B: Pair Facts, the core's spot test result (0 none, 1 passed, 2 suspect, 3 failed, 4 running)
        bool g_healthLoaded=false;ULONGLONG g_healthSavedAt=0;
        constexpr const char* kHealthBuild=__DATE__ " " __TIME__;  // the build that made a record: a new build ages old evidence
        // F7 reader (card FR1): a copy of the model records, published after each tick; your allows queue here for Health to apply.
        std::mutex g_healthPubLock;std::map<unsigned,spawnhealth::Record> g_healthPub;std::vector<std::pair<unsigned,bool>> g_healthAllowQueue;
        std::map<std::string,spawnhealth::Record> g_healthSpotPub;std::map<unsigned,std::string> g_healthWhy;  // card RI-4: rejected spots, each model's last fail reason (readers: F7)
        std::wstring HealthFile(){return fvopaths::File(L"traffic_health.txt");}
        void HealthLoad(){
            if(g_healthLoaded)return;g_healthLoaded=true;g_health.build=kHealthBuild;
            const auto path=HealthFile();if(path.empty()){Log("OBS system=traffic.health event=file_load result=no_folder");return;}
            std::string text;if(FILE* f=_wfopen(path.c_str(),L"rb")){char buf[4096];std::size_t n;while((n=std::fread(buf,1,sizeof buf,f))>0)text.append(buf,n);std::fclose(f);}
            if(text.empty()){Log("OBS system=traffic.health event=file_load result=none_yet reason=new_record_file");return;}
            const bool ok=g_health.Load(text);int rejected=0;for(const auto& [k,r]:g_health.models)rejected+=r.rejected&&!r.allowed;
            g_health.dirty=false;
            Log("OBS system=traffic.health event=file_load result=%s models=%zu spots=%zu models_rejected=%d build=%s",ok?"read":"unknown_format_ignored",g_health.models.size(),g_health.spots.size(),rejected,kHealthBuild);
        }
        void HealthSave(ULONGLONG now,bool force){
            if(!g_healthLoaded||!g_health.dirty||(!force&&now-g_healthSavedAt<5000))return;
            g_healthSavedAt=now;const auto path=HealthFile();if(path.empty())return;
            const auto text=g_health.Save();const auto tmp=path+L".tmp";bool ok=false;
            if(FILE* f=_wfopen(tmp.c_str(),L"wb")){ok=std::fwrite(text.data(),1,text.size(),f)==text.size();ok=std::fclose(f)==0&&ok;}
            ok=ok&&MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
            if(ok)g_health.dirty=false;
            Log("OBS system=traffic.health event=file_save result=%s models=%zu spots=%zu error=%lu",ok?"written":"failed_kept_in_memory",g_health.models.size(),g_health.spots.size(),ok?0ul:GetLastError());
        }
        void HealthPublish(){
            std::lock_guard lock(g_healthPubLock);
            for(const auto& [id,allow]:g_healthAllowQueue){g_health.Allow(id,allow);Log("OBS system=traffic.health event=user_allow model=%08X allow=%d reason=f7_types",id,int(allow));}
            g_healthAllowQueue.clear();
            g_healthPub.clear();for(const auto& [k,r]:g_health.models)g_healthPub[unsigned(std::strtoul(k.c_str(),nullptr,16))]=r;
            g_healthSpotPub.clear();for(const auto& [k,r]:g_health.spots)if(r.rejected)g_healthSpotPub[k]=r;  // RI-4: only rejected spots are published
        }
        // One report into Health's store, traced with every change it caused (card HR1).
        void Evidence(int i,const Pair& p,spawnhealth::Stage stage,bool pass,const char* why){
            if(!p.base)return;
            if(!pass&&why&&*why){std::lock_guard lock(g_healthPubLock);g_healthWhy[p.base]=why;}  // RI-4: the model's last fail reason, for F7
            const auto c=g_health.Report(stage,p.base,p.spotKey,pass);const auto* r=g_health.Model(p.base);const int s=int(stage);
            Log("OBS system=traffic.health vehicle=%08X driver=%08X event=evidence slot=%d stage=%s result=%s model=%08X spot=%s reason=%s model_pass=%.1f model_fail=%.1f model_spots=%zu",
                p.vehicle,p.driver,i,spawnhealth::Name(stage),pass?"pass":"fail",p.base,p.spotKey.empty()?"none":p.spotKey.c_str(),why,r?r->stage[s].pass:0.0,r?r->stage[s].fail:0.0,r?r->stage[s].with.size():std::size_t(0));
            if(c.modelRejected)Log("OBS system=traffic.health event=model_rejected model=%08X stage=%s pass=%.1f fail=%.1f spots=%zu reason=fails_at_several_spots; Demand leaves it out (trial every %d asks)",p.base,spawnhealth::Name(stage),r->stage[s].pass,r->stage[s].fail,r->stage[s].with.size(),spawnhealth::rules::retrialEvery);
            if(c.modelCleared)Log("OBS system=traffic.health event=model_cleared model=%08X stage=%s reason=passed_since",p.base,spawnhealth::Name(stage));
            if(c.spotRejected)Log("OBS system=traffic.health event=spot_rejected slot=%d spot=%s stage=%s reason=fails_with_several_models",i,p.spotKey.c_str(),spawnhealth::Name(stage));
            if(c.spotCleared)Log("OBS system=traffic.health event=spot_cleared slot=%d spot=%s stage=%s",i,p.spotKey.c_str(),spawnhealth::Name(stage));
            if(c.unexplained)Log("OBS system=traffic.health event=unexplained slot=%d model=%08X spot=%s stage=%s reason=same_model_same_spot_keeps_failing; no verdict: likely an FVO fault, not the model or the spot",i,p.base,p.spotKey.c_str(),spawnhealth::Name(stage));
        }
        // A pair Health called broken: its fail goes to the stage it never got past (only when that stage could be tested).
        void BrokenEvidence(int i,const Pair& p,const char* why){
            if(why&&(!std::strcmp(why,"taken_by_the_player")||!std::strcmp(why,"driver_dead")||!std::strcmp(why,"empty_vehicle")||!std::strcmp(why,"seated_no_trip")))return;  // SR-2: no trip is the route side's, not the model's or the spot's  // EV-1: an emptied car is the world's doing, not the model's or the spot's
            if(!p.bothLoadedOnce){Log("OBS system=traffic.health vehicle=%08X event=not_tested slot=%d reason=%s why=models_never_loaded",p.vehicle,i,why?why:"");return;}
            if(p.releaseAttempted&&!p.releaseJudged)Evidence(i,p,spawnhealth::Stage::Release,false,why?why:"broken_before_release");
            else if(p.releaseJudged&&!p.driveJudged)Evidence(i,p,spawnhealth::Stage::Drive,false,why?why:"broken_while_driving");
        }
        FvoTrafficCensusPublishV1 g_censusPublish=nullptr;FvoTrafficCensusForgetV1 g_censusForget=nullptr;
        FvoTrafficBirthFnV1 g_birthListener=nullptr;
        FvoTrafficBirthFnV2 g_roadBirth=nullptr;
        FvoRoadCheckFnV1 g_roadCheck=nullptr;
        AdoptionSite g_adoptionSite=nullptr;
        FvoAdoptionFactsFnV1 g_adoptionFacts=nullptr;
        FvoAdoptionClaimFnV1 g_adoptionClaim=nullptr;
        int (*g_roadVehicles)(FvoTrafficVehicle*,int)=nullptr;
        std::set<int> g_madeThisWindow;   // card C2: slots given a birth in the open window (the Ledger's made vs kept)

		struct Pos { double x = 0, y = 0, z = 0; };
		using Snap = std::vector<FvoTrafficVehicle>;
        // Step 2, Census: the only writer of a pair's state. A transition the flow never makes is refused and traced, never applied.
        // The core's copy (trafficcensusapi.h) is published when the core offers it; it is a read-only copy, never a second registry.
        void CensusPublish(int slot,const Pair& p);
        void SetLife(int slot,Pair& p,spawnflow::Life to,const char* why){
            if(p.life==to)return;
            if(!spawnflow::Allowed(p.life,to)){
                Log("OBS system=traffic.census vehicle=%08X driver=%08X event=refused slot=%d from=%s to=%s reason=%s",p.vehicle,p.driver,slot,spawnflow::Name(p.life),spawnflow::Name(to),why);return;}
            Log("OBS system=traffic.census vehicle=%08X driver=%08X event=state slot=%d from=%s to=%s control=%d reason=%s",p.vehicle,p.driver,slot,spawnflow::Name(p.life),spawnflow::Name(to),spawnflow::Control(to),why);
            p.life=to;p.lifeWhy=why;
            if(!p.vehicle)return;  // no vehicle yet (creation queued): CensusPublish sends this state once the id arrives (change card C2)
            if(to==spawnflow::Life::Gone||to==spawnflow::Life::None){if(g_censusForget)g_censusForget(p.vehicle);return;}
            CensusPublish(slot,p);
        }
        // Placement step 2: the only writer of Pair::place. A refused transition changes nothing and is a Ledger bug report.
        void MovePlace(int slot,Pair& p,spawnflow::PlaceEvent e){
            const auto before=p.place;
            if(!spawnflow::Apply(p.place,e)){
                Log("OBS system=traffic.ledger vehicle=%08X event=refused_transition slot=%d place_event=%s hold=%s",
                    p.vehicle,slot,spawnflow::Name(e),spawnflow::Name(before.hold));
                return;
            }
            if(before.hold!=p.place.hold)
                Log("OBS system=traffic.placement vehicle=%08X event=place slot=%d place_event=%s hold=%s->%s",
                    p.vehicle,slot,spawnflow::Name(e),spawnflow::Name(before.hold),spawnflow::Name(p.place.hold));
        }
        // S1 (spawn one-place cards): the pair's lifecycle is the Census (Life). Birth's own progress (St) is read only by Birth; other steps
        // read these named answers. Driving: handed to the driving pipeline (Driving or Recovering). BirthFailed: Birth's fact that it
        // could not make or seat the pair (St::Failed). SlotFree: the Arbiter's free slot (nothing made there, nothing queued).
        bool Driving(const Pair& p){return p.life==spawnflow::Life::Driving||p.life==spawnflow::Life::Recovering;}
        bool BirthFailed(const Pair& p){return p.st==St::Failed;}
        bool SlotFree(const Pair& p){return p.st==St::Empty&&!p.owed&&!p.barred;}
        // The core's read-only copy of the current state (trafficcensusapi.h). Also called when a queued creation gives the vehicle its id,
        // so the copy never misses a pair born before its id existed (2026-11-06 run: every Census line had vehicle 0).
        void CensusPublish(int slot,const Pair& p){
            if(!g_censusPublish||!p.vehicle)return;
            FvoTrafficCensusV1 c;c.vehicle=p.vehicle;c.driver=p.driver;c.model=p.base;c.slot=slot;c.life=int(spawnflow::ToOwner(p.life));c.control=spawnflow::Control(p.life);c.at=GetTickCount64();
            std::snprintf(c.reason,sizeof c.reason,"%s",p.lifeWhy?p.lifeWhy:"");
            if(g_censusPublish(&c)==2)Log("OBS system=traffic.census vehicle=%08X event=stronger_owner slot=%d reason=core_owner_record_holds_it",p.vehicle,slot);
        }

		bool Info(unsigned id, FvoTrafficRef& r) { return id && engineport::Forward<&FvoTrafficApi::ref>(g_api,"ref","generator",0u,id, &r) != 0; }
		bool Exists(unsigned id) { FvoTrafficRef r; return Info(id, r); }
		unsigned BaseId(unsigned id) { FvoTrafficRef r; return Info(id, r) ? r.baseId : 0; }
		bool Usable(unsigned id, bool& has3D)
		{
			FvoTrafficRef r;
			has3D = false;
			if (!Info(id, r) || !r.usable) return false;
			has3D = r.has3D != 0;
			return true;
		}
        bool AdoptionStillOurs(const Pair& p){
            FvoAdoptionOwner owner=FvoAdoptionOwner::OtherProtected;
            return p.adopted&&g_adoptionFacts&&g_adoptionFacts(p.vehicle,p.base,&owner)&&
                trafficadoption::MayClaim(owner,true,true,false);
        }
        bool PlayerTook(const Pair& p){
            if(p.adopted)return !AdoptionStillOurs(p);
            return p.vehicle&&g_api->playerTook&&g_api->playerTook(p.vehicle);
        }
		bool LooksLikeActor(unsigned id) { FvoTrafficRef r; return Info(id, r) && r.isActor; }
		bool IsDead(unsigned id) { FvoTrafficRef r; return Info(id, r) && r.dead; }
		Pos PosOf(unsigned id) { FvoTrafficRef r; Pos p; if (Info(id, r)) { p.x = r.x; p.y = r.y; p.z = r.z; } return p; }
		bool Aboard(unsigned driver, unsigned vehicle) { return driver && vehicle && engineport::Forward<&FvoTrafficApi::vehicleOf>(g_api,"vehicleOf","generator",0u,driver) == vehicle; }
		bool HasBody(unsigned vehicle,const Snap& snap){return std::any_of(snap.begin(),snap.end(),[&](const auto& v){return v.id==vehicle&&v.hasBody;});}
		// Seated (2026-10-29 22:36 run): the game reports sit state 0 until it next processes the driver; aboard with both models
		// and the driver on the vehicle (under 1 m) is in the seat.
		bool SeatedPair(bool v3D,bool d3D,bool aboard,int sit,double separation){
			return trafficpair::ReadyAt(v3D,d3D,aboard,sit,separation);}  // sitting (sit state 3), not merely linked
		// AP-1 (2026-11-21): in the air only when the ground there is known and the car is well above it. Unknown ground (off the
		// road, no navmesh) is not proof of air: 17:36 run, FF100060 stood on the ground 40 m off its lane, was frozen as "in the air",
		// and its driver ended 92.7 m from it.
        trafficpair::Support FloorAt(const Pair& p,const FvoTrafficRef& v,ULONGLONG now){
            double nav=0,baked=0;
            const int known=g_api->ground?engineport::Forward<&FvoTrafficApi::ground>(
                g_api,"ground","generator",0u,v.x,v.y,v.z,&nav,&baked):0;
            return trafficpair::SupportAt(v.z,known,nav,baked,now,p.floorSampleAt,p.floorSampleGap);
        }

		// Bound at the start of a frame, so a concurrent load cannot redirect an old frame's writes.
        std::wstring g_profileIni;
#ifdef FVO_GENERATOR_TEST
        std::wstring g_testIni;
        const std::wstring& Ini(){return g_testIni;}
#else
        const std::wstring& Ini() { return g_profileIni; }
#endif
		std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
		std::wstring PairKey(int i)
		{
			const bool named = i < int(g_names.size()) && !g_names[std::size_t(i)].empty();
			return named ? L"pair_" + Wide(g_names[std::size_t(i)]) : L"spot" + std::to_wstring(i);
		}
        std::wstring FactoryKey(int i) {
            if(IsRuntimeStock(i))return kRuntimeStockKey+Wide(g_names[std::size_t(i)].substr(sizeof kRuntimeStockPrefix-1));
            return L"factory_v1_" + Wide(g_names[std::size_t(i)].substr(sizeof kFactorySlotPrefix - 1));
        }
        void LoadFactoryIds(int i, Pair& p) {
            wchar_t text[384]{};
            GetPrivateProfileStringW(Wide(g_world).c_str(), FactoryKey(i).c_str(), L"", text, DWORD(std::size(text)), Ini().c_str());
            const bool runtime=IsRuntimeStock(i);
            const auto stock=runtime?factoryrecord::Read(text):factoryrecord::Stock{};
            const auto row=runtime?stock.pair:retiringrecord::ParsePair(text);
            p.vehicle=row.vehicle;p.driver=row.driver;p.base=row.base;
            p.factoryCommitted=row.staged;p.factoryRevoked=row.surplus;
            unsigned unsettled=0;
            std::swscanf(text,L"%*x %*x %*x %*x %*x %x",&unsettled);
            p.factoryDriverUnsettled=unsettled!=0;
            if(runtime){
                p.factoryOrigin=stock.origin;
                p.factoryVehicleUnsettled=stock.vehicleUnsettled;
                p.factoryDriverUnsettled=stock.driverUnsettled;
            }
            p.factoryLoaded=true;
        }
        bool WriteRegistry(const wchar_t* section, const wchar_t* key, const wchar_t* value) {
#ifndef FVO_GENERATOR_TEST
            // Lock only the file operation, never engine queries/mutations made by Tick.
            trafficprofileclient::Guard files;
            if (!files) return false;
#endif
            return WritePrivateProfileStringW(section, key, value, Ini().c_str())!=0;
        }
		void LoadIds(int i, Pair& p)
		{
			wchar_t text[64]{};
			GetPrivateProfileStringW(Wide(g_world).c_str(), PairKey(i).c_str(), L"", text, 64, Ini().c_str());
			const auto row=retiringrecord::ParsePair(text);
			p.vehicle=row.vehicle;p.driver=row.driver;p.base=row.base;MovePlace(i,p,row.staged?spawnflow::PlaceEvent::RestoredStaged:spawnflow::PlaceEvent::RestoredFree);p.restorePending=row.vehicle&&row.driver&&row.base;
		}
		bool SaveIds(int i, const Pair& p)
		{
            // Existing registry records imply the chassis may be retired after a reload.
            if(p.adopted)return true;
            if(IsFactorySlot(i)){
                // A lease and its readiness verdict must be re-proved after loading a save.
                const retiringrecord::PairRow pair{p.vehicle,p.driver,p.base,p.factoryCommitted,p.factoryRevoked};
                const bool runtime=IsRuntimeStock(i);
                auto value=runtime?factoryrecord::Write({pair,p.factoryDriverUnsettled,p.factoryVehicleUnsettled,p.factoryOrigin}):
                    retiringrecord::FormatPair(pair);
                if(value.empty())return false;
                if(!runtime&&p.factoryDriverUnsettled)value+=L" 1";
                if(p.vehicle&&p.base)g_factoryArchived[p.vehicle]=p.base;
                return WriteRegistry(Wide(g_world).c_str(),FactoryKey(i).c_str(),p.vehicle||p.factoryVehicleUnsettled?value.c_str():nullptr);
            }
			const auto value=retiringrecord::FormatPair({p.vehicle,p.driver,p.base,p.Staged(),p.retired});
			const auto key=p.storedKey.empty()?PairKey(i):p.storedKey;
			return WriteRegistry(Wide(g_world).c_str(),key.c_str(),value.c_str());
		}

        // A landing spot works like a placement: a vehicle waits there, one per spot, once the player is in range, and stays for later. Kept in trafficpool.ini per world; a remembered id is checked by its base.
        struct Landing{FvoPoolSpot at{};std::string key;unsigned vehicle=0,base=0;bool loaded=false,pending=false;FvoPoolSpot requestAt{};};
        std::vector<Landing> g_landings;
        bool g_coldFilling=false;
        ULONGLONG g_landingAt=0;
        constexpr double kRidFar = 350.0;  // no notice distance from the core: this far counts as far
        Pos g_playerAt{};
        // V1 (spawn one-place cards, strip build 3): the one answer to "can the player notice this point?". Every unseen rule below reads
        // it and none measures on its own. Each part is measured at most once per answer, only when a rule asks for it.
        int (*g_panelCover)()=nullptr;
        struct Sight {
            double x = 0, y = 0, z = 0; unsigned base = 0; bool driver = false; int screen = 0;  // screen: presentation (2+ covered, 1 play)
            int exposure_ = -1; double notice_ = -1;
            bool Covered() const { return spawnrule::ProvenCover(screen,screen==2&&g_panelCover&&g_panelCover()!=0); }
            double Dist() const { return std::hypot(x - g_playerAt.x, y - g_playerAt.y); }
            double Notice() { if (notice_ < 0) notice_ = g_api->noticeFar ? engineport::Forward<&FvoTrafficApi::noticeFar>(g_api, "noticeFar", "generator", 0u, driver ? 0u : base) : kRidFar; return notice_; }
            bool Far(bool fell = false) { return spawnflow::RetirementDistance(Dist(), z - g_playerAt.z, fell) >= Notice(); }
            int Exposure() { if (exposure_ < 0) exposure_ = g_api->exposure ? engineport::Forward<&FvoTrafficApi::exposure>(g_api, "exposure", "generator", 0u, x, y, z) : 0; return exposure_; }  // 1 seen, 2 hidden, 0 unknown
        };
        Sight SightAt(double x, double y, double z, unsigned base = 0, bool driver = false) {
            Sight s; s.x = x; s.y = y; s.z = z; s.base = base; s.driver = driver;
            s.screen = g_api->presentation ? engineport::Forward<&FvoTrafficApi::presentation>(g_api, "presentation", "generator", 0u) : 0;
            return s;
        }
        // Birth's rule for a spot it acts at: the map covers it, or it is hidden and the player has never seen that spot.
        bool Concealed(const FvoPoolSpot& sp,Pair& p){
            if(!g_api->presentation||!g_api->exposure)return false;
            auto s=SightAt(sp.x,sp.y,sp.z);if(!s.screen)return false;
            if(s.Covered())return true;
            if(s.screen!=1)return false;
            const int visibility=s.Exposure();
            if(visibility==1){p.observed=true;g_observedOrigins[g_world].insert(OriginKey(sp));}
            if(g_observedOrigins[g_world].count(OriginKey(sp)))p.observed=true;
            return !p.observed&&visibility==2;
        }
        bool Measure(Pair& p,unsigned base){if(!g_api->hullSize||!engineport::Forward<&FvoTrafficApi::hullSize>(g_api,"hullSize","generator",0u,base,&p.radius,&p.halfHeight)){p.radius=8;p.halfHeight=6;return false;}return true;}  // no stored bounds: generous default
        bool Retiring(unsigned id);
        RoadSpacingGate g_roadSpacing=nullptr;
        const char* Occupied(int self,const FvoPoolSpot& at,const Snap& snap,const RoadSite& road,double& gap,const Pair* moving=nullptr){
            const auto* shape=moving?moving:self>=0&&self<int(g_pairs.size())?&g_pairs[self]:nullptr;
            const double radius=shape?shape->radius:8;
            const double height=shape?shape->halfHeight:6;
            const unsigned own=shape?shape->vehicle:0;
            const spawnflow::Pose site{at.x,at.y,at.z,at.heading};
            const auto spacing=[&](const FvoPoolSpot& other,double otherRadius,double otherHeight,bool onRoad){
                const auto local=spawnflow::VehicleSpacing(site,radius,height,{other.x,other.y,other.z},otherRadius,otherHeight);
                if(local)return local;
                return onRoad&&road.interval>0&&g_roadSpacing&&g_roadSpacing(self,road,other,gap)?"kilometre_gap_occupied":nullptr;
            };
            for(const auto& v:snap)if(v.id&&v.id!=own){
                const auto why=spacing({v.x,v.y,v.z,0},v.radius>0?v.radius:8,v.halfHeight>0?v.halfHeight:6,true);
                if(!why)continue;
                FvoTrafficRef seen{};if(!v.hasBody&&Info(v.id,seen)&&seen.disabled&&!seen.has3D)continue;
                return why;
            }
            // Include pending native creations, not just this frame's stale snapshot.
            for(int j=0;j<int(g_pairs.size());++j){if(j==self)continue;const auto& q=g_pairs[std::size_t(j)];
                if(own&&q.vehicle==own)continue;
                FvoTrafficRef ref{};const bool live=Info(q.vehicle,ref);
                const auto pos=live?FvoPoolSpot{ref.x,ref.y,ref.z,0}:q.birth;  // one being checked holds the place it is going to
                if(live||q.reserved){
                    const bool pending=q.vehiclePending;
                    if(const auto why=spacing(pos,q.radius,q.halfHeight,live||pending))return why;
                }
            }
            return nullptr;
        }

        FvoRushState g_rush{};std::mutex g_rushLock;
        std::atomic<bool> g_rushRequest{false};
        bool g_rushFill=false;int g_rushMade=0; // Start/Swap fill in progress under the editor panel
        bool g_coverPassDone=false;
        std::set<std::pair<unsigned,unsigned>> g_adoptionScanned;
        bool g_rosterRecoveryPending=true;
        ULONGLONG g_linkedRecoveryAt=0,g_registryRecoveryAt=0;
        // A saved row waiting for the game to build its vehicle. slot: the place held for it; released: the X panel filled that place.
        struct DeferredPair { std::wstring key; retiringrecord::PairRow row; int slot=-1; bool released=false; unsigned long long nearMs=0; ULONGLONG checkedAt=0; };
        savedowed::Places g_savedAt;std::wstring g_savedAtWritten;ULONGLONG g_savedAtAt=0;
        std::vector<DeferredPair> g_deferredRegistry;
        std::size_t g_registryRecoveryCursor=0;
        constexpr ULONGLONG kLinkedRecoveryIntervalMs=3000,kRegistryRecoveryIntervalMs=250;
        constexpr std::size_t kRegistryRecoveryBatch=12;
        bool XPanelCovered(){return !g_panelCover||g_panelCover()!=0;}
        // Spares: a list older versions saved (key `spares`: hidden vehicle/driver pairs kept for reuse). Nothing adds to it any more;
        // CoverPass retires what is still listed and Retirement drops entries as they go, so the record empties itself.
        struct Spare{unsigned vehicle=0,driver=0,base=0;};std::vector<Spare> g_spares;std::string g_sparesWorld;
        // Retirement owns these ids until save reset, even after deletion is acknowledged. An orphan scan or stale
        // spare entry must never reclaim a reference while the engine still has deferred work for it.
        std::set<unsigned> g_retiring;
        bool Retiring(unsigned id){return id&&g_retiring.count(id)!=0;}
        void SaveSpares(){
            if(g_world.empty())return;std::wstring list;
            for(const auto& sp:g_spares){wchar_t b[40];swprintf(b,40,L"%s%08X %08X %08X",list.empty()?L"":L", ",sp.vehicle,sp.driver,sp.base);list+=b;}
            WriteRegistry(Wide(g_world).c_str(),L"spares",list.c_str());
        }
        void LoadSpares(){
            if(g_sparesWorld==g_world)return;g_sparesWorld=g_world;g_spares.clear();
            std::vector<wchar_t> buf(65536);GetPrivateProfileStringW(Wide(g_world).c_str(),L"spares",L"",buf.data(),DWORD(buf.size()),Ini().c_str());
            for(const wchar_t* c=buf.data();*c;){Spare sp{};wchar_t* e=nullptr;
                sp.vehicle=unsigned(std::wcstoul(c,&e,16));if(e==c){++c;continue;}c=e;
                sp.driver=unsigned(std::wcstoul(c,&e,16));if(e==c)break;c=e;
                sp.base=unsigned(std::wcstoul(c,&e,16));if(e==c)break;c=e;
                // A remembered id can be something else in this save: only a vehicle that still has that base counts.
                FvoTrafficRef v{},d{};
                if(sp.vehicle&&sp.base&&!Retiring(sp.vehicle)&&!Retiring(sp.driver)&&g_api->ref&&engineport::Forward<&FvoTrafficApi::ref>(g_api,"ref","generator",0u,sp.vehicle,&v)&&v.baseId==sp.base&&engineport::Forward<&FvoTrafficApi::ref>(g_api,"ref","generator",0u,sp.driver,&d)&&d.isActor&&!d.dead)g_spares.push_back(sp);
                while(*c==L','||*c==L' ')++c;}
        }
        // Only a pair on a trip, and not one just born: a new pair is still waiting for its models, its seat and its pilot.
        // A pair given up on (St::Failed) is bad too: it has no job, so nothing else ever looks at it again.
        // A pair is one unit (2026-10-30, the user: "when you disband one you can easily disband its vehicle too"; hiding only the driver
        // left empty vehicles scattered along the routes). Both are hidden, never deleted (deleting traffic has crashed the game), and the
        // position is filled again, at its next lane alternative if it has one, so a spot that keeps failing varies. A pair that already
        // came off the shelf and failed again stays hidden for good: it is not offered a third time.
        // The line keeps the evidence the disband removes from view (the user: does this also find the cause?): the model, where the pair
        // was born and where each half ended up, so a run shows what the failures share.
        // Hidden now, deleted once the hide has landed (a disable is queued).
        struct Doomed{unsigned id;ULONGLONG at;bool submitted=false;unsigned baseId=0;ULONGLONG retryAt=0,missingSince=0;int refused=0;unsigned chassis=0;bool actor=false;};
        std::vector<Doomed> g_doomed;
        // SW-1 Census (2026-11-07, user: "yes write both but maintain mandate"): a pair being retired stays in the Census, saved per world
        // in trafficpool.ini under the additive key `retiring` (vehicle vbase driver dbase, comma separated), until Retirement reports it
        // gone. Retirement reports (CensusRetiringSave / CensusRetiringClear); only the Census writes the record. Older files: no key.
        using RetiringEntry=retiringrecord::Entry;  // the pure parts: retiringrecord.h (tests/traffic_rules_test.cpp)
        std::vector<RetiringEntry> g_retiringSaved;std::string g_retiringWorld;
        void SaveRetiringSaved(){
            if(g_world.empty())return;const std::wstring list=retiringrecord::Format(g_retiringSaved);
            WriteRegistry(Wide(g_world).c_str(),L"retiring",list.empty()?nullptr:list.c_str());
        }
        void LoadRetiringSaved(){
            if(g_retiringWorld==g_world)return;g_retiringWorld=g_world;
            std::vector<wchar_t> buf(65536);GetPrivateProfileStringW(Wide(g_world).c_str(),L"retiring",L"",buf.data(),DWORD(buf.size()),Ini().c_str());
            g_retiringSaved=retiringrecord::Parse(buf.data());
        }
        void CensusRetiringSave(unsigned vehicle,unsigned driver,const char* why){
            if(!vehicle&&!driver)return;LoadRetiringSaved();
            for(const auto& e:g_retiringSaved)if((vehicle&&e.vehicle==vehicle)||(driver&&e.driver==driver))return;
            FvoTrafficRef v{},d{};RetiringEntry e;e.vehicle=vehicle;e.driver=driver;
            if(vehicle&&Info(vehicle,v))e.vbase=v.baseId;if(driver&&Info(driver,d))e.dbase=d.baseId?d.baseId:kDriverBase;else if(driver)e.dbase=kDriverBase;
            g_retiringSaved.push_back(e);SaveRetiringSaved();
            Log("OBS system=traffic.census vehicle=%08X driver=%08X event=retiring_saved base=%08X driver_base=%08X reason=%s",vehicle,driver,e.vbase,e.dbase,why?why:"");
        }
        void CensusRetiringClear(unsigned id,const char* why,unsigned paired=0){
            if(!id&&!paired)return;LoadRetiringSaved();
            const bool first=retiringrecord::Clear(g_retiringSaved,id);
            const bool second=retiringrecord::Clear(g_retiringSaved,paired);
            if(!first&&!second)return;
            SaveRetiringSaved();Log("OBS system=traffic.census vehicle=%08X event=retiring_cleared reason=%s",id,why);
        }
        // A failed lookup is not proof the reference is gone (2026-10-31 18:59 run: FF016B4E read as gone at 19:02:53, built again at 19:04:23 and stayed parked with no driver).
        constexpr ULONGLONG kDoomedMissingMs=15000,kDeleteRetryMs=5000,kDeleteRetryMaxMs=60000;
        constexpr int kDeleteGiveUp=6;
        ULONGLONG g_clock=0;  // this update's time
        // Step 9, Retirement: the only remover. Every removal in the addon comes here with its reason; each caller has already waited for a cover
        // or for the pair to be out of sight (spawnflow::MayRemove). Never a vehicle the world owns: one the player took is refused here.
        // A spot barred by "FVO was here" opens again only for a car FVO itself removes: spot name -> the car last seen on it.
        std::set<std::string> g_barred;std::map<unsigned,std::string> g_heldBy;
        struct RetirementOrder {
            unsigned vehicle,driver;
            const char* why;
            const char* rule;
            spawnflow::Removal decision;
        };
        handoff::RetireShow g_retireShowV2=nullptr;
        void ApplyRetirement(const RetirementOrder& order){
            if(!order.decision.now)return;
            const auto [vehicle,driver,why,rule,decision]=order;
            if (vehicle && g_fleetRelease) g_fleetRelease(vehicle);
            Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=grant speaker=arbiter reason=%s rule=%s",vehicle,driver,why,rule);
            if(const auto was=g_heldBy.find(vehicle);vehicle&&was!=g_heldBy.end()){
                if(g_barred.erase(was->second))Log("OBS system=traffic.saved vehicle=%08X event=spot_reopened reason=fvo_removed_its_car why=%s",vehicle,why);
                g_heldBy.erase(was);
            }
            CensusRetiringSave(vehicle,driver,why);  // SW-1: kept in the Census until gone, across loads
            ++g_tally.retired;if(vehicle&&g_censusForget)g_censusForget(vehicle);  // Census: gone from traffic; the core copy forgets only traffic metadata
            Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=request already_retiring=%d reason=%s",vehicle,driver,Retiring(vehicle),why);
            if(vehicle&&engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,vehicle))engineport::Forward<&FvoTrafficApi::endJob>(g_api,"endJob","generator",0u,vehicle,"traffic: unhealthy pair deleted");
            const auto oldSize=g_spares.size();
            g_spares.erase(std::remove_if(g_spares.begin(),g_spares.end(),[&](const Spare& sp){return sp.vehicle==vehicle||sp.driver==driver||sp.driver==vehicle||sp.vehicle==driver;}),g_spares.end());
            for(const unsigned id:{vehicle,driver})if(id){
                const bool camera=std::strncmp(rule,"deep_below_terrain",18)!=0;
                if(g_retireShowV2)g_retireShowV2(id,vehicle,id==driver,camera);
                if(g_retiring.insert(id).second){
                    FvoTrafficRef known{};Info(id,known);
                    g_doomed.push_back({id,g_clock});
                    g_doomed.back().baseId=known.baseId;
                    g_doomed.back().chassis=vehicle;
                    g_doomed.back().actor=id==driver;
                    Log("OBS system=traffic.retirement vehicle=%08X event=queued base=%08X lookup_ok=%d disabled=%d model=%d",id,known.baseId,known.id!=0,known.disabled,known.has3D);
                }
            }
            if(g_spares.size()!=oldSize)SaveSpares();
        }
        auto FinishRetirement(std::vector<Doomed>::iterator entry,const char* reason){
            if(reason)CensusRetiringClear(entry->id,reason);
            g_retiring.erase(entry->id);
            return g_doomed.erase(entry);
        }
        void DeleteTick(ULONGLONG now){
            int done=0;
            for(auto it=g_doomed.begin();it!=g_doomed.end();){
                if(it->chassis&&g_api->playerTook&&g_api->playerTook(it->chassis)){
                    g_takenRelease.insert(it->chassis);
                    it=FinishRetirement(it,"taken_by_the_player");continue;
                }
                FvoTrafficRef r{};
                if(now-it->at<2000){++it;continue;}
                if(!Info(it->id,r)){
                    if(it->submitted){Log("OBS system=traffic.retirement vehicle=%08X event=gone_after_delete",it->id);it=FinishRetirement(it,"gone_after_delete");continue;}
                    if(!it->missingSince){it->missingSince=now;Log("OBS system=traffic.retirement vehicle=%08X event=lookup_failed base=%08X",it->id,it->baseId);}
                    if(now-it->missingSince<kDoomedMissingMs){++it;continue;}
                    Log("OBS system=traffic.retirement vehicle=%08X event=gave_up lookup_failed_ms=%llu",it->id,now-it->missingSince);
                    it=FinishRetirement(it,"gave_up_lookup_failed");continue;
                }
                const bool same=(r.isActor!=0)==it->actor&&
                    (it->baseId?r.baseId==it->baseId:!it->actor);
                if(!same){
                    Log("OBS system=traffic.retirement vehicle=%08X event=identity_changed base=%08X was=%08X actor=%d",it->id,r.baseId,it->baseId,r.isActor);
                    it=FinishRetirement(it,"id_reused");continue;
                }
                if(it->missingSince){
                    // The id came back. The game reuses ids: act only if it still names what was retired, and nothing here uses it now. A driver's base is
                    // not checked by the core, so one whose base was never read is left alone.
                    const unsigned id=it->id;
                    const bool inUse=std::any_of(g_pairs.begin(),g_pairs.end(),[&](const Pair& q){return q.vehicle==id||q.driver==id;});
                    Log("OBS system=traffic.retirement vehicle=%08X event=lookup_returned after_ms=%llu base=%08X was=%08X actor=%d same=%d in_use=%d model=%d",id,now-it->missingSince,r.baseId,it->baseId,r.isActor,same,inUse,r.has3D);
                    if(inUse){it=FinishRetirement(it,"in_use_again");continue;}
                    it->missingSince=0;
                    if(!r.disabled&&g_api->show)engineport::Forward<&FvoTrafficApi::show>(g_api,"show","generator",0u,id,0);
                }
                if(now-it->at<30000&&!r.disabled){++it;continue;}
                if(it->retryAt&&now<it->retryAt){++it;continue;}  // refused: waits without using this update's turns
                if(++done>2)break;  // a few at a time, so no burst of teardowns lands in one frame
                if(it->submitted&&r.disabled&&!r.has3D){Log("OBS system=traffic.retirement vehicle=%08X event=retired",it->id);it=FinishRetirement(it,"retired");continue;}
                if(!r.disabled){if(g_api->show)engineport::Forward<&FvoTrafficApi::show>(g_api,"show","generator",0u,it->id,0);++it;continue;}
                // Disabling is asynchronous. Do not delete a reference while its model may still be used by a
                // background update (18:10 crash: FF014591, Get3D returned null in FUN_141313D80).
                if(r.has3D){++it;continue;}
                if(!it->submitted&&g_api->deleteRef){
                    if(engineport::Forward<&FvoTrafficApi::deleteRef>(g_api,"deleteRef","generator",0u,it->id)){
                        it->submitted=true;Log("Traffic pool: %08X native delete completed; waiting for model retirement",it->id);
                    }else if(!(g_api->mutationPending&&engineport::Forward<&FvoTrafficApi::mutationPending>(g_api,"mutationPending","generator",0u,it->id,"delete"))){
                        // Finished and refused (the core logs why). Asking again every update held a request slot for good.
                        const ULONGLONG wait=std::min(kDeleteRetryMs<<std::min(it->refused,4),kDeleteRetryMaxMs);
                        ++it->refused;it->retryAt=now+wait;
                        Log("OBS system=traffic.retirement vehicle=%08X event=delete_refused refused=%d retry_ms=%llu",it->id,it->refused,wait);
                        // The game keeps refusing (engine_refused): it stays hidden and out of traffic, and stops counting against new traffic. A later load sweeps it.
                        if(it->refused>=kDeleteGiveUp){
                            Log("OBS system=traffic.retirement vehicle=%08X event=delete_given_up refused=%d",it->id,it->refused);
                            it=FinishRetirement(it,nullptr);continue; // Keep the saved retirement for the next cover pass.
                        }
                    }
                }
                ++it;
            }
        }
        void ShelveBadPair(int i,Pair& p,const RetirementOrder& order,const char* how){
            const char* why=order.why;
            FvoTrafficRef v{},d{};Info(p.vehicle,v);Info(p.driver,d);
            double nav=0,baked=0;const int known=g_api->ground?engineport::Forward<&FvoTrafficApi::ground>(g_api,"ground","generator",0u,v.x,v.y,v.z,&nav,&baked):0;
            const int sit=g_api->sitState?engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","generator",0u,p.driver):-1;
            SetLife(i,p,spawnflow::Life::Broken,why);SetLife(i,p,spawnflow::Life::Retiring,how);
            ApplyRetirement(order);
            Log("Traffic pool: spot %d: pair %08X / %08X disbanded %s: %s; deleted, the position is filled from a landing spot; model %08X, state %d, born at (%.0f, %.0f, %.1f), vehicle at (%.0f, %.0f, %.1f) model %d, driver at (%.0f, %.0f, %.1f) model %d, %.1f m apart, ground %.1f (known %d), sit %d, aboard %d",
                i,p.vehicle,p.driver,how,why,p.base,int(p.st),p.birth.x,p.birth.y,p.birth.z,v.x,v.y,v.z,v.has3D,d.x,d.y,d.z,d.has3D,
                std::hypot(std::hypot(v.x-d.x,v.y-d.y),v.z-d.z),known&2?baked:nav,known,sit,engineport::Forward<&FvoTrafficApi::vehicleOf>(g_api,"vehicleOf","generator",0u,p.driver)==p.vehicle?1:0);
            p=Pair{};p.st=St::Empty;SaveIds(i,p);g_initialRejected.erase(i);g_initialFails.erase(i);
            const auto alternatives=g_initialAlternatives.find(i);const int next=g_initialAttempt[i]+1;
            if(alternatives!=g_initialAlternatives.end()&&next<=int(alternatives->second.size()))g_initialAttempt[i]=next;else g_initialAttempt.erase(i);
        }
        // Never where it can be noticed (the FVO Traffic mandate: no unexplained disappearances; the user, 2026-10-30: "needs to be far and out of sight"): under a cover,
        // or each half with no model, or far AND out of sight. Far alone proves nothing: the Full LOD pass exists to keep far vehicles visible (53 held, out to 1378 m, in the
        // 11:57 run), and someone on the ground can have a clear view. A pair given up on goes at the first such moment; any other bad pair after 10 s of being bad.
        // Simple traffic step 2 (E2): the core's answer from the engine's visibility mask on the pair's driver. null: an older core (rays only).
        double (*g_lodWindow)(unsigned*)=nullptr;
        int (*g_driverSeen)(unsigned)=nullptr;
        int (*g_healthSample)(unsigned,FvoPairHealthSampleV1*)=nullptr;  // CH-1: core FVO_PairHealthSampleV1; null: an older core
        void (*g_spotRequest)(unsigned)=nullptr;                          // CH-4: core FVO_SpotTestRequestV1; null: an older core
        unsigned (*g_playClock)()=nullptr;  // W1: core FVO_PlayClockV1 (0 = play time runs)
        // W1 (spawn one-place cards): every play-time clock here reads this one answer.
        bool PlayTime(){return g_playClock&&g_playClock()==0u;}
        bool FellThroughWorld(const Pair& p){return p.fault&&std::strcmp(p.fault,"fell_through_world")==0;}
        const char* g_unseenRule="";  // which rule cleared (or held) the last UnseenPair answer, for the Retirement trace
        bool UnseenPair(const Pair& p){
            g_unseenRule="no_presentation";
            if(!g_api->presentation)return false;
            const int screen=engineport::Forward<&FvoTrafficApi::presentation>(g_api,"presentation","generator",0u);
            if(spawnrule::ProvenCover(screen,screen==2&&g_panelCover&&XPanelCovered())){g_unseenRule="covered";return true;}
            g_unseenRule="not_in_play";
            if(screen!=1)return false;
            // A half with no model cannot be seen. Past the notice distance (trafficpair::NoticeFar, per thing) the rays decide, as before, and
            // the engine's visibility mask on the pair's driver (E2) vetoes: a seen driver keeps the pair. Simple traffic step 2 (2026-12-19).
            const bool fell=FellThroughWorld(p);
            const int driverSeen=g_driverSeen?g_driverSeen(p.driver?p.driver:p.vehicle):-1;
            const auto half=[&](unsigned,const FvoTrafficRef& r,bool driver){
                if(!r.has3D)return spawnflow::HalfUnseen(false,false,-1,0);
                auto s=SightAt(r.x,r.y,r.z,r.baseId,driver);
                if(p.uncontrolledFall&&p.fallRetirementPending&&g_api->ground&&spawnflow::DeepFallCandidate(fell,g_playerAt.z-r.z,s.Notice())){
                    double terrain=0;
                    const int known=engineport::Forward<&FvoTrafficApi::ground>(g_api,"ground","generator",p.vehicle,r.x,r.y,r.z,nullptr,&terrain);
                    if(spawnflow::BelowBakedTerrain((known&2)!=0,terrain,r.z))
                        return spawnflow::Unseen{true,"deep_below_terrain"};
                }
                const bool beyond=s.Far(fell);
                return spawnflow::HalfUnseen(true,beyond,driverSeen,beyond&&driverSeen!=1?s.Exposure():0);};
            FvoTrafficRef v{},d{};
            g_unseenRule="no_reference";
            if(!p.vehicle&&Info(p.driver,d)){
                const auto driver=half(p.driver,d,true);g_unseenRule=driver.rule;return driver.yes;
            }
            if(!Info(p.vehicle,v))return false;
            // A vehicle whose driver reference is gone is judged on the vehicle alone.
            const bool driverGone=!p.driver||!Info(p.driver,d);
            const auto hv=half(p.vehicle,v,false);
            if(!hv.yes){g_unseenRule=hv.rule;return false;}
            if(driverGone){
                g_unseenRule=std::strcmp(hv.rule,"deep_below_terrain")==0?"deep_below_terrain_driver_gone":"vehicle_only_driver_gone";
                return true;
            }
            const auto hd=half(p.driver,d,true);
            g_unseenRule=hd.yes?hv.rule:hd.rule;
            if(hd.yes&&(std::strcmp(hv.rule,"deep_below_terrain")==0||std::strcmp(hd.rule,"deep_below_terrain")==0))
                g_unseenRule="deep_below_terrain_pair_unseen";
            else if(hd.yes&&fell)
                g_unseenRule="fell_through_world_pair_unseen";
            return hd.yes;
        }
        // R1 (spawn one-place cards, strip build 3): Retirement is the only remover. Every other step asks here with its reason; Retirement
        // applies its one rule (MayRemove: covered, or the pair unseen by the sight answer) and removes now, or keeps the request and asks
        // again every tick.
        struct RemoveRequest { unsigned vehicle = 0, driver = 0; const char* why = ""; ULONGLONG at = 0; };
        std::vector<RemoveRequest> g_removeQueue;
        struct ParkedGrant { unsigned base; ULONGLONG expires; };
        std::map<unsigned,ParkedGrant> g_parkedGrants;
        constexpr ULONGLONG kParkedRetryMs=2000;
        RetirementOrder DecideRetirement(Pair& pair,unsigned driver,const char* why,bool protectedIdentity=false){
            // A stock pair the player left behind in another cell is the lab's to recycle (labpool::NeedsRecycle); other stock stays the world's.
            const bool privateStock=pair.factory!=FactoryPhase::Road&&!pair.labStranded&&FactoryStock(pair.vehicle);
            const bool owned=protectedIdentity||pair.adopted||privateStock||pair.life==spawnflow::Life::World||
                (pair.vehicle&&g_api->playerTook&&engineport::Forward<&FvoTrafficApi::playerTook>(g_api,"playerTook","generator",pair.vehicle,pair.vehicle));
            const bool cover=SightAt(0,0,0).Covered();
            bool unseen=false;
            const char* rule=owned?"world_owns_it":cover?"covered":"waiting_unseen";
            if(!owned&&!cover&&!pair.restoreCleanup){
                if(pair.faultConcealed){
                    FvoTrafficRef v{};unseen=Info(pair.vehicle,v)&&Concealed({v.x,v.y,v.z,0},pair);
                    rule="concealed";
                    if(unseen&&g_driverSeen&&g_driverSeen(driver?driver:pair.vehicle)==1){unseen=false;rule="driver_seen";}  // E2 veto
                }else{
                    unseen=UnseenPair(pair);rule=g_unseenRule;
                }
            }
            spawnflow::PopulationRequest request{spawnflow::PopulationAction::Retirement};
            request.window.cover=cover;request.worldOwned=owned;request.unseen=unseen;
            return {pair.vehicle,driver,why,rule,spawnflow::ArbitratePopulation(request)};
        }
        RetirementOrder DecideRetirement(unsigned vehicle,unsigned driver,const char* why){
            if(vehicle)for(auto& pair:g_pairs)if(pair.vehicle==vehicle)return DecideRetirement(pair,driver,why);
            Pair pair;pair.vehicle=vehicle;pair.driver=driver;
            return DecideRetirement(pair,driver,why);
        }
        bool RetireRequest(unsigned vehicle,unsigned driver,const char* why){
            if(!vehicle&&!driver)return true;
            const auto order=DecideRetirement(vehicle,driver,why);
            if(order.decision.now){ApplyRetirement(order);return true;}
            if(!std::strcmp(order.decision.why,"world_owns_it"))return false;
            for(const auto& r:g_removeQueue)if(r.vehicle==vehicle&&r.driver==driver)return false;
            g_removeQueue.push_back({vehicle,driver,why,GetTickCount64()});CensusRetiringSave(vehicle,driver,why);  // SW-1: a waiting request survives a load
            Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=request_waiting reason=%s rule=%s",vehicle,driver,why,order.rule);
            return false;
        }
        bool PopulationTracks(unsigned vehicle,unsigned driver){
            return std::any_of(g_pairs.begin(),g_pairs.end(),[&](const Pair& p){return (vehicle&&p.vehicle==vehicle)||(driver&&p.driver==driver);});
        }
        void RetireRequestsTick(ULONGLONG now){
            for(auto it=g_removeQueue.begin();it!=g_removeQueue.end();){
                if(!std::strcmp(it->why,"driver_watch_orphan")&&PopulationTracks(it->vehicle,it->driver)){
                    CensusRetiringClear(it->vehicle,"rejoined_census",it->driver);it=g_removeQueue.erase(it);continue;
                }
                const auto order=DecideRetirement(it->vehicle,it->driver,it->why);
                if(order.decision.now){
                    Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=queue_resolved reason=%s rule=%s waited_ms=%llu",it->vehicle,it->driver,it->why,order.rule,now-it->at);
                    ApplyRetirement(order);it=g_removeQueue.erase(it);}
                else if(!std::strcmp(order.decision.why,"world_owns_it")){
                    CensusRetiringClear(it->vehicle,"world_owns_it",it->driver);it=g_removeQueue.erase(it);}
                else ++it;
            }
        }
        void ReleaseAdoption(int i,Pair& p,const char* why,bool retireDriver,bool endOwnedJob=true){
            const auto vehicle=p.vehicle,driver=p.driver;
            if(g_fleetRelease)g_fleetRelease(vehicle);
            if(endOwnedJob&&p.st==St::Started&&!p.handoffForeign&&g_api->usesVehicle&&g_api->usesVehicle(vehicle)&&g_api->endJob)
                g_api->endJob(vehicle,"traffic: released adopted chassis");
            if(g_adoptionClaim)g_adoptionClaim(vehicle,p.base,0);
            SetLife(i,p,spawnflow::Life::None,why);
            if(retireDriver&&driver)RetireRequest(0,driver,why);
            Log("OBS system=traffic.adoption vehicle=%08X driver=%08X event=released slot=%d reason=%s",vehicle,driver,i,why);
            const bool surplus=p.retired;
            p=Pair{};p.st=St::Empty;p.retired=surplus;p.at=g_clock+5000;
        }
        void JudgeSeat(int i,Pair& p,bool sat);
        // Step 7, Health: the only judge, and what it judges is the car (rail-first, 2026-12-24): a driver that is missing, late or not
        // seated is never a fault. Records the verdict; never removes. true: the slot was let go.
        bool HealthJudge(int i,Pair& p,const Snap& snap,ULONGLONG now,bool cover=false){
            if(p.retired||p.fallRetirementPending||!p.vehicle)return false;
            if(!cover&&!p.restoreProof.at&&now-p.judgedAt<spawnflow::rules::judgeEveryMs)return false;
            p.judgedAt=now;
            if(p.fault&&!p.faultConcealed&&std::strcmp(p.fault,"fell_through_world")!=0)p.fault=nullptr;
            FvoPairHealthSampleV1 hs{};
            const bool sampled=g_healthSample&&g_healthSample(p.vehicle,&hs)==1;
            p.floorSampleAt=sampled&&hs.onRail&&hs.floorKnown?hs.at:0;
            p.floorSampleGap=hs.floorGap;
            FvoTrafficRef v{},d{};const bool haveV=Info(p.vehicle,v),haveD=p.driver&&Info(p.driver,d);
            const bool aboard=Aboard(p.driver,p.vehicle);
            const int sit=p.driver&&g_api->sitState?engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","generator",0u,p.driver):-1;
            const double apart=haveV&&haveD?std::hypot(std::hypot(v.x-d.x,v.y-d.y),v.z-d.z):-1;
            const bool play=PlayTime();
            const bool body=HasBody(p.vehicle,snap);
            const bool models=haveV&&haveD&&v.has3D&&d.has3D&&v.usable&&d.usable&&!d.dead;
            const bool sitting=models&&SeatedPair(true,true,aboard,sit,apart);
            // A far driver can legitimately lose 3D. A posted transfer still needs
            // a result on the existing active-play clock, even if its body leaves the census.
            p.handoffWait.Observe(p.handoffPending&&models&&body,play&&!cover,now);
            // Relocation: while the core says this pair is being relocated nothing about distance, descent or the handoff clock is judged;
            // a receipt that says applied re-bases the fall baseline to the destination (once per serial); anything else is only recorded.
            FvoRelocationStatusV1 reloc{};const bool haveReloc=g_relocation&&g_relocation(p.vehicle,&reloc)==1;
            const bool relocating=haveReloc&&reloc.relocating!=0;
            if(haveReloc&&!relocating&&reloc.serial&&reloc.serial!=p.relocSerial){
                p.relocSerial=reloc.serial;
                if(reloc.result==1){p.relocToZ=reloc.to[2];p.relocBase=true;p.hHave=false;p.hPosAt=0;p.uncontrolledFall=false;}
                Log("OBS system=traffic.health vehicle=%08X event=rebased slot=%d reason=relocation_receipt serial=%llu result=%d fall_baseline_z=%.2f was_birth_z=%.2f",
                    p.vehicle,i,(unsigned long long)reloc.serial,reloc.result,reloc.to[2],p.birth.z);}
            // A handoff that never proves itself is given up; the car drives on and the pilot is asked again.
            if(!relocating&&p.handoffPending&&p.handoffWait.elapsed>=spawnflow::rules::seatedNoTripMs){
                Log("OBS system=traffic.handoff vehicle=%08X driver=%08X event=given_up slot=%d waited_ms=%llu car=unchanged",p.vehicle,p.driver,i,p.handoffWait.elapsed);
                p.handoffPending=false;p.handoff={};p.handoffWait={};}
            if(sitting)JudgeSeat(i,p,true);
            // Card HR1, the other stages. Body: the vehicle's model is loaded, so a body is due (fail: the no_physics_body fact). Drive: released
            // and has driven spawnhealth::rules::driveProof m. Release fails are reported where Health's Broken verdict is acted on.
            if(haveV&&haveD&&v.has3D&&d.has3D)p.bothLoadedOnce=true;
            if(!p.bodyJudged&&p.bornAt&&haveV&&v.has3D&&body){p.bodyJudged=true;Evidence(i,p,spawnhealth::Stage::Body,true,"physics_body");}
            if(p.releaseJudged&&!p.driveJudged&&haveV&&spawnhealth::DriveProved(v.x-p.relX,v.y-p.relY)){
                p.driveJudged=true;Evidence(i,p,spawnhealth::Stage::Drive,true,"drove_from_release");}
            const int record=g_api->pairHealth?engineport::Forward<&FvoTrafficApi::pairHealth>(g_api,"pairHealth","generator",0u,p.vehicle):0;
            spawnflow::Facts f;
            // The world's facts need a driver who was in the car: one still being loaded is not the world's doing.
            f.dead=haveD&&d.dead!=0&&(aboard||p.st==St::Started);
            f.outOnGround=p.st==St::Started&&haveD&&!aboard&&!d.dead&&record==int(trafficpair::PairHealth::Healthy);
            // Through the world: past the loaded cells nothing holds a car up (2026-11-07: FF10002F at z -6054, falling at 104 m/s).
            double navFloor=0,bakedFloor=0;const int floorKnown=haveV&&g_api->ground?engineport::Forward<&FvoTrafficApi::ground>(g_api,"ground","generator",0u,v.x,v.y,v.z,&navFloor,&bakedFloor):0;
            const double floorZ=floorKnown&2?bakedFloor:navFloor;
            const bool underFloor=floorKnown&&std::isfinite(floorZ)&&v.z<floorZ-spawnflow::rules::fellBelowFloor;
            const bool haveBase=p.relocBase||(p.birth.x||p.birth.y||p.birth.z);
            const bool deepBelowBirth=spawnflow::DeepBelowBase(haveBase,p.relocBase?p.relocToZ:p.birth.z,v.z);
            const auto sampleMs=p.hPosAt&&now>=p.hPosAt?now-p.hPosAt:0ull;
            const double drop=sampleMs?p.hz-v.z:0;
            const bool descending=haveV&&spawnflow::UncontrolledDescent(std::hypot(v.x-p.hx,v.y-p.hy),drop,sampleMs);
            if(p.restorePending){
                const bool covered=SightAt(0,0,0).Covered();
                double xy=0,dz=0;
                const bool linked=std::any_of(snap.begin(),snap.end(),[&](const auto& c){return c.id==p.vehicle&&c.driver==p.driver;});
                const bool eligible=covered&&!p.fault&&!p.brokenSticky&&!p.adopted&&!p.Staged()&&!relocating&&
                    !p.handoffPending&&!p.handoffForeign&&p.life!=spawnflow::Life::World&&
                    (!IsFactorySlot(i)||p.factory==FactoryPhase::Road)&&models&&body&&aboard&&sitting&&linked&&
                    v.baseId==p.base&&!v.isActor&&d.isActor&&g_savedLane&&
                    g_savedLane(p.vehicle,p.base,g_world.c_str(),v.x,v.y,v.z,xy,dz)&&
                    g_api->playerTook&&!engineport::Forward<&FvoTrafficApi::playerTook>(g_api,"playerTook","generator",p.vehicle,p.vehicle)&&
                    g_api->usesVehicle&&!engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",p.vehicle,p.vehicle);
                const bool confirmed=p.restoreProof.Observe(eligible,now,v.x,v.y,v.z,xy,dz,floorKnown,navFloor,bakedFloor);
                if(p.restoreProof.at){
                    if(confirmed){
                        p.restoreCleanup=true;
                        Log("OBS system=traffic.cleanup vehicle=%08X event=buried_confirmed lane_dz=%.2f nav=%.2f baked=%.2f z=%.2f",p.vehicle,dz,navFloor,bakedFloor,v.z);
                        return false; // one-shot referral, never latch a sticky failure
                    }else return true; // defer handoff only while the screen is covered
                }else if(!covered||eligible)p.restorePending=false;
            }
            if(!p.fault&&haveV){
                if(relocating)observations::Record(g_logFn,now,"traffic.health",p.vehicle,1u,"slot=%d event=held reason=relocating_no_fall_verdict z=%.2f",i,v.z);
                else if(spawnflow::JudgeFall(relocating,underFloor,deepBelowBirth,descending)){
                    p.fault="fell_through_world";p.faultConcealed=false;
                    Log("OBS system=traffic.cleanup vehicle=%08X event=fault slot=%d reason=fell_through_world z=%.2f birth_z=%.2f map_floor=%.2f floor_source=%s drop=%.2f sample_ms=%llu",
                        p.vehicle,i,v.z,p.birth.z,floorZ,floorKnown&2?"baked":floorKnown?"nav":"none",drop,sampleMs);
                }else if(underFloor)observations::Record(g_logFn,now,"traffic.cleanup.floor",p.vehicle,unsigned(floorKnown),
                    "slot=%d event=deferred reason=floor_discrepancy_without_descent z=%.2f map_floor=%.2f floor_source=%s drop=%.2f sample_ms=%llu",
                    i,v.z,floorZ,floorKnown&2?"baked":"nav",drop,sampleMs);
            }
            const bool falling=FellThroughWorld(p)&&descending;
            if(falling!=p.uncontrolledFall){
                p.uncontrolledFall=falling;
                Log("OBS system=traffic.health vehicle=%08X event=uncontrolled_fall slot=%d active=%d",p.vehicle,i,int(falling));}
            f.gaveUp=BirthFailed(p);  // the car itself could not be made or found
            f.fault=p.fault;
            bool spotFailure=false;
            {static bool told=false;if(!told){told=true;Log("OBS system=traffic.health vehicle=00000000 event=spot_test_source available=%d reason=%s",int(g_spotTest!=nullptr),g_spotTest?"core_exports_FVO_SpotTestV1":"older_core_no_spot_test");}
             const int spot=g_spotTest?g_spotTest(p.vehicle):0;
             spotFailure=spot==3;f.misplaced=spot==5;}
            // CH-3/CH-5 (strip build 2): one continuous account replaces the self-report holds (PF-1), PairVerdict's own wait and the 20 s
            // no-physics clock. Facts in (the core's raw sample, what this step sees), the account decides; Judge reads its answer.
            {   healthscore::Input hi;hi.play=PlayTime();hi.driving=Driving(p)&&haveV&&!f.dead&&!f.gaveUp;
                hi.sample=sampled;
                if(hi.sample){hi.askedKnown=true;hi.asked=hs.asked;hi.actual=hs.actual;hi.steps=hs.steps!=0;hi.lateral=hs.lateral;hi.halfWidth=hs.halfWidth;
                    hi.fieldShare=hs.fieldShare;hi.floorGap=hs.floorGap;hi.floorKnown=hs.floorKnown!=0;hi.onRail=hs.onRail!=0;hi.upZ=hs.upZ;}
                else hi.steps=!g_api->pilotLive||!engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,p.vehicle)||  // no pilot: the rail has it
                    engineport::Forward<&FvoTrafficApi::pilotLive>(g_api,"pilotLive","generator",0u,p.vehicle)!=0;
                hi.fell=f.fault&&!std::strcmp(f.fault,"fell_through_world");hi.noBody=f.fault&&!std::strcmp(f.fault,"no_physics_body");
                hi.spotDead=spotFailure;hi.misplaced=f.misplaced;
                if(haveV){if(p.hHave)hi.moved=std::hypot(std::hypot(v.x-p.hx,v.y-p.hy),v.z-p.hz);p.hx=v.x;p.hy=v.y;p.hz=v.z;p.hHave=true;p.hPosAt=now;}
                const auto was=p.health.state;const auto st=healthscore::Step(p.health,hi,now);
                f.spotFailed=p.health.decisive==healthscore::Kind::SpotDead;
                if(st!=was||now-p.accountLogAt>=5000&&st!=healthscore::State::Healthy){p.accountLogAt=now;
                    Log("OBS system=traffic.health vehicle=%08X driver=%08X event=account slot=%d state=%s score=%.1f top=%s decisive=%s sample=%d play=%d asked=%.1f actual=%.1f steps=%d lateral=%.1f field=%.2f floor_gap=%.1f up_z=%.2f",
                        p.vehicle,p.driver,i,healthscore::Name(st),p.health.score,*p.health.top?p.health.top:"-",healthscore::Name(p.health.decisive),int(hi.sample),int(hi.play),hi.asked,hi.actual,int(hi.steps),hi.lateral,hi.fieldShare,hi.floorGap,hi.upZ);}
                if(st!=healthscore::State::Healthy&&hi.driving){f.bad=true;f.badWhy=p.health.why;f.badWaitOver=st==healthscore::State::Broken;}
                // CH-4: a doubtful pair is spot-tested again, any number of times (the core paces and hides it).
                if(st==healthscore::State::Doubtful&&g_spotRequest&&now-p.spotAskAt>=3000){p.spotAskAt=now;g_spotRequest(p.vehicle);
                    Log("OBS system=traffic.health vehicle=%08X event=spot_test_requested slot=%d score=%.1f top=%s",p.vehicle,i,p.health.score,*p.health.top?p.health.top:"-");}
            }
            auto j=spawnflow::Judge(f);
            // CH-5: Broken sticks. Only a break by the account's score may clear (after real driving, inside the account).
            // HB-1: Broken also sticks against the world's verdicts (driver dead or out): FF10005D 22:15:07 lost its Broken to driver_dead and was never
            // retired. Taking by the player is handled before Health and lets go of the pair there.
            if(p.brokenSticky&&j.verdict!=spawnflow::Verdict::Broken)j={spawnflow::Verdict::Broken,spawnflow::Life::Broken,p.verdictWhy};
            if(j.verdict==spawnflow::Verdict::Broken&&!(p.health.brokenByScore&&p.health.decisive==healthscore::Kind::None&&f.badWhy&&j.why==f.badWhy))p.brokenSticky=true;
            const bool changed=j.verdict!=p.verdict||std::strcmp(j.why,p.verdictWhy)!=0;
            const bool newlyBroken=j.verdict==spawnflow::Verdict::Broken&&p.verdict!=spawnflow::Verdict::Broken;
            if(newlyBroken)p.brokenAt=now;
            if(p.brokenSticky&&j.verdict==spawnflow::Verdict::Broken&&!p.brokenEvidenceJudged){p.brokenEvidenceJudged=true;BrokenEvidence(i,p,j.why);}
            p.verdict=j.verdict;p.verdictWhy=j.why;
            if(changed)Log("OBS system=traffic.health vehicle=%08X driver=%08X event=verdict slot=%d verdict=%s reason=%s life=%s record=%d occupant=%s aboard=%d sit=%d apart=%.1f",
                p.vehicle,p.driver,i,spawnflow::Name(j.verdict),j.why,spawnflow::Name(p.life),record,
                p.driverPending?"being_made":!p.driver?"none":sitting?"seated":spawnflow::Waiting(haveV&&v.has3D,haveD&&d.has3D,body,aboard,sit==3),int(aboard),sit,apart);
            if(j.verdict==spawnflow::Verdict::World)SetLife(i,p,spawnflow::Life::World,j.why);
            else if(j.verdict==spawnflow::Verdict::Recovering)SetLife(i,p,spawnflow::Life::Recovering,j.why);
            else if(j.verdict==spawnflow::Verdict::Healthy&&p.life==spawnflow::Life::Recovering&&!p.handoffPending)SetLife(i,p,spawnflow::Life::Driving,"recovered");
            return false;
        }
        // Step 9, Retirement: the only remover of a pair Health called broken. Only under cover or out of sight. true: the slot is empty.
        bool RetireTick(int i,Pair& p,ULONGLONG now){
            if(!p.vehicle||(!p.restoreCleanup&&p.verdict!=spawnflow::Verdict::Broken))return false;
            if(p.restoreCleanup){
                const auto order=DecideRetirement(p,p.driver,"restored_below_route_and_floors");
                p.restoreCleanup=false;
                p.restoreProof.at=0;
                if(!order.decision.now||std::strcmp(order.rule,"covered")!=0)return false;
                ShelveBadPair(i,p,order,"under cover");
                return true;
            }
            if(p.adopted){
                ReleaseAdoption(i,p,p.verdictWhy,true);
                return true;
            }
            if(p.uncontrolledFall&&!p.fallRetirementPending){
                const bool taken=g_api->playerTook&&engineport::Forward<&FvoTrafficApi::playerTook>(g_api,"playerTook","generator",p.vehicle,p.vehicle);
                if(spawnflow::QueueFallRetirement(p.verdict,p.life,p.uncontrolledFall,p.fallRetirementPending,taken)){
                    p.fallRetirementPending=true;
                    CensusRetiringSave(p.vehicle,p.driver,"fell_through_world");
                    const bool hasJob=g_api->endJob&&engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",p.vehicle,p.vehicle);
                    // PilotStop's existing world-loss reason bypasses the normal landing attempt.
                    if(hasJob)engineport::Forward<&FvoTrafficApi::endJob>(g_api,"endJob","generator",p.vehicle,p.vehicle,"traffic: fell through world");
                    Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=fall_queued slot=%d end_job_requested=%d",
                        p.vehicle,p.driver,i,int(hasJob));
                }
            }
            const char* why=p.fallRetirementPending?"fell_through_world":p.verdictWhy;
            const auto order=DecideRetirement(p,p.driver,why);
            const auto may=order.decision;const char* rule=order.rule;
            if(!may.now){observations::Record(g_logFn,now,"traffic.zone.fault",p.vehicle,std::uint64_t(int(p.verdict)),"driver=%08X event=%s slot=%d reason=%s rule=%s",p.driver,may.why,i,p.verdictWhy,rule);return false;}
            Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=retired slot=%d reason=%s how=%s rule=%s waited_ms=%llu",p.vehicle,p.driver,i,why,may.why,rule,p.brokenAt?now-p.brokenAt:0ull);
            Log("OBS system=traffic.simple step=retire vehicle=%08X driver=%08X slot=%d rule=%s driver_seen=%d reason=%s",p.vehicle,p.driver,i,rule,g_driverSeen?g_driverSeen(p.driver?p.driver:p.vehicle):-1,why);
            if(g_fleetRelease)g_fleetRelease(p.vehicle);
            ShelveBadPair(i,p,order,!std::strcmp(rule,"covered")?"under cover":"where it cannot be noticed");
            return true;
        }
        bool RetireSurplus(int i,Pair& p,const Snap& snap,ULONGLONG now){
            if(!p.retired||p.fallRetirementPending)return false;
            if(!p.vehicle||p.life==spawnflow::Life::World)return true;
            if(p.adopted){
                ReleaseAdoption(i,p,"fleet_target_reduced",true);
                return true;
            }
            if(std::any_of(snap.begin(),snap.end(),[&](const auto& v){return v.id==p.vehicle&&v.who==kFvoWhoPlayer;}))return true;
            if(engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",p.vehicle,p.vehicle)||
               (g_api->tripActive&&engineport::Forward<&FvoTrafficApi::tripActive>(g_api,"tripActive","generator",p.vehicle,p.vehicle)))return false;

            // A driver still being seated is ours and goes with the car; one who got out of a driven car is the world's.
            const unsigned driver=(p.st==St::Created||Aboard(p.driver,p.vehicle))?p.driver:0;
            const auto order=DecideRetirement(p.vehicle,driver,"fleet_target_reduced");
            if(!order.decision.now){
                observations::Record(g_logFn,now,"traffic.surplus",p.vehicle,0,
                    "driver=%08X event=waiting slot=%d reason=fleet_target_reduced rule=%s",p.driver,i,order.rule);
                return true;
            }
            const auto key=p.storedKey.empty()?PairKey(i):p.storedKey;
            SetLife(i,p,spawnflow::Life::Retiring,"fleet_target_reduced");
            if(g_fleetRelease)g_fleetRelease(p.vehicle);
            ApplyRetirement(order);
            if(IsFactorySlot(i))SaveIds(i,Pair{});
            else WriteRegistry(Wide(g_world).c_str(),key.c_str(),nullptr);
            p=Pair{};p.retired=true;p.st=St::Empty;
            return true;
        }

		// Traffic NPCs: pool vehicles and their drivers are a fixed pool, made once and reused: both persistent (moved into the
		// world's persistent cell, as named NPCs are), so distance never unloads them. The drivers stay ordinary mortal citizens
		// (the user: "not be essential and unable to be killed").
		void MakeTrafficPair(int i, const Pair& p)
		{
			if(p.adopted)return;  // temporary pair has no recovery record
			const bool v = engineport::Forward<&FvoTrafficApi::makeTraffic>(g_api,"makeTraffic","generator",0u,p.vehicle, 0) != 0, d = p.driver && engineport::Forward<&FvoTrafficApi::makeTraffic>(g_api,"makeTraffic","generator",0u,p.driver, 1) != 0;
			Log("Traffic pool: spot %d: vehicle %08X %s, driver %08X %s", i, p.vehicle, v ? "persistent" : "NOT persistent",
				p.driver, d ? "persistent" : "NOT persistent");
		}

        // The car is the unit: a driver that will not be made, loaded or seated is let go and asked for again later. The car keeps
        // its place, its route and its motion.
        void DropOccupant(int i,Pair& p,const char* why){
            const auto driver=p.driver;
            p.driver=0;p.driverPending=false;p.st=St::Created;p.tries=0;p.seatAt=0;p.floatingSince=p.missingSince=0;p.reloads=0;p.reloadAt=0;
            p.fault=nullptr;p.handoff={};p.handoffWait={};p.handoffPending=false;
            p.driverFails=std::min(p.driverFails+1,6);
            p.driverAfter=g_clock+std::min<ULONGLONG>(kDriverRetryMs<<(p.driverFails-1),kDriverRetryMaxMs);
            if(driver)RetireRequest(0,driver,why);
            SaveIds(i,p);
            Log("OBS system=traffic.occupant vehicle=%08X driver=%08X event=let_go slot=%d reason=%s fails=%d retry_ms=%llu car=unchanged",
                p.vehicle,driver,i,why,p.driverFails,p.driverAfter-g_clock);
        }
        void Fail(int i, Pair& p, const char* why){
            Log("Traffic pool: spot %d (%s): pair %08X/%08X parked/deferred: %s (no visible deletion or replacement)",i,g_world.c_str(),p.vehicle,p.driver,why);
            p.st=St::Failed;
        }
        bool InitialAdmissionsPending(){
            const int n=std::min(int(g_initialScene.size()),int(g_pairs.size()));
            for(int i=0;i<n;++i)if(SlotFree(g_pairs[i])&&!g_pairs[i].vehicle&&!g_pairs[i].retired&&!g_modelUnavailable.count(i)&&!g_passRefused.count(i))return true;
            return false;
        }
        // CC-4 Window (2026-11-07, user: "the X panel can be extended to do it whilst it's loading"; replaces XP-1, which read the seat
        // itself): the X panel also stays up while Health has a pair still being proved without a seated driver, or a broken pair
        // Retirement has not removed yet. Reads Health's output only (verdict and its reason). Bounded by kResetLimitMs.
        int UnprovenUnderPanel(const char** first=nullptr){
            int c=0;const int n=std::min(int(g_initialScene.size()),int(g_pairs.size()));
            for(int i=0;i<n;++i){const auto& p=g_pairs[std::size_t(i)];
                if(p.retired)continue;
                const bool broken=p.vehicle&&p.verdict==spawnflow::Verdict::Broken&&p.life!=spawnflow::Life::World;
                const bool pending=p.vehiclePending||p.driverPending;  // a birth still in the service queue
                if(broken||pending){if(first&&!c)*first=broken?"broken_not_removed":"birth_pending";++c;}}
            return c;
        }
        // CC-2 + CC-3: the cover is closing (kind 3: the cover owner's report on the loading screen's close frame; kind 2: the X panel
        // about to close). Health judges every car (step 7, the one judge), then Retirement removes what it
        // called broken under its own rule; the cover still holds on this frame, so that rule is "covered". Returns pairs removed.
        int CoverClosing(const Snap& snap,ULONGLONG now,int kind){
            int judged=0,broken=0,removed=0;
            const int total=std::min(int(g_initialScene.size()),int(g_pairs.size()));
            for(int i=0;i<total;++i){auto& p=g_pairs[std::size_t(i)];
                if(p.retired||!p.vehicle)continue;
                if(p.vehiclePending||p.driverPending||
                   (g_fleetState&&g_fleetState(p.vehicle)>=2))continue;
                ++judged;
                if(HealthJudge(i,p,snap,now,true))continue;
                if(p.verdict==spawnflow::Verdict::Broken)++broken;
                if(RetireTick(i,p,now))++removed;
            }
            Log("OBS system=traffic.health vehicle=00000000 event=cover_closing kind=%d judged=%d broken=%d removed=%d cover=%d",kind,judged,broken,removed,
                engineport::Forward<&FvoTrafficApi::presentation>(g_api,"presentation","generator",0u));
            return removed;
        }

		// Randomized traffic models (2026-10-29, the user: "randomize from vehicles that exist in game", "general not from a specific
		// vehicle list"): the pool is whatever the load order holds, every distinct model with the game's vehicle keyword (core's
		// vehicleTypes), never a list of ours. Each route position gets a seeded pick (world + slot), so the same position shows the
		// same model every visit and after every load. trafficpool.ini [types] skip = FORMID, FORMID leaves models out.
		std::vector<unsigned> g_typePool;std::string g_typeWorld;
		// Vehicle rules (2026-10-31, the user: models left out still appeared after X): the models each position may not hold.
		std::vector<std::vector<unsigned>> g_slotSkip;
		unsigned (*g_idAdapter)(unsigned)=nullptr;  // stored form ids -> this load order (trafficidmap.ini)
        std::map<int,std::set<unsigned>> g_fitRejected;ModelGate g_modelGate=nullptr;SiteGate g_siteGate=nullptr;
		bool SlotSkips(int slot,unsigned id){
			if(const auto fit=g_fitRejected.find(slot);fit!=g_fitRejected.end()&&fit->second.count(id))return true;
            if(slot<0||slot>=int(g_slotSkip.size()))return false;
			const auto& list=g_slotSkip[std::size_t(slot)];
			return std::find(list.begin(),list.end(),id)!=list.end();
		}
		std::set<unsigned> SkippedTypes(){
			std::set<unsigned> out;
			for(const wchar_t* key:{L"skip",L"auto_skip"}){wchar_t buf[2048]{};
				GetPrivateProfileStringW(L"types",key,L"",buf,2048,Ini().c_str());
				for(const wchar_t* c=buf;*c;){wchar_t* end=nullptr;const unsigned long v=std::wcstoul(c,&end,16);if(end==c){++c;continue;}if(v)out.insert(g_idAdapter?g_idAdapter(unsigned(v)):unsigned(v));c=end;}}
			return out;
		}
		// Models whose drivers do not sit (2026-10-30: some mod vehicles have no seat FVO's instant seat can use). Spawn flow step 7, Health,
		// owns the verdict: a model whose drivers failed to sit twice and never sat is rejected in Health's model record (logged, reversible:
		// a reset or a load starts the evidence again). Demand reads the record (VehicleBase). It no longer writes trafficpool.ini [types]
		// auto_skip silently (removed 2026-11-07); entries an older build wrote there are still read as earlier verdicts (SkippedTypes).
		// Card HR1: the seat stage goes into Health's one store (model and spot, kept across loads by HR2); the rule and the blame live there.
		void JudgeSeat(int i,Pair& p,bool sat){
			if(p.seatJudged||!p.base)return;
			p.seatJudged=true;
			Log("OBS system=traffic.health vehicle=%08X driver=%08X event=seat_judged model=%08X result=%s play_ms=%llu",p.vehicle,p.driver,p.base,sat?"sat":"never_sat",p.seatPlayMs);
			Evidence(i,p,spawnhealth::Stage::Seat,sat,sat?"sat":"never_sat");
		}
		const std::vector<unsigned>& TypePool(){
			if(g_typeWorld==g_world&&!g_typePool.empty())return g_typePool;
			g_typePool.clear();
			if(g_api->vehicleTypes){
				unsigned ids[128]{};const int n=engineport::Forward<&FvoTrafficApi::vehicleTypes>(g_api,"vehicleTypes","generator",0u,ids,128);const auto skip=SkippedTypes();
				for(int k=0;k<n;++k)if(!skip.count(ids[k])&&engineport::Forward<&FvoTrafficApi::formExists>(g_api,"formExists","generator",0u,ids[k]))g_typePool.push_back(ids[k]);
				if(!g_typePool.empty()){
					std::string list;for(const unsigned id:g_typePool){char b[16];std::snprintf(b,sizeof b," %08X",id);list+=b;}
					Log("Traffic models: %zu vehicle model(s) in this load order are used for traffic (%zu skipped):%s",g_typePool.size(),skip.size(),list.c_str());
					g_typeWorld=g_world;
				}
			}
			return g_typePool;
		}
		// As much variety as possible (2026-10-29, the user): not an independent roll per position but a seeded shuffle of the whole
		// pool for this world, dealt out across positions in turn and reshuffled for each round. Every model gets used about equally
		// and neighbouring positions (interleaved across routes) never repeat within a round. Still fixed per position.
		unsigned VehicleBase(int slot,int deal=-1)
		{
			const auto& pool=TypePool();
			if(pool.empty())return engineport::Forward<&FvoTrafficApi::formExists>(g_api,"formExists","generator",0u,kRev8)&&!SlotSkips(slot,kRev8)&&!g_health.ModelRejected(kRev8)?kRev8:0;  // no pool yet (or none in the load order): the base game's REV-8
            const auto position=std::size_t(std::max(deal<0?slot:deal,0));
			const std::size_t n=pool.size(),round=position/n,at=position%n;
			std::uint32_t seed=2166136261u;for(const char c:g_world)seed=(seed^std::uint8_t(c))*16777619u;
			for(const unsigned id:pool)seed=(seed^id)*16777619u;
			seed^=std::uint32_t(round+1)*2654435761u;
			std::vector<unsigned> order(pool.begin(),pool.end());
			for(std::size_t k=n;k>1;--k){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;std::swap(order[k-1],order[seed%k]);}
			// Left out here: the next model in this round's order, so a position with no rules keeps the one it always had. None allowed: no vehicle here.
			// Spawn flow step 3, Demand: your Types first (SlotSkips: route/lane rules, [types] skip), Health's model verdicts second.
			const char* why="";const unsigned id=spawnflow::Model(order,at,[&](unsigned m){return SlotSkips(slot,m);},g_health,&why);
			if(!id){static std::set<int> told;if(told.insert(slot).second)Log("OBS system=traffic.demand vehicle=00000000 event=no_model slot=%d reason=%s",slot,why);}
			return id;
		}


        // The model to make for a slot: `wanted` unless the profile's rules for this slot or Health's rejection forbid it; then the next model of the
        // pool that the same rules allow (VehicleBase's own rules: spawnflow::Model). 0: none allowed. why: set when the model had to change.
        unsigned FallbackModelFor(int slot,unsigned wanted,const char** why){
            *why="";
            std::vector<unsigned> order=TypePool();
            if(order.empty()&&engineport::Forward<&FvoTrafficApi::formExists>(g_api,"formExists","generator",0u,kRev8))order.push_back(kRev8);
            const auto at=wanted?std::find(order.begin(),order.end(),wanted):order.end();
            if(wanted){
                if(at==order.end())*why="model_not_in_the_profile_pool";
                else if(SlotSkips(slot,wanted))*why="profile_rule_or_earlier_fit_refusal_for_this_slot";
                else if(g_health.ModelRejected(wanted)&&!g_health.ModelTrial(wanted))*why="health_rejected_model";
                else return wanted;
            }
            if(at!=order.end())std::rotate(order.begin(),at+1,order.end());
            const char* w="";
            return spawnflow::Model(order,0,[&](unsigned m){return m==wanted||SlotSkips(slot,m);},g_health,&w);
        }

        bool MutationPending(unsigned id,const char* operation){return g_api->mutationPending&&engineport::Forward<&FvoTrafficApi::mutationPending>(g_api,"mutationPending","generator",id,id,operation);}
        FvoBirthWindow BirthWindow(int screen,const spawnflow::Window& window) {
            if(window.emptyCar)return FvoBirthWindow::EmptyCar;
            if(!window.open||!window.cover)return FvoBirthWindow::Closed;
            if(screen==3)return FvoBirthWindow::Loading;
            return screen==2?FvoBirthWindow::Panel:FvoBirthWindow::Closed;
        }
        std::uint64_t SpeakBirth(spawnflow::BirthBudget& budget,const spawnflow::PopulationRequest& request,FvoBirthSource source,int slot,unsigned base,unsigned vehicle,const FvoPoolSpot& at) {
            const auto decision=spawnflow::ArbitratePopulation(request,&budget);
            if(!decision.now)return 0;
            static std::uint64_t serial=0;
            const auto grant=++serial;
            Log("OBS system=traffic.birth event=grant speaker=arbiter grant=%llu source=%s slot=%d base=%08X vehicle=%08X pos=%.2f,%.2f,%.2f window=%s",
                static_cast<unsigned long long>(grant),BirthSourceName(source),slot,base,vehicle,at.x,at.y,at.z,request.window.why);
            return grant;
        }
        struct BirthReply { unsigned id=0; bool pending=false, ambiguous=false; };
        BirthReply ListenBirth(std::uint64_t grant,FvoBirthSource source,FvoBirthWindow window,int slot,unsigned base,unsigned vehicle,const FvoPoolSpot& at,bool& issued,
            const FvoRoadProofV1* road=nullptr) {
            if(road&&!issued&&!roadclearance::Fresh(road->at,GetTickCount64(),roadclearance::ProofMs(window==FvoBirthWindow::Loading))){
                Log("OBS system=traffic.birth event=deferred reason=unissued_road_proof_expired slot=%d grant=%llu",slot,static_cast<unsigned long long>(grant));
                return {};
            }
            if(!issued&&window==FvoBirthWindow::Closed)return {0,true};
            const FvoTrafficBirthV1 request{source,window,!issued,grant,slot,base,vehicle,at.x,at.y,at.z,at.heading};
            FvoBirthState state{};
            const auto id=road?g_roadBirth(&request,road,&state):g_birthListener(&request,&state);
            if(state==FvoBirthState::Completed)return {id,false};
            if(state==FvoBirthState::Pending){issued=true;return {0,true};}
            if(issued)Log("OBS system=traffic.birth event=ticket_lost grant=%llu source=%s slot=%d base=%08X vehicle=%08X",static_cast<unsigned long long>(grant),BirthSourceName(source),slot,base,vehicle);
            return {0,!issued,issued};
        }
        int FleetCount(){
            int n=0;
            for(std::size_t i=0;i<g_pairs.size();++i){
                const auto& p=g_pairs[i];
                const bool privateStock=IsFactorySlot(int(i))&&p.factory!=FactoryPhase::Road&&
                    (IsRuntimeStock(int(i))||g_names[i].starts_with(kBelowStockPrefix));
                if(!privateStock&&!p.factoryRevoked&&(p.vehicle||p.vehiclePending))++n;
            }
            return n;
        }
        // Pool bookkeeping over the runtime stock slots: local pairs (and births in flight), pairs stranded in another cell, empty slots,
        // and the pairs that proved motion and wait for delivery (phase Ready).
        labpool::Counts LabCounts(int* ready=nullptr){
            labpool::Counts c;
            if(ready)*ready=0;
            for(std::size_t i=0;i<g_pairs.size();++i){
                if(!IsRuntimeStock(int(i)))continue;
                const auto& p=g_pairs[i];
                if(p.retired)continue;
                if(p.vehicle||p.vehiclePending){
                    if(p.labStranded)++c.stranded;
                    else if(!p.factoryRevoked){++c.local;if(ready&&p.factory==FactoryPhase::Ready)++*ready;}
                }else ++c.empty;
            }
            return c;
        }
        bool ObserveFactoryStock(const Snap& snap,ULONGLONG now){
            if(g_factoryStockAt&&now-g_factoryStockAt<spawnflow::rules::readinessEveryMs)return false;
            g_factoryStockAt=now;
            FvoFactoryStockV1 rows[kFvoFactoryStockCountV1]{};
            const int count=g_factoryStockQuery?std::clamp(g_factoryStockQuery(rows,kFvoFactoryStockCountV1),0,kFvoFactoryStockCountV1):0;
            int resolved=0,models=0,bodies=0;
            bool changed=false;
            for(auto& [name,stock]:g_belowStock)stock.driverOriginReady=false;
            for(int i=0;i<count;++i){
                const auto& row=rows[i];
                if(!row.vehicle)continue;
                ++resolved;models+=row.usable&&row.modelLoaded;
                const bool body=HasBody(row.vehicle,snap);
                bodies+=body;
                if(row.inPlayerWorld&&std::isfinite(row.x)&&std::isfinite(row.y)&&std::isfinite(row.z)){
                    const std::string name=kBelowStockPrefix+std::to_string(row.local);
                    if(!g_belowStock.contains(name)){
                        g_belowStock.emplace(name,FactoryBay{name,row.vehicle,{row.x,row.y,row.z,0},{}});
                        changed=true;
                    }
                    g_belowStock.at(name).driverOriginReady=row.inPlayerCell!=0;
                }
                const auto state=unsigned(row.usable)|(unsigned(row.modelLoaded)<<1)|(unsigned(body)<<2)|(unsigned(row.inPlayerCell)<<3);
                observations::Record(g_logFn,now,"traffic.factory_stock",row.vehicle,state,
                    "event=stock_observed local=%03X base=%08X usable=%d model=%d body=%d player_cell=%d pos=%.2f,%.2f,%.2f",
                    row.local,row.base,row.usable,row.modelLoaded,int(body),row.inPlayerCell,row.x,row.y,row.z);
            }
            const int requested=int(g_initialScene.size()), resident=FleetCount();
            const auto runtime=std::count_if(g_pairs.begin(),g_pairs.end(),[](const Pair& p){
                return p.vehicle&&IsRuntimeStock(int(&p-g_pairs.data()));
            });
            // The real dispatch capability and the real stock counts (no fixed text): which function pointers are attached, how many
            // pairs are ready to deliver, local to this cell, stranded in another, and how many slots are empty.
            int ready=0;
            const auto lab=LabCounts(&ready);
            const unsigned capability=unsigned(g_stockTransfer!=nullptr)|(unsigned(g_stockRoute!=nullptr)<<1)|
                (unsigned(g_relocation!=nullptr)<<2)|(unsigned(g_siteGate!=nullptr)<<3);
            observations::Record(g_logFn,now,"traffic.factory_dispatch",0,
                std::uint64_t(count)|(std::uint64_t(resolved)<<8)|(std::uint64_t(bodies)<<16)|(std::uint64_t(runtime)<<24)|
                (std::uint64_t(capability)<<32)|(std::uint64_t(ready)<<40)|(std::uint64_t(lab.local)<<48)|(std::uint64_t(lab.stranded)<<56),
                "event=status dispatch=%s transfer_fn=%d route_fn=%d relocation_fn=%d site_gate=%d ready_pairs=%d lab_local=%d lab_stranded=%d lab_empty=%d pool=%d reach_m=%.0f placed_stock=%d resolved=%d models=%d bodies=%d runtime_stock=%zu route_target=%d public_resident_or_pending=%d",
                StockDispatchAvailable()&&g_relocation&&g_siteGate?"available":"capability_missing",
                int(g_stockTransfer!=nullptr),int(g_stockRoute!=nullptr),int(g_relocation!=nullptr),int(g_siteGate!=nullptr),
                ready,lab.local,lab.stranded,lab.empty,labpool::kPoolSize,factorydispatch::maxAxisShift,
                count,resolved,models,bodies,std::size_t(runtime),requested,resident);
            return changed;
        }
        // A request returning zero is not a failed birth while its owned command
        // or completion is outstanding. Poll the exact same request before any
        // health check, alternate model selection, or retry counter.
        constexpr ULONGLONG kFactoryRegistryRetryMs=250;
        bool SaveFactoryDriverResult(int slot,Pair& p,ULONGLONG now){
            if(now<p.factoryDriverWriteAt)return false;
            if(!SaveIds(slot,p)){
                if(p.factoryDriverWriteAt==now)
                    Log("OBS system=traffic.factory vehicle=%08X driver=%08X event=driver_receipt_write_deferred slot=%d",p.vehicle,p.driver,slot);
                p.factoryDriverWriteAt=now+kFactoryRegistryRetryMs;
                return false;
            }
            p.factoryDriverWriteAt=0;
            return true;
        }
        bool FinishBirth(int i,Pair& p,ULONGLONG now,int screen,const spawnflow::Window& window){
            if(p.factoryDriverWriteAt&&!SaveFactoryDriverResult(i,p,now))return false;
            if(p.vehiclePending){
                if(!p.vehicleIssued&&p.retired){
                    p.vehiclePending=p.driverPending=false;
                    SetLife(i,p,spawnflow::Life::None,"profile_removed_unissued_birth");
                    p=Pair{};p.st=St::Empty;SaveIds(i,p);
                    return false;
                }
                const auto reply=ListenBirth(p.birthGrant,FvoBirthSource::Fleet,BirthWindow(screen,window),i,p.base,0,p.birth,p.vehicleIssued,
                    p.roadProof.epoch?&p.roadProof:nullptr);
                if(reply.pending)return false;
                p.vehicle=reply.id;
                p.vehiclePending=false;
                // Birth failed (the core or the engine refused the create): the Census records it and the Ledger counts it (card C2).
                if(!p.vehicle){SetLife(i,p,spawnflow::Life::None,"create_refused");g_tally.Refuse("create_refused");g_madeThisWindow.erase(i);
                    if(!window.cover){FvoBirthRefusalV1 r;const bool known=CoreRefusal(p.birthGrant,i,r);LogRefusal("completion",i,p.base,p.birthGrant,known?&r:nullptr);}
                    p=Pair{};p.st=St::Empty;p.at=now+5000;SaveIds(i,p);g_initialRejected.insert(i);return false;}
                Log("OBS system=traffic.birth event=completed slot=%d vehicle=%08X driver_pending=%d",i,p.vehicle,int(!p.retired));
                Log("OBS system=traffic.live vehicle=%08X event=chassis_created slot=%d create_ms=%llu screen=%d",p.vehicle,i,p.bornAt?now-p.bornAt:0ull,screen);
                p.driverPending=IsFactorySlot(i)&&!p.retired;SaveIds(i,p);CensusPublish(i,p);
                if(!IsFactorySlot(i))MakeTrafficPair(i,p);  // the car is kept whether or not it ever has a driver
            }
            if(p.driverPending){
                if(!p.driverIssued&&(p.retired||PlayerTook(p))){
                    p.driverPending=false;
                    if(IsFactorySlot(i)){
                        p.factoryDriverUnsettled=false;p.factoryDriverWriteAt=now;
                        return SaveFactoryDriverResult(i,p,now);
                    }
                    return true;
                }
                // In play a driver is seated onto a car that is already there (core window EmptyCar).
                const auto driverWindow=screen==1&&!IsFactorySlot(i)?FvoBirthWindow::EmptyCar:BirthWindow(screen,window);
                if(g_handoffFacts&&screen&&p.vehicle&&!p.driverIssued&&driverWindow==FvoBirthWindow::Closed){
                    if(!IsFactorySlot(i)){p.driverPending=false;return true;}  // asked again by LoadOccupants
                    p.driverPending=false;p.st=St::Failed;p.at=now;
                    p.factoryDriverUnsettled=false;
                    Log("OBS system=traffic.birth vehicle=%08X event=partial_pair slot=%d reason=cover_closed_before_driver",p.vehicle,i);
                    if(IsFactorySlot(i)){
                        p.factoryDriverWriteAt=now;return SaveFactoryDriverResult(i,p,now);
                    }
                    SaveIds(i,p);MakeTrafficPair(i,p);
                    return true;
                }
                const auto reply=ListenBirth(p.birthGrant,p.driverSource,driverWindow,i,kDriverBase,p.vehicle,p.driverAt,p.driverIssued);
                if(reply.pending)return !IsFactorySlot(i);  // the car does not wait for its driver
                p.driver=reply.id;
                if(!p.driver&&!IsFactorySlot(i)){DropOccupant(i,p,"driver_birth_failed");return true;}
                p.driverPending=false;p.st=p.driver?St::Created:St::Failed;p.at=now;
                if(!IsFactorySlot(i)){Log("OBS system=traffic.live vehicle=%08X event=driver_created slot=%d driver=%08X create_ms=%llu screen=%d",p.vehicle,i,p.driver,p.bornAt?now-p.bornAt:0ull,screen);}
                p.factoryDriverUnsettled=reply.ambiguous&&IsFactorySlot(i);
                if(IsFactorySlot(i)){
                    if(p.driver&&!p.factoryRevoked)
                        engineport::Forward<&FvoTrafficApi::makeTraffic>(g_api,"makeTraffic","factory",p.driver,p.driver,1);
                    p.factoryDriverWriteAt=now;
                    if(!SaveFactoryDriverResult(i,p,now))return false;
                }else{SaveIds(i,p);MakeTrafficPair(i,p);}
            }
            return true;
        }

        void FactoryState(int slot,Pair& p,FactoryPhase phase,const char* reason){
            if(p.factory==phase&&!std::strcmp(p.factoryWhy,reason))return;
            p.factory=phase;p.factoryWhy=reason;
            Log("OBS system=traffic.factory vehicle=%08X driver=%08X bay=%s phase=%d reason=%s lease=%llu",
                p.vehicle,p.driver,g_names[std::size_t(slot)].c_str(),int(phase),reason,
                static_cast<unsigned long long>(p.factoryLease));
        }
        bool FactoryAt(const FvoTrafficRef& ref,const FvoPoolSpot& place){
            return spawnflow::FactoryPose(ref.x-place.x,ref.y-place.y,ref.z-place.z);
        }
        bool FactorySeated(const Pair& p,const FvoTrafficRef& v,int& sit,double& apart){
            FvoTrafficRef driver{};
            if(!Info(p.driver,driver)||!driver.isActor||!driver.usable||driver.dead||!driver.has3D)return false;
            sit=engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","factory",p.driver,p.driver);
            apart=std::hypot(v.x-driver.x,v.y-driver.y,v.z-driver.z);
            return SeatedPair(v.has3D!=0,true,Aboard(p.driver,p.vehicle),sit,apart);
        }
        void FactoryCancel(Pair& p){
            if(g_factoryLease&&p.factoryLease)
                g_factoryLease(FvoTrafficFactoryLeaseActionV1::Cancel,p.vehicle,p.driver,&p.factoryLease,nullptr);
            p.factoryLease=0;p.factoryStarted=0;p.factoryReleased=false;p.factoryArrivalSample=false;
        }
        FvoPoolSpot FactoryOrigin(const FvoRoadSiteV1& origin){
            return {origin.x,origin.y,origin.z,origin.heading};
        }
        bool CollectFactoryChassis(int slot,Pair& p,int screen,const spawnflow::Window& window,
                                   const FvoFactorySiteProofV1* proof){
            const auto at=FactoryOrigin(p.factoryOrigin);
            const auto now=GetTickCount64();
            if(!p.factoryChassisWriteAt){
            const auto birthWindow=BirthWindow(screen,window);
                const FvoTrafficBirthV1 request{FvoBirthSource::FactoryStock,birthWindow,!p.vehicleIssued,
                    p.birthGrant,slot,p.base,0,at.x,at.y,at.z,at.heading};
                FvoBirthState state{};
                const auto id=g_factoryBirth(&request,proof,&state);
                if(state==FvoBirthState::Pending){p.vehicleIssued=true;return false;}
                p.vehiclePending=false;
                if(state==FvoBirthState::Missing&&p.vehicleIssued){
                    FactoryState(slot,p,FactoryPhase::Suspended,"factory_chassis_receipt_needs_reconciliation");
                    return false;
                }
                p.vehicle=id;p.factoryVehicleUnsettled=false;p.factoryChassisWriteAt=now;
            }
            if(now<p.factoryChassisWriteAt)return false;
            if(!SaveIds(slot,p)){
                p.factoryChassisWriteAt=now+kFactoryRegistryRetryMs;
                FactoryState(slot,p,FactoryPhase::Suspended,"factory_chassis_receipt_write_refused");
                return false;
            }
            p.factoryChassisWriteAt=0;
            if(!p.vehicle){
                p.at=now+kCreateGapMs;
                FactoryState(slot,p,FactoryPhase::Standby,"factory_chassis_create_refused");
                return false;
            }
            p.birth=at;p.st=St::Created;
            SetLife(slot,p,spawnflow::Life::Born,"factory_chassis_receipt");
            SetLife(slot,p,spawnflow::Life::Proving,"factory_chassis_wait_driver");
            FactoryState(slot,p,FactoryPhase::Seating,"factory_chassis_created");
            return true;
        }
        void SearchFactorySite(int slot,Pair& p,const Pos& player,const Snap& snap,ULONGLONG now,int screen,
                               const spawnflow::Window& window,spawnflow::BirthBudget& budget){
            if(g_factoryAnchors.empty()){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_wait_routes");return;
            }
            if(now<p.at||now<g_factorySearchAt||snap.size()>=kSnapMax||
               budget.granted>=spawnflow::rules::maxCreatePerTick)return;
            // The pool is keyed to the player's cell: only local pairs and births in flight count, stock left in another cell never does.
            if(const auto lab=LabCounts();!labpool::MayBirth(lab)){
                FactoryState(slot,p,FactoryPhase::Standby,lab.local>=labpool::kPoolSize?"factory_pool_full":"factory_pool_no_free_slot");return;
            }
            // World camera rays expire after 180 ms. Poll before the answer can expire.
            g_factorySearchAt=now+50;
            std::vector<std::size_t> nearby;
            for(std::size_t i=0;i<g_factoryAnchors.size();++i){
                const auto& origin=g_factoryAnchors[i];
                if(std::hypot(origin.x-player.x,origin.y-player.y)<kSpawnNear)nearby.push_back(i);
            }
            if(nearby.empty()){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_no_route_anchor_near_player_cell");return;
            }
            std::stable_sort(nearby.begin(),nearby.end(),[&](std::size_t a,std::size_t b){
                const auto& left=g_factoryAnchors[a];const auto& right=g_factoryAnchors[b];
                return std::hypot(left.x-player.x,left.y-player.y)<std::hypot(right.x-player.x,right.y-player.y);
            });
            const std::size_t candidate=g_factorySearchCursor%nearby.size();
            const std::size_t offset=g_factorySearchCursor/nearby.size();
            constexpr double offsets[][2]={{0,0},{24,0},{0,24},{-24,0},{0,-24},{48,0},{0,48},{-48,0},{0,-48}};
            const auto lane=nearby[candidate];
            const auto& anchor=g_factoryAnchors[lane];
            const auto& shift=offsets[offset%std::size(offsets)];
            const auto base=VehicleBase(-1,int(g_factorySearchCursor%labpool::kSlotCount));
            if(!base||!Measure(p,base)){
                ++g_factorySearchCursor;
                g_factoryCandidateAt=0;
                FactoryState(slot,p,FactoryPhase::Standby,"factory_no_known_model_bounds");return;
            }
            // The lab lives under the player's own cell (GTA-style local stock): the whole hull must sit inside the cell the
            // player is in, or the site gate answers WrongCell (136 of 262 tries in the 2026-11-20 20:35 run). Clamp the
            // candidate into that cell instead of letting an anchor or shift land across a cell edge.
            constexpr double kLabCellM=100.0;  // off::kCellSize
            const double labReach=p.radius+2.0;
            const double cellX=std::floor(player.x/kLabCellM)*kLabCellM,cellY=std::floor(player.y/kLabCellM)*kLabCellM;
            const double labX=std::clamp(anchor.x+shift[0],cellX+labReach,cellX+kLabCellM-labReach);
            const double labY=std::clamp(anchor.y+shift[1],cellY+labReach,cellY+kLabCellM-labReach);
            const FvoRoadSiteV1 draft{labX,labY,anchor.z,anchor.heading,p.radius,p.halfHeight};
            FvoFactorySiteProofV1 proof{};
            const auto result=g_factorySite(base,&draft,&proof);
            observations::Record(g_logFn,now,"traffic.factory_site",unsigned(slot),unsigned(result),
                "event=site slot=%d world=%s model=%08X anchor=%zu offset=%zu status=%d pos=%.2f,%.2f,%.2f",
                slot,g_world.c_str(),base,lane,offset%std::size(offsets),int(result),draft.x,draft.y,draft.z);
            if(result!=FvoFactorySiteStatusV1::Ready){
                if(!g_factoryCandidateAt)g_factoryCandidateAt=now;
                if(result!=FvoFactorySiteStatusV1::Pending||now-g_factoryCandidateAt>=3000){
                    ++g_factorySearchCursor;
                    g_factoryCandidateAt=0;
                }else if(window.open&&window.cover&&screen==2)g_factoryCoverWorkUntil=now+300;
                FactoryState(slot,p,FactoryPhase::Standby,"factory_wait_live_subsurface_site");return;
            }
            g_factoryCandidateAt=0;
            if(window.open&&window.cover)g_factoryCoverWorkUntil=now+300;
            if(BirthWindow(screen,window)==FvoBirthWindow::Closed){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_site_ready_wait_cover");return;
            }
            const auto birthGap=StockDispatchAvailable()?factorybirth::rules::stockBirthGapMs:kCreateGapMs;
            if(now-g_factoryCreatedAt<birthGap){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_birth_cooldown");return;
            }
            const auto at=FactoryOrigin(proof.site);
            const auto grant=SpeakBirth(budget,{spawnflow::PopulationAction::FleetBirth,window},FvoBirthSource::FactoryStock,slot,base,0,at);
            if(!grant)return;
            p.base=base;p.factoryOrigin=proof.site;p.birthGrant=grant;
            p.factoryVehicleUnsettled=true;
            if(!SaveIds(slot,p)){
                p.factoryVehicleUnsettled=false;
                FactoryState(slot,p,FactoryPhase::Standby,"factory_chassis_fence_write_refused");return;
            }
            ++g_factorySearchCursor;
            g_factoryCreatedAt=now;p.vehiclePending=true;p.vehicleIssued=false;
            FactoryState(slot,p,FactoryPhase::Standby,"factory_chassis_ticket");
            CollectFactoryChassis(slot,p,screen,window,&proof);
        }
        // Demand/Siting/Arbiter: fill one explicitly authored chassis during normal covered admission.
        // Birth uses the original DriverRepair grant and collects its exact receipt through FinishBirth.
        void FactoryPrepare(int slot,Pair& p,const FactoryBay& bay,const Snap& snap,ULONGLONG now,int screen,
          const spawnflow::Window& window,spawnflow::BirthBudget& budget){
            if(BirthWindow(screen,window)==FvoBirthWindow::Closed){FactoryState(slot,p,FactoryPhase::Standby,"factory_wait_concealed_birth_window");return;}
            if(!bay.driverOriginReady){FactoryState(slot,p,FactoryPhase::Standby,"factory_driver_birth_origin_not_in_player_cell");return;}
            const bool privateStock=IsRuntimeStock(slot)||bay.key.starts_with(kBelowStockPrefix);
            if(privateStock?g_factoryAnchors.empty():g_initialClockPending){
                FactoryState(slot,p,FactoryPhase::Standby,privateStock?"factory_wait_routes":"factory_wait_route_clock");return;
            }
            if(!privateStock&&!trafficadmission::Capacity(FleetCount()-int(p.vehicle!=0),0,0,int(g_initialScene.size()))){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_profile_full");return;
            }
            if(p.reloads>=kMaxReloads){FactoryState(slot,p,FactoryPhase::Suspended,"factory_driver_birth_retries_exhausted");return;}
            const auto birthGap=privateStock&&StockDispatchAvailable()?factorybirth::rules::stockBirthGapMs:kCreateGapMs;
            if(now-g_factoryCreatedAt<birthGap||budget.granted>=spawnflow::rules::maxCreatePerTick)return;
            if(std::any_of(g_pairs.begin(),g_pairs.end(),[&](const Pair& row){return &row!=&p&&row.vehicle==bay.vehicle;})||
               Retiring(bay.vehicle)||std::any_of(g_spares.begin(),g_spares.end(),[&](const Spare& row){return row.vehicle==bay.vehicle;})){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_chassis_already_claimed");return;
            }
            FvoTrafficRef v{};
            const auto loaded=std::find_if(snap.begin(),snap.end(),[&](const auto& row){return row.id==bay.vehicle;});
            if(loaded==snap.end()||snap.size()>=kSnapMax||!loaded->hasBody||!Info(bay.vehicle,v)||
               !v.usable||v.isActor||!v.has3D||!FactoryAt(v,bay.at)||!v.baseId||
               (p.base&&p.base!=v.baseId)){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_wait_placed_body_and_pose");return;
            }
            if(privateStock&&!IsRuntimeStock(slot)&&SightAt(v.x,v.y,v.z,v.baseId).Exposure()!=2){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_stock_visibility_unconfirmed");return;
            }
            if(loaded->driver||loaded->who==kFvoWhoPlayer||loaded->who==kFvoWhoNpc||
               !g_api->canManagePlacement||!engineport::Forward<&FvoTrafficApi::canManagePlacement>(g_api,"canManagePlacement","factory",v.id,v.id)||
               engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","factory",v.id,v.id)){
                FactoryState(slot,p,FactoryPhase::Standby,"factory_chassis_has_stronger_owner");return;
            }
            FvoPoolSpot at{v.x,v.y,v.z,bay.at.heading};
            const auto action=privateStock?spawnflow::PopulationAction::StockDriver:spawnflow::PopulationAction::DriverRepair;
            const auto grant=SpeakBirth(budget,{action,window},FvoBirthSource::DriverRepair,slot,kDriverBase,v.id,at);
            if(!grant)return;
            p.vehicle=v.id;p.base=v.baseId;p.birth=at;p.birthGrant=grant;p.driverSource=FvoBirthSource::DriverRepair;
            p.driverAt=at;p.driverIssued=false;p.driverPending=true;p.at=now;
            p.factoryDriverUnsettled=true;
            if(!SaveIds(slot,p)){
                p.driverPending=false;p.factoryDriverUnsettled=false;
                FactoryState(slot,p,FactoryPhase::Standby,"factory_census_write_refused");
                return;
            }
            ++p.reloads;
            g_factoryCreatedAt=now;
            Measure(p,p.base);
            SetLife(slot,p,spawnflow::Life::Born,"factory_driver_granted");
            SetLife(slot,p,spawnflow::Life::Proving,"factory_await_driver");
            FactoryState(slot,p,FactoryPhase::Seating,"factory_driver_ticket");
            FinishBirth(slot,p,now,screen,window);
        }
        // A factory proof is Health evidence. Route and Handoff still own the departure and arrival.
        bool FactoryMotion(const Pair& p){
            FvoSpotMotionProofV1 proof{};
            return p.factoryReleased&&p.factoryStarted&&g_factoryProof(p.vehicle,p.factoryStarted-1,&proof)&&
                proof.body&&proof.builtAt&&proof.steps&&proof.started<=proof.completed;
        }
        void FactoryArrive(int slot,Pair& p,const Snap& snap,ULONGLONG now){
            FvoTrafficRef v{};int sit=-1;double apart=0;
            const bool arrived=Info(p.vehicle,v)&&v.usable&&v.has3D&&v.baseId==p.base&&
                HasBody(p.vehicle,snap)&&FactoryAt(v,p.factoryArrival)&&FactorySeated(p,v,sit,apart);
            handoff::Facts facts{};
            if(arrived&&g_handoffFacts)g_handoffFacts(p.vehicle,p.driver,&facts);
            if(!facts.package||!facts.bound||!facts.sampled||!facts.recentStep){
                p.factoryArrivalSample=false;return;
            }
            if(!p.factoryArrivalSample){
                p.factoryArrivalSample=true;p.factoryArrivalStep=facts.step;return;
            }
            if(facts.step<=p.factoryArrivalStep||!g_factoryTrip||
               !g_factoryTrip(FactoryTripAction::Complete,p.vehicle,v.x,v.y,v.z,nullptr))return;
            p.st=St::Started;p.watchAt=now;
            SetLife(slot,p,spawnflow::Life::Driving,"factory_public_arrival_proved");
            FactoryState(slot,p,FactoryPhase::Road,"factory_public_arrival_proved");
        }

        int StockRoadIndex(const Pair& p){
            const auto end=g_names.begin()+std::min(g_names.size(),g_initialScene.size());
            const auto found=std::find(g_names.begin(),end,p.stockRoadName);
            return found==end?-1:int(found-g_names.begin());
        }

        void EndStockTransfer(int slot,Pair& p,bool untouched,const char* why){
            const int road=StockRoadIndex(p);
            if(g_stockRoute)g_stockRoute(StockRouteAction::Cancel,road,p.vehicle,p.factoryArrival,nullptr);
            if(road>=0&&!g_pairs[road].vehicle&&!p.stockRoadWritten)g_pairs[road].reserved=false;
            g_stockInFlight=0;
            p.stockTransfer={};p.stockRoadName.clear();p.stockPendingAt=0;
            if(untouched){
                p.factoryCommitted=false;
                if(!SaveIds(slot,p))p.factoryCommitted=true;
            }
            if(p.factoryCommitted)FactoryCancel(p);
            FactoryState(slot,p,p.factoryCommitted?FactoryPhase::Suspended:FactoryPhase::Ready,why);
        }

        void FinishStockTransfer(int slot,Pair& p,ULONGLONG now){
            FvoRelocationStatusV1 receipt{};
            if(!g_relocation||!g_relocation(p.vehicle,&receipt)||receipt.relocating||receipt.serial!=p.stockTransfer.serial){
                if(now-p.stockPendingAt>=8000)EndStockTransfer(slot,p,false,"factory_transfer_receipt_unavailable");
                return;
            }
            if(receipt.result!=1||!receipt.stepAfter){
                EndStockTransfer(slot,p,receipt.result==2,"factory_transfer_not_applied");return;
            }
            const int road=StockRoadIndex(p);
            if(road<0||!g_pairs[road].reserved||g_pairs[road].vehicle){
                EndStockTransfer(slot,p,false,"factory_destination_reservation_lost");return;
            }
            FvoTrafficRef vehicle{};
            int sit=0;double apart=0;
            handoff::Facts facts{};
            if(!Info(p.vehicle,vehicle)||!FactoryAt(vehicle,p.factoryArrival)||!FactorySeated(p,vehicle,sit,apart)||
               !g_handoffFacts){
                if(now-p.stockPendingAt>=8000)EndStockTransfer(slot,p,false,"factory_destination_pair_unproved");
                return;
            }
            g_handoffFacts(p.vehicle,p.driver,&facts);
            if(!facts.bound||!facts.sampled||!facts.package||!facts.recentStep){
                if(now-p.stockPendingAt>=8000)EndStockTransfer(slot,p,false,"factory_destination_step_unproved");
                return;
            }
            FvoTripClaim claim{};
            if(!g_stockRoute(StockRouteAction::Commit,road,p.vehicle,p.factoryArrival,&claim)||!claim.step){
                EndStockTransfer(slot,p,false,"factory_route_reservation_revoked");return;
            }
            Pair publicPair{};
            publicPair.vehicle=p.vehicle;publicPair.driver=p.driver;publicPair.base=p.base;
            publicPair.st=St::Started;publicPair.at=publicPair.watchAt=now;
            publicPair.birth=p.factoryArrival;publicPair.bornAt=now;
            publicPair.radius=p.radius;publicPair.halfHeight=p.halfHeight;
            publicPair.spotKey=road<int(g_spotKeys.size())?g_spotKeys[road]:std::string();
            publicPair.factory=FactoryPhase::Road;
            if(!p.stockRoadWritten&&!SaveIds(road,publicPair)){
                if(now-p.stockPendingAt>=8000)EndStockTransfer(slot,p,false,"factory_public_registry_unavailable");
                return;
            }
            p.stockRoadWritten=true;
            std::uint64_t serial=0;
            using Action=FvoStockTransferActionV1;using Reply=FvoStockTransferResultV1;
            const auto promote=g_stockTransfer(Action::Promote,&p.stockTransfer,&serial,&claim);
            if(promote!=Reply::Promoted){
                if(promote==Reply::Refused||now-p.stockPendingAt>=8000)EndStockTransfer(slot,p,false,"factory_promotion_refused");
                return;
            }
            publicPair.life=spawnflow::Life::Proving;
            g_pairs[road]=std::move(publicPair);
            SetLife(road,g_pairs[road],spawnflow::Life::Driving,"factory_seated_public_handoff");
            g_madeThisWindow.insert(road);
            ++g_tally.made;if(g_rushFill)++g_rushMade;
            Log("OBS system=traffic.factory_dispatch event=driving speaker=handoff serial=%llu vehicle=%08X driver=%08X stock_slot=%d road_slot=%d step=%llu",
                static_cast<unsigned long long>(p.stockTransfer.serial),p.vehicle,p.driver,slot,road,static_cast<unsigned long long>(facts.step));
            g_factoryArchived.erase(p.vehicle);
            p={};p.factoryLoaded=true;p.at=now+factorybirth::rules::stockBirthGapMs;
            if(!SaveIds(slot,p))p.factoryPublicRecovered=true;
            g_stockInFlight=0;
        }

        void DispatchStock(int slot,Pair& p,const FvoTrafficRef& vehicle,const Pos& player,const Snap& snap,ULONGLONG now,int screen){
            if(!StockDispatchAvailable()||!g_relocation||!g_siteGate||g_initialClockPending){
                FactoryState(slot,p,FactoryPhase::Ready,"factory_dispatch_capability_unavailable");return;
            }
            if(screen!=1||!PlayTime()||g_stockInFlight||now<g_stockSearchAt||now<p.stockTryAt)return;
            if(FleetCount()>=int(g_initialScene.size())){
                FactoryState(slot,p,FactoryPhase::Ready,"factory_public_demand_satisfied");return;
            }
            g_stockSearchAt=now+50;
            p.stockTryAt=now+95;
            const int count=std::min(int(g_initialScene.size()),int(g_pairs.size()));
            struct Candidate {int road,attempt;FvoPoolSpot at;double distance;};
            std::vector<Candidate> candidates;
            for(int road=0;road<count;++road){
                const auto& q=g_pairs[road];
                if(!SlotFree(q)||q.vehicle||q.reserved||q.retired||SlotSkips(road,p.base))continue;
                if(g_routeRoom&&g_routeRoom(road,nullptr,nullptr,nullptr)==-1)continue;
                if(g_modelGate&&!g_modelGate(road,p.base,p.radius,p.halfHeight,true))continue;
                const auto add=[&](int attempt,const FvoPoolSpot& at){
                    const FvoRoadSiteV1 target{at.x,at.y,at.z,at.heading,p.radius,p.halfHeight};
                    // GTA rule: only slots inside the density ring around the player, nearest the player first; the core refuses a
                    // destination in the player's sight, which moves this pair on to the next slot.
                    const double fromPlayer=std::hypot(at.x-player.x,at.y-player.y);
                    if(labpool::InRing(fromPlayer)&&
                       factorydispatch::Reachable(vehicle.x,vehicle.y,vehicle.z,p.factoryOrigin.heading,target))
                        candidates.push_back({road,attempt,at,fromPlayer});
                };
                add(0,g_initialScene[road]);
                if(const auto alternatives=g_initialAlternatives.find(road);alternatives!=g_initialAlternatives.end())
                    for(int i=0;i<int(alternatives->second.size());++i)add(i+1,alternatives->second[i]);
            }
            if(candidates.empty()){
                FactoryState(slot,p,FactoryPhase::Ready,"factory_no_free_lane_in_density_ring");return;
            }
            std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){return labpool::NearestFirst(a.distance,b.distance);});
            auto [road,attempt,at,distance]=candidates[p.stockSearch%candidates.size()];
            const auto next=[&]{++p.stockSearch;p.stockPendingAt=0;};
            RoadSite site{};const char* why="field_refused";double gap=0;
            const bool spotRejected=road<int(g_spotKeys.size())&&g_health.SpotRejected(g_spotKeys[road]);
            if(!g_siteGate(road,attempt,p.base,p.radius,p.halfHeight,at,false,spotRejected,site,&why)||
               g_observedOrigins[g_world].count(OriginKey(at))||Occupied(road,at,snap,site,gap,&p)){
                next();FactoryState(slot,p,FactoryPhase::Ready,"factory_destination_field_or_continuity_refused");return;
            }
            FvoStockTransferV1 transfer;
            transfer.vehicle=p.vehicle;transfer.driver=p.driver;transfer.lease=p.factoryLease;
            transfer.target={at.x,at.y,at.z,at.heading,p.radius,p.halfHeight};
            if(!StockDispatchAvailable())return;
            std::uint64_t serial=0;
            using Action=FvoStockTransferActionV1;using Reply=FvoStockTransferResultV1;
            const auto ready=g_stockTransfer(Action::Check,&transfer,&serial,nullptr);
            if(ready!=Reply::Ready){
                if(!p.stockPendingAt)p.stockPendingAt=now;
                if(ready==Reply::Refused||now-p.stockPendingAt>=2500)next();
                FactoryState(slot,p,FactoryPhase::Ready,ready==Reply::Refused?"factory_destination_transfer_refused":"factory_wait_destination_proof");return;
            }
            if(!g_stockRoute(StockRouteAction::Reserve,road,p.vehicle,at,nullptr)){
                next();FactoryState(slot,p,FactoryPhase::Ready,"factory_route_has_no_vacancy");return;
            }
            p.stockRoadName=g_names[road];p.factoryArrival=at;p.factoryCommitted=true;
            g_pairs[road].reserved=true;g_pairs[road].birth=at;
            if(!SaveIds(slot,p)){
                EndStockTransfer(slot,p,true,"factory_departure_fence_write_refused");return;
            }
            if(g_stockTransfer(Action::Start,&transfer,&serial,nullptr)!=Reply::Armed||!serial){
                EndStockTransfer(slot,p,true,"factory_transfer_start_deferred");next();return;
            }
            transfer.serial=serial;p.stockTransfer=transfer;p.stockPendingAt=now;g_stockInFlight=p.vehicle;
            FactoryState(slot,p,FactoryPhase::Transfer,"factory_seated_transfer_armed");
            Log("OBS system=traffic.factory_dispatch event=armed speaker=arbiter serial=%llu vehicle=%08X driver=%08X slot=%d road=%d distance=%.2f",
                static_cast<unsigned long long>(serial),p.vehicle,p.driver,slot,road,distance);
        }
        // Retirement of stock the player left behind, only when the lab lacks the empty slots its pool needs (labpool::NeedsRecycle). One pair per
        // interval, the one stranded longest. The decision is Retirement's (cover or unseen); a refusal keeps the pair and asks again.
        ULONGLONG g_labRecycleAt=0;
        void RecycleStranded(int slot,Pair& p,ULONGLONG now){
            if(now<g_labRecycleAt||!p.labStranded||!p.vehicle||p.vehiclePending)return;
            const auto lab=LabCounts();
            if(!labpool::NeedsRecycle(lab))return;
            for(std::size_t i=0;i<g_pairs.size();++i){
                const auto& other=g_pairs[i];
                if(int(i)!=slot&&IsRuntimeStock(int(i))&&other.labStranded&&other.vehicle&&
                   (other.labStrandedAt<p.labStrandedAt||(other.labStrandedAt==p.labStrandedAt&&int(i)<slot)))return;
            }
            const auto order=DecideRetirement(p,p.driver,"lab_stranded_other_cell");
            if(!order.decision.now){
                observations::Record(g_logFn,now,"traffic.lab_recycle",p.vehicle,0,
                    "event=waiting slot=%d reason=lab_stranded_other_cell rule=%s stranded=%d local=%d empty=%d",slot,order.rule,lab.stranded,lab.local,lab.empty);
                return;
            }
            g_labRecycleAt=now+labpool::kRecycleEveryMs;
            Log("OBS system=traffic.lab_recycle vehicle=%08X driver=%08X event=retired slot=%d rule=%s stranded=%d local=%d empty=%d stranded_ms=%llu",
                p.vehicle,p.driver,slot,order.rule,lab.stranded,lab.local,lab.empty,static_cast<unsigned long long>(now-p.labStrandedAt));
            SetLife(slot,p,spawnflow::Life::Retiring,"lab_stranded_other_cell");
            ApplyRetirement(order);
            g_factoryArchived.erase(p.vehicle);
            p={};p.st=St::Empty;p.factoryLoaded=true;p.at=now+factorybirth::rules::stockBirthGapMs;
            SaveIds(slot,p);
        }
        // True when this slot is still private or needs reconciliation. A proved public trip reuses ordinary Step.
        bool StepFactory(int slot,Pair& p,const Pos& player,const Snap& snap,ULONGLONG now,int screen,
          spawnflow::Window window,spawnflow::BirthBudget& budget){
            if(!p.factoryLoaded)LoadFactoryIds(slot,p);
            if(IsRuntimeStock(slot)&&StockDispatchAvailable()&&screen==1&&PlayTime())window={true,false,"factory_live_concealed"};
            if(p.factoryPublicRecovered&&!ClearRecoveredFactorySource(slot,p))return true;
            if(p.factoryChassisWriteAt&&!CollectFactoryChassis(slot,p,screen,window,nullptr))return true;
            if(p.factoryDriverWriteAt&&!FinishBirth(slot,p,now,screen,window))return true;
            if(p.factory==FactoryPhase::Transfer){FinishStockTransfer(slot,p,now);return true;}
            if(!p.factoryRevoked&&p.vehicle&&g_api->playerTook&&engineport::Forward<&FvoTrafficApi::playerTook>(g_api,"playerTook","factory",p.vehicle,p.vehicle)){
                FactoryCancel(p);p.factoryRevoked=true;
                SetLife(slot,p,spawnflow::Life::World,"factory_taken_by_player");
                SaveIds(slot,p);
            }
            if(p.factoryRevoked){
                if(p.driverPending)FinishBirth(slot,p,now,screen,window);
                FactoryState(slot,p,FactoryPhase::Suspended,"factory_world_owns_pair");return true;
            }
            if(p.factory==FactoryPhase::Road)return false;
            if(p.factory==FactoryPhase::Departure){FactoryArrive(slot,p,snap,now);return true;}
            if(PhysicalFleetActive()) {
                // Let old committed transactions finish above. The matched arbiter seeds the public fleet
                // in its covered window, so private factory stock cannot launch a competing population path.
                if(p.factoryLease)FactoryCancel(p);
                return true;
            }
            if(p.factory==FactoryPhase::Test&&p.factoryLease&&p.factoryStarted&&g_factoryProof&&PlayTime()&&
               now-p.factoryStarted>=factorybirth::rules::leaseProofLimitMs&&!FactoryMotion(p)){
                FactoryCancel(p);
                p.tripAt=now;
                // The lease goes to the next stock pair and this one waits out a growing backoff before asking again, so one pair that never
                // proves motion cannot keep taking the lease back (core refuses a second stock lease while one lacks proof).
                ++p.labYields;
                p.labLeaseHoldUntil=now+labpool::YieldBackoffMs(p.labYields);
                Log("OBS system=traffic.factory vehicle=%08X driver=%08X event=lease_yielded slot=%d yields=%d backoff_ms=%llu proof_limit_ms=%llu",
                    p.vehicle,p.driver,slot,p.labYields,static_cast<unsigned long long>(labpool::YieldBackoffMs(p.labYields)),
                    static_cast<unsigned long long>(factorybirth::rules::leaseProofLimitMs));
                FactoryState(slot,p,FactoryPhase::Seating,"factory_proof_deadline_yielded_lease");
                return true;
            }
            if(p.factoryCommitted){
                if(g_savedFleetJourney&&g_savedFleetJourney(p.vehicle,p.base,g_world.c_str())){
                    p.restorePending=true;p.st=St::Unknown;FactoryState(slot,p,FactoryPhase::Road,"factory_restored_public_journey");return false;
                }
                FactoryState(slot,p,FactoryPhase::Suspended,"factory_interrupted_departure_needs_reconciliation");return true;
            }
            const auto& name=g_names[std::size_t(slot)];
            const auto stock=g_belowStock.find(name);
            const bool runtime=IsRuntimeStock(slot);
            const bool below=runtime||stock!=g_belowStock.end();
            FactoryBay runtimeSite;
            if(runtime){
                if(!g_factorySite||!g_factoryBirth||!g_factoryBind){
                    FactoryState(slot,p,FactoryPhase::Suspended,"factory_runtime_adapter_unavailable");return true;
                }
                if(p.vehiclePending){
                    if(window.open&&window.cover)g_factoryCoverWorkUntil=now+300;
                    if(!CollectFactoryChassis(slot,p,screen,window,nullptr))return true;
                }
                if(p.factoryVehicleUnsettled){
                    FactoryState(slot,p,FactoryPhase::Suspended,"factory_chassis_receipt_needs_reconciliation");return true;
                }
                if(!p.vehicle){
                    if((StockDispatchAvailable()||g_belowStock.empty())&&g_factoryProof&&g_factoryLease&&g_handoffFacts&&g_handoffRelease&&g_birthListener)
                        SearchFactorySite(slot,p,player,snap,now,screen,window,budget);
                    return true;
                }
                runtimeSite={name,p.vehicle,FactoryOrigin(p.factoryOrigin),{},false};
                using Sight=FvoFactorySiteStatusV1;
                // An older core has only bind, which answers zero for both a bad site and a sight query still in flight. With a lease in
                // progress that zero is a pending query, never a cancellation (the lease proof deadline still bounds the wait).
                const auto observation=g_factoryObserve?g_factoryObserve(p.vehicle,p.base,&p.factoryOrigin):
                    (g_factoryBind(p.vehicle,p.base,&p.factoryOrigin)?Sight::Ready:(p.factoryLease?Sight::Pending:Sight::Unsafe));
                runtimeSite.driverOriginReady=observation==Sight::Ready;
                if(runtimeSite.driverOriginReady&&p.labStranded){
                    p.labStranded=false;
                    Log("OBS system=traffic.factory vehicle=%08X driver=%08X event=lab_readopted slot=%d reason=player_back_in_cell",p.vehicle,p.driver,slot);
                }
                if(!runtimeSite.driverOriginReady){
                    if(p.driverPending&&p.driverIssued)FinishBirth(slot,p,now,screen,window);
                    if(observation==Sight::WrongCell){
                        // The player left this pair's cell. It stops counting against the pool; the lab births local stock instead, and when
                        // the slots run short the oldest stranded pair is recycled through Retirement.
                        if(!p.labStranded){
                            p.labStranded=true;p.labStrandedAt=now;
                            Log("OBS system=traffic.factory vehicle=%08X driver=%08X event=lab_stranded slot=%d reason=player_left_cell",p.vehicle,p.driver,slot);
                        }
                        FactoryCancel(p);
                        FactoryState(slot,p,FactoryPhase::Standby,"factory_stock_in_other_cell");
                        RecycleStranded(slot,p,now);
                        return true;
                    }
                    if(observation==Sight::Pending||observation==Sight::Visible){
                        FactoryState(slot,p,p.factory,observation==Sight::Pending?
                            "factory_wait_sight_observation":"factory_wait_concealment");
                        return true;
                    }
                    FactoryCancel(p);
                    FactoryState(slot,p,FactoryPhase::Standby,"factory_runtime_origin_not_bound");return true;
                }
            }
            const FactoryBay* site=runtime?&runtimeSite:below?&stock->second:g_factoryBay&&name==FactorySlotName(*g_factoryBay)?&*g_factoryBay:nullptr;
            if(!site||(!below&&(!g_factoryTrip||!g_roadCheck))||!g_factoryProof||!g_factoryLease||
               !g_handoffFacts||!g_handoffRelease||!g_birthListener){
                if(p.driverPending&&p.driverIssued)FinishBirth(slot,p,now,screen,window);
                else if(p.driverPending){p.driverPending=false;p.factoryDriverUnsettled=false;SaveIds(slot,p);}
                FactoryCancel(p);FactoryState(slot,p,FactoryPhase::Suspended,"factory_profile_or_adapter_unavailable");return true;
            }
            const auto& bay=*site;
            if(p.vehicle&&p.vehicle!=bay.vehicle){
                FactoryCancel(p);FactoryState(slot,p,FactoryPhase::Suspended,"factory_saved_placement_mismatch");return true;
            }
            if(std::any_of(g_pairs.begin(),g_pairs.end(),[&](const Pair& other){
                return &other!=&p&&((p.vehicle&&other.vehicle==p.vehicle)||(p.driver&&other.driver==p.driver));})){
                FactoryCancel(p);FactoryState(slot,p,FactoryPhase::Suspended,"factory_saved_pair_already_claimed");return true;
            }
            if(!FinishBirth(slot,p,now,screen,window))return true;
            if(p.factoryDriverUnsettled){
                FactoryState(slot,p,FactoryPhase::Suspended,"factory_driver_receipt_needs_reconciliation");return true;
            }
            if(!p.driver){FactoryPrepare(slot,p,bay,snap,now,screen,window,budget);return true;}

            FvoTrafficRef v{};
            const bool body=Info(p.vehicle,v)&&v.usable&&v.has3D&&v.baseId==p.base&&HasBody(p.vehicle,snap);
            int sit=-1;double apart=-1;
            const bool seated=body&&FactorySeated(p,v,sit,apart);
            handoff::Facts facts{};
            if(seated)g_handoffFacts(p.vehicle,p.driver,&facts);
            const bool bound=facts.package&&facts.bound&&facts.sampled;
            if(p.factoryLease&&!g_factoryLease(FvoTrafficFactoryLeaseActionV1::Status,p.vehicle,p.driver,&p.factoryLease,nullptr))
                FactoryCancel(p);
            if(!body||!FactoryAt(v,bay.at)){
                FactoryCancel(p);FactoryState(slot,p,FactoryPhase::Seating,"factory_wait_placed_body_and_pose");return true;
            }
            const bool hidden=runtime?runtimeSite.driverOriginReady:
                (window.open&&window.cover)||(screen==1&&SightAt(v.x,v.y,v.z,v.baseId).Exposure()==2);
            if(!seated){
                FactoryCancel(p);
                FactoryState(slot,p,FactoryPhase::Seating,"factory_wait_seated_driver");
                if(hidden&&PlayTime()&&p.tries<kSeatTries&&now-p.seatAt>=(runtime?labpool::kSeatEveryMs:kSeatEveryMs)&&
                   trafficpair::NeedsSnap(v.has3D!=0,apart>=0,sit,apart)){
                    const auto who=std::find_if(snap.begin(),snap.end(),[&](const auto& row){return row.id==p.vehicle;});
                    if(who==snap.end()||(who->driver&&who->driver!=p.driver))return true;
                    p.seatAt=now;
                    const int reply=engineport::Forward<&FvoTrafficApi::snapSeat>(g_api,"snapSeat","factory",p.driver,p.driver,p.vehicle);
                    if(spawnflow::SeatAttemptSpent(reply,reply==0&&MutationPending(p.driver,"seat")))++p.tries;
                }
                return true;
            }
            if(p.life==spawnflow::Life::None)SetLife(slot,p,spawnflow::Life::Proving,"factory_restored_seated_pair");
            if(!p.factoryLease){
                if(!hidden||!PlayTime()||now-p.tripAt<kTripRetryMs)return true;
                if(now<p.labLeaseHoldUntil){FactoryState(slot,p,FactoryPhase::Seating,"factory_lease_backoff_after_yield");return true;}
                p.tripAt=now;
                FvoTripClaim claim{};
                if(!below&&(!g_factoryTrip(FactoryTripAction::Test,p.vehicle,v.x,v.y,v.z,&claim)||!claim.step)){
                    FactoryState(slot,p,FactoryPhase::Seating,"factory_no_private_route_claim");return true;
                }
                const auto action=below?FvoTrafficFactoryLeaseActionV1::StartStock:FvoTrafficFactoryLeaseActionV1::Start;
                if(!g_factoryLease(action,p.vehicle,p.driver,&p.factoryLease,below?nullptr:&claim)||!p.factoryLease){
                    if(!below)g_factoryTrip(FactoryTripAction::Rollback,p.vehicle,v.x,v.y,v.z,nullptr);
                    FactoryState(slot,p,FactoryPhase::Seating,"factory_private_lease_refused");return true;
                }
                p.factoryStarted=now;
                FactoryState(slot,p,FactoryPhase::Test,"factory_private_lease_admitted");return true;
            }
            if(!p.factoryReleased){
                if(hidden&&bound&&g_handoffRelease(p.vehicle,false))p.factoryReleased=true;
                return true;
            }
            if(!bound||!FactoryMotion(p)){
                FactoryState(slot,p,FactoryPhase::Test,"factory_wait_matched_pulse_and_steps");return true;
            }
            p.labYields=0;p.labLeaseHoldUntil=0;
            if(below){
                if(IsRuntimeStock(slot))DispatchStock(slot,p,v,player,snap,now,screen);
                else FactoryState(slot,p,FactoryPhase::Ready,"factory_placed_stock_held");
                return true;
            }
            if(p.factory!=FactoryPhase::Ready)FactoryState(slot,p,FactoryPhase::Ready,"factory_motion_proved");
            if(!hidden||!PlayTime()||now-p.tripAt<kTripRetryMs)return true;
            p.tripAt=now;
            // Arrival Siting uses the current core clearance for the complete vehicle envelope.
            FvoRoadProofV1 proof{};
            const FvoRoadSiteV1 target{bay.arrival.x,bay.arrival.y,bay.arrival.z,bay.arrival.heading,p.radius,p.halfHeight};
            if(g_roadCheck(&target,&proof)!=FvoRoadClearance::Clear||!proof.epoch||
               !roadclearance::Fresh(proof.at,GetTickCount64(),roadclearance::ProofMs(screen==3))){
                FactoryState(slot,p,FactoryPhase::Ready,"factory_wait_road_clearance");return true;
            }
            if(!g_factoryTrip(FactoryTripAction::Dispatch,p.vehicle,v.x,v.y,v.z,nullptr)){
                FactoryState(slot,p,FactoryPhase::Ready,"factory_wait_compatible_route_vacancy");return true;
            }
            p.factoryCommitted=true;
            if(!SaveIds(slot,p)){
                g_factoryTrip(FactoryTripAction::Rollback,p.vehicle,v.x,v.y,v.z,nullptr);
                p.factoryCommitted=false;
                FactoryState(slot,p,FactoryPhase::Ready,"factory_census_write_refused");return true;
            }
            if(!g_factoryLease(FvoTrafficFactoryLeaseActionV1::Depart,p.vehicle,p.driver,&p.factoryLease,nullptr)){
                g_factoryTrip(FactoryTripAction::Rollback,p.vehicle,v.x,v.y,v.z,nullptr);
                p.factoryCommitted=false;SaveIds(slot,p);
                FactoryState(slot,p,FactoryPhase::Ready,"factory_departure_authority_refused");return true;
            }
            p.factoryArrival=bay.arrival;
            FactoryState(slot,p,FactoryPhase::Departure,"factory_departure_admitted");
            return true;
        }
		void Step(int i, Pair& p, const Pos& pp, const Snap& snap, ULONGLONG now,
            int screen,const spawnflow::Window& window,spawnflow::BirthBudget& budget)
		{
			g_clock=now;
            p.handoffEligible=false;
            if(IsFactorySlot(i)&&StepFactory(i,p,pp,snap,now,screen,window,budget))return;
            const bool awaitingAdoptedDriver=p.adopted&&p.driverPending;
            if(p.adopted&&!AdoptionStillOurs(p)&&!awaitingAdoptedDriver){
                ReleaseAdoption(i,p,"adoption_authority_revoked",false,false);
                return;
            }
            if(p.Staged()&&p.vehicle&&!p.takeoverQueued&&PlayerTook(p)){
                p.takeoverQueued=true;g_takenRelease.insert(p.vehicle);
                Log("OBS system=traffic.handoff vehicle=%08X event=release_requested slot=%d reason=taken_by_the_player",p.vehicle,i);
            }
			if(!FinishBirth(i,p,now,screen,window)){
                observations::Record(g_logFn,now,"traffic.mutation-wait",p.vehicle,(std::uint64_t(p.vehiclePending)<<8)|(std::uint64_t(p.driverPending)<<9),
                    "slot=%d driver=%08X base=%08X vehicle_pending=%d driver_pending=%d",i,p.driver,p.base,p.vehiclePending,p.driverPending);return;
            }
            if(p.adopted&&!p.driverPending){  // a driver ticket is drained first, so its actor is never lost
                const bool owns=AdoptionStillOurs(p);
                if(p.st==St::Failed||!owns){
                    ReleaseAdoption(i,p,owns?"adopted_chassis_refused":"adoption_authority_revoked",
                        owns||awaitingAdoptedDriver,owns);
                    return;
                }
            }
            observations::Record(g_logFn,now,"traffic.slot",p.vehicle,unsigned(p.st)|(std::uint64_t(p.Staged())<<8)|(std::uint64_t(p.retired)<<10),
                "slot=%d driver=%08X base=%08X phase=%d staged=%d reserved=%d retired=%d seat_tries=%d birth=%.2f,%.2f,%.2f target_slots=%zu",i,p.driver,p.base,int(p.st),p.Staged(),p.reserved,p.retired,p.tries,p.birth.x,p.birth.y,p.birth.z,g_pairs.size());
			if (p.reloadAt) {  // the driver's 3D reload: enabled again after the gap, then seated by Created
				if (now - p.reloadAt < kReloadGapMs) return;
				p.reloadAt = 0;
				if (Exists(p.driver)) engineport::Forward<&FvoTrafficApi::show>(g_api,"show","generator",0u,p.driver, 1);
				p.at = now; p.tries = 0; p.seatAt = 0;
				Log("Traffic pool: spot %d: driver %08X enabled again (3D reload %d)", i, p.driver, p.reloads);
				return;
			}
			g_playerAt=pp;
			// The player took it: it is theirs, and the position is filled again. Never hidden or moved, and its driver is a person in the world now.
			if(!p.adopted&&PlayerTook(p)){
                if(p.driverPending){g_fleetRelease(p.vehicle);return;}  // let go of the car now; the slot empties once the ticket is in
				Log("Traffic pool: spot %d: the player took vehicle %08X: traffic lets go of it (driver %08X), the position is filled again",i,p.vehicle,p.driver);
                if(p.fallRetirementPending)CensusRetiringClear(p.vehicle,"taken_by_the_player",p.driver);
                // A receipt can supply a chassis after the first ownership check.
                if(p.Staged()&&!p.takeoverQueued)g_takenRelease.insert(p.vehicle);
                g_fleetRelease(p.vehicle);
				SetLife(i,p,spawnflow::Life::World,"taken_by_the_player");  // Health: the world's now; never on the retire list
				p=Pair{};p.st=St::Empty;SaveIds(i,p);g_initialRejected.erase(i);g_initialAttempt.erase(i);g_initialFails.erase(i);
				return;
			}
            if(p.handoffForeign){
                if(engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,p.vehicle))return;
                p.handoffForeign=false;p.st=St::Created;p.at=now;
                SetLife(i,p,spawnflow::Life::Proving,"previous_job_released");
            }
            // A car under its own pilot's journey is the core's to move; nothing else is asked of it. Every other car is the rail's.
            if(p.vehicle&&!p.retired&&p.driver&&!p.handoffPending){
                const int mode=g_fleetState(p.vehicle);
                if((mode==2||mode==3)&&engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",p.vehicle,p.vehicle)!=0){
                    FvoTrafficRef driver{},vehicle{};
                    const bool dead=Info(p.driver,driver)&&driver.dead;
                    const bool dismounted=driver.has3D&&Info(p.vehicle,vehicle)&&vehicle.has3D&&!Aboard(p.driver,p.vehicle);
                    if(!dead&&!dismounted)return;
                }
            }
            if(p.vehicle&&!IsFactorySlot(i)&&p.life==spawnflow::Life::None&&p.st!=St::Unknown&&p.st!=St::Empty)
                SetLife(i,p,spawnflow::Life::Driving,"car_on_the_road");
			// Step 7 then step 9: every car judged once, and only Retirement removes. A slot with a birth ticket out is not emptied.
			if((!p.driverPending&&RetireSurplus(i,p,snap,now))||HealthJudge(i,p,snap,now)||(!p.driverPending&&RetireTick(i,p,now)))return;
            // Handoff does not offer another trip after Retirement commits a terminal fall.
            if(p.fallRetirementPending)return;
			switch (p.st) {
			case St::Unknown: {
                // The car is what was saved. Its driver, if it still has one, is loaded onto it; without one it drives all the same.
                const unsigned base=BaseId(p.vehicle);bool v3=false,d3=false;
                const bool car=Exists(p.vehicle)&&retiringrecord::RecoveryBaseMatches(p.base,base,kRev8)&&Usable(p.vehicle,v3);
                if(!car){
                    if(p.vehicle&&Exists(p.vehicle))p.st=St::Failed; else {p.vehicle=p.driver=0;p.st=St::Empty;}
                    return;
                }
                if(p.driver&&Exists(p.driver)&&(!Usable(p.driver,d3)||!LooksLikeActor(p.driver)||IsDead(p.driver)))p.driver=0;
                if(p.Staged()&&g_api->holdBirth)engineport::Forward<&FvoTrafficApi::holdBirth>(g_api,"holdBirth","generator",0u,p.vehicle);
                // Saved in the air (2026-10-29): held still until the rail has its path, or it drops the moment physics starts.
                bool air=false;
                {FvoTrafficRef v{};
                 if(!p.Staged()&&g_api->holdBirth&&Info(p.vehicle,v)&&!FloorAt(p,v,now).Grounded()){
                     engineport::Forward<&FvoTrafficApi::holdBirth>(g_api,"holdBirth","generator",0u,p.vehicle);MovePlace(i,p,spawnflow::PlaceEvent::ReHold);air=true;}}
                p.st=St::Created;p.at=p.watchAt=now;p.tries=0;p.seatAt=0;
                MakeTrafficPair(i,p);SaveIds(i,p);
                SetLife(i,p,spawnflow::Life::Driving,"restored_from_save");
                Log("OBS system=traffic.restore vehicle=%08X driver=%08X event=restored slot=%d air=%d occupant=%s",p.vehicle,p.driver,i,int(air),
                    !p.driver?"none":Aboard(p.driver,p.vehicle)?"aboard":"to_load");
				return;
			}
            case St::Empty: return;  // 2026-11-06: positions are filled only by InitialScene, behind the loading screen or the X panel

			case St::Created: {
                if(!p.driver)return;  // no occupant: the car drives without one; LoadOccupants asks when the player comes near
				FvoTrafficRef vr{}, dr{};  // failure logging also reads a short-circuited lookup
				const bool haveCar = Info(p.vehicle, vr) && vr.usable, haveDriver = Info(p.driver, dr) && dr.usable;
				// Not loaded yet is not gone (2026-12-24): a saved car or driver can arrive late. Wait; give up only on a real loss.
				if (!haveCar || (!haveDriver && !dr.dead)) {
					if (!p.missingSince) p.missingSince = now;
					if (now - p.missingSince < 300000) return;
					if (!haveCar) Fail(i, p, "vehicle gone"); else DropOccupant(i, p, "driver_gone");
					return;
				}
				p.missingSince = 0;
				if (dr.dead) { if (!Aboard(p.driver, p.vehicle)) DropOccupant(i, p, "driver_dead"); return; }  // seated: Health's (the world's)
				const double separation=std::hypot(std::hypot(vr.x-dr.x,vr.y-dr.y),vr.z-dr.z);
				const bool seated=SeatedPair(vr.has3D!=0,dr.has3D!=0,Aboard(p.driver,p.vehicle),engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","generator",0u,p.driver),separation);
				// An unseated driver rides along unseen until the seat holds (the car is not braked for it).
				if(!seated&&g_api->holdDriver)engineport::Forward<&FvoTrafficApi::holdDriver>(g_api,"holdDriver","generator",0u,p.driver,p.vehicle);
				if(trafficpair::Floating(dr.has3D!=0,vr.has3D!=0,separation)&&!seated){
					if(!p.floatingSince)p.floatingSince=now;
					if(vr.has3D&&now-p.seatAt>=250){p.seatAt=now;engineport::Forward<&FvoTrafficApi::snapSeat>(g_api,"snapSeat","generator",0u,p.driver,p.vehicle);}
					if(now-p.floatingSince>=(vr.has3D?kApartMs:kNoModelMs))DropOccupant(i,p,vr.has3D?"driver_far_from_vehicle":"no_vehicle_model");
					return;
				}
				p.floatingSince=0;
				if (!vr.has3D || !dr.has3D) {
					if(vr.has3D&&!dr.has3D&&now-p.at>=kNo3DMs&&p.reloads<kMaxReloads&&std::hypot(vr.x-pp.x,vr.y-pp.y)<kDriver3DNear&&Concealed({vr.x,vr.y,vr.z,0},p)){
						++p.reloads;engineport::Forward<&FvoTrafficApi::show>(g_api,"show","generator",0u,p.driver,0);p.reloadAt=now;p.at=now;
						Log("Traffic pool: spot %d: reloading driver model",i);return;
					}
					if (std::hypot(vr.x - pp.x, vr.y - pp.y) > trafficpair::kDriverModelReach) { p.at = now; return; }  // the game loads no driver model out there
					if (now - p.at > kLoadWaitMs) DropOccupant(i, p, "no_3d_after_120_s");
					return;
				}
				if (seated) {
					Log("Traffic pool: spot %d: driver %08X sits in vehicle %08X", i, p.driver, p.vehicle);
					p.st = St::Ready; p.tripAt = 0; p.driverFails = 0; return;
				}
				if (p.seatAt && now - p.seatAt < kSeatEveryMs) return;
				if (p.tries >= kSeatTries) { if(HasBody(p.vehicle,snap))JudgeSeat(i,p,false); DropOccupant(i, p, "would_not_sit"); return; }
				p.seatAt = now;
				const int r = engineport::Forward<&FvoTrafficApi::snapSeat>(g_api,"snapSeat","generator",0u,p.driver, p.vehicle);
                const bool pending=r==0&&MutationPending(p.driver,"seat");
                const bool spent=spawnflow::SeatAttemptSpent(r,pending);
                if(spent)++p.tries;
				Log("OBS system=traffic.seat vehicle=%08X driver=%08X event=%s slot=%d reply=%d sit=%d completed_tries=%d pending=%d",
                    p.vehicle,p.driver,spent?"attempt":"deferred",i,r,engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","generator",0u,p.driver),p.tries,int(pending));
				return;
			}
			case St::Ready: {
                if(p.retired)return;
				if (p.tripAt && (now < p.tripAt || now - p.tripAt < kTripRetryMs)) return;  // tripAt may lie ahead (a back-off)
				p.tripAt = now;
				if (!Exists(p.vehicle) || !Exists(p.driver) || !Aboard(p.driver, p.vehicle)) { p.st = St::Created; p.at = now; p.tries = 0; return; }  // fell out: seat again
                if(!HasBody(p.vehicle,snap))return;  // a pilot needs the car's physics; until then the rail drives it
				FvoTrafficRef vr{},dr{};
				if(!Info(p.vehicle,vr)||!Info(p.driver,dr)||!vr.usable||!dr.usable||dr.dead||
					!SeatedPair(vr.has3D!=0,dr.has3D!=0,true,engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","generator",0u,p.driver),std::hypot(std::hypot(vr.x-dr.x,vr.y-dr.y),vr.z-dr.z))){
					p.st=St::Created;p.at=now;p.tries=0;p.seatAt=0;return;
				}
				if (!g_trip) return;
				// Already driving under another job (e.g. reused aboard after a load): watch it, never claim a trip for it.
				if (engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,p.vehicle)) {
                    p.st=St::Started;p.watchAt=now;
                    handoff::Facts facts{};
                    g_handoffFacts(p.vehicle,p.driver,&facts);
                    if(facts.package){
                        p.handoff={};p.handoff.beforeRelease=facts.step;
                        p.handoffWait={};p.handoffPending=p.handoffEligible=true;
                    }else{
                        p.handoffForeign=true;
                        SetLife(i,p,spawnflow::Life::World,"existing_job_without_matching_traffic_package");
                    }
                    return;
				}
				// Ask first, claim after: a trip claimed and then refused held an addon slot (and a route's count) every 2 s.
				char why[160]{};
				if (engineport::Forward<&FvoTrafficApi::tripRefusal>(g_api,"tripRefusal","generator",0u,p.driver, p.vehicle, why, int(sizeof why))) {
                    engineport::Report(engineport::Event::Refused,"tripRefusal","generator",p.vehicle,why);
					unsigned h = 2166136261u;
					for (const char* c = why; *c; ++c) h = (h ^ unsigned(static_cast<unsigned char>(*c))) * 16777619u;
					if (!p.refusedAt || h != p.refusedHash || now - p.refusedAt > 600000) {
						p.refusedHash = h;
						Log("Traffic pool: spot %d: vehicle %08X cannot start a trip yet: %s (asked again in 10 s)", i, p.vehicle, why);
						p.refusedAt = now;
					}
					p.tripAt = now + 8000;  // with kTripRetryMs: 10 s
					return;
				}
				const Pos vp = PosOf(p.vehicle);
				FvoTripClaim claim{};
				if (!g_trip(i, p.vehicle, vp.x, vp.y, vp.z, &claim) || !claim.step) {  // the route side waits (a slot, a route)
					if(!p.routeWaitTold){p.routeWaitTold=true;Log("Traffic pool: spot %d: pair %08X / %08X is seated and waits for room on a route",i,p.vehicle,p.driver);}
					return;
				}
				const bool ok = engineport::Forward<&FvoTrafficApi::startTrip>(g_api,"startTrip","generator",p.vehicle,p.driver, p.vehicle, &claim) != 0;
                if(!ok)engineport::Report(engineport::Event::Refused,"startTrip","generator",p.vehicle,"adapter_returned_false");
				Log("Traffic pool: spot %d: vehicle %08X with driver %08X starts a %s -> %s", i, p.vehicle, p.driver, claim.name ? claim.name : "trip", ok ? "accepted; awaiting handoff proof" : "refused");
				if (ok) {
					p.st = St::Started; p.watchAt = now;
					p.handoff={};p.handoffWait={};p.handoffPending=true;
				}
				return;
			}
			case St::Started: {
                // Health has already confirmed this handoff failed. Leave the pair to Retirement.
                if(!p.Staged()&&p.verdict==spawnflow::Verdict::Broken&&p.uncontrolledFall)return;
                // (HR1, 2026-11-07: the per-model seat check moved to Health's tick, HealthJudge; it judged only started pairs, and pairs
                // whose drivers never sit never start. Same test: both models loaded, aboard, sit state 3 within 10 s of play.)
                // (Removed 2026-11-07, spawn flow v3: the post-load spot check moved placed vehicles a second time through mappedSpot + moveTo.
                // Siting is the only writer of a birth position; solids in a field are F7 tile warnings while drawing, not spawn gates.)
                p.handoffEligible=p.handoffPending;
                if(p.handoffPending)return;
				// Watch: the trip ended at its spot. After kIdleMs with no trip: a driver still aboard gets a new trip, one out of the
				// vehicle is seated again first. kRestarts times.
				if (now - p.watchAt < kWatchMs) return;
				p.watchAt = now;
				if (!Exists(p.vehicle)) { p.idleSince = 0; return; }
				if (!Exists(p.driver)) { DropOccupant(i, p, "driver_gone"); return; }
				if (IsDead(p.driver)) { p.idleSince = 0; return; }
				if (engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,p.vehicle)) {
					// Driving: a minute of it earns its restarts back.
					p.idleSince = 0;
					if (!p.busySince) p.busySince = now;
					else if (now - p.busySince > 60000) { p.restarts = 0; p.reloads = 0; }
					// M1: the in-play driver-model reload is gone; a driver with no model near the player is Health's fact (driver_no_model).
					return;
				}
				p.busySince = 0;
				const bool aboard = Aboard(p.driver, p.vehicle);
				// Out of the seat with no job. Out on the ground is the world's (Health); otherwise the car drives on and they are seated again.
				if (!aboard) {
					if (!g_api->pairHealth || engineport::Forward<&FvoTrafficApi::pairHealth>(g_api,"pairHealth","generator",0u,p.vehicle)!=int(trafficpair::PairHealth::Healthy)) { p.st=St::Created; p.at=now; p.tries=0; p.seatAt=0; }
					return;
				}
				// A driver aboard gets a new trip wherever the vehicle stopped (the journey goes on).
                const bool ours=p.verdict!=spawnflow::Verdict::Broken&&p.life!=spawnflow::Life::World;
                if (p.fault || !trafficpair::MayRetryTrip(aboard,p.Staged(),false,ours,p.restarts,kRestarts)) return;
				if (!p.idleSince) { p.idleSince = now; return; }
				if (now - p.idleSince < kIdleMs) return;
				p.idleSince = 0;
				++p.restarts;
				Log("Traffic pool: spot %d: vehicle %08X has had no trip for %llu s (driver aboard): new trip (restart %d)", i, p.vehicle,
					static_cast<unsigned long long>(kIdleMs / 1000), p.restarts);
				p.st = St::Ready; p.tripAt = 0;  // Birth's own progress: ask for the next trip (the Census stays Driving)
				return;
			}
			default: return;
			}
		}

		bool PlayerNow(Pos& pp, std::string& world)
		{
			FvoTrafficPlayer pl{};
			if (!engineport::Forward<&FvoTrafficApi::player>(g_api,"player","generator",0u,&pl)) return false;
			pp = { pl.x, pl.y, pl.z };
			world = pl.world;
			return true;
		}

        void RushStep(){
            if(!g_rushRequest.exchange(false))return;
            g_initialMap=true;g_passRefused.clear();g_rushSettlingAt=0;
            g_initialRejected.clear();g_initialAttempt.clear();g_initialFails.clear();
            g_rosterRecoveryPending=true;
            // The X panel is the user asking for the gaps to be filled: held places are given up; the records stay and are still taken back.
            for(auto& r:g_deferredRegistry){
                if(!r.released)Log("OBS system=traffic.saved vehicle=%08X driver=%08X event=hold_released reason=x_panel",r.row.vehicle,r.row.driver);
                r.released=true;
            }
            std::lock_guard lock(g_rushLock);
            g_rush={};g_rush.phase=int(spawnrule::Preparation::Filling);g_rush.total=int(g_pairs.size());g_rush.done=g_rush.total;
            g_rushMade=0;g_rushFill=true;g_coverPassDone=false;g_rush.active=1;
            Log("OBS system=traffic.spawn vehicle=00000000 event=x_prepare slots=%d reason=fill_gaps_keep_fleet",int(g_pairs.size()));
        }

        // The lab (factory bay, below-world stock and runtime stock) is kept but not used yet (user, 2026-11-21: "keep the lab for now ...
        // just kept but not used yet"; later uses: the X fill, vehicles leaving a worldspace). With this off no lab slot is made, so
        // none of its steps run and saved lab rows stay untouched for when it is switched on.
        constexpr bool kLabActive = false;
        void Reconcile(){
            std::lock_guard lock(g_lock);
            if(g_wantWorld!=g_world)return;
            auto old=std::move(g_pairs);auto oldNames=std::move(g_names);auto oldSpots=std::move(g_spots);auto oldReuse=std::move(g_reuse);
            std::set<unsigned> used;std::vector<bool> taken(old.size(),false);
            g_pairs.clear();g_names=g_wantNames;g_spots=g_wantSpots;g_reuse=g_wantReuse;
            g_factoryBay=kLabActive&&g_belowStock.empty()?g_wantFactory:std::nullopt;
            for(const auto& [name,stock]:g_belowStock){
                if(!kLabActive)break;
                g_names.push_back(name);g_spots.push_back(stock.at);g_reuse.push_back(0);
            }
            if(g_factoryBay){
                if(g_names.size()<std::size_t(kMaxSpots)){
                    g_names.push_back(FactorySlotName(*g_factoryBay));
                    g_spots.push_back(g_factoryBay->at);
                    g_reuse.push_back(0);
                }else g_factoryBay.reset();
            }
            if(kLabActive&&g_factorySite&&g_factoryBirth&&g_factoryBind){
                for(int i=0;i<labpool::kSlotCount;++i){
                    g_names.push_back(kRuntimeStockPrefix+std::to_string(i));
                    g_spots.emplace_back();g_reuse.push_back(0);
                }
            }
            for(std::size_t i=0;i<g_names.size();++i){
                Pair pair;
                for(std::size_t j=0;j<old.size();++j)if(!taken[j]&&oldNames[j]==g_names[i]){pair=old[j];taken[j]=true;break;}
                if(pair.vehicle)used.insert(pair.vehicle);
                const bool reactivated=pair.retired;
                pair.retired=false;g_pairs.push_back(std::move(pair));
                if(reactivated&&g_pairs.back().vehicle)SaveIds(int(i),g_pairs.back());
            }
            // Census keeps surplus identities until Retirement can clear them.
            for(std::size_t j=0;j<old.size();++j)if(!taken[j]&&(old[j].vehicle||old[j].vehiclePending)&&!used.count(old[j].vehicle)){
                if(old[j].vehicle)used.insert(old[j].vehicle);
                const bool newlySurplus=!old[j].retired;
                old[j].retired=true;
                g_pairs.push_back(std::move(old[j]));g_spots.push_back(oldSpots[j]);g_reuse.push_back(oldReuse[j]);g_names.push_back(oldNames[j]);
                const auto& pair=g_pairs.back();
                if(newlySurplus){
                    if(pair.vehicle)SaveIds(int(g_pairs.size()-1),pair);
                    Log("OBS system=traffic.census vehicle=%08X driver=%08X event=surplus reason=fleet_target_reduced",pair.vehicle,pair.driver);
                }
            }
            g_admission=-1;g_appliedRevision=g_revision;
        }
        bool RecoverySlot(const Pair& p){
            return !p.vehicle&&!p.driver&&!p.vehiclePending&&!p.driverPending&&!p.reserved&&!p.retired;
        }
        // A public identity can win over an archived stock record only when the committed private
        // transfer and its durable public arrival describe the same exact pair.
        std::map<unsigned,retiringrecord::PairRow> g_factoryPublicRecovery;
        bool SameFactoryPair(const retiringrecord::PairRow& a,const retiringrecord::PairRow& b){
            return a.vehicle&&a.driver&&a.base&&a.vehicle==b.vehicle&&a.driver==b.driver&&a.base==b.base;
        }
        bool RecoveredFactoryOnRoad(const retiringrecord::PairRow& row){
            const auto it=g_factoryPublicRecovery.find(row.vehicle);
            return it!=g_factoryPublicRecovery.end()&&SameFactoryPair(row,it->second);
        }
        bool ClearRecoveredFactorySource(int slot,Pair& p){
            if(!p.factoryPublicRecovered)return true;
            if(!SaveIds(slot,Pair{})){
                FactoryState(slot,p,FactoryPhase::Suspended,"factory_source_clear_pending");
                return false;
            }
            p=Pair{};p.factoryLoaded=true;
            Log("OBS system=traffic.census event=duplicate_factory_source_cleared slot=%d",slot);
            return true;
        }
        void ClaimRecovered(int index,Pair pair,const FvoTrafficRef& v,ULONGLONG now,const char* source){
            pair.restorePending=true;pair.base=v.baseId;pair.at=now;Measure(pair,pair.base);
            g_pairs[index]=std::move(pair);
            auto& p=g_pairs[index];
            if(p.Staged()&&g_api->holdBirth)engineport::Forward<&FvoTrafficApi::holdBirth>(g_api,"holdBirth","census",p.vehicle,p.vehicle);
            SaveIds(index,p);
            Log("OBS system=traffic.census vehicle=%08X driver=%08X event=fleet_recovered slot=%d reason=%s",
                p.vehicle,p.driver,index,source);
        }
        // Saved-car log (2026-12-24, records only): every car in the saved list at load, then each change in what the
        // game and FVO say about it for five minutes. Answers whether a saved car loads late, is missing, or is never taken back.
        struct SavedSeen{unsigned vehicle=0,driver=0,base=0;int state=-1;};
        std::vector<SavedSeen> g_savedSeen;
        ULONGLONG g_savedSeenFrom=0,g_savedSeenAt=0;
        void SavedSeenTick(ULONGLONG now){
#ifndef FVO_RELEASE
            if(g_savedSeen.empty()||now-g_savedSeenFrom>300000||now<g_savedSeenAt)return;
            g_savedSeenAt=now+250;
            for(auto& c:g_savedSeen){
                FvoTrafficRef v{},d{};
                const bool hv=Info(c.vehicle,v),hd=c.driver&&Info(c.driver,d);
                const bool aboard=hv&&hd&&Aboard(c.driver,c.vehicle);
                const bool tracked=PopulationTracks(c.vehicle,c.driver);
                const bool deferred=std::any_of(g_deferredRegistry.begin(),g_deferredRegistry.end(),[&](const auto& r){return r.row.vehicle==c.vehicle;});
                const int state=int(hv)|(int(hv&&v.usable)<<1)|(int(hv&&v.has3D)<<2)|(int(hd)<<3)|(int(hd&&d.has3D)<<4)|(int(aboard)<<5)|(int(tracked)<<6)|(int(deferred)<<7);
                if(state==c.state)continue;
                c.state=state;
                Log("OBS system=traffic.saved vehicle=%08X driver=%08X event=state since_load_ms=%llu found=%d usable=%d model=%d driver_found=%d driver_model=%d aboard=%d tracked=%d waiting=%d base_saved=%08X base_now=%08X away_m=%.0f",
                    c.vehicle,c.driver,now-g_savedSeenFrom,int(hv),int(hv&&v.usable),int(hv&&v.has3D),int(hd),int(hd&&d.has3D),int(aboard),int(tracked),int(deferred),
                    c.base,hv?v.baseId:0u,hv?std::hypot(v.x-g_playerAt.x,v.y-g_playerAt.y):-1.0);
            }
#else
            (void)now;
#endif
        }
        std::wstring RowKey(int i){return g_pairs[i].storedKey.empty()?PairKey(i):g_pairs[i].storedKey;}
        // Each owed record holds one place, so only the shortfall is ever created. A record's row is moved to the key of its place
        // (or a retained key), so a later write for another pair never overwrites it.
        // FVO was here (2026-12-24, the user: a flag that FVO was active in this save, so it never creates there again): the spot
        // names the loaded save already had cars on (ini key `seeded`, or its saved pair rows in older saves) are never filled by
        // creation; only a route the save never had gets new cars. g_ownBases: car models of the saved pairs, which prove a
        // seated pair found without a record is one of FVO's.
        std::set<std::string> g_seeded;std::set<unsigned> g_ownBases;std::wstring g_seededWritten;
        void BarSpots(){
            for(int i=0;i<int(g_pairs.size());++i){
                const std::string name=i<int(g_names.size())?g_names[std::size_t(i)]:std::string();
                auto& p=g_pairs[std::size_t(i)];
                p.barred=!g_barred.empty()&&g_barred.count(name)!=0;
                if(p.vehicle&&!name.empty()){g_seeded.insert(name);g_heldBy[p.vehicle]=name;}
            }
            std::wstring text;for(const auto& n:g_seeded)text+=(text.empty()?L"":L",")+Wide(n);
            if(text!=g_seededWritten&&!text.empty()&&WriteRegistry(Wide(g_world).c_str(),L"seeded",text.c_str()))g_seededWritten=text;
        }
        void HoldOwed(){
            BarSpots();
            const int total=std::min(int(g_initialScene.size()),int(g_pairs.size()));
            for(auto& p:g_pairs)p.owed=false;
            std::vector<std::wstring> records,places;std::vector<bool> owed,free;
            for(const auto& r:g_deferredRegistry){records.push_back(r.key);owed.push_back(!r.row.surplus&&!r.released);}
            for(int i=0;i<total;++i){places.push_back(PairKey(i));free.push_back(!IsFactorySlot(i)&&RecoverySlot(g_pairs[i]));}
            const auto slot=savedowed::AssignPlaces(records,owed,places,free);
            std::set<std::wstring> used;
            for(int i=0;i<int(g_pairs.size());++i)if(g_pairs[i].vehicle)used.insert(RowKey(i));
            for(std::size_t r=0;r<g_deferredRegistry.size();++r){
                auto& d=g_deferredRegistry[r];d.slot=slot[r];
                if(d.slot>=0)g_pairs[d.slot].owed=true;
                auto wanted=d.slot>=0?places[std::size_t(d.slot)]:d.key;
                if(d.slot<0&&(used.count(wanted)||std::find(places.begin(),places.end(),wanted)!=places.end()))
                    wanted=L"pair_retained."+std::to_wstring(d.row.vehicle);
                if(wanted==d.key)continue;
                if(!WriteRegistry(Wide(g_world).c_str(),wanted.c_str(),retiringrecord::FormatPair(d.row).c_str()))continue;
                const bool shared=used.count(d.key)||std::any_of(g_deferredRegistry.begin(),g_deferredRegistry.end(),[&](const DeferredPair& o){return &o!=&d&&o.key==d.key;});
                if(!shared)WriteRegistry(Wide(g_world).c_str(),d.key.c_str(),nullptr);
                d.key=wanted;
            }
        }
        // Where each saved vehicle last was: the only thing that can later prove one gone.
        void SavedPlacesTick(ULONGLONG now){
            if(now<g_savedAtAt)return;g_savedAtAt=now+5000;
            savedowed::Places keep;
            const auto last=[&](unsigned id){const auto it=g_savedAt.find(id);if(it!=g_savedAt.end())keep[id]=it->second;};
            for(const auto& p:g_pairs)if(p.vehicle&&!p.adopted){
                FvoTrafficRef v{};if(Info(p.vehicle,v))keep[p.vehicle]={v.x,v.y};else last(p.vehicle);
            }
            for(const auto& r:g_deferredRegistry)last(r.row.vehicle);
            g_savedAt=std::move(keep);
            const auto text=savedowed::FormatPlaces(g_savedAt);
            if(text!=g_savedAtWritten&&WriteRegistry(Wide(g_world).c_str(),L"saved_at",text.empty()?nullptr:text.c_str()))g_savedAtWritten=text;
        }
        void RecoverRegistry(){
            g_deferredRegistry.clear();g_registryRecoveryCursor=0;g_registryRecoveryAt=0;g_linkedRecoveryAt=0;
            g_factoryArchived.clear();g_factoryPublicRecovery.clear();
            const auto now=GetTickCount64();
            // Read the entire historical registry: route-key churn used to orphan
            // old saved fleets. Adopt each valid physical pair at most once.
            std::vector<wchar_t> section(65536);
            GetPrivateProfileSectionW(Wide(g_world).c_str(),section.data(),DWORD(section.size()),Ini().c_str());
            constexpr wchar_t prefix[]=L"factory_v1_";
            std::map<unsigned,retiringrecord::PairRow> committedFactory,publicRows;
            std::set<unsigned> ambiguousFactory,ambiguousPublic;
            for(const wchar_t* item=section.data();*item;item+=wcslen(item)+1){
                const bool factory=!wcsncmp(item,prefix,std::size(prefix)-1)||!wcsncmp(item,kRuntimeStockKey,std::size(kRuntimeStockKey)-1);
                if(!factory&&wcsncmp(item,L"pair_",5)&&wcsncmp(item,L"spot",4))continue;
                const auto value=wcschr(item,L'=');
                if(!value)continue;
                const auto saved=retiringrecord::ParsePair(value+1);
                if(factory&&saved.vehicle&&saved.base)g_factoryArchived[saved.vehicle]=saved.base;
                if(!saved.vehicle||!saved.driver||!saved.base||saved.surplus)continue;
                if(factory){
                    if(saved.staged&&!committedFactory.emplace(saved.vehicle,saved).second)ambiguousFactory.insert(saved.vehicle);
                }else{
                    const auto [it,inserted]=publicRows.emplace(saved.vehicle,saved);
                    if(!inserted&&!SameFactoryPair(it->second,saved))ambiguousPublic.insert(saved.vehicle);
                }
            }
            for(const auto& [id,privateRow]:committedFactory){
                const auto publicRow=publicRows.find(id);
                if(!ambiguousFactory.count(id)&&!ambiguousPublic.count(id)&&publicRow!=publicRows.end()&&SameFactoryPair(privateRow,publicRow->second))
                    g_factoryPublicRecovery.emplace(id,publicRow->second);
            }
            g_savedSeen.clear();g_savedSeenFrom=GetTickCount64();g_savedSeenAt=0;
            for(const wchar_t* item=section.data();*item;item+=wcslen(item)+1){
                if(wcsncmp(item,L"pair_",5)&&wcsncmp(item,L"spot",4))continue;
                const auto value=wcschr(item,L'=');if(!value)continue;
                const auto saved=retiringrecord::ParsePair(value+1);
                if(saved.vehicle&&g_savedSeen.size()<256)g_savedSeen.push_back({saved.vehicle,saved.driver,saved.base,-1});
            }
            g_barred.clear();g_heldBy.clear();g_ownBases.clear();g_seededWritten.clear();
            for(const auto& c:g_savedSeen)if(c.base)g_ownBases.insert(c.base);
            {std::vector<wchar_t> names(65536);GetPrivateProfileStringW(Wide(g_world).c_str(),L"seeded",L"",names.data(),DWORD(names.size()),Ini().c_str());
                std::string one;for(const wchar_t* c=names.data();;++c){if(*c&&*c!=L','){one+=char(*c);continue;}if(!one.empty())g_barred.insert(one);one.clear();if(!*c)break;}}
            // A save from before this key: any saved car means FVO was here, on every route it now has spots for.
            if(g_barred.empty()&&!g_savedSeen.empty())for(const auto& n:g_names)if(!n.empty())g_barred.insert(n);
            g_seeded=g_barred;BarSpots();
            Log("OBS system=traffic.saved vehicle=00000000 event=fvo_was_here barred_spots=%zu saved_cars=%zu car_models=%zu",g_barred.size(),g_savedSeen.size(),g_ownBases.size());
            Log("OBS system=traffic.saved vehicle=00000000 event=list_read cars=%zu",g_savedSeen.size());
            {std::vector<wchar_t> at(65536);GetPrivateProfileStringW(Wide(g_world).c_str(),L"saved_at",L"",at.data(),DWORD(at.size()),Ini().c_str());
                g_savedAt=savedowed::ParsePlaces(at.data());g_savedAtWritten=at.data();g_savedAtAt=now+5000;}
            LoadRetiringSaved();
            const auto retiring=[&](const FvoTrafficRef& v){
                return std::any_of(g_retiringSaved.begin(),g_retiringSaved.end(),[&](const auto& entry){
                    return entry.vehicle==v.id&&retiringrecord::VehicleStillOurs(v.id!=0,v.isActor!=0,v.baseId,entry.vbase);
                });
            };
            std::set<unsigned> vehicles,drivers;
            for(int i=0;i<int(g_pairs.size());++i)if(IsFactorySlot(i)){
                auto& p=g_pairs[i];
                if(!p.factoryLoaded)LoadFactoryIds(i,p);
                if(p.factoryCommitted&&RecoveredFactoryOnRoad({p.vehicle,p.driver,p.base})){
                    Log("OBS system=traffic.census vehicle=%08X driver=%08X event=public_factory_owner_restored slot=%d",p.vehicle,p.driver,i);
                    p=Pair{};p.factoryLoaded=true;p.factoryPublicRecovered=true;
                    ClearRecoveredFactorySource(i,p);
                }else{
                    if(p.vehicle)vehicles.insert(p.vehicle);
                    if(p.driver)drivers.insert(p.driver);
                }
            }
            for(int i=0;i<int(g_pairs.size());++i){auto& p=g_pairs[i];
                if(IsFactorySlot(i))continue;
                if(!p.vehicle)LoadIds(i,p);
                if(p.vehicle&&RecoveredFactoryOnRoad({p.vehicle,p.driver,p.base}))p.factory=FactoryPhase::Road;
                else if(p.vehicle&&FactoryStock(p.vehicle))p={};
                FvoTrafficRef v{},d{};
                if(p.vehicle&&!Info(p.vehicle,v)){p={};p.st=St::Empty;}  // not built yet: the row loop below keeps it
                if(p.vehicle&&(v.isActor||!retiringrecord::RecoveryBaseMatches(p.base,v.baseId,kRev8)||vehicles.count(p.vehicle)||retiring(v)))p={};
                if(p.vehicle&&p.driver&&((Info(p.driver,d)&&!d.isActor)||drivers.count(p.driver)))p.driver=0;  // not ours any more: the car is
                if(p.vehicle){Measure(p,v.baseId);vehicles.insert(p.vehicle);if(p.driver)drivers.insert(p.driver);if(p.Staged()&&g_api->holdBirth)engineport::Forward<&FvoTrafficApi::holdBirth>(g_api,"holdBirth","generator",0u,p.vehicle);}
            }
            for(const wchar_t* row=section.data();*row;row+=wcslen(row)+1){
                if(wcsncmp(row,L"pair_",5)&&wcsncmp(row,L"spot",4))continue;
                const auto eq=wcschr(row,L'=');if(!eq)continue;
                const auto saved=retiringrecord::ParsePair(eq+1);
                const bool publicFactory=RecoveredFactoryOnRoad(saved);
                if(!saved.vehicle||(!publicFactory&&FactoryStock(saved.vehicle))||vehicles.count(saved.vehicle)||(saved.driver&&drivers.count(saved.driver)))continue;
                Pair p;
                p.vehicle=saved.vehicle;p.driver=saved.driver;p.base=saved.base;MovePlace(-1,p,saved.staged?spawnflow::PlaceEvent::RestoredStaged:spawnflow::PlaceEvent::RestoredFree);
                if(publicFactory)p.factory=FactoryPhase::Road;
                FvoTrafficRef v{},d{};
                const bool haveVehicle=Info(p.vehicle,v);
                const bool haveDriver=p.driver&&Info(p.driver,d);
                if(haveVehicle&&(!v.usable||v.isActor||!retiringrecord::RecoveryBaseMatches(p.base,v.baseId,kRev8)||retiring(v)))continue;
                const bool linked=haveDriver&&d.usable&&d.isActor&&!d.dead&&Aboard(p.driver,p.vehicle);
                if(!haveVehicle){
                    // Not built yet: wait for it (RecoverDeferredRegistry decides).
                    const bool listed=std::any_of(g_deferredRegistry.begin(),g_deferredRegistry.end(),[&](const DeferredPair& o){return o.row.vehicle==saved.vehicle;});
                    if(!listed&&g_deferredRegistry.size()<1024){g_deferredRegistry.push_back({std::wstring(row,eq),saved});
                        Log("OBS system=traffic.saved vehicle=%08X driver=%08X event=owed found=0 driver_found=%d place_known=%d",saved.vehicle,saved.driver,int(haveDriver),int(g_savedAt.count(saved.vehicle)));}
                    continue;
                }
                // The car comes back now. An unlinked actor may belong to the world; one not built yet is waited for on the car.
                if(!linked&&haveDriver){
                    if(!p.base)continue;
                    p.driver=0;
                }
                auto target=saved.surplus?g_pairs.end():
                    std::find_if(g_pairs.begin(),g_pairs.end(),[&](const Pair& q){
                        return !IsFactorySlot(int(&q-g_pairs.data()))&&RecoverySlot(q);});
                if(target==g_pairs.end()){
                    if(g_pairs.size()>=1024)break; // bound legacy-cache recovery, not physical admission
                    p.storedKey.assign(row,eq);p.retired=true;
                    const auto name=p.storedKey.starts_with(L"pair_")?p.storedKey.substr(5):L"retained."+std::to_wstring(p.vehicle);
                    g_pairs.push_back({});g_spots.push_back({v.x,v.y,v.z,0});g_reuse.push_back(0);
                    g_names.emplace_back(name.begin(),name.end());target=std::prev(g_pairs.end());
                }
                p.st=St::Created;p.at=now;
                vehicles.insert(p.vehicle);if(p.driver)drivers.insert(p.driver);
                ClaimRecovered(int(target-g_pairs.begin()),std::move(p),v,now,"saved_registry");
            }
        }

        void RecoverDeferredRegistry(ULONGLONG now){
            if(g_deferredRegistry.empty()||now<g_registryRecoveryAt)return;
            g_registryRecoveryAt=now+kRegistryRecoveryIntervalMs;
            const auto budget=std::min(kRegistryRecoveryBatch,g_deferredRegistry.size());
            for(std::size_t examined=0;examined<budget&&!g_deferredRegistry.empty();++examined){
                const auto index=g_registryRecoveryCursor%g_deferredRegistry.size();
                const auto candidate=g_deferredRegistry[index];
                const auto& row=candidate.row;
                const auto forget=[&]{g_deferredRegistry.erase(g_deferredRegistry.begin()+index);};
                if(PopulationTracks(row.vehicle,row.driver)||Retiring(row.vehicle)||Retiring(row.driver)||
                    (g_api->playerTook&&g_api->playerTook(row.vehicle))||
                    std::any_of(g_spares.begin(),g_spares.end(),[&](const Spare& s){return s.vehicle==row.vehicle||(row.driver&&s.driver==row.driver);})||
                    std::any_of(g_retiringSaved.begin(),g_retiringSaved.end(),[&](const auto& r){return r.vehicle==row.vehicle;})){
                    forget();continue;
                }
                FvoTrafficRef v{},d{};
                savedowed::Facts facts;
                facts.vehicle=Info(row.vehicle,v);
                facts.driver=row.driver&&Info(row.driver,d);
                auto& record=g_deferredRegistry[index];
                {const auto dt=record.checkedAt?now-record.checkedAt:0;record.checkedAt=now;
                    double away=std::numeric_limits<double>::infinity();
                    if(facts.vehicle)away=std::hypot(v.x-g_playerAt.x,v.y-g_playerAt.y);
                    else if(const auto at=g_savedAt.find(row.vehicle);at!=g_savedAt.end())away=std::hypot(at->second.first-g_playerAt.x,at->second.second-g_playerAt.y);
                    const bool play=g_api->presentation&&engineport::Forward<&FvoTrafficApi::presentation>(g_api,"presentation","generator",0u)==1&&(!g_playClock||PlayTime());
                    facts.proven=savedowed::NearProof(play,away,dt,record.nearMs);}
                facts.vehicleUsable=v.usable!=0;facts.vehicleActor=v.isActor!=0;
                facts.baseOk=facts.vehicle&&retiringrecord::RecoveryBaseMatches(row.base,v.baseId,kRev8);
                facts.busy=facts.vehicle&&g_api->usesVehicle&&g_api->usesVehicle(row.vehicle);
                facts.driverUsable=d.usable!=0;facts.driverActor=d.isActor!=0;facts.driverDead=d.dead!=0;
                facts.aboard=facts.vehicle&&facts.driver&&Aboard(row.driver,row.vehicle);
                facts.surplus=row.surplus&&row.base;
                const auto find=savedowed::Decide(facts);
                if(find==savedowed::Find::Wait){++g_registryRecoveryCursor;continue;}
                if(find==savedowed::Find::Forget){
                    Log("OBS system=traffic.saved vehicle=%08X driver=%08X event=record_dropped found=%d usable=%d base_ok=%d driver_dead=%d stood_where_saved=%d",
                        row.vehicle,row.driver,int(facts.vehicle),int(facts.vehicleUsable),int(facts.baseOk),int(facts.driverDead),int(facts.proven));
                    bool keyInUse=false;
                    for(int i=0;i<int(g_pairs.size());++i)if(g_pairs[i].vehicle&&RowKey(i)==candidate.key)keyInUse=true;
                    if(!keyInUse)WriteRegistry(Wide(g_world).c_str(),candidate.key.c_str(),nullptr);
                    forget();continue;
                }
                Pair pair;pair.vehicle=row.vehicle;pair.driver=find==savedowed::Find::Take?row.driver:0;
                MovePlace(-1,pair,row.staged?spawnflow::PlaceEvent::RestoredStaged:spawnflow::PlaceEvent::RestoredFree);
                if(RecoveredFactoryOnRoad(row))pair.factory=FactoryPhase::Road;
                const int total=std::min(int(g_initialScene.size()),int(g_pairs.size()));
                const auto open=[&](int i){return i>=0&&i<total&&!IsFactorySlot(i)&&RecoverySlot(g_pairs[i]);};
                int target=-1;
                if(!row.surplus){
                    if(open(candidate.slot))target=candidate.slot;
                    for(int i=0;target<0&&i<total;++i)if(open(i)&&!g_pairs[i].owed)target=i;
                }
                if(target<0){
                    // More saved than wanted (or an already surplus row): FVO's own by its record; Retirement removes it unseen.
                    if(!total||g_pairs.size()>=1024){++g_registryRecoveryCursor;continue;}
                    target=int(g_pairs.size());pair.retired=true;pair.storedKey=candidate.key;
                    const auto name=candidate.key.starts_with(L"pair_")?candidate.key.substr(5):L"retained."+std::to_wstring(row.vehicle);
                    g_pairs.push_back({});g_spots.push_back({v.x,v.y,v.z,0});g_reuse.push_back(0);g_names.emplace_back(name.begin(),name.end());
                }else if(candidate.key!=PairKey(target)){
                    bool keyInUse=false;
                    for(int i=0;i<int(g_pairs.size());++i)if(g_pairs[i].vehicle&&RowKey(i)==candidate.key)keyInUse=true;
                    if(!keyInUse)WriteRegistry(Wide(g_world).c_str(),candidate.key.c_str(),nullptr);
                }
                pair.st=St::Created;
                Log("OBS system=traffic.saved vehicle=%08X driver=%08X event=taken_back slot=%d surplus=%d with_driver=%d aboard=%d released=%d",
                    row.vehicle,row.driver,target,int(pair.retired),int(pair.driver!=0),int(facts.aboard),int(candidate.released));
                ClaimRecovered(target,std::move(pair),v,now,"late_saved_registry");
                forget();
            }
            HoldOwed();
        }

        // Census: a linked actor alone is not evidence that a pair belongs to FVO. The same
        // save's journey must identify the vehicle and world before a missing entry is adopted.
        void RecoverJourneyPairs(ULONGLONG now){
            if(!g_savedFleetJourney||!g_api->linkedPairs)return;
            const auto end=g_pairs.begin()+std::min(g_pairs.size(),g_initialScene.size());
            const auto free=[&](const Pair& p){return !p.owed&&RecoverySlot(p)&&now>=p.at;};
            // A car that is really there outranks a place held for one that has not turned up.
            const auto room=[&](const Pair& p){return RecoverySlot(p)&&now>=p.at;};
            if(std::none_of(g_pairs.begin(),end,room))return;
            LoadSpares();LoadRetiringSaved();
            std::set<unsigned> claimed;
            for(const auto& p:g_pairs){if(p.vehicle)claimed.insert(p.vehicle);if(p.driver)claimed.insert(p.driver);}
            for(const auto& spare:g_spares){claimed.insert(spare.vehicle);claimed.insert(spare.driver);}
            for(const auto& retiring:g_retiringSaved){claimed.insert(retiring.vehicle);claimed.insert(retiring.driver);}
            unsigned drivers[kMaxSpots]{},vehicles[kMaxSpots]{};
            const int found=engineport::Forward<&FvoTrafficApi::linkedPairs>(g_api,"linkedPairs","generator",0u,drivers,vehicles,kMaxSpots);
            int recovered=0,unmatched=0,deferred=0;
            for(int i=0;i<std::min(found,kMaxSpots);++i){
                const unsigned vehicle=vehicles[i],driver=drivers[i];
                if(!vehicle||!driver||vehicle==driver||claimed.count(vehicle)||claimed.count(driver)||Retiring(vehicle)||Retiring(driver))continue;
                FvoTrafficRef v{},d{};
                if(!Info(vehicle,v)||!v.usable||v.isActor||!Info(driver,d)||!d.usable||!d.isActor||d.dead||!Aboard(driver,vehicle))continue;
                if(!g_savedFleetJourney(vehicle,v.baseId,g_world.c_str())&&!g_ownBases.count(v.baseId)){++unmatched;
                    if(g_rosterRecoveryPending)Log("OBS system=traffic.saved vehicle=%08X driver=%08X event=seated_unmatched base=%08X model=%d away_m=%.0f",vehicle,driver,v.baseId,int(v.has3D),std::hypot(v.x-g_playerAt.x,v.y-g_playerAt.y));
                    continue;}
                auto slot=std::find_if(g_pairs.begin(),end,free);
                if(slot==end)slot=std::find_if(g_pairs.begin(),end,room);
                if(slot==end){++deferred;continue;}
                const int index=int(slot-g_pairs.begin());
                Pair pair;pair.vehicle=vehicle;pair.driver=driver;
                ClaimRecovered(index,std::move(pair),v,now,g_ownBases.count(v.baseId)?"seated_in_a_saved_car_model":"same_save_journey_and_live_link");
                claimed.insert(vehicle);claimed.insert(driver);++recovered;
            }
            if(recovered||g_rosterRecoveryPending)Log("OBS system=traffic.census vehicle=00000000 event=fleet_recovery recovered=%d unverified_left_alone=%d deferred_no_slot=%d",recovered,unmatched,deferred);
        }
        void RecoverSavedFleet(ULONGLONG now,int presentation){
            SavedSeenTick(now);
            if(!presentation||g_initialClockPending)return;
            LoadSpares();LoadRetiringSaved();
            HoldOwed();
            RecoverDeferredRegistry(now);
            const bool covered=spawnrule::Open(presentation,g_rushFill&&(presentation!=2||XPanelCovered()));
            if(g_initialScene.empty()||(!covered&&presentation!=1)||(!g_rosterRecoveryPending&&now<g_linkedRecoveryAt))return;
            RecoverJourneyPairs(now);
            g_rosterRecoveryPending=false;g_linkedRecoveryAt=now+kLinkedRecoveryIntervalMs;
        }
	}

	void Attach(const FvoTrafficApi* api, FvoLog_t log) { g_api = api; g_logFn = log; engineport::observer.store(&BoundaryTrace); }

	void SetSpots(const char* world, const FvoPoolSpot* spots, int count, const int* parking, const char* const* names, FvoPoolTrip trip)
	{
		std::lock_guard lk(g_lock);
		g_wantWorld = world ? world : "";
        const int n=spots?std::clamp(count,0,kMaxSpots):0;
        std::vector<FvoPoolSpot> next;if(n)next.assign(spots,spots+n);
        std::vector<int> reused(std::size_t(n),0);if(parking&&n)std::copy(parking,parking+n,reused.begin());
        std::vector<std::string> labels;for(int k=0;k<n;++k)labels.push_back(names&&names[k]?names[k]:"");
        bool changed=g_wantSpots.size()!=next.size()||g_wantNames!=labels||g_wantReuse!=reused;
        for(std::size_t k=0;!changed&&k<next.size();++k)changed=g_wantSpots[k].x!=next[k].x||g_wantSpots[k].y!=next[k].y||g_wantSpots[k].z!=next[k].z||g_wantSpots[k].heading!=next[k].heading;
        if(changed)++g_revision;
        g_wantSpots=std::move(next);g_wantReuse=std::move(reused);g_wantNames=std::move(labels);
		g_trip = trip;
	}

    void SetStorage(const wchar_t* registry){std::lock_guard lock(g_lock);g_profileIni=registry?registry:L"";}
    void SetFactoryStockQuery(FvoFactoryStockQueryV1 query){g_factoryStockQuery=query;}
    void SetStockDispatch(FvoStockTransferFnV1 transfer,StockRoute route){g_stockTransfer=transfer;g_stockRoute=route;}
    void SetFactoryBirth(FvoFactorySiteFnV1 site,FvoFactoryBirthFnV1 birth,FvoFactoryStockBindFnV1 bind,
                         FvoFactoryStockObserveFnV1 observe){
        g_factorySite=site;g_factoryBirth=birth;g_factoryBind=bind;g_factoryObserve=observe;
    }
    void SetFactoryAnchors(std::vector<FvoPoolSpot> anchors){g_factoryAnchors=std::move(anchors);}
    void SetFactoryBay(const FactoryBay* bay,FactoryTrip trip,FvoSpotMotionProofQueryV1 proof,FvoTrafficFactoryLeaseFnV1 lease){
        std::lock_guard lock(g_lock);
        if(trip)g_factoryTrip=trip;
        if(proof)g_factoryProof=proof;
        if(lease)g_factoryLease=lease;
        const auto finite=[](const FvoPoolSpot& pose){
            return std::isfinite(pose.x)&&std::isfinite(pose.y)&&std::isfinite(pose.z)&&std::isfinite(pose.heading);
        };
        const bool valid=bay&&trip&&proof&&lease&&bay->vehicle&&!bay->key.empty()&&bay->key.size()<=80&&
            std::all_of(bay->key.begin(),bay->key.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='-'||c=='.';})&&
            finite(bay->at)&&finite(bay->arrival);
        if(!valid){
            if(g_wantFactory){g_wantFactory.reset();++g_revision;}
            return;
        }
        const auto same=[](const FvoPoolSpot& a,const FvoPoolSpot& b){
            return a.x==b.x&&a.y==b.y&&a.z==b.z&&a.heading==b.heading;
        };
        if(g_wantFactory&&g_wantFactory->key==bay->key&&g_wantFactory->vehicle==bay->vehicle&&
           same(g_wantFactory->at,bay->at)&&same(g_wantFactory->arrival,bay->arrival))return;
        g_wantFactory=*bay;++g_revision;
    }
    void SetModelRules(const std::vector<std::vector<unsigned>>& skip){g_slotSkip=skip;g_fitRejected.clear();g_modelUnavailable.clear();}
    void SetModelGate(ModelGate gate){g_modelGate=gate;}
    void SetSiteGate(SiteGate gate,RoadSpacingGate spacing){g_siteGate=gate;g_roadSpacing=spacing;}
    void SetFlowPose(FlowPose pose){g_flowPose=pose;}
    void SetCensusPublisher(FvoTrafficCensusPublishV1 publish,FvoTrafficCensusForgetV1 forget){g_censusPublish=publish;g_censusForget=forget;}
    void SetBirthListener(FvoTrafficBirthFnV1 listener){g_birthListener=listener;}
    void SetHandoffListeners(handoff::ReadFacts facts,handoff::Release release,handoff::RetireShow retire,handoff::ReadHold readHold){
        g_readHold=readHold;g_handoffFacts=release?facts:nullptr;g_handoffRelease=g_handoffFacts?release:nullptr;g_retireShowV2=retire;
    }
    // Required with the fleet exports (every core that has those has these): without them Tick creates no traffic.
    void SetAdoptionSite(AdoptionSite site){g_adoptionSite=site;}
    void SetAdoptionSources(FvoAdoptionFactsFnV1 facts,FvoAdoptionClaimFnV1 claim){
        g_adoptionFacts=facts;g_adoptionClaim=claim;
    }
    void SetRoadClearance(int (*read)(FvoTrafficVehicle*,int), FvoRoadCheckFnV1 check, FvoTrafficBirthFnV2 birth){
        const bool available=read&&check&&birth&&g_birthListener;
        g_roadVehicles=available?read:nullptr;g_roadCheck=available?check:nullptr;g_roadBirth=available?birth:nullptr;
    }
    int DecideParkedRetirement(unsigned vehicle,const char* reason,bool protectedIdentity){
        if(!g_api)return 0;
        Pos player;std::string world;FvoTrafficRef v{};
        if(!PlayerNow(player,world)||!Info(vehicle,v)||!v.usable||v.isActor)return 0;
        const bool activeWorld=world==g_world;
        const bool preparingCensus=!activeWorld&&g_api->trafficOn&&g_api->trafficOn();
        const bool pendingSaved=activeWorld&&std::any_of(g_deferredRegistry.begin(),g_deferredRegistry.end(),[&](const DeferredPair& p){
            return p.row.vehicle==vehicle&&(!p.row.base||p.row.base==v.baseId);
        });
        const bool savedJourney=g_savedFleetJourney&&g_savedFleetJourney(vehicle,v.baseId,world.c_str());
        const bool pendingBirth=activeWorld&&std::any_of(g_pairs.begin(),g_pairs.end(),[&](const Pair& p){
            return p.vehiclePending&&p.reserved&&p.base==v.baseId&&
                std::hypot(v.x-p.birth.x,v.y-p.birth.y)<=2.0&&std::abs(v.z-p.birth.z)<=8.0;
        });
        const bool claimed=protectedIdentity||FactoryStock(vehicle)||preparingCensus||pendingSaved||savedJourney||pendingBirth||
            (activeWorld&&(PopulationTracks(vehicle,0)||Retiring(vehicle)||
                std::any_of(g_spares.begin(),g_spares.end(),[=](const Spare& s){return s.vehicle==vehicle;})));
        const auto now=GetTickCount64();
        const auto previous=g_parkedGrants.find(vehicle);
        if(previous!=g_parkedGrants.end()&&previous->second.base==v.baseId&&now<previous->second.expires)return 0;
        Pair candidate;candidate.vehicle=vehicle;
        g_playerAt=player;
        const auto order=DecideRetirement(candidate,0,reason,claimed);
        if(!order.decision.now)return 0;
        if(g_parkedGrants.size()>=256){
            std::erase_if(g_parkedGrants,[&](const auto& entry){return entry.second.expires<=now;});
            if(g_parkedGrants.size()>=256)return 0;
        }
        g_parkedGrants[vehicle]={v.baseId,now+kParkedRetryMs};
        Log("OBS system=traffic.retirement vehicle=%08X event=grant speaker=arbiter effect=hide_only reason=%s rule=%s",vehicle,reason,order.rule);
        return 1;
    }
    void ReportDriverRetirement(unsigned vehicle,unsigned driver){
        if(!driver||g_world.empty())return;
        if(PopulationTracks(vehicle,driver)){
            Log("OBS system=traffic.retirement vehicle=%08X driver=%08X event=watch_report listener=health reason=registered_pair",vehicle,driver);
            return; // Health already reads the watch's PairHealth observation for registered traffic.
        }
        FvoTrafficRef ref{};
        if(vehicle&&(!Info(vehicle,ref)||!ref.usable))return; // the unknown half could still be in sight
        if(vehicle&&g_adoptionFacts){
            FvoAdoptionOwner owner=FvoAdoptionOwner::OtherProtected;
            if(!g_adoptionFacts(vehicle,ref.baseId,&owner)||!trafficadoption::MayRetireChassis(owner))vehicle=0;
        }
        RetireRequest(vehicle,driver,"driver_watch_orphan");
    }
    void SetIdAdapter(unsigned (*adapter)(unsigned)){g_idAdapter=adapter;}
    void SetInitialSpotKeys(const std::vector<std::string>& keys){g_spotKeys=keys;}
    int OutOfTraffic(unsigned* out,int max){int n=0;for(const auto& p:g_pairs)if(n<max&&p.vehicle&&!p.retired&&p.verdict==spawnflow::Verdict::Broken&&p.life!=spawnflow::Life::World)out[n++]=p.vehicle;return n;}
    void SetHealthSources(int (*sample)(unsigned,FvoPairHealthSampleV1*),void (*spot)(unsigned)){g_healthSample=sample;g_spotRequest=spot;}  // CH-1/CH-4, optional
    void SetPlayClock(unsigned (*fn)()){g_playClock=fn;Log("OBS system=traffic.window vehicle=00000000 event=play_clock_source available=%d reason=%s",int(fn!=nullptr),fn?"core_FVO_PlayClockV1":"older_core_presentation");}
    void SetBirthRefusal(FvoBirthRefusalFnV1 refusal){g_birthRefusal=refusal;}
    void SetBirthHidden(int (*fn)(unsigned base, double x, double y, double z)){g_birthHidden=fn;}
    void SetBirthInSpotCell(bool yes){g_birthInSpotCell=yes;}
    bool HeldForPlacement(unsigned vehicle){return vehicle&&g_readHold&&g_readHold(vehicle)==1;}
    void SetPhysicalFleet(FvoFleetRailAssignV1Fn assign,FvoFleetRailReleaseV1Fn release,
                          FvoFleetRailStateV1Fn state,FleetPath path){
        const bool ready=assign&&release&&state&&path;
        g_fleetAssign=ready?assign:nullptr;
        g_fleetRelease=ready?release:nullptr;
        g_fleetState=ready?state:nullptr;
        g_fleetPath=ready?path:nullptr;
    }
    bool PhysicalFleetActive(){return g_fleetAssign!=nullptr;}
    void SetLodWindow(double (*read)(unsigned*)){g_lodWindow=read;}
    void SetDriverSeen(int (*fn)(unsigned)){g_driverSeen=fn;Log("OBS system=traffic.simple step=retire event=rule driver_seen_export=%d reason=%s",int(fn!=nullptr),fn?"engine_visibility_mask":"older_core_rays_only");}
    void SetRelocation(FvoRelocationStatusFn fn){g_relocation=fn;}
    void SetSpotTest(int (*fn)(unsigned)){g_spotTest=fn;}  // logged on the first Health judgement (the log is not attached yet here)
    bool HealthModel(unsigned model,FvoTrafficHealthModelV1& out){
        std::lock_guard lock(g_healthPubLock);const auto it=g_healthPub.find(model);if(it==g_healthPub.end())return false;const auto& r=it->second;
        out.known=1;out.rejected=r.rejected?1:0;out.allowed=r.allowed?1:0;out.stage=r.why;
        const int s=r.why>=0?r.why:int(spawnhealth::Stage::Seat);out.pass=float(r.stage[s].pass);out.fail=float(r.stage[s].fail);out.spots=int(r.stage[s].with.size());
        std::snprintf(out.stageName,sizeof out.stageName,"%s",spawnhealth::Name(spawnhealth::Stage(s)));return true;}
    void HealthAllow(unsigned model,bool allow){std::lock_guard lock(g_healthPubLock);g_healthAllowQueue.push_back({model,allow});}
    bool HealthReason(unsigned model,char* out,int n){
        if(!out||n<=0)return false;out[0]=0;std::lock_guard lock(g_healthPubLock);const auto it=g_healthWhy.find(model);if(it==g_healthWhy.end())return false;
        std::snprintf(out,std::size_t(n),"%s",it->second.c_str());return true;}
    // Spot keys are spawnhealth::SpotKey: <route>/<lane>/<ix>_<iy> (route cleaned, cells 10 m).
    bool HealthSpot(const char* route,int index,FvoTrafficHealthSpotV1& out){
        if(!route||index<0)return false;const std::string prefix=spawnhealth::Clean(route)+"/";
        std::lock_guard lock(g_healthPubLock);int k=0;
        for(const auto& [key,r]:g_healthSpotPub){if(key.compare(0,prefix.size(),prefix)!=0)continue;if(k++!=index)continue;
            int lane=0;long ix=0,iy=0;if(std::sscanf(key.c_str()+prefix.size(),"%d/%ld_%ld",&lane,&ix,&iy)!=3)return false;
            out.lane=lane;out.x=(double(ix)+.5)*10;out.y=(double(iy)+.5)*10;out.stage=r.why;const int s=r.why>=0?r.why:0;
            out.pass=float(r.stage[s].pass);out.fail=float(r.stage[s].fail);out.models=int(r.stage[s].with.size());
            std::snprintf(out.stageName,sizeof out.stageName,"%s",spawnhealth::Name(spawnhealth::Stage(s)));return true;}
        return false;}
    void SetInitialScene(const FvoPoolSpot* spots,int count){
        g_slotPose.clear();g_slotPoseOk.clear();g_initialScene.clear();if(spots&&count>0)g_initialScene.assign(spots,spots+std::min(count,kMaxSpots));g_initialRejected.clear();
        g_initialAlternatives.clear();g_initialAttempt.clear();g_initialFails.clear();g_initialCursor=0;g_modelUnavailable.clear();g_fitRejected.clear();g_clearanceWaiting.clear();
    }
    void SetInitialAlternatives(int slot,const FvoPoolSpot* spots,int count){if(slot>=0&&slot<int(g_initialScene.size())&&spots&&count>0)g_initialAlternatives[slot].assign(spots,spots+std::min(count,16));}
    void WaitForInitialClock(bool pending){g_initialClockPending=pending;}
    bool InitialVehicle(int spot){return spot>=0&&spot<int(g_pairs.size())&&(g_pairs[spot].Staged()||g_pairs[spot].adopted);}
    bool AdoptedVehicle(unsigned vehicle){
        return std::any_of(g_pairs.begin(),g_pairs.end(),[vehicle](const Pair& p){return p.vehicle==vehicle&&p.adopted;});
    }
    // Under cover, finish previously recorded retirements and give Health its usual covered check.
    // A pair missing from the roster is not a retirement decision.
    void CoverPass(const Snap& snap,ULONGLONG now){
        (void)now;g_coverPassDone=true;
        if(!g_api->holdBirth||!g_api->moveTo||!g_api->show)return;
        std::set<unsigned> mine;for(const auto& p:g_pairs){if(p.vehicle)mine.insert(p.vehicle);if(p.driver)mine.insert(p.driver);}
        // A shelved pair is already owned by cleanup. Do not submit a second hide for the same asynchronous retirement.
        for(const auto& sp:g_spares){mine.insert(sp.vehicle);mine.insert(sp.driver);}
        int hiddenLeft=0;
        const int total=std::min(int(g_initialScene.size()),int(g_pairs.size()));
        // Old spares are old traffic too: hidden already, now deleted (the user, 2026-11-06). A stored id passed LoadSpares' base check.
        {LoadSpares();const auto old=g_spares;for(const auto& sp:old){Log("OBS system=traffic.spawn vehicle=%08X event=old_spare_deleted driver=%08X base=%08X",sp.vehicle,sp.driver,sp.base);RetireRequest(sp.vehicle,sp.driver,"old_spare");++hiddenLeft;}}
        // SW-2 Retirement: pairs the last session was still retiring (SW-1 Census record) are finished here, under cover, before Arrival.
        // Ids are reused across saves: only an id that still names the stored base is touched (a driver: an actor with the stored base).
        {LoadRetiringSaved();const auto saved=g_retiringSaved;int asked=0,dropped=0;
         for(const auto& e:saved){FvoTrafficRef v{},d{};
            const bool vOk=e.vehicle&&retiringrecord::VehicleStillOurs(Info(e.vehicle,v),v.isActor!=0,v.baseId,e.vbase);
            const bool dOk=e.driver&&retiringrecord::DriverStillOurs(Info(e.driver,d),d.isActor!=0,d.baseId,e.dbase);
            if(e.vehicle&&!vOk){Log("OBS system=traffic.census vehicle=%08X event=retiring_dropped reason=id_reused_or_gone base_was=%08X base_now=%08X",e.vehicle,e.vbase,v.baseId);CensusRetiringClear(e.vehicle,"id_reused_or_gone");++dropped;}
            if(e.driver&&!dOk){Log("OBS system=traffic.census vehicle=%08X event=retiring_dropped reason=driver_id_reused_or_gone base_was=%08X base_now=%08X",e.driver,e.dbase,d.baseId);CensusRetiringClear(e.driver,"driver_id_reused_or_gone");++dropped;}
            if(mine.count(e.vehicle)||mine.count(e.driver))continue;  // a slot or a spare owns it now
            if(vOk||dOk){RetireRequest(vOk?e.vehicle:0,dOk?e.driver:0,"retiring_from_last_session");++asked;++hiddenLeft;}
         }
         if(asked||dropped)Log("OBS system=traffic.retirement vehicle=00000000 event=last_session_retiring asked=%d dropped=%d",asked,dropped);}
        // Bad pairs (2026-10-30, the user: replaced behind the loading screen, never seen): hidden and kept as spares; the arrival
        // fills their positions under this same cover, and the handoff keeps a new vehicle frozen until its driver really sits.
        int replaced=0;
        for(int i=0;i<total;++i){auto& p=g_pairs[std::size_t(i)];
            if(p.driverPending||(p.vehicle&&g_fleetState&&g_fleetState(p.vehicle)>=2))continue;
            if(HealthJudge(i,p,snap,now,true))continue;
            if(RetireTick(i,p,now))++replaced;
        }
        if(replaced)Log("Traffic cover pass: %d bad pair(s) replaced",replaced);
        if(hiddenLeft)Log("Traffic cover pass: %d recorded retirement(s) handled",hiddenLeft);
    }
    // Handoff is the sole release arbiter. Step supplies eligible Census rows after Health.
    void ServiceHandovers(const Snap& snap,ULONGLONG now){
        const auto release=[](unsigned vehicle,bool player){
            if(g_handoffRelease)return g_handoffRelease(vehicle,player)!=0;
            return g_api->releaseBirth&&engineport::Forward<&FvoTrafficApi::releaseBirth>(g_api,"releaseBirth","generator",0u,vehicle);
        };
        // KO-2a Handoff: ask again for each taken frozen vehicle until the birth-hold service grants it.
        for(auto it=g_takenRelease.begin();it!=g_takenRelease.end();){
            if(g_api->playerTook&&!g_api->playerTook(*it)){it=g_takenRelease.erase(it);continue;}
            if(release(*it,true)){
                Log("OBS system=traffic.handoff vehicle=%08X event=released reason=taken_by_the_player",*it);it=g_takenRelease.erase(it);}
            else ++it;}
        // C5 (2026-12-19): a pair another owner claimed (Life World: foreign job, dead driver) while its birth hold still stands.
        // The hold is released to that owner (its pilot moves it from where it is; simple traffic: every car is born at its own spot).
        // The player's takeovers are KO-2a's (above).
        for(int i=0;i<int(g_pairs.size());++i){
            auto& p=g_pairs[std::size_t(i)];
            if(p.life!=spawnflow::Life::World||!p.vehicle||p.retired||p.fallRetirementPending||PlayerTook(p)||!HeldForPlacement(p.vehicle))continue;
            if(release(p.vehicle,false)){
                MovePlace(i,p,spawnflow::PlaceEvent::Released);p.fault=nullptr;SaveIds(i,p);
                Log("OBS system=traffic.handoff vehicle=%08X event=released slot=%d reason=claimed_by_world_owner why=%s",p.vehicle,i,p.lifeWhy?p.lifeWhy:"");
            }else if(!p.worldReleaseLogged){p.worldReleaseLogged=true;
                Log("OBS system=traffic.handoff vehicle=%08X event=wait slot=%d reason=claimed_by_world_owner_release_not_ready",p.vehicle,i);}
        }
        // Rail-first: a new car is held only until the rail has its path. No driver is needed to let it go.
        for(int i=0;i<int(g_pairs.size());++i){
            auto& p=g_pairs[std::size_t(i)];
            if(!p.Staged()||!p.vehicle||p.retired||!p.railAt||p.fallRetirementPending||p.verdict==spawnflow::Verdict::Broken||
                p.life==spawnflow::Life::World||PlayerTook(p))continue;
            p.releaseAttempted=true;
            if(!release(p.vehicle,false)){
                if(now-p.handoffLogAt>=5000){p.handoffLogAt=now;
                    Log("OBS system=traffic.handoff vehicle=%08X event=wait slot=%d reason=core_release_not_ready occupant=%08X",p.vehicle,i,p.driver);}
                continue;
            }
            MovePlace(i,p,spawnflow::PlaceEvent::Released);p.fault=nullptr;SaveIds(i,p);
            FvoTrafficRef v{};
            if(p.bornAt&&!p.releaseJudged&&Info(p.vehicle,v)){p.releaseJudged=true;p.relX=v.x;p.relY=v.y;Evidence(i,p,spawnhealth::Stage::Release,true,"released");}
            Log("OBS system=traffic.handoff vehicle=%08X event=released slot=%d reason=rail_has_path ms=%llu occupant=%08X",p.vehicle,i,p.bornAt?now-p.bornAt:0ull,p.driver);
        }
        constexpr unsigned kReadyLimit=8;
        unsigned serviced=0;
        for(std::size_t scanned=0;scanned<g_pairs.size()&&serviced<kReadyLimit;++scanned){
            const int i=int(g_handoffCursor++%g_pairs.size());
            auto& p=g_pairs[i];
            if(!p.handoffEligible||!p.handoffPending||p.life==spawnflow::Life::World||p.fallRetirementPending||p.verdict==spawnflow::Verdict::Broken||
                PlayerTook(p))continue;
            if(!HasBody(p.vehicle,snap))continue;
            ++serviced;
            // Confirmed handoff: the pilot has it once its package, body binding and a fresh physics step are seen.
            FvoTrafficRef hv{},driver{};
            const bool handoffReady=Info(p.vehicle,hv)&&hv.has3D&&Aboard(p.driver,p.vehicle)&&
                ((Info(p.driver,driver)&&driver.usable&&!driver.dead&&
                  trafficpair::FarReleasable(true,true,driver.has3D!=0,std::hypot(hv.x-g_playerAt.x,hv.y-g_playerAt.y)))||
                 trafficpair::Sitting(engineport::Forward<&FvoTrafficApi::sitState>(g_api,"sitState","generator",0u,p.driver)));
            handoff::Facts facts{};
            if(handoffReady)g_handoffFacts(p.vehicle,p.driver,&facts);
            const auto previous=p.handoff.phase;
            const auto phase=p.handoff.Observe(handoffReady,facts.package,facts.bound,p.Staged(),facts.sampled,facts.recentStep!=0&&!p.fault,facts.step);
            if(previous!=phase)Log("OBS system=traffic.handoff vehicle=%08X driver=%08X event=phase slot=%d from=%d to=%d step=%llu",
                p.vehicle,p.driver,i,int(previous),int(phase),static_cast<unsigned long long>(facts.step));
            if(phase==handoff::Phase::Driving){
                p.handoffPending=false;
                SetLife(i,p,spawnflow::Life::Driving,"fresh_physics_after_handoff");
                Log("OBS system=traffic.handoff vehicle=%08X driver=%08X event=driving slot=%d physics_step=%llu",
                    p.vehicle,p.driver,i,static_cast<unsigned long long>(facts.step));
            }
        }
    }

    // The same ring reach sorts covered placements and rolling path updates. Every
    // candidate receives a rank, including beyond the outermost ring.
    unsigned FleetRing(double distance,const trafficsight::Reach& reach){
        if(distance<=trafficsight::rules::rangeM)return 0;
        const double beyond=distance-trafficsight::rules::rangeM;
        if(!(reach.stepM>0)||!(beyond<=reach.totalM))return unsigned(reach.rings+1);
        return unsigned(std::ceil(beyond/reach.stepM));
    }
    struct FleetViewer {
        Pos prior{};
        ULONGLONG at=0;
        double speed=0,vx=0,vy=0;
        trafficsight::Reach Update(const Pos& position,ULONGLONG now,bool playing){
            const auto elapsed=now-at;
            if(!playing||!at||elapsed>1500)speed=vx=vy=0;
            else if(elapsed>=100){
                const double distance=std::hypot(position.x-prior.x,position.y-prior.y);
                speed=distance<=150?std::min(150.0,distance*1000.0/double(elapsed)):0;
                vx=speed>0?(position.x-prior.x)*1000.0/double(elapsed):0;vy=speed>0?(position.y-prior.y)*1000.0/double(elapsed):0;
            }
            if(!at||!playing||elapsed>=100){prior=position;at=now;}
            g_fleetViewerSpeed.store(speed,std::memory_order_relaxed);
            return trafficsight::ReachOf(speed);
        }
    } g_fleetViewer;

    unsigned FleetPriority(double distance){
        return FleetRing(distance,trafficsight::ReachOf(g_fleetViewerSpeed.load(std::memory_order_relaxed)));
    }

    void ClearFleetAssignments(){
        if(g_fleetRelease)g_fleetRelease(0);
        g_fleetViewer={};
        g_fleetViewerSpeed.store(0,std::memory_order_relaxed);
        g_fleetRefreshAt=0;
    }

    // Early loading: what lies ahead of the player's travel is prepared first.
    bool BehindViewer(double dx,double dy){
        return g_fleetViewer.speed>3&&dx*g_fleetViewer.vx+dy*g_fleetViewer.vy<0;
    }

    void RefreshFleetPaths(const Pos& player,const trafficsight::Reach& reach,ULONGLONG now){
        if(g_fleetRefreshAt&&now-g_fleetRefreshAt<750)return;
        g_fleetRefreshAt=now;
        struct Candidate { int slot; FvoTrafficRef vehicle; double distance; unsigned ring; bool behind; };
        std::vector<Candidate> ordered;
        for(int i=0;i<int(g_pairs.size());++i){
            const auto& p=g_pairs[std::size_t(i)];
            if(IsFactorySlot(i)||p.retired||!p.vehicle||p.fallRetirementPending)continue;
            const bool worldOwned=g_api->playerTook&&
                engineport::Forward<&FvoTrafficApi::playerTook>(g_api,"playerTook","generator",p.vehicle,p.vehicle);
            if(worldOwned||p.life==spawnflow::Life::World||p.verdict==spawnflow::Verdict::Broken){
                const int state=g_fleetState(p.vehicle);
                if(state==2||state==3)g_fleetRelease(p.vehicle);
                continue;
            }
            FvoTrafficRef vehicle{};
            if(!Driving(p)||!Info(p.vehicle,vehicle)||!vehicle.usable)continue;
            const double dx=vehicle.x-player.x,dy=vehicle.y-player.y,distance=std::hypot(dx,dy);
            if(!std::isfinite(distance))continue;
            ordered.push_back({i,vehicle,distance,FleetRing(distance,reach),BehindViewer(dx,dy)});
        }
        std::stable_sort(ordered.begin(),ordered.end(),[](const Candidate& a,const Candidate& b){
            if(a.ring!=b.ring)return a.ring<b.ring;
            if(a.behind!=b.behind)return b.behind;
            return a.distance<b.distance;
        });
        std::vector<FvoFleetRailPoint> points;
        points.reserve(64);
        for(const auto& item:ordered){
            auto& p=g_pairs[std::size_t(item.slot)];
            const unsigned occupant=p.driver&&Aboard(p.driver,p.vehicle)?p.driver:0;  // 0: a car with nobody in it
            double speed=0;
            points.clear();
            spawnflow::PopulationRequest request{spawnflow::PopulationAction::FleetPath};
            request.sited=g_fleetPath(p.vehicle,item.vehicle,points,speed)&&points.size()>=2;
            if(!spawnflow::ArbitratePopulation(request).now){
                // Release any stale/diverted FleetRail path so the car never stays pinned at an old car.path.End().
                if(g_fleetState(p.vehicle)==2)g_fleetRelease(p.vehicle);
                // A car with no journey (never driven, or its trip ended) takes one here; no driver is needed for it.
                if(g_trip&&now>=p.carTripAt&&!engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,p.vehicle)){
                    p.carTripAt=now+kCarTripMs;
                    FvoTripClaim claim{};
                    const bool claimed=g_trip(item.slot,p.vehicle,item.vehicle.x,item.vehicle.y,item.vehicle.z,&claim)!=0;
                    observations::Record(g_logFn,now,"traffic.fleet.journey",p.vehicle,unsigned(claimed),"slot=%d event=journey_asked claimed=%d occupant=%08X",item.slot,int(claimed),occupant);
                }
                continue;
            }
            const FvoFleetRailRequest assignment{p.vehicle,occupant,points.data(),static_cast<unsigned>(points.size()),speed};
            const int accepted=g_fleetAssign(&assignment);
            if(accepted)p.railAt=now;
            observations::Record(g_logFn,now,"traffic.fleet",p.vehicle,unsigned(accepted)|(std::uint64_t(item.ring)<<8),
                "event=path_result driver=%08X accepted=%d ring=%u points=%zu speed=%.1f",occupant,accepted,item.ring,points.size(),speed);
        }
    }

    // The driver is decoration on a working car: asked for only once the car is inside the range where an empty seat could be noticed
    // (with a lead), cars ahead of the player first. Nothing here changes the car.
    double OccupantRange(){
        const double notice=SightAt(0,0,0,0,true).Notice();
        return std::max(notice,trafficpair::kDriverModelReach)+kSeatLeadM+g_fleetViewer.speed*kSeatLeadS;
    }
    void LoadOccupants(const Pos& player,ULONGLONG now,int screen,const spawnflow::Window& given,spawnflow::BirthBudget& budget){
        spawnflow::Window window=given;
        if(screen==1){if(!PlayTime())return;window.open=true;window.emptyCar=true;window.why="driver_for_a_near_car";}
        else if(!window.open||!window.cover)return;
        const double range=OccupantRange();
        struct Want { int slot; FvoTrafficRef car; double distance; bool behind; };
        std::vector<Want> wanted;
        for(int i=0;i<int(g_pairs.size());++i){
            const auto& p=g_pairs[std::size_t(i)];
            if(IsFactorySlot(i)||p.retired||!p.vehicle||p.st!=St::Created||p.driver||p.driverPending||p.vehiclePending||
               p.fallRetirementPending||now<p.driverAfter||p.verdict==spawnflow::Verdict::Broken||!Driving(p)||PlayerTook(p))continue;
            FvoTrafficRef v{};
            if(!Info(p.vehicle,v)||!v.usable||!v.has3D)continue;
            const double dx=v.x-player.x,dy=v.y-player.y,distance=std::hypot(dx,dy);
            if(!(distance<=range))continue;
            wanted.push_back({i,v,distance,BehindViewer(dx,dy)});
        }
        std::sort(wanted.begin(),wanted.end(),[](const Want& a,const Want& b){
            if(a.behind!=b.behind)return b.behind;
            return a.distance<b.distance;
        });
        budget.limit=spawnflow::CreateLimit(window);
        for(const auto& w:wanted){
            if(screen==1&&now-g_createdAt<kDriverGapMs)break;
            auto& p=g_pairs[std::size_t(w.slot)];
            FvoPoolSpot at{};at.x=w.car.x;at.y=w.car.y;at.z=w.car.z;at.heading=p.birth.heading;
            const auto grant=SpeakBirth(budget,{spawnflow::PopulationAction::DriverRepair,window},FvoBirthSource::DriverRepair,w.slot,kDriverBase,p.vehicle,at);
            if(!grant)break;
            g_createdAt=now;
            p.birthGrant=grant;p.driverSource=FvoBirthSource::DriverRepair;p.driverAt=at;p.driverIssued=false;
            const auto reply=ListenBirth(p.birthGrant,p.driverSource,screen==1?FvoBirthWindow::EmptyCar:BirthWindow(screen,window),w.slot,kDriverBase,p.vehicle,p.driverAt,p.driverIssued);
            p.driver=reply.id;p.driverPending=reply.pending;p.at=now;p.tries=0;p.seatAt=0;
            Log("OBS system=traffic.occupant vehicle=%08X driver=%08X event=asked slot=%d distance=%.0f range=%.0f behind=%d pending=%d",
                p.vehicle,p.driver,w.slot,w.distance,range,int(w.behind),int(reply.pending));
            if(p.driver){SaveIds(w.slot,p);MakeTrafficPair(w.slot,p);}
            else if(!reply.pending)DropOccupant(w.slot,p,"driver_birth_refused");
        }
    }


    // (LandingStock removed 2026-11-07, spawn flow v3: it created vehicles in play outside the Window and was no longer called.)
    // Covered census gets first use of the same grants as vacant-slot births.
    // A road-list entry can be partial. Every candidate still needs a live ref,
    // a live body, and a fresh core claim before its driver can be requested.
    void AdoptCoveredChassis(const Snap& vehicles,const Snap& live,const Pos& focus,ULONGLONG now,int screen,
                             const spawnflow::Window& window,spawnflow::BirthBudget& budget,int& waiting,std::set<int>& slots){
        if((!window.cover&&!window.emptyCar)||!g_adoptionFacts||!g_adoptionClaim||!g_adoptionSite)return;
        static std::set<unsigned> toldBlocked;
        constexpr int maxChecksPerTick=16;
        const int total=std::min(int(g_initialScene.size()),int(g_pairs.size()));
        int checked=0,resident=FleetCount();
        std::vector<const FvoTrafficVehicle*> candidates;
        for(const auto& v:vehicles)if(v.id&&v.baseId&&std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z)&&!g_adoptionScanned.count({v.id,v.baseId}))
            candidates.push_back(&v);
        auto distance=[&](const FvoTrafficVehicle& v){return std::hypot(v.x-focus.x,v.y-focus.y);};
        std::sort(candidates.begin(),candidates.end(),[&](const auto* left,const auto* right){
            const auto a=distance(*left),b=distance(*right);
            return a!=b?a<b:left->id<right->id;
        });
        for(const auto* row:candidates){
            if(checked>=maxChecksPerTick||!spawnflow::MayCreate(window,budget.granted,waiting,budget.limit))break;
            const auto& v=*row;
            if(PopulationTracks(v.id,0)||Retiring(v.id)||FactoryStock(v.id)||
                std::any_of(g_retiringSaved.begin(),g_retiringSaved.end(),[&](const auto& entry){return entry.vehicle==v.id;})||
                std::any_of(g_deferredRegistry.begin(),g_deferredRegistry.end(),[&](const auto& saved){return saved.row.vehicle==v.id;})||
                std::any_of(g_spares.begin(),g_spares.end(),[&](const auto& spare){return spare.vehicle==v.id;})){
                g_adoptionScanned.emplace(v.id,v.baseId);
                continue;
            }
            if(!HasBody(v.id,live)&&!v.hasBody)continue;
            ++checked;
            FvoAdoptionOwner identity=FvoAdoptionOwner::OtherProtected;
            if(!g_adoptionFacts(v.id,v.baseId,&identity))continue;
            // Facts and Claim both recheck the actual native seat. A snapshot can label a
            // parked car as Player because it was the last player-held chassis.
            const bool occupied=v.driver||v.who==kFvoWhoNpc||
                (v.who==kFvoWhoPlayer&&identity!=FvoAdoptionOwner::PlayerSavedAuto);
            if(!trafficadoption::MayClaim(identity,screen==3,true,occupied)){
                g_adoptionScanned.emplace(v.id,v.baseId);
                continue;
            }
            if(g_api->usesVehicle&&g_api->usesVehicle(v.id))continue;
            FvoTrafficRef ref{};
            if(!Info(v.id,ref)||ref.baseId!=v.baseId||ref.isActor||!ref.usable||!ref.has3D)continue;
            auto current=v;
            current.x=ref.x;current.y=ref.y;current.z=ref.z;
            Pair candidate;
            const bool hullKnown=Measure(candidate,v.baseId);
            int best=-1;
            double bestDistance=std::numeric_limits<double>::infinity();
            FvoPoolSpot bestPose{};
            bool onRoad=false, modelFits=false;
            for(int i=0;i<total;++i){
                FvoPoolSpot pose{};
                double gap=0;
                if(!g_adoptionSite(i,current,pose,gap))continue;
                onRoad=true;
                if(SlotSkips(i,v.baseId)||(g_modelGate&&!g_modelGate(i,v.baseId,candidate.radius,candidate.halfHeight,hullKnown)))continue;
                modelFits=true;
                const auto& p=g_pairs[i];
                const bool open=SlotFree(p)||(p.st==St::Empty&&!p.owed&&p.barred);  // barred stops new cars; this one is already there
                if(!open||p.vehicle||p.vehiclePending||p.driverPending||p.reserved||p.retired||now<p.at||gap>=bestDistance)continue;
                if(g_routeRoom){
                    int on=-1,want=-1;const char* route=nullptr;
                    const int room=g_routeRoom(i,&on,&want,&route);
                    if(room<=0)continue;
                    const auto pending=std::count_if(slots.begin(),slots.end(),[&](int other){
                        const char* name=nullptr;g_routeRoom(other,nullptr,nullptr,&name);
                        return route&&name&&!std::strcmp(route,name);
                    });
                    if(pending>=room)continue;
                }
                best=i;bestDistance=gap;bestPose=pose;
            }
            g_adoptionScanned.emplace(v.id,v.baseId);
            if(best<0||!trafficadmission::Capacity(resident,0,0,total)){
                if(window.emptyCar&&!toldBlocked.insert(v.id).second)continue;  // in play: tell once, never remove
                if(!window.emptyCar&&onRoad&&!modelFits&&trafficadoption::MayRetireChassis(identity)){
                    if(RetireRequest(v.id,0,"unusable_fvo_chassis_blocks_lane"))
                        Log("OBS system=traffic.adoption vehicle=%08X event=retirement_requested reason=unusable_fvo_chassis_blocks_lane",v.id);
                }else{
                    Log("OBS system=traffic.adoption vehicle=%08X event=left_as_obstacle reason=%s",v.id,
                        !onRoad?"off_lane_no_planner_proof":!modelFits?"lane_model_refused":"no_compatible_empty_slot");
                }
                continue;
            }
            if(!g_adoptionClaim(v.id,v.baseId,1))continue;
            auto& p=g_pairs[best];
            const bool barred=p.barred;
            p=std::move(candidate);
            p.barred=barred;
            p.adopted=true;p.reserved=true;p.at=now;
            p.vehicle=v.id;p.base=v.baseId;p.birth=bestPose;
            p.st=St::Created;
            SetLife(best,p,spawnflow::Life::Born,"covered_adoption_granted");
            SetLife(best,p,spawnflow::Life::Driving,"adopted_chassis_on_the_road");
            Log("OBS system=traffic.adoption vehicle=%08X event=claimed slot=%d owner=%u base=%08X station_gap=%.2f screen=%d",
                v.id,best,unsigned(identity),v.baseId,bestDistance,screen);
            ++resident;++waiting;slots.insert(best);
        }
    }

    void InitialScene(const Snap& snap,const Snap* occupancy,const Pos& pp,ULONGLONG now,int screen,bool panelCover,
        const spawnflow::Window& window,spawnflow::BirthBudget& budget){
        // Why-not-made trace (2026-12-24): logging only. One line naming what became of every slot in this update.
        static ULONGLONG whyToldAt=0;
        if(!screen){if(now-whyToldAt>=10000){whyToldAt=now;Log("OBS system=traffic.whynot event=skipped reason=no_screen open=%d cover=%d",int(window.open),int(window.cover));}return;}
        const bool covered=window.open&&window.cover;
        if(covered!=g_wasCovered){g_wasCovered=covered;if(covered){g_passRefused.clear();g_clearanceWaiting.clear();g_tally.Clear();g_madeThisWindow.clear();}
            Log("OBS system=traffic.spawn vehicle=00000000 event=window state=%s screen=%d reset=%d reason=%s",covered?"open":"closed",screen,g_rushFill,window.why);
            // Step 10, Ledger: one line per window.
            // kept = pairs with a vehicle born before this window opened; made = this window's pairs that got a vehicle (card C2: the
            // 2026-11-06 run showed kept=-13 when every create was refused and made still counted the requests).
            if(!covered){int empty=0,kept=0,made=0;for(int k=0;k<std::min(int(g_initialScene.size()),int(g_pairs.size()));++k){const auto& q=g_pairs[k];
                    if(q.vehicle){if(g_madeThisWindow.count(k))++made;else ++kept;}else if(SlotFree(q))++empty;}
                g_tally.empty=empty;g_tally.kept=kept;g_tally.made=made;char line[600];g_tally.Line(line,sizeof line);Log("OBS system=traffic.ledger vehicle=00000000 event=window %s",line);}}
        if(!(covered&&window.cover)){
            if(g_coverPassDone)g_passRefused.clear();
            g_coverPassDone=false;g_adoptionScanned.clear();
        }  // the next covered window runs the pass again (never in play)
        if(covered&&window.cover&&!g_coverPassDone){
            g_adoptionScanned.clear();
            CoverPass(snap,now);
        }
        RetireRequestsTick(now);  // R1
        DeleteTick(now);
        if(g_initialClockPending&&now-whyToldAt>=2000){whyToldAt=now;Log("OBS system=traffic.whynot event=skipped reason=waiting_for_game_clock screen=%d",screen);}
        if(g_initialClockPending){if(g_api->arrivalProgress)engineport::Forward<&FvoTrafficApi::arrivalProgress>(g_api,"arrivalProgress","generator",0u,std::max(1,int(g_initialScene.size())),0);return;}
        const int total=std::min(int(g_initialScene.size()),int(g_pairs.size()));
        // Arrival and X use the same gap-fill path while their cover is active. Tick runs this only with the fleet exports.
        g_coldFilling=screen==3;
        const bool filling=covered;
        const auto reach=g_fleetViewer.Update(pp,now,screen==1&&PlayTime());
        if(window.cover||(screen==1&&PlayTime()))RefreshFleetPaths(pp,reach,now);
        // One admission per update at the authored lane position. Pending operations and active model checks are paced
        // separately from the fleet target. The current handoff path budgets only observed readiness.
        int waiting=0,resident=FleetCount();std::set<int> slots;
        // In flight: cars made or claimed under this cover that the rail has no path for yet.
        for(int k=0;k<int(g_pairs.size());++k){const auto& q=g_pairs[std::size_t(k)];
            if(q.retired||q.railAt||(!q.vehiclePending&&!q.vehicle))continue;
            if(q.vehiclePending||(q.bornAt&&now-q.bornAt<spawnflow::rules::seatedNoTripMs)){++waiting;slots.insert(k);}
        }
        // The Arbiter's limits live in spawnflow::rules (one create per tick; 12 being proved at once: 2026-10-31 11:23 run, 79 fully simulated actors).
        const int maxLook=window.cover?spawnflow::rules::maxLookCovered:spawnflow::rules::maxLookPlay,maxWaiting=window.cover?spawnflow::rules::maxWaitingCovered:spawnflow::rules::maxWaitingPlay;
        // Why positions stay empty, every 5 s while filling (site_wait and occupied stay 0 since Siting answers at once; refusals carry the reason).
        static ULONGLONG fillToldAt=0;static int fillSiteWait=0,fillRefused=0,fillOccupied=0;
        if(filling&&now-fillToldAt>=5000){
            int empty=0,held=0;for(int k=0;k<total;++k){if(SlotFree(g_pairs[k])&&!g_pairs[k].vehicle)++empty;if(g_pairs[k].owed)++held;}
            Log("OBS system=traffic.fill vehicle=00000000 event=state empty=%d total=%d waiting=%d max_waiting=%d site_wait=%d site_refused=%d occupied=%d doomed=%d screen=%d held_for_saved=%d",empty,total,waiting,maxWaiting,fillSiteWait,fillRefused,fillOccupied,int(g_doomed.size()),screen,held);
            fillToldAt=now;fillSiteWait=fillRefused=fillOccupied=0;
        }
        // Spawn flow step 4, Arbiter: spread the first grants along each route. Distance breaks ties between equally ranked slots.
        std::vector<spawnflow::Candidate> order;
        budget.limit=spawnflow::CreateLimit(window);
        struct WhyNot {
            std::vector<const char*> slot;std::function<void()> tell;
            ~WhyNot(){if(tell)tell();}
        } whynot;
        whynot.slot.assign(std::size_t(std::max(0,total)),filling?"unset":"not_filling");
        if(now-whyToldAt>=(covered?2000u:10000u)){whyToldAt=now;whynot.tell=[&]{
            std::map<std::string,std::pair<int,int>> tally;  // reason -> count, first slot
            for(int i=0;i<total;++i){auto& t=tally[whynot.slot[std::size_t(i)]];if(!t.first++)t.second=i;}
            std::string text;for(const auto& [reason,t]:tally)text+=(text.empty()?"":",")+reason+":"+std::to_string(t.first)+"@"+std::to_string(t.second);
            Log("OBS system=traffic.whynot event=slots screen=%d open=%d cover=%d filling=%d total=%d candidates=%zu granted=%d limit=%d waiting=%d resident=%d may_create=%d traffic_on=%d slots=%s",
                screen,int(window.open),int(window.cover),int(filling),total,order.size(),budget.granted,budget.limit,waiting,resident,
                int(spawnflow::MayCreate(window,budget.granted,waiting,budget.limit)),g_api->trafficOn?g_api->trafficOn():-1,text.c_str());
        };}
        if(filling&&occupancy){
            AdoptCoveredChassis(*occupancy,snap,pp,now,screen,window,budget,waiting,slots);
            resident=FleetCount();
        }else if(screen==1&&PlayTime()&&occupancy){
            // The same pickup in play (2026-12-24): one empty car a second.
            static ULONGLONG pickedAt=0;
            if(now-pickedAt>=1000){
                pickedAt=now;g_adoptionScanned.clear();
                spawnflow::Window play{true,false,"empty_car",true};
                spawnflow::BirthBudget one;one.limit=1;
                AdoptCoveredChassis(*occupancy,snap,pp,now,screen,play,one,waiting,slots);
                resident=FleetCount();
            }
        }
        if(filling){
            for(int i=0;i<total;++i){
                const auto& q=g_pairs[i];
                whynot.slot[std::size_t(i)]=q.barred&&q.st==St::Empty?"fvo_was_here":q.owed?"held_for_saved_car":!SlotFree(q)?"not_empty":q.vehicle?"has_vehicle":q.vehiclePending?"vehicle_pending":q.retired?"retired":
                    now<q.at?"waiting_for_retry_time":g_passRefused.count(i)?"refused_this_pass":"outside_reservation";
                if(!SlotFree(q)||q.vehicle||q.vehiclePending||q.retired||now<q.at||g_passRefused.count(i))continue;
                const auto alt=g_initialAlternatives.find(i);
                const auto attempt=g_initialAttempt[i];
                const auto& slotAt=attempt>0&&alt!=g_initialAlternatives.end()&&std::size_t(attempt)<=alt->second.size()?
                    alt->second[std::size_t(attempt-1)]:SlotPose(i);
                const auto distance=std::hypot(slotAt.x-pp.x,slotAt.y-pp.y);
                order.push_back({i,distance,FleetRing(distance,reach)});
            }
        }
        // Reserve the whole outer band before creating its first ticket.
        // Local slots use native coverage. Count pending and restored slots once.
        unsigned limited=0;
        const double lodEdge=g_lodWindow?g_lodWindow(&limited):190.;
        if(!order.empty()){
            std::vector<trafficlod::Demand> outer;
            unsigned retained=0;
            for(int i=0;i<total;++i){
                const auto& p=g_pairs[i];
                if(!p.vehicle&&!p.vehiclePending)continue;
                const auto& at=SlotPose(i);
                if(std::hypot(at.x-pp.x,at.y-pp.y)>=lodEdge)++retained;
            }
            static trafficlod::Pressure pressure;
            MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
            if(GlobalMemoryStatusEx(&mem))pressure.Sample(now,mem.ullAvailPhys>>20,limited?16:0);
            for(const auto& item:order)if(item.distance>=lodEdge)
                outer.push_back({unsigned(item.slot),item.distance,pressure.Allow(now,item.distance)});
            trafficlod::Reserve(outer,retained);
            std::erase_if(order,[&](const auto& item){
                return !std::isfinite(item.distance)||(item.distance>=lodEdge&&
                    !trafficlod::Admitted(outer,unsigned(item.slot)));
            });
        }
        spawnflow::Order(order);
        for(const auto& item:order)whynot.slot[std::size_t(item.slot)]="candidate_not_reached";  // past the reservation
        for(int k=0,looked=0;k<int(order.size())&&looked<maxLook&&
            spawnflow::MayCreate(window,budget.granted,waiting,budget.limit);++k){const int i=order[std::size_t(k)].slot;auto& p=g_pairs[i];
            whynot.slot[std::size_t(i)]="tried";
            g_initialRejected.erase(i);
            ++looked;g_initialCursor=(i+1)%total;
            const int attempt=g_initialAttempt[i];const auto alternatives=g_initialAlternatives.find(i);
            auto at=attempt&&alternatives!=g_initialAlternatives.end()?alternatives->second[std::size_t(attempt-1)]:SlotPose(i);
            // Hidden traffic waiting for its delete takes no fleet place (13:34 run: 186 old refs held the whole window).
            spawnflow::PopulationRequest request{spawnflow::PopulationAction::FleetBirth,window};
            request.profileHasRoom=trafficadmission::Capacity(resident,0,0,total);
            // The core proves the exact road footprint even if unrelated cells exceed the census buffer.
            request.worldComplete=occupancy&&(occupancy->size()<kSnapMax||g_roadCheck);
            if(!request.profileHasRoom||!request.worldComplete){
                const char* why=request.profileHasRoom?"world_vehicle_list_incomplete":"traffic_profile_full";
                observations::Record(g_logFn,now,"traffic.birth",0,request.profileHasRoom?1u:2u,
                    "event=deferred speaker=arbiter reason=%s resident=%d target=%d world_vehicles=%zu",why,resident,total,occupancy?occupancy->size():0);
                break;
            }
            if(!trafficadmission::ValidOrigin(at.x,at.y)) { g_initialRejected.insert(i);p.at=now+5000;g_tally.Refuse("invalid_origin");continue; }
            // SR-3 Demand: never make a pair its route has no trip room for (it would sit seated and never be released). Room's own
            // counts (route side), less the cars of this route with no path yet.
            if(g_routeRoom){int on=-1,want=-1;const char* route=nullptr;const int left=g_routeRoom(i,&on,&want,&route);
                if(left>=0&&route){int waitingSame=0;
                    for(int k=0;k<total;++k){const auto& q=g_pairs[std::size_t(k)];if(k==i||(!q.vehicle&&!q.vehiclePending)||q.retired||q.railAt)continue;
                        const char* rk=nullptr;g_routeRoom(k,nullptr,nullptr,&rk);if(rk&&!std::strcmp(rk,route))++waitingSame;}
                    if(!spawnflow::RouteHasRoom(left,waitingSame)){g_initialRejected.insert(i);p.at=now+5000;g_tally.Refuse("route_has_no_trip_room");
                        static ULONGLONG toldAt=0;if(now-toldAt>=5000){toldAt=now;Log("OBS system=traffic.spawn vehicle=00000000 event=demand_skip slot=%d reason=route_has_no_trip_room route=%s on=%d want=%d proving_same_route=%d",i,route,on,want,waitingSame);}
                        continue;}}}
            // Step 3, Demand: the slot's model (your Types first, Health second; VehicleBase).
            if(g_modelUnavailable.erase(i))g_fitRejected.erase(i);
            unsigned base=VehicleBase(i);
            if(!base){g_modelUnavailable.insert(i);g_initialRejected.insert(i);p.at=now+5000;g_tally.Refuse("no_model");continue;}
            g_modelUnavailable.erase(i);
            bool hullKnown=Measure(p,base);  // Model Bounds (source)
            if(hullKnown&&g_health.Fingerprint(base,p.radius,p.halfHeight))Log("OBS system=traffic.health event=model_record_reset model=%08X reason=bounds_changed_id_reused radius=%.2f half_height=%.2f",base,p.radius,p.halfHeight);
            if(g_modelGate&&!g_modelGate(i,base,p.radius,p.halfHeight,hullKnown)){
                g_fitRejected[i].insert(base);
                Log("OBS system=traffic.admission vehicle=00000000 event=refused slot=%d model=%08X reason=lane_model_fit_or_rule",i,base);
                // A slot never stays empty because of one model alone: the next pool model that fits this lane is made instead (2026-11-21: this
                // fallback once served only the removed dot-world grants, so the covered fill gave up on the first model that did not fit).
                unsigned fitted=0;
                {
                    const unsigned refused=base;const char* w="";
                    for(int tries=0;tries<int(TypePool().size())+1&&!fitted;++tries){
                        const unsigned alt=FallbackModelFor(i,0u,&w);if(!alt||alt==refused||SlotSkips(i,alt))break;
                        const bool known=Measure(p,alt);
                        if(!g_modelGate||g_modelGate(i,alt,p.radius,p.halfHeight,known)){fitted=alt;hullKnown=known;}
                        else{g_fitRejected[i].insert(alt);Log("OBS system=traffic.admission vehicle=00000000 event=refused slot=%d model=%08X reason=lane_model_fit_or_rule",i,alt);}
                    }
                    if(fitted){Log("OBS system=traffic.admission vehicle=00000000 event=model_changed slot=%d from=%08X to=%08X reason=lane_model_fit_or_rule",i,refused,fitted);base=fitted;}
                }
                if(!fitted){
                    p.at=now+100;g_tally.Refuse("lane_model_fit_or_rule");
                    continue;
                }
            }
            // The core checks concealment at creation; its refusal reason is logged in the add-on's own line.
            // Step 5, Siting: one pose or one reason, from the field box, the model's bounds, other vehicles and Health's spot verdict only.
            // No navmesh, no World levels, no site rays (the user, 2026-11-06). A refusal tries the slot's next authored alternative; none
            // left: empty until the next window.
            const std::string spotKey=i<int(g_spotKeys.size())?g_spotKeys[std::size_t(i)]:std::string();
            bool rejectedSpot=!spotKey.empty()&&g_health.SpotRejected(spotKey);
            if(rejectedSpot&&g_health.SpotTrial(spotKey)){rejectedSpot=false;Log("OBS system=traffic.health event=spot_trial slot=%d spot=%s reason=retrial_due",i,spotKey.c_str());}
            const char* why="no_field_provider";
            int site=0;
            RoadSite road;double gap=-1;
            FvoRoadProofV1 clearance{};
            if(g_siteGate){
                FvoPoolSpot pose=at;site=g_siteGate(i,attempt,base,p.radius,p.halfHeight,pose,false,rejectedSpot,road,&why);
                if(site==1){
                    if(const auto spacing=Occupied(i,pose,*occupancy,road,gap)){site=0;why=spacing;}
                }
                if(site==1&&g_roadCheck){
                    const FvoRoadSiteV1 envelope{pose.x,pose.y,pose.z,pose.heading,p.radius,p.halfHeight};
                    const auto result=g_roadCheck(&envelope,&clearance);
                    if((result==FvoRoadClearance::Unknown||(result==FvoRoadClearance::Clear&&!clearance.epoch))&&window.cover){
                        // Under cover (loading screen / X panel) the core's road check often cannot answer yet (its inventory is still being
                        // copied, or the spot's cell is not attached): the spacing check above, against every vehicle the add-on can see, is
                        // the occupancy answer and nothing is visible (user, 2026-11-21: "Yes, do that"). The birth goes without road proof.
                        clearance={};
                        observations::Record(g_logFn,now,"traffic.birth",0,4u,
                            "event=road_check_skipped speaker=arbiter reason=covered_road_clearance_unknown slot=%d at=%.2f,%.2f,%.2f",i,pose.x,pose.y,pose.z);
                    }
                    else if(result==FvoRoadClearance::Unknown||(result==FvoRoadClearance::Clear&&!clearance.epoch)){
                        ++fillSiteWait;p.at=now+250;
                        g_clearanceWaiting.insert(i);
                        if(alternatives!=g_initialAlternatives.end()&&!alternatives->second.empty())
                            g_initialAttempt[i]=(attempt+1)%(int(alternatives->second.size())+1);
                        observations::Record(g_logFn,now,"traffic.birth",0,3u,
                            "event=deferred speaker=arbiter reason=road_clearance_unknown slot=%d at=%.2f,%.2f,%.2f",i,pose.x,pose.y,pose.z);
                        continue;
                    }
                    if(result==FvoRoadClearance::Occupied){site=0;why="road_clearance_occupied";++fillOccupied;}
                }
                if(site==1)at=pose;
            }
            if(site!=1){
                ++fillRefused;g_tally.Refuse(why);
                Log("OBS system=traffic.spawn vehicle=00000000 event=refused slot=%d model=%08X at=%.2f,%.2f,%.2f attempt=%d reason=%s",i,base,at.x,at.y,at.z,attempt,why);
                if(gap>=0)Log("OBS system=traffic.spawn event=road_gap_refused slot=%d station_m=%.1f conflict_gap_m=%.1f nominal_interval_m=%.1f",i,road.station,gap,road.interval);
                if(alternatives!=g_initialAlternatives.end()&&attempt<int(alternatives->second.size())){++g_initialAttempt[i];p.at=now+100;}
                else if(g_clearanceWaiting.count(i)){g_initialAttempt[i]=0;p.at=now+250;}
                else {g_initialAttempt[i]=0;if(window.cover)g_passRefused.insert(i);g_initialRejected.insert(i);p.at=now+(window.cover?5000:10000);}  // LV-3: a covered window asks again at its next opening; play asks again in 10 s (a car that blocked the spot will have moved)
                continue;
            }
            g_clearanceWaiting.erase(i);
            Log("OBS system=traffic.spawn vehicle=00000000 event=sited slot=%d model=%08X at=%.2f,%.2f,%.2f heading=%.3f reason=%s",i,base,at.x,at.y,at.z,at.heading,why);
            if(road.interval>0)Log("OBS system=traffic.spawn event=road_station slot=%d station_m=%.1f nominal_interval_m=%.1f coverage_rank=%u attempt=%d",i,road.station,road.interval,order[std::size_t(k)].coverage,attempt);
            // Step 6, Birth reads Siting's pose (card C1) through the core's birth listener (required with the fleet exports).
            // Simple traffic step 1 (2026-12-19): every car is born at its own spot; the core creates it in that spot's cell (E4), and a car
            // past the loaded cells waits there until the engine loads it. An older core makes cars in the player's cell (ghosts far away):
            // with it, far slots stay empty, as before (K6).
            const FvoPoolSpot birthPose=at;
            const double fillDist=std::hypot(at.x-pp.x,at.y-pp.y);
            if(!trafficlod::FinalSite(order[std::size_t(k)].distance,fillDist,lodEdge)){
                g_passRefused.insert(i);
                Log("OBS system=traffic.lod event=site_outside_reservation slot=%d booked=%.1f actual=%.1f",i,order[std::size_t(k)].distance,fillDist);
                continue;
            }
            if(fillDist>200.0&&!g_birthInSpotCell){
                g_passRefused.insert(i);
                observations::Record(g_logFn,now,"traffic.simple",0,1u,"step=fill slot=%d event=refused reason=older_core_births_in_player_cell dist=%.0f",i,fillDist);
                continue;
            }
            Log("OBS system=traffic.simple step=fill slot=%d model=%08X at=%.1f,%.1f,%.1f dist=%.0f reason=%s",i,base,at.x,at.y,at.z,fillDist,why?why:"");
            request.sited=site==1;
            const auto grant=SpeakBirth(budget,request,FvoBirthSource::Fleet,i,base,0,birthPose);
            if(!grant){whynot.slot[std::size_t(i)]="no_birth_grant";break;}

            p.birthGrant=grant;
            const auto birthWindow=BirthWindow(screen,window);
            p.vehicleIssued=false;
            const auto reserved=p.reserved;const auto previousBirth=p.birth;
            p.birth=birthPose;p.reserved=true;
            const auto reply=ListenBirth(grant,FvoBirthSource::Fleet,birthWindow,i,base,0,birthPose,p.vehicleIssued,clearance.epoch?&clearance:nullptr);
            p.vehicle=reply.id;
            if(!p.vehicle&&!reply.pending){
                p.reserved=reserved;p.birth=previousBirth;
                g_initialRejected.insert(i);p.at=now+5000;
                
                Log("Traffic arrival: slot %d: creation not completed; still queued for the requested fleet, retry in 5 s",i);
                {FvoBirthRefusalV1 r;const bool known=CoreRefusal(grant,i,r);LogRefusal("request",i,base,grant,known?&r:nullptr);}
                continue;
            }
            p.base=base;p.birth=birthPose;MovePlace(i,p,spawnflow::PlaceEvent::BornDirect);p.reserved=true;p.at=now;p.bornAt=now;p.armed=false;p.vehiclePending=!p.vehicle;g_madeThisWindow.insert(i);
            p.roadProof=clearance;
            p.spotKey=spotKey;p.bothLoadedOnce=p.brokenEvidenceJudged=p.bodyJudged=p.releaseAttempted=p.releaseJudged=p.driveJudged=false;
            p.seatJudged=p.seatTested=false;p.seatPlayMs=p.seatCheckAt=0;
            p.hPosAt=0;p.uncontrolledFall=false;p.fallRetirementPending=false;
            p.worldReleaseLogged=false;  // C5: a new pair
            slots.insert(i);++waiting;
            g_createdAt=now;
            // The car alone is born. Its driver is loaded by LoadOccupants when the player is near enough to notice an empty seat.
            p.driver=0;p.driverPending=false;p.driverAfter=p.railAt=0;p.driverFails=0;
            p.st=St::Created;
            SaveIds(i,p);if(!p.vehiclePending)MakeTrafficPair(i,p);++resident;
            SetLife(i,p,spawnflow::Life::Born,"sited_and_made");SetLife(i,p,spawnflow::Life::Driving,"car_on_the_road");++g_tally.made;
            Log("OBS system=traffic.birth event=%s slot=%d vehicle=%08X stage=car at=%.2f,%.2f,%.2f",
                p.vehicle?"completed":"queued",i,p.vehicle,at.x,at.y,at.z);
            ++g_rushMade;
        }
        // Progress for the loading-screen log line: route positions that hold a vehicle (placed now,
        // or kept from an earlier visit). Staged ones stay frozen until their autopilot takes them.
        int placed=0;
        for(int i=0;i<total;++i){const auto& p=g_pairs[i];FvoTrafficRef v{};
            if(p.vehicle&&Info(p.vehicle,v))++placed;
        }
        (void)pp;
        if(g_api->arrivalProgress)engineport::Forward<&FvoTrafficApi::arrivalProgress>(g_api,"arrivalProgress","generator",0u,total-int(std::count_if(g_pairs.begin(),g_pairs.begin()+std::max(0,total),[](const Pair& p){return p.owed||(p.barred&&p.st==St::Empty);})),placed);
        // Start/Swap: the editor's loading panel stays up while positions are still being filled under the map.
        if(g_rushFill){
            const bool underCover=screen>=2&&panelCover;
            const char* holdWhy="";const int unproven=underCover?UnprovenUnderPanel(&holdWhy):0;  // CC-4: Health's output
            const auto elapsed=now-g_rushAt.load();
            const bool work=underCover&&(InitialAdmissionsPending()||unproven>0||
                (now<g_factoryCoverWorkUntil&&elapsed<spawnrule::kSettleLimitMs));
            const bool nearbyPilot=underCover&&!work&&std::any_of(g_pairs.begin(),g_pairs.end(),[&](const Pair& p){
                if(!p.vehicle||p.retired||(!p.Staged()&&!p.handoffPending))return false;
                return std::any_of(snap.begin(),snap.end(),[&](const FvoTrafficVehicle& v){
                    return p.vehicle==v.id&&v.hasBody&&std::hypot(v.x-pp.x,v.y-pp.y)<kDriver3DNear;
                });
            });
            if(work||!nearbyPilot)g_rushSettlingAt=0;
            else if(!g_rushSettlingAt)g_rushSettlingAt=now;
            const auto phase=spawnrule::DecidePreparation(underCover,work,
                g_rushSettlingAt&&now-g_rushSettlingAt<spawnrule::kSettleLimitMs,elapsed);
            const bool pending=spawnrule::Active(phase);
            {static ULONGLONG holdLog=0;if(pending&&unproven&&now-holdLog>=2000){holdLog=now;
                Log("OBS system=traffic.spawn vehicle=00000000 event=x_panel_held unproven=%d first=%s elapsed_ms=%llu limit_ms=%llu",unproven,holdWhy,elapsed,spawnrule::kResetLimitMs);}}
            if(!pending&&unproven>0)CoverClosing(snap,now,2);  // CC-4: settled by Health and Retirement while the panel still covers
            std::lock_guard lock(g_rushLock);
            g_rush.total=total;g_rush.placed=placed;g_rush.made=g_rushMade;g_rush.skipped=int(g_initialRejected.size());
            g_rush.driving=0;
            for(const auto& p:g_pairs)if(p.vehicle&&(!g_handoffFacts||(!p.Staged()&&!p.handoffPending&&Driving(p)))&&
                (p.railAt||engineport::Forward<&FvoTrafficApi::usesVehicle>(g_api,"usesVehicle","generator",0u,p.vehicle)))++g_rush.driving;
            g_rush.active=pending?1:0;g_rush.phase=int(phase);
            if(!pending){g_rushFill=false;
                Log("OBS system=traffic.window event=x_panel_closed phase=%d screen=%d panel=%d elapsed_ms=%llu",int(phase),screen,int(panelCover),elapsed);
                Log("Traffic preparation: %d of %d route positions hold vehicles, %d created under the panel, %d deferred",
                    placed,total,g_rushMade,g_rush.skipped);}
        }
    }
    void Reset(){
        ClearFleetAssignments();
        ++observations::epoch;
        std::scoped_lock lock(g_lock,g_rushLock);
        g_world.clear();g_spots.clear();g_reuse.clear();g_names.clear();g_pairs.clear();g_worldPools.clear();g_observedOrigins.clear();g_observeCursor=0;
        g_rush={};g_rushRequest=false;g_rushAt=0;g_rushSettlingAt=0;g_rushFill=false;g_rushMade=0;g_coverPassDone=false;g_rosterRecoveryPending=true;g_spares.clear();g_sparesWorld.clear();g_retiringWorld.clear();g_removeQueue.clear();g_parkedGrants.clear();  /* R1: ids are reused across saves */
        g_wantWorld.clear();g_wantSpots.clear();g_wantReuse.clear();g_wantNames.clear();
        g_wantFactory.reset();g_factoryBay.reset();g_factoryArchived.clear();
        g_factoryStockAt=0;g_belowStock.clear();
        g_factorySearchAt=0;g_factoryCandidateAt=0;g_factorySearchCursor=0;g_factoryCoverWorkUntil=0;
        g_factoryAnchors.clear();
        g_off=false;g_createdAt=g_factoryCreatedAt=g_lastTick=0;g_admission=-1;g_cursor=0;
        g_slotPose.clear();g_slotPoseOk.clear();g_initialScene.clear();g_initialRejected.clear();g_initialAlternatives.clear();g_initialAttempt.clear();g_initialFails.clear();g_initialCursor=0;g_initialMap=false;
        g_initialClockPending=false;g_deferredRegistry.clear();g_savedAt.clear();g_savedAtWritten.clear();g_savedAtAt=0;g_registryRecoveryAt=0;g_linkedRecoveryAt=0;g_registryRecoveryCursor=0;g_takenRelease.clear();g_handoffCursor=0;
        g_passRefused.clear();g_clearanceWaiting.clear();g_wasCovered=false;g_coldFilling=false;g_landings.clear();g_landingAt=0;g_doomed.clear();g_retiring.clear();
        HealthSave(GetTickCount64(),true);g_tally.Clear();  // card HR2: Health's records last across loads (no Clear)
        // These clears were inside the comment above and never ran (found 2026-11-21): the model rules come back with the
        // pool resend that ResetAll requests, and the inspection list must not show the previous save's pairs.
        g_slotSkip.clear();g_fitRejected.clear();g_modelUnavailable.clear();populationinspect::Publish({});
    }
    void Rush(const FvoRushPlace*,int){
        std::lock_guard lock(g_rushLock);
        g_rush={};g_rush.phase=int(spawnrule::Preparation::Filling);g_rush.active=1;
        g_rushAt=GetTickCount64();g_rushRequest.store(true);
    }
    void SetLandingSpots(const FvoPoolSpot* spots,const char* const* names,int count){
        g_landings.clear();
        for(int i=0;spots&&i<count;++i){Landing l;l.at=spots[i];l.key=names&&names[i]?names[i]:std::to_string(i);g_landings.push_back(l);}
    }
    void SetSavedLane(SavedLaneFn fn){g_savedLane=fn;}
    void SetSavedFleetJourney(bool (*matches)(unsigned,unsigned,const char*)){g_savedFleetJourney=matches;}
    void SetPanelCover(int (*covered)()){g_panelCover=covered;}
    void RushStatus(FvoRushState* out){
        if(!out)return;
        std::lock_guard lock(g_rushLock);*out=g_rush;
        const auto start=g_rushAt.load();
        // A stalled world/profile tick cannot leave the editor trapped under cover.
        // Normal ticks publish their terminal result after the final covered Health pass.
        if(out->active&&start&&GetTickCount64()-start>=spawnrule::kResetLimitMs){
            out->active=0;out->phase=int(spawnrule::Preparation::TimedOut);
        }
    }
    void Housekeeping(){if(g_api)Tick();}
    // CC-1 -> CC-2/CC-3: the core's cover owner reports the loading screen's close frame (the cover still holds on it). Same checks as
    // Tick (traffic on, the world this pool belongs to); then Health judges and Retirement removes under cover.
    void SetTripReaders(const char* (*refusal)(unsigned,int*,int*),int (*routeRoom)(int,int*,int*,const char**)){g_tripRefusal=refusal;g_routeRoom=routeRoom;}
    bool ReadVehicles(Snap& snap,bool includeHeld=false){
        snap.resize(kSnapMax);
        const int n=includeHeld&&g_roadVehicles?g_roadVehicles(snap.data(),kSnapMax):
            engineport::Forward<&FvoTrafficApi::vehicles>(g_api,"vehicles","generator",0u,snap.data(),kSnapMax);
        if(n<0)return false;
        snap.resize(std::size_t(std::min(n,kSnapMax)));
        return true;
    }
    int CoverClosingNow(int kind){
        if(!g_api||g_off||!engineport::Forward<&FvoTrafficApi::trafficOn>(g_api,"trafficOn","generator",0u)||!g_api->presentation)return -1;
        Pos pp;std::string name;if(!PlayerNow(pp,name))return -1;
        {std::lock_guard lock(g_lock);if(g_wantWorld!=name||g_world!=name)return -1;}
        Snap snap;if(!ReadVehicles(snap))return -1;
        const auto now=GetTickCount64();g_clock=now;
        return CoverClosing(snap,now,kind);
    }
    void Tick(){
        // 2026-11-21: the dot-based live fill is removed. A core without the fleet rail exports gets no population at all,
        // so two population systems can never run against each other.
        if(!PhysicalFleetActive()){static bool told=false;if(!told){told=true;Log("OBS system=traffic.fleet event=refused reason=core_without_fleet_rail_exports effect=no_population");}return;}
        // Every core with the fleet exports also has the birth listener and road clearance; their older-core fallbacks are gone,
        // so a core missing one is refused the same way instead of running a second birth path.
        if(!g_birthListener||!g_roadCheck||!g_handoffFacts||!g_handoffRelease){static bool told=false;if(!told){told=true;
            Log("OBS system=traffic.fleet event=refused reason=core_without_required_export missing=%s effect=no_population",
                !g_birthListener?"FVO_TrafficBirthRequestV1":!g_roadCheck?"FVO_TrafficRoadVehiclesV1_FVO_TrafficRoadCheckV1_FVO_TrafficBirthRequestV2":"FVO_TrafficHandoffFactsV1_FVO_TrafficHandoffReleaseV1");}return;}
        if(!g_api||g_off||!engineport::Forward<&FvoTrafficApi::trafficOn>(g_api,"trafficOn","generator",0u)||!g_api->presentation||!engineport::Forward<&FvoTrafficApi::presentation>(g_api,"presentation","generator",0u))return;
        Pos pp;std::string name;if(!PlayerNow(pp,name))return;
        HealthLoad();
        {std::lock_guard lock(g_lock);if(g_wantWorld!=name)return;}
        if(g_world!=name){
            ClearFleetAssignments();
            g_factoryStockAt=0;g_belowStock.clear();
            g_factorySearchAt=0;g_factoryCandidateAt=0;g_factorySearchCursor=0;g_factoryCoverWorkUntil=0;
            g_parkedGrants.clear();
            g_admission=-1;g_lastTick=0;g_coverPassDone=false;
            for(auto& p:g_pairs)if(p.factoryLease)FactoryCancel(p);
            if(!g_world.empty())g_worldPools[g_world]={g_spots,g_reuse,g_names,g_pairs};
            g_world=name;auto it=g_worldPools.find(name);
            if(it!=g_worldPools.end()){g_spots=it->second.spots;g_reuse=it->second.reuse;g_names=it->second.names;g_pairs=it->second.pairs;}
            else {g_spots.clear();g_reuse.clear();g_names.clear();g_pairs.clear();}
            Reconcile();RecoverRegistry();g_rosterRecoveryPending=true;
        }else if(g_appliedRevision!=g_revision)Reconcile();

        RushStep();
        const auto now=GetTickCount64();
        if(g_lastTick&&now-g_lastTick>1000){const auto gap=now-g_lastTick;
            for(auto& p:g_pairs)for(auto* t:{&p.at,&p.seatAt,&p.tripAt,&p.watchAt,&p.idleSince,&p.askAt,&p.busySince,&p.no3DSince})if(*t)*t+=gap;
        }g_lastTick=now;
        Snap snap;if(!ReadVehicles(snap))return;
        if(!PhysicalFleetActive()&&ObserveFactoryStock(snap,now))Reconcile();
        const int presentation=engineport::Forward<&FvoTrafficApi::presentation>(g_api,"presentation","generator",0u);
        g_playerAt=pp;
        RecoverSavedFleet(now,presentation);
        // Remember observable origins independently of which fleet member is
        // waiting there; a new slot/route must not erase the player's knowledge.
        if(presentation==1&&g_api->exposure&&!g_spots.empty())for(int count=0;count<4;++count){
            const auto& origin=g_spots[g_observeCursor++%g_spots.size()];
            if(SightAt(origin.x,origin.y,origin.z).Exposure()==1)g_observedOrigins[g_world].insert(OriginKey(origin));  // V1
        }
        // One candidate's physical queries at a time: no fleet burst, queue flood,
        // or concurrent births hidden from the snapshot.
        if(g_admission<0||g_admission>=int(g_pairs.size())||!SlotFree(g_pairs[g_admission])||now-g_admissionAt>5000){
            g_admission=-1;
            for(std::size_t j=0;j<g_pairs.size();++j){const auto i=(g_cursor+j)%g_pairs.size();
                if(SlotFree(g_pairs[i])&&!g_pairs[i].retired){g_admission=int(i);g_cursor=(i+1)%g_pairs.size();g_admissionAt=now;break;}}
        }
        const bool panelCover=presentation!=2||!g_rushFill||XPanelCovered();
        const bool preparing=g_rushFill&&GetTickCount64()-g_rushAt.load()<spawnrule::kResetLimitMs;
        const auto window=spawnflow::WindowNow(presentation,preparing,panelCover);
        spawnflow::BirthBudget budget;
        for(int i=0;i<int(g_pairs.size());++i)Step(i,g_pairs[i],pp,snap,now,presentation,window,budget);
        ServiceHandovers(snap,now);
        Snap held;
        const Snap* occupancy=&snap;
        if(g_roadVehicles&&spawnflow::MayCreate(window,budget.granted,0))
            occupancy=ReadVehicles(held,true)?&held:nullptr;
        static ULONGLONG flowStepAt=0;
        if(g_flowPose&&(now-flowStepAt>=kFlowStepMs||g_slotPose.size()!=std::size_t(std::min(int(g_initialScene.size()),int(g_pairs.size()))))){
            flowStepAt=now;
            const int slots=std::min(int(g_initialScene.size()),int(g_pairs.size()));
            g_slotPose.resize(std::size_t(slots));g_slotPoseOk.resize(std::size_t(slots));
            int real=0,simulated=0;
            for(int i=0;i<slots;++i){
                auto& p=g_pairs[std::size_t(i)];
                FvoTrafficRef v{};const bool haveCar=p.vehicle&&!p.retired&&Info(p.vehicle,v)&&v.usable;
                const FvoPoolSpot car{v.x,v.y,v.z,0};
                // A real car (loaded or still waiting in its unloaded cell) holds its position; otherwise the position is simulated.
                const FvoPoolSpot* sample=haveCar?&car:nullptr;
                if(haveCar)++real;else ++simulated;
                g_slotPoseOk[std::size_t(i)]=g_flowPose(i,sample,g_slotPose[std::size_t(i)])?1:0;
            }
            if(now-g_flowToldAt>=10000){g_flowToldAt=now;
                Log("OBS system=traffic.flow vehicle=00000000 event=state positions=%d real=%d simulated=%d",
                    slots,real,simulated);}
        }
        InitialScene(snap,occupancy,pp,now,presentation,panelCover,window,budget);
        LoadOccupants(pp,now,presentation,window,budget);  // after the cars: a driver never takes a car's birth grant
        std::vector<FvoPopulationInspectV1> inspected;inspected.reserve(g_pairs.size());
        for(std::size_t i=0;i<g_pairs.size();++i){const auto& pair=g_pairs[i];FvoPopulationInspectV1 row;row.vehicle=pair.vehicle;row.driver=pair.driver;row.state=int(pair.st);row.retired=pair.retired;row.staged=pair.Staged();row.armed=pair.armed;row.vehiclePending=pair.vehiclePending;row.driverPending=pair.driverPending;row.at=now;
            std::snprintf(row.name,sizeof row.name,"%s",i<g_names.size()?g_names[i].c_str():"unnamed slot");
            const int fleetMode=pair.vehicle&&g_fleetState?g_fleetState(pair.vehicle):0;
            const char* reason=fleetMode==2?"active journey; rail owns motion":fleetMode==3?"active journey; awaiting engine evidence":IsFactorySlot(int(i))?pair.factoryWhy:pair.retired?"retiring existing identity":pair.vehiclePending?"vehicle creation pending":pair.driverPending?"driver creation pending":pair.no3DSince?"waiting for driver model":pair.handoffPending?"handoff proof pending":pair.Staged()?"held; awaiting a rail path":pair.st==St::Started?"active journey":pair.st==St::Ready?"ready; awaiting route assignment":pair.st==St::Created?(pair.driver?"driver being seated":"car without a driver"):pair.st==St::Failed?"existing recovery pending":pair.st==St::Empty?"empty; awaiting admission":"reconciling saved identity";
            std::snprintf(row.reason,sizeof row.reason,"%s",reason);inspected.push_back(row);
        }
        populationinspect::Publish(std::move(inspected));
        HealthPublish();HealthSave(now,false);
        SavedPlacesTick(now);
    }
}
