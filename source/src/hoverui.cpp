#include "hudslots.h"
#include "vehicleicons.h"
#include "hoverui.h"
#include "trafficpool.h"
#include "passenger.h"
#include "bindings.h"
#include "hudprompts.h"
#include "hudchildren.h"
#include "huddefaults.h"
#include "features.h"

#include "addresses.h"
#include "game.h"
#include "log.h"
#include "notify.h"
#include "controlmap.h"
#include "controlspage.h"
#include "scannercontext.h"
#include "vehiclecamera.h"
#include "cameraroll.h"
#include "routeedit.h"
#include "vehiclehits.h"
#include "inputgate.h"
#include "npcvehicles.h"
#include "vehicleflight.h"

#include "fvopaths.h"

#include <Windows.h>
#include <ShlObj.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Scaleform GFx from the decompile of 1.16.244 (layouts as CommonLibSF's RE::Scaleform::GFx, checked against the game):
//  - GFx::Value (0x30): +0x10 ObjectInterface*, +0x18 type (0x8F mask: 2 bool, 5 number, 6 string, 8 object, 10 display
//    object; 0x40 = managed), +0x20 value. FUN_142555B20 (GameMenuBase::LoadMovie) uses exactly this.
//  - ObjectInterface: GetMember FUN_1433528A0, SetMember FUN_143352C90 ("SetMember aborted"), Invoke FUN_1433530B0,
//    ObjectRelease FUN_1433524A0 (all (iface, data, ...), last argument "is display object").
//  - Movie::CreateObject FUN_143189060: movie+0x18 (AS3 MovieRoot), vtable +0x170 (slot 46, FUN_1433676E0,
//    "Exception in CreateObject"): (root, Value* out, const char* class, const Value* args, uint32 count).
//  - IMenu: +0x58 the root object (Value), +0x88 the movie. HUDMenu vtable 0x144D099D0 (RTTI .?AVHUDMenu@@); its slot 7
//    (FUN_141EC74A0) runs on the HUD's thread but only rarely (1 call in 30 s): used only to learn which menu is the HUD.
//  - MovieImpl vtable 0x143BCFEE8 (RTTI .?AVMovieImpl@GFx@Scaleform@@) slot 24 = Advance (FUN_14318C860:
//    float (movie, float dt, int catchUp, bool capture), calls the AS3 root's AdvanceFrame): the per-frame tick of every
//    movie. The buttons are updated there, for the HUD's movie only.
// hudmenu.swf (JPEXS export): HUDVehicle (root.RightMeters_mc.HUDVehicle_mc) shows GetUpButton_mc with
// new ButtonBaseData("", new UserEventData("VehicleExit", null, ExitVehicleEvent)); BasicButton is exported by
// ButtonClips.swf, which the HUD imports.
namespace hoverui
{
	namespace
	{
		using uptr = std::uintptr_t;

		struct Value
		{
			Value* prev = nullptr;
			Value* next = nullptr;
			void* iface = nullptr;
			std::int32_t type = 0;
			std::int32_t pad = 0;
			union {
				double number;
				const char* string;
				void* object;
				bool boolean;
				std::uint64_t raw = 0;
			};
			std::size_t aux = 0;
		};
		static_assert(sizeof(Value) == 0x30);

		constexpr std::int32_t kBool = 2, kNumber = 5, kString = 6, kManaged = 0x40;
		constexpr std::uint32_t kRvaGetMember = 0x033528A0, kRvaSetMember = 0x03352C90, kRvaInvoke = 0x033530B0, kRvaRelease = 0x033524A0;
		constexpr std::uint32_t kRvaHudMenuVtbl = 0x04D099D0, kRvaHudUpdate = 0x01EC74A0;
		constexpr int kSlotUpdate = 7;
		constexpr std::uint32_t kRvaMovieImplVtbl = 0x03BCFEE8, kRvaMovieAdvance = 0x0318C860, kRvaMovieDtor = 0x03198DC0;
		constexpr int kSlotAdvance = 24;

		bool IsObject(const Value& v) { const int t = v.type & 0x8F; return t == 8 || t == 9 || t == 10; }
		bool IsDisplay(const Value& v) { return (v.type & 0x8F) == 10; }
		uptr Fn(std::uint32_t rva) { return game::Base() + rva; }

		bool GetMember(const Value& o, const char* name, Value* out)
		{
			return reinterpret_cast<bool (*)(void*, void*, const char*, Value*, bool)>(Fn(kRvaGetMember))(o.iface, o.object, name, out, IsDisplay(o));
		}
		bool SetMember(const Value& o, const char* name, const Value& v)
		{
			return reinterpret_cast<bool (*)(void*, void*, const char*, const Value*, bool)>(Fn(kRvaSetMember))(o.iface, o.object, name, &v, IsDisplay(o));
		}
		bool Invoke(const Value& o, const char* name, const Value* args, std::size_t n)
		{
			return reinterpret_cast<bool (*)(void*, void*, Value*, const char*, const Value*, std::size_t, bool)>(Fn(kRvaInvoke))(o.iface, o.object, nullptr, name, args,
				n, IsDisplay(o));
		}
		bool InvokeR(const Value& o, const char* name, const Value* args, std::size_t n, Value* result)
		{
			return reinterpret_cast<bool (*)(void*, void*, Value*, const char*, const Value*, std::size_t, bool)>(Fn(kRvaInvoke))(o.iface, o.object, result, name, args,
				n, IsDisplay(o));
		}
		void Release(Value& v)
		{
			if ((v.type & kManaged) && v.iface && v.object) {
				reinterpret_cast<void (*)(void*, Value*, void*)>(Fn(kRvaRelease))(v.iface, &v, v.object);
			}
			v = Value{};
		}
		bool CreateObject(uptr movie, Value* out, const char* cls, const Value* args, std::uint32_t n)
		{
			const uptr root = *reinterpret_cast<uptr*>(movie + 0x18);
			if (!root) return false;
			auto** vt = *reinterpret_cast<void***>(root);
			reinterpret_cast<void (*)(uptr, Value*, const char*, const Value*, std::uint32_t)>(vt[46])(root, out, cls, args, n);
			return IsObject(*out);
		}
		bool GetVariable(uptr movie, Value* out, const char* path)
		{
			const uptr root = *reinterpret_cast<uptr*>(movie + 0x18);
			return root && reinterpret_cast<bool (*)(uptr, Value*, const char*)>((*reinterpret_cast<void***>(root))[0x32])(root, out, path);
		}
		// A borrowed view of a managed value for passing as an argument (the owner keeps it alive).
		Value Arg(const Value& v)
		{
			Value a;
			a.iface = v.iface;
			a.type = v.type & ~kManaged;
			a.raw = v.raw;
			return a;
		}
		Value Str(const char* s) { Value v; v.type = kString; v.string = s; return v; }
		Value Num(double d) { Value v; v.type = kNumber; v.number = d; return v; }
		Value Bool(bool b) { Value v; v.type = kBool; v.boolean = b; return v; }

		// ---- Layout (edited on the main thread, applied in the HUD update) ----
		// In the rover widget's own coordinates:
		//  - WASD cluster: by the S key's centre (cx, cy) and the key distance d (A and D at cx -/+ d level with S, W at
		//    cy - d). Labels all under (or all above) their keys.
		//  - Column: Descend, Gear, Hover top to bottom, right-aligned on their key boxes' right edge (colRight), key centres
		//    colTop, colTop + colStep, colTop + 2 colStep.
		//  - Gear box: a key box with the gear number only, by its centre (gx, gy).
		// Saved to Documents\My Games\Starfield\SFSE\Logs\FlyingVehicleOverhaul\hoverui.ini.
		enum { kW, kA, kS, kD, kGearDown, kGearUp, kHover, kGear, kButtons };
		// Editor selections: the added HUD rows (kSelHud ...), W A S D, the VTOL instrument, each of the rover widget's own
		// clips (kSelNative + i, e.g. the Exit button) and All. The other names are kept for the saved layout's data.
		enum { kSelLine = kButtons, kSelTarget, kSelRows, kSelCluster, kSelColumn, kSelExtras, kSelAll, kSelRoute = 90, kSelAttitude = 91, kSelAttitudeText = 92,
			kSelHud = 94, kSelAim = 95, kSelScanActions = 96, kSelRouteInfo = 97, kSelNative = 100 };
		constexpr int kFootEls = 8, kCarEls = 3;
		constexpr double kBaseScale = hudslots::kBaseScale;
		// Each element has its own size (F7 editor: + / - on the selection; hoverui.ini "size_<name>"). 1 = the default look.
		constexpr double kMinSize = 0.5, kMaxSize = 2.5;
		// One factor for the mod's HUD, everything together: key caps and their letters, words, bars, icons and the space
		// between them (2026-12-26: "a lot of the UI elements are small"). Join / Steal keep the game's own prompt size.
		constexpr double kUiScale = hudslots::kUiScale;
		// The top of the mod's block above the game's health meters, in stage pixels: the scanner's action row stays over it.
		std::atomic<int> g_hudTopStage{ 0 };
		std::atomic<ULONGLONG> g_hudTopAt{ 0 };
		double OverlayScale() { return kBaseScale; }
		const char* const kButtonNames[kButtons] = { "W", "A", "S", "D", "geardown", "gearup", "hover", "gear" };
		// Legacy gang layout keys retain the exact saved position now used by Target.
		const char* const kFootNames[kFootEls] = { "summon", "follow", "getin", "status", "gang", "pass", "eject", "vehicles" };
		const char* const kCarNames[kCarEls] = { "autoline", "ganginveh", "vehiclesinveh" };
		// The defaults are the user's own layout (hoverui.ini of 2026-10-25 15:29, "make current UI settings from my game default";
		// before that the 2026-10-21 17:5x one); F7's Delete returns to them.
		constexpr double kDefOff[kButtons][2] = { { 7.0, -63.0 }, { -24.0, 2.0 }, { 0.0, 0.0 }, { 24.0, 1.0 }, { -767.0, 237.0 }, { 0.0, 0.0 }, { -770.0, 92.0 }, { 0.0, 0.0 } };
		constexpr double kDefFoot[kFootEls][2] = { { -9.0, 25.0 }, { 165.0, 24.0 }, { -96.0, 32.0 }, { 64.0, -100.0 }, { 65.0, -185.0 }, { 51.0, -88.0 }, { -243.0, -135.0 }, { 66.0, -238.0 } };
		constexpr double kDefCar[kCarEls][2] = { { 994.0, -166.0 }, { 989.0, -484.0 }, { 992.0, -412.0 } };
		constexpr double kDefRouteX = 38.0, kDefRouteY = 111.0;
		// VTOL instrument and its P/B readout: separate F7 elements; the readout starts where it sat above the instrument.
		constexpr double kDefAttX = 2.0, kDefAttY = 415.0, kDefAttTextX = 2.0, kDefAttTextY = 337.5, kAttTextScale = 0.65;
		constexpr double kDefAttSize = 0.90, kDefAttTextSize = 1.40;
		struct Layout_t
		{
			std::mutex lock;
			// Minted from the player's hoverui.ini of 2026-10-25 15:29 (every element); F7 still edits, and hoverui.ini overrides.
			double cx = 371.0, cy = -247.0, d = 62.0;  // d <= 0: measured once (W's key + label clear the S row)
			bool labelsAbove = false;  // unused: Accelerate's label is above W, the others under their keys
			double colRight = 726.0, colTop = -254.0, colStep = 54.5;
			double gx = 431.4, gy = 63.2;
			double sx = 1739.0, sy = 961.0;  // the scanner call button's key box centre, in the scanner root's coordinates
			double fx = 1665.0, fy = 961.0;  // the scanner follow button's key box centre
			double tx = 1701.0, ty = 908.0;  // the scanner status box's centre
			double routeX=kDefRouteX,routeY=kDefRouteY; // route group in HUD/scanner root coordinates
			// The route group while the scanner is held: its own place and size (F7 edits whichever is on screen).
			double routeSX=kDefRouteX,routeSY=kDefRouteY,routeSSize=1.30;
			bool haveScanRoute=false;
			double attitudeX=kDefAttX,attitudeY=kDefAttY,attitudeSize=kDefAttSize; // offset from screen centre, in HUD coordinates
			double attitudeTextX=kDefAttTextX,attitudeTextY=kDefAttTextY,attitudeTextSize=kDefAttTextSize; // the P/B readout, same frame
			// The 2026-12-26 HUD's own offsets from its design places (hud_row, hud_aim, hud_actions, hud_info; size_hud_*).
			double hudX=0,hudY=0,hudSize=1,aimX=0,aimY=0,aimSize=1,scanX=0,scanY=0,scanSize=1,infoX=0,infoY=0,infoSize=1;
			int msel = 3;                    // scanner editor: 0 Summon, 1 Follow, 2 status, 3 all
			// The contextual HUD (2026-10-17): the on-foot panel (Summon, Follow, Get in, status, target) in RightMeters_mc's
			// coordinates (Summon's key centre; measured from the rover widget once), and the in-vehicle extras' offset.
			double fpx = -292.4, fpy = -237.4;
			bool haveFoot = true;
			double eox = -990.0, eoy = -143.0;
			bool scannerOld = false;          // read as the earlier top-left corner: converted once the button exists
			bool haveCluster = true, haveColumn = true, haveGearBox = true;
			bool oldRows = false;      // only the earlier per-row positions are known: derive the column from them
			double oldX[3] = {}, oldY[3] = {};  // Gear+, Gear-, Hover (the earlier order)
			double off[kButtons][2] = { { kDefOff[0][0], kDefOff[0][1] }, { kDefOff[1][0], kDefOff[1][1] }, { kDefOff[2][0], kDefOff[2][1] }, { kDefOff[3][0], kDefOff[3][1] },
				{ kDefOff[4][0], kDefOff[4][1] }, { kDefOff[5][0], kDefOff[5][1] }, { kDefOff[6][0], kDefOff[6][1] }, { kDefOff[7][0], kDefOff[7][1] } };  // per element nudges (W, A, S, D, Gear-, Gear+, Hover); the gear box uses gx, gy
			double footOff[kFootEls][2] = { { kDefFoot[0][0], kDefFoot[0][1] }, { kDefFoot[1][0], kDefFoot[1][1] }, { kDefFoot[2][0], kDefFoot[2][1] }, { kDefFoot[3][0], kDefFoot[3][1] },
				{ kDefFoot[4][0], kDefFoot[4][1] }, { kDefFoot[5][0], kDefFoot[5][1] }, { kDefFoot[6][0], kDefFoot[6][1] }, { kDefFoot[7][0], kDefFoot[7][1] } };  // per element nudges of the on-foot panel (Summon, Follow, Get in, status, target, Passenger, Eject, vehicles, Auto mode)
			double carOff[kCarEls][2] = { { kDefCar[0][0], kDefCar[0][1] }, { kDefCar[1][0], kDefCar[1][1] }, { kDefCar[2][0], kDefCar[2][1] } };    // per element nudges of the in-vehicle extras (Trip status, target, vehicles, Auto mode)
			// Per element sizes (multipliers of each element's default scale).
			double btnSize[kButtons] = { 1.25, 1.30, 1.25, 1.25, 1.55, 1.50, 1.50, 1.30 }, footSize[kFootEls] = { 1.15, 1.15, 1.15, 1.15, 1.15, 1.15, 1.15, 1.15 },
				carSize[kCarEls] = { 1.80, 1.90, 1.80 }, routeSize = 1.30;
			// The rover widget's own clips (found by name when the widget is first seen) and their nudges.
			std::vector<std::string> natNames;
			std::map<std::string, std::pair<double, double>> natOff;
            hudprompts::Layout prompts{};
            hudchildren::Layout children=huddefaults::Children();
			bool edit = false;
			int sel = kSelAll;
			int fsel = kSelHud;   // on foot
		} g_lay;

				std::atomic<bool> g_showAll{ true }, g_editOn{ false };
		std::atomic<ULONGLONG> g_boardedAt{ 0 };
		std::atomic<int> g_rides{ 0 };
		constexpr int kTeachRides = 3;
		constexpr ULONGLONG kTeachMs = 10000;
		// The entry keys (WASD and the game's own Exit prompt): briefly after getting in, and while editing. show_all and rides
		// are still read and saved for older builds; the Hints screen they drove is gone (2026-12-26).
		bool BasicsVisible() { return g_editOn || GetTickCount64() - g_boardedAt < kTeachMs; }

		std::wstring IniPath()
		{
			PWSTR docs = nullptr;
			std::wstring path;
			if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
				path = fvopaths::Dir();
				SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
				path += L"\\hoverui.ini";
			}
			CoTaskMemFree(docs);
			return path;
		}

        std::string SelName(bool inVehicle);
        void RenderCommands(uptr menu,uptr movie,bool scanner);

		void SaveLayout()  // caller holds g_lay.lock
		{
			std::ofstream out(IniPath(), std::ios::trunc);
			char line[160];
			out << "; Flying Vehicle Overhaul (FVO) HUD layout, in the rover widget's coordinates\n";
			std::snprintf(line, sizeof(line), "cluster = %.1f %.1f %.1f %d   ; S key centre x y, key distance, labels above (1) or under (0)\n", g_lay.cx, g_lay.cy,
				g_lay.d, g_lay.labelsAbove ? 1 : 0);
			out << line;
			std::snprintf(line, sizeof(line), "column = %.1f %.1f %.1f   ; key boxes' right edge, first key centre y, row step (Descend, Gear, Hover)\n", g_lay.colRight,
				g_lay.colTop, g_lay.colStep);
			out << line;
			std::snprintf(line, sizeof(line), "gearbox = %.1f %.1f   ; centre x y\n", g_lay.gx, g_lay.gy);
			out << line;
			const char* names[7] = { "W", "A", "S", "D", "geardown", "gearup", "hover" };
			for (int i = 0; i < 7; ++i) {
				std::snprintf(line, sizeof(line), "nudge_%s = %.1f %.1f\n", names[i], g_lay.off[i][0], g_lay.off[i][1]);
				out << line;
			}
			std::snprintf(line, sizeof(line), "scanner_key = %.1f %.1f   ; the scanner's summon button, key box centre x y\n", g_lay.sx, g_lay.sy);
			out << line;
			std::snprintf(line, sizeof(line), "scanner_follow = %.1f %.1f   ; the scanner's follow button, key box centre x y\n", g_lay.fx, g_lay.fy);
			out << line;
			std::snprintf(line, sizeof(line), "scanner_status = %.1f %.1f   ; the scanner's status box, centre x y\n", g_lay.tx, g_lay.ty);
			out << line;
			std::snprintf(line,sizeof(line),"route = %.1f %.1f\n",g_lay.routeX,g_lay.routeY);out<<line;
			std::snprintf(line,sizeof(line),"route_scanner = %.1f %.1f   ; the route group while the scanner is held\n",g_lay.routeSX,g_lay.routeSY);out<<line;
			std::snprintf(line,sizeof(line),"hud_row = %.1f %.1f\nhud_aim = %.1f %.1f\n",g_lay.hudX,g_lay.hudY,g_lay.aimX,g_lay.aimY);out<<line;
			std::snprintf(line,sizeof(line),"hud_actions = %.1f %.1f\nhud_info = %.1f %.1f\n",g_lay.scanX,g_lay.scanY,g_lay.infoX,g_lay.infoY);out<<line;
			std::snprintf(line,sizeof(line),"attitude = %.1f %.1f\n",g_lay.attitudeX,g_lay.attitudeY);out<<line;
			std::snprintf(line,sizeof(line),"attitude_text = %.1f %.1f\n",g_lay.attitudeTextX,g_lay.attitudeTextY);out<<line;
			std::snprintf(line,sizeof(line),"rides = %d   ; vehicle boardings seen (the basic controls show for the first %d)\n",g_rides.load(),kTeachRides);out<<line;
			std::snprintf(line,sizeof(line),"show_all = %d   ; every hint and panel shown (the hints key toggles it)\n",g_showAll.load()?1:0);out<<line;
			// Sizes (F7 editor: + / - on the selection), 1 = default.
			auto size=[&](const char* name,double v){std::snprintf(line,sizeof(line),"size_%s = %.2f\n",name,v);out<<line;};
			for(int i=0;i<kButtons;++i)size(kButtonNames[i],g_lay.btnSize[i]);
			for(int i=0;i<kFootEls;++i)size((std::string("foot_")+kFootNames[i]).c_str(),g_lay.footSize[i]);
			for(int i=0;i<kCarEls;++i)size(kCarNames[i],g_lay.carSize[i]);
			size("route",g_lay.routeSize);
			size("route_scanner",g_lay.routeSSize);
			size("attitude",g_lay.attitudeSize);
			size("attitude_text",g_lay.attitudeTextSize);
			size("hud_row",g_lay.hudSize);size("hud_aim",g_lay.aimSize);size("hud_actions",g_lay.scanSize);size("hud_info",g_lay.infoSize);
			if (g_lay.haveFoot) {
				std::snprintf(line, sizeof(line), "foot = %.1f %.1f   ; on-foot panel: Summon's key centre x y\n", g_lay.fpx, g_lay.fpy);
				out << line;
			}
			std::snprintf(line, sizeof(line), "extras = %.1f %.1f   ; in-vehicle Auto / status / target offset x y\n", g_lay.eox, g_lay.eoy);
			out << line;
			for (int i = 0; i < kFootEls; ++i) {
				std::snprintf(line, sizeof(line), "foot_%s = %.1f %.1f\n", kFootNames[i], g_lay.footOff[i][0], g_lay.footOff[i][1]);
				out << line;
			}
			for (int i = 0; i < kCarEls; ++i) {
				std::snprintf(line, sizeof(line), "nudge_%s = %.1f %.1f\n", kCarNames[i], g_lay.carOff[i][0], g_lay.carOff[i][1]);
				out << line;
			}
			for (const auto& [name, o] : g_lay.natOff) {
				std::snprintf(line, sizeof(line), "native %s = %.1f %.1f   ; the rover widget's own clip, nudge x y\n", name.c_str(), o.first, o.second);
				out << line;
			}
            out<<hudprompts::Save(g_lay.prompts);
            out<<hudchildren::Save(g_lay.children);
		}

		void ReadLayout(std::istream& in)  // caller holds g_lay.lock
		{
			std::string line;
			double row[5][2] = {};
			int rows = 0;
			bool haveAttText = false, haveAttitude = false;
			while (std::getline(in, line)) {
				double a = 0, b = 0, c = 0;
				int above = 0, i = -1;
                if(hudprompts::Load(line,g_lay.prompts)||hudchildren::Load(line,g_lay.children))continue;
				if (std::sscanf(line.c_str(), "cluster = %lf %lf %lf %d", &a, &b, &c, &above) >= 3) {
					g_lay.oldRows = false;
					g_lay.cx = a; g_lay.cy = b; g_lay.d = c; g_lay.labelsAbove = above != 0; g_lay.haveCluster = true;
				}
				else if (std::sscanf(line.c_str(), "column = %lf %lf %lf", &a, &b, &c) == 3) {
					g_lay.colRight = a; g_lay.colTop = b; g_lay.colStep = c; g_lay.haveColumn = true;
				}
				else if (std::sscanf(line.c_str(),"route = %lf %lf",&a,&b)==2) {g_lay.routeX=a;g_lay.routeY=b;}
				else if (std::sscanf(line.c_str(),"route_scanner = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.routeSX=a;g_lay.routeSY=b;g_lay.haveScanRoute=true;}
				else if (std::sscanf(line.c_str(),"attitude = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.attitudeX=a;g_lay.attitudeY=b;haveAttitude=true;}
				else if (std::sscanf(line.c_str(),"attitude_text = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.attitudeTextX=a;g_lay.attitudeTextY=b;haveAttText=true;}
				else if (std::sscanf(line.c_str(),"hud_row = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.hudX=a;g_lay.hudY=b;}
				else if (std::sscanf(line.c_str(),"hud_aim = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.aimX=a;g_lay.aimY=b;}
				else if (std::sscanf(line.c_str(),"hud_actions = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.scanX=a;g_lay.scanY=b;}
				else if (std::sscanf(line.c_str(),"hud_info = %lf %lf",&a,&b)==2 && std::isfinite(a) && std::isfinite(b)) {g_lay.infoX=a;g_lay.infoY=b;}
				else if (std::sscanf(line.c_str(),"rides = %d",&i)==1) g_rides=std::max(0,i);
				else if (std::sscanf(line.c_str(),"show_all = %d",&i)==1) g_showAll=i!=0;
				else if (line.rfind("size_",0)==0) {
					char name[64]={};
					if(std::sscanf(line.c_str(),"size_%63s = %lf",name,&a)==2 && std::isfinite(a)) {
						a=std::clamp(a,kMinSize,kMaxSize);const std::string n=name;
						for(int k=0;k<kButtons;++k)if(n==kButtonNames[k])g_lay.btnSize[k]=a;
						for(int k=0;k<kFootEls;++k)if(n==std::string("foot_")+kFootNames[k])g_lay.footSize[k]=a;
						for(int k=0;k<kCarEls;++k)if(n==kCarNames[k])g_lay.carSize[k]=a;
						if(n=="route")g_lay.routeSize=a;
						if(n=="route_scanner")g_lay.routeSSize=a;
						if(n=="attitude")g_lay.attitudeSize=a;
						if(n=="attitude_text")g_lay.attitudeTextSize=a;
						if(n=="hud_row")g_lay.hudSize=a;
						if(n=="hud_aim")g_lay.aimSize=a;
						if(n=="hud_actions")g_lay.scanSize=a;
						if(n=="hud_info")g_lay.infoSize=a;
					}
				}
				else if (line.rfind("nudge_", 0) == 0) {
					const char* names[7] = { "W", "A", "S", "D", "geardown", "gearup", "hover" };
					for (int k = 0; k < 7; ++k) {
						char fmt[48];
						std::snprintf(fmt, sizeof(fmt), "nudge_%s = %%lf %%lf", names[k]);
						if (std::sscanf(line.c_str(), fmt, &a, &b) == 2) { g_lay.off[k][0] = a; g_lay.off[k][1] = b; }
					}
					for (int k = 0; k < kCarEls; ++k) {
						char fmt[48];
						std::snprintf(fmt, sizeof(fmt), "nudge_%s = %%lf %%lf", kCarNames[k]);
						if (std::sscanf(line.c_str(), fmt, &a, &b) == 2) { g_lay.carOff[k][0] = a; g_lay.carOff[k][1] = b; }
					}
				}
				else if (line.rfind("foot_", 0) == 0) {
					for (int k = 0; k < kFootEls; ++k) {
						char fmt[48];
						std::snprintf(fmt, sizeof(fmt), "foot_%s = %%lf %%lf", kFootNames[k]);
						if (std::sscanf(line.c_str(), fmt, &a, &b) == 2) { g_lay.footOff[k][0] = a; g_lay.footOff[k][1] = b; }
					}
				}
				else if (line.rfind("native ", 0) == 0) {
					char name[96] = {};
					if (std::sscanf(line.c_str(), "native %95s = %lf %lf", name, &a, &b) == 3) g_lay.natOff[name] = { a, b };
				}
				else if (std::sscanf(line.c_str(), "scanner_follow = %lf %lf", &a, &b) == 2) { g_lay.fx = a; g_lay.fy = b; }
				else if (std::sscanf(line.c_str(), "foot = %lf %lf", &a, &b) == 2) { g_lay.fpx = a; g_lay.fpy = b; g_lay.haveFoot = true; }
				else if (std::sscanf(line.c_str(), "extras = %lf %lf", &a, &b) == 2) { g_lay.eox = a; g_lay.eoy = b; }
				else if (std::sscanf(line.c_str(), "scanner_status = %lf %lf", &a, &b) == 2) { g_lay.tx = a; g_lay.ty = b; }
				else if (std::sscanf(line.c_str(), "scanner_key = %lf %lf", &a, &b) == 2) {
					g_lay.sx = a; g_lay.sy = b; g_lay.scannerOld = false;
				}
				else if (std::sscanf(line.c_str(), "scanner_call = %lf %lf", &a, &b) == 2) {
					g_lay.sx = a; g_lay.sy = b; g_lay.scannerOld = true;
				}
				else if (std::sscanf(line.c_str(), "gearbox = %lf %lf", &a, &b) == 2) {
					g_lay.gx = a; g_lay.gy = b; g_lay.haveGearBox = true;
				}
				else if (std::sscanf(line.c_str(), "gearup = %lf %lf", &a, &b) == 2) { g_lay.oldX[0] = a; g_lay.oldY[0] = b; g_lay.oldRows = true; }
				else if (std::sscanf(line.c_str(), "geardown = %lf %lf", &a, &b) == 2) { g_lay.oldX[1] = a; g_lay.oldY[1] = b; g_lay.oldRows = true; }
				else if (std::sscanf(line.c_str(), "hover = %lf %lf", &a, &b) == 2) { g_lay.oldX[2] = a; g_lay.oldY[2] = b; g_lay.oldRows = true; }
				else if (std::sscanf(line.c_str(), "row%d = %lf %lf", &i, &a, &b) == 3 && i >= 0 && i < 5) {
					row[i][0] = a; row[i][1] = b; ++rows;
				}
			}
			if (rows == 5) {
				// The first editor's rows: Accelerate, Brake, Gear+ (2), Gear- (3), Hover (4).
				g_lay.cx = row[1][0] + 40.0; g_lay.cy = row[1][1] + 15.0; g_lay.d = 60.0; g_lay.haveCluster = true;
				for (int k = 0; k < 3; ++k) { g_lay.oldX[k] = row[2 + k][0]; g_lay.oldY[k] = row[2 + k][1]; }
				g_lay.oldRows = true;
				g_lay.haveColumn = false;
			}
			if (g_lay.oldRows) g_lay.haveColumn = false;
			if (haveAttitude && !haveAttText) {
				// Before the split the readout rode inside the instrument at (0, -106), 0.65 of its size: keep it there.
				g_lay.attitudeTextX=g_lay.attitudeX; g_lay.attitudeTextY=g_lay.attitudeY-106.0*g_lay.attitudeSize;
				g_lay.attitudeTextSize=g_lay.attitudeSize;
			}
			logger::Write("Hover UI: layout read (cluster %d, column %d, gear box %d, earlier rows %d)", g_lay.haveCluster, g_lay.haveColumn, g_lay.haveGearBox,
				g_lay.oldRows);
		}

        void LoadLayout()  // caller holds g_lay.lock
        {
            std::istringstream preset(huddefaults::Layout);
            ReadLayout(preset);
            std::ifstream saved(IniPath());
            if(saved)ReadLayout(saved); // existing users keep their saved overrides
            // No separate scanner route yet: it starts as a copy of the plain one, so nothing moves on the first load.
            if(!g_lay.haveScanRoute){g_lay.routeSX=g_lay.routeX;g_lay.routeSY=g_lay.routeY;g_lay.routeSSize=g_lay.routeSize;g_lay.haveScanRoute=true;}
            if(!g_lay.children.haveScan){g_lay.children.routeScan=g_lay.children.route;g_lay.children.actionsScan=g_lay.children.actions;g_lay.children.haveScan=true;}
        }

		// ---- State (main thread -> HUD update) ----
		std::atomic<bool> g_inVehicle{ false }, g_hovering{ false }, g_reset{ false }, g_accelHeld{ false };
		std::atomic<bool> g_garageHudGone{ false };  // the HUD's movie changed: the garage panel's clips went with it
		struct Context
		{
			std::mutex lock;
			bool own = false, nearOwn = false, autoOn = false, occupied = false;
			std::string occKey;
			std::string summonKey, followKey, useKey, status, autoLine, summonLabel, coverLabel, autoKey, lifebar;
			std::string planLine; unsigned long long planLineAt = 0;  // the plan ledger line (test builds), shown while fresh
			std::string rows[kMaxRows];
			int rowCount = 0;
			std::string vbarName;  // the vehicle bar under the game's enemy bar (empty: hidden)
			float vbarShare = 0;
		} g_ctx;
		std::atomic<int> g_gear{ 2 };
		// Main thread -> HUD: the health of the vehicle you are in (or your own, on foot), and since when Steal is held.
		std::atomic<float> g_vehShare{ 1.0f };
		std::atomic<bool> g_vehKnown{ false }, g_vehWrecked{ false };
		std::atomic<ULONGLONG> g_stealSince{ 0 };
		std::mutex g_keyLock;
		std::string g_accelName = "W", g_brakeName = "S";

		// ---- HUD side (only touched inside the HUD menu's update) ----
		using Update_t = void (*)(uptr);
		Update_t g_original = nullptr;
		using Advance_t = float (*)(uptr, float, int, bool);
		Advance_t g_advanceOriginal = nullptr;
		std::atomic<uptr> g_hudMenu{ 0 }, g_hudMovie{ 0 };
		// The movie's scalar deleting destructor (MovieImpl vtable slot 0, FUN_143198DC0(this, flags): dtor
		// FUN_143189D20, then free when flags & 1). Back at the main menu the HUD movie is destroyed; our menu pointer
		// and values stayed behind and the next load touched them (2026-10-17 17:26: crash on menu -> load / new game,
		// nothing logged). Now its death forgets them.
		using MovieDtor_t = void* (*)(uptr, unsigned);
		MovieDtor_t g_movieDtorOriginal = nullptr;
		// Layout defaults from the player's screenshot, in units of the native [E] button's height (32 px there).
		constexpr double kShotE = 32.0, kShotBarRight = 311.0, kShotAboveLabel = 50.0, kShotRow = 30.0;
		struct Ui
		{
			uptr movie = 0;
			Value widget;              // HUDVehicle_mc
			bool built = false, failed = false;
			// The rover widget's own clips (not ours), with where the game put them (the nudges add to that).
			struct Nat
			{
				Value clip;
				std::string name;
				double bx = 0, by = 0, alpha = 1.0;
				bool dimmed = false;
			};
			static constexpr int kMaxNat = 32;
			Nat nat[kMaxNat];
			int natCount = 0;
		} g_ui;
		unsigned g_calls = 0;
		ULONGLONG g_lastReport = 0;

		void DropHud(bool release);
		void DropAttitude(bool release);
		void Drop(bool release)
		{
			for (int i = 0; i < g_ui.natCount; ++i) {
				auto& n = g_ui.nat[i];
				if (release && IsObject(n.clip)) {
					// The same movie stays: put the game's clip back where it was, so the next build reads its own place.
					SetMember(n.clip, "x", Num(n.bx));
					SetMember(n.clip, "y", Num(n.by));
					if (n.dimmed) SetMember(n.clip, "alpha", Num(n.alpha));
					Release(n.clip);
				}
				n = Ui::Nat{};
			}
			g_ui.natCount = 0;
			if (release) Release(g_ui.widget);
			g_ui.widget = Value{};
			DropHud(release);
			DropAttitude(release);
			g_ui.built = false;
		}

		bool GetNumber(const Value& o, const char* name, double& out)
		{
			Value v;
			if (!GetMember(o, name, &v)) return false;
			const int t = v.type & 0x8F;
			bool ok = true;
			if (t == kNumber) out = v.number;
			else if (t == 3) out = double(static_cast<std::int32_t>(v.raw));
			else if (t == 4) out = double(static_cast<std::uint32_t>(v.raw));
			else ok = false;
			Release(v);
			return ok;
		}

		// A string member (managed strings hold a pointer to the text pointer).
		std::string GetString(const Value& o, const char* name)
		{
			Value v;
			std::string s;
			if (GetMember(o, name, &v) && (v.type & 0x8F) == kString) {
				const char* p = (v.type & kManaged) ? *reinterpret_cast<const char* const*>(v.string) : v.string;
				if (p) s = p;
			}
			Release(v);
			return s;
		}

		// The rover widget's own clips (the Exit button and the rest): each one can be nudged in the editor.
		void FindNatives()
		{
			double count = 0;
			if (!GetNumber(g_ui.widget, "numChildren", count)) return;
			std::vector<std::string> names;
			for (int i = 0; i < int(count) && g_ui.natCount < Ui::kMaxNat; ++i) {
				auto& n = g_ui.nat[g_ui.natCount];
				const Value args[1] = { Num(i) };
				if (!InvokeR(g_ui.widget, "getChildAt", args, 1, &n.clip) || !IsObject(n.clip)) {
					Release(n.clip);
					continue;
				}
				n.name = GetString(n.clip, "name");
				if (n.name.rfind("sv_", 0) == 0) {
					Release(n.clip);
					n = Ui::Nat{};
					continue;
				}
				if (n.name.empty()) {
					char t[24];
					std::snprintf(t, sizeof(t), "child%d", i);
					n.name = t;
				}
				GetNumber(n.clip, "x", n.bx);
				GetNumber(n.clip, "y", n.by);
				names.push_back(n.name);
				logger::Write("Hover UI: rover widget clip %d '%s' at (%.1f, %.1f)", i, n.name.c_str(), n.bx, n.by);
				++g_ui.natCount;
			}
			std::lock_guard lk(g_lay.lock);
			g_lay.natNames = names;
		}

		bool Build(uptr menu)
		{
			const Value& root = *reinterpret_cast<const Value*>(menu + 0x58);
			if (!IsObject(root)) return false;
			Value meters;
			if (!GetMember(root, "RightMeters_mc", &meters) || !IsObject(meters)) {
				Release(meters);
				logger::Write("Hover UI: root.RightMeters_mc not found");
				return false;
			}
			const bool okWidget = GetMember(meters, "HUDVehicle_mc", &g_ui.widget) && IsObject(g_ui.widget);
			Release(meters);
			if (!okWidget) {
				logger::Write("Hover UI: RightMeters_mc.HUDVehicle_mc not found");
				return false;
			}
			FindNatives();
			g_ui.built = true;
			return true;
		}

		void KeyBox(const Value& b, double& px, double& py, double& pw, double& ph)
		{
			Value pc;
			px = py = pw = ph = 0;
			if (GetMember(b, "PCButton_mc", &pc) && IsObject(pc)) {
				GetNumber(pc, "x", px);
				GetNumber(pc, "y", py);
				GetNumber(pc, "width", pw);
				GetNumber(pc, "height", ph);
			}
			Release(pc);
		}

		// Places a key button so that its key box is centred on (x, y), with its label centred under (or above) the key.
		// MinimalButton's public clips: PCButton_mc (the key box) and Label_mc (LabelInstance_mc.Label_tf); the button's
		// own alignment only moves LabelInstance_mc inside Label_mc, so moving Label_mc sticks.
		// The rendered bounds of a clip in the button's coordinates (AS3 getBounds(button)).
		bool BoundsIn(const Value& clip, const Value& space, double& x, double& y, double& w, double& h)
		{
			Value rect;
			const Value args[1] = { Arg(space) };
			bool ok = InvokeR(clip, "getBounds", args, 1, &rect) && IsObject(rect);
			ok = ok && GetNumber(rect, "x", x) && GetNumber(rect, "y", y) && GetNumber(rect, "width", w) && GetNumber(rect, "height", h);
			Release(rect);
			return ok;
		}

		// Places a key button so that its key box is centred on (x, y), with its label centred under (or above) the key,
		// 3 px away, measured from the label's rendered bounds (MinimalButton's public Label_mc; the button's own
		// alignment only moves LabelInstance_mc inside it, so moving Label_mc sticks).
		void PlaceButtonKey(const Value& b, double x, double y, bool above, double scale = OverlayScale());

		void PlaceButtonKey(const Value& b, double x, double y, bool above, double scale)
		{
			double px, py, pw, ph;
			KeyBox(b, px, py, pw, ph);
			// the key box is measured in the button's own (unscaled) space; a scaled button lands it at scale * that
			SetMember(b, "scaleX", Num(scale));
			SetMember(b, "scaleY", Num(scale));
			SetMember(b, "x", Num(x - scale * (px + pw / 2.0)));
			SetMember(b, "y", Num(y - scale * (py + ph / 2.0)));
			Value lab;
			double bx, by, bw, bh, lx = 0, ly = 0;
			if (GetMember(b, "Label_mc", &lab) && IsObject(lab) && BoundsIn(lab, b, bx, by, bw, bh) && bw > 0.0) {
				GetNumber(lab, "x", lx);
				GetNumber(lab, "y", ly);
				const double gap = 3.0;
				const double wantTop = above ? py - gap - bh : py + ph + gap;
				SetMember(lab, "x", Num(lx + (px + pw / 2.0) - (bx + bw / 2.0)));
				SetMember(lab, "y", Num(ly + wantTop - by));
			}
			Release(lab);
		}

		// The game's own clips in the rover widget: the player's nudges, and the exit button shown only while teaching.
		void Layout()
		{
			bool edit;
			int sel;
			{
				std::lock_guard lk(g_lay.lock);
				edit = g_lay.edit;
				sel = g_lay.sel;
			}
			const bool blinkOff = edit && (GetTickCount64() / 300) % 2 == 0;
			// The widget's own clips: where the game put them plus their nudges.
			for (int i = 0; i < g_ui.natCount; ++i) {
				auto& n = g_ui.nat[i];
				if (!IsObject(n.clip)) continue;
				double ox = 0, oy = 0;
				{
					std::lock_guard lk(g_lay.lock);
					if (auto it = g_lay.natOff.find(n.name); it != g_lay.natOff.end()) { ox = it->second.first; oy = it->second.second; }
				}
				if (ox != 0.0 || oy != 0.0 || edit) {
					SetMember(n.clip, "x", Num(n.bx + ox));
					SetMember(n.clip, "y", Num(n.by + oy));
				}
				const bool picked = sel == kSelAll || sel == kSelNative + i;
				const bool hide = n.name == "GetUpButton_mc" && !(BasicsVisible() && !g_vehWrecked && !passenger::RidingVehicle());
				if (hide || (blinkOff && picked)) {
					if (!n.dimmed) {
						GetNumber(n.clip, "alpha", n.alpha);
						n.dimmed = true;
					}
					SetMember(n.clip, "alpha", Num(hide ? 0.0 : n.alpha * 0.35));
				}
				else if (n.dimmed) {
					SetMember(n.clip, "alpha", Num(n.alpha));
					n.dimmed = false;
				}
			}
		}

		void WorkVehicleBar(uptr menu, uptr movie);
		void RunHud(uptr menu, uptr movie);
		void UpdateDetour(uptr menu)
		{
			g_original(menu);
			g_hudMovie.store(*reinterpret_cast<uptr*>(menu + 0x88));
			if (g_hudMenu.exchange(menu) != menu) logger::Write("Hover UI: HUD menu %p (movie %p)", reinterpret_cast<void*>(menu), *reinterpret_cast<void**>(menu + 0x88));
		}

		void RenderAttitude(uptr menu, uptr movie);

		void Work(uptr menu)
		{
			++g_calls;
			const ULONGLONG now = GetTickCount64();
			if (now - g_lastReport >= 60000) {
				if (!g_lastReport) logger::Write("Hover UI: HUD movie advances on thread %lu", GetCurrentThreadId());
				g_lastReport = now;
				if (logger::Verbose()) logger::Write("Hover UI: HUD movie advanced %u times in the last minute", g_calls);
				g_calls = 0;
			}
			__try {
				const uptr movie = *reinterpret_cast<uptr*>(menu + 0x88);
				if (movie != g_ui.movie) {
					Drop(false);  // the old movie (and its value list) is gone: forget, never release
					g_garageHudGone = true;
					g_ui.movie = movie;
					g_ui.failed = false;
				}
				else if (g_reset.exchange(false)) {
					Drop(true);   // same movie: release properly and rebuild
					g_ui.failed = false;
				}
				if (!movie || g_ui.failed) return;
				RenderCommands(menu,movie,false);
				RenderAttitude(menu, movie);
				WorkVehicleBar(menu, movie);
				RunHud(menu, movie);
				if (!g_ui.built && !(g_inVehicle.load() && Build(menu))) {
					if (g_inVehicle.load()) g_ui.failed = !g_ui.built;
					return;
				}
				if (g_inVehicle.load()) Layout();
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				g_ui.failed = true;
				logger::Write("Hover UI: exception 0x%08lX in the HUD update; native buttons disabled until the next load", GetExceptionCode());
			}
		}


		// ---- Scanner (MonocleMenu, monoclemenu.swf): the rover call button ----
		// MonocleMenu vtable 0x144C84D70 (RTTI .?AVMonocleMenu@@): slot 8 = its ProcessMessage (FUN_1415F9080), which
		// runs when the scanner opens; it tells which movie is the scanner's. The button is a BasicButton on the
		// scanner's root, its key box showing the call key (SetText), positioned with F7 while the scanner is open.
		constexpr std::uint32_t kRvaMonoVtbl = 0x04C84D70, kRvaMonoMessage = 0x015F9080;
		constexpr int kSlotMessage = 8;
		using Message_t = std::uint64_t (*)(uptr, void*);
		Message_t g_monoOriginal = nullptr;
		std::atomic<uptr> g_monoMenu{ 0 }, g_monoMovie{ 0 };
		std::atomic<ULONGLONG> g_monoSeen{ 0 };  // last scanner frame (the scanner counts as open for 300 ms after)
		std::atomic<bool> g_callAvail{ false }, g_followOn{ false };
		std::atomic<int> g_status{ 0 };  // 0 idle, 1 summoning, 2 following
		std::mutex g_callLock;
		std::string g_callKey = "N", g_followKey = "U";
		std::mutex g_scanLock;
		std::string g_placeName;
		ULONGLONG g_placeAt = 0;
		double g_placeDistance = 0;
		ScannerPick g_pick;
		std::string g_routeText;
		std::string g_routeSkipKey,g_routeClearKey,g_routeRetryKey;
		std::string g_scanText;  // the scanner screen status box text
        bool g_targetLocation=false,g_targetActor=false,g_targetHostile=false,g_targetExact=false,g_targetSavedSpot=false;
        ULONGLONG g_targetHintsAt=0;

		bool TransformPoint(uptr movie, const Value& space, const char* method, double& x, double& y)
		{
			Value point, result;
			const Value coords[] = { Num(x), Num(y) };
			bool ok = false;
			if (IsObject(space) && CreateObject(movie, &point, "flash.geom.Point", coords, 2)) {
				const Value args[] = { Arg(point) };
				ok = InvokeR(space, method, args, 1, &result) && IsObject(result) &&
					GetNumber(result, "x", x) && GetNumber(result, "y", y) && std::isfinite(x) && std::isfinite(y);
			}
			Release(result); Release(point);
			return ok;
		}
		struct MonoEl;
		std::uint64_t MonoMessageDetour(uptr menu, void* msg)
		{
			const auto r = g_monoOriginal(menu, msg);
			g_monoMovie.store(*reinterpret_cast<uptr*>(menu + 0x88));
			if (g_monoMenu.exchange(menu) != menu) logger::Write("Hover UI: scanner menu %p", reinterpret_cast<void*>(menu));
			return r;
		}

		bool ScannerOpen() { return GetTickCount64() - g_monoSeen.load() < 300; }

		// Vehicle settings and controls inside Gameplay Options (2026-10-22).
		// pausemenu.swf / mainmenu.swf: root.SettingsPanel_mc (Shared.Components.SystemPanels.SettingsPanel) fills
		// CategoryPanel_mc.CategoryList_mc from the data model SettingsCategoriesData and OptionsPanel_mc.OptionsList_mc from
		// Gameplay uses PEOPanel_mc.OptionsList_mc and PEOData.aGeneralSettingsList.
		// Our rows join the live gameplay entries; no extra category is added. The data model is
		// reached through public members only: root.loaderInfo.applicationDomain.getDefinition("Shared.AS3.Data.BSUIDataManager")
		// .GetDataFromClient("PEOData").data. The panel sends SettingsPanel_CheckBoxChanged / _OpenCategory /
		// _ResetToDefaults to the game through AutoRegisterEvent<TUIEventDispatcher<...>> (vtable slot 1 (this, GFx::Value*
		// event), FUN_14152DF90 / 14152D810 / 14152DD10); ours are handled here and never reach the game.
		constexpr std::uint32_t kRvaPauseVtbl = 0x04C909A8, kRvaPauseMessage = 0x01669060;  // PauseMenu (RTTI .?AVPauseMenu@@), slot 8
		constexpr std::uint32_t kRvaMainVtbl = 0x04D0A7F0, kRvaMainMessage = 0x01ECC710;    // MainMenu (RTTI .?AVMainMenu@@), slot 8
		constexpr std::uint32_t kRvaCheckDisp = 0x04C6EFE0, kRvaCheckFn = 0x0152DF90;
		constexpr std::uint32_t kRvaOpenDisp = 0x04C6F040, kRvaOpenFn = 0x0152D810;
		constexpr std::uint32_t kRvaResetDisp = 0x04C6F080, kRvaResetFn = 0x0152DD10;
		constexpr int kSlotDispatch = 1;
		constexpr unsigned kCategoryId = 0;                  // SettingsPanel.PEO_CATEGORY = Gameplay Options
		constexpr unsigned kOldCategoryId = 900;
		constexpr unsigned kSettingBase = 0x46560000;        // "FV": our option ids
		constexpr unsigned kControlBase = kSettingBase + 0x100;
		constexpr unsigned kRestoreControls = kControlBase + unsigned(bindings::Action::Count);
		constexpr unsigned kFeatureHeader = kSettingBase + 0x200, kControlsHeader = kFeatureHeader + 1;
		constexpr unsigned kReloadTraffic = kFeatureHeader + 2;  // "Reload traffic files" (FVO Traffic reads them on demand)
		constexpr unsigned kFlightHeader = kFeatureHeader + 3, kKeyHeader = kFeatureHeader + 4, kKeyGroups = 4;  // group headings
		constexpr std::uint32_t kRvaLinkDisp = 0x04C6F0C0, kRvaLinkFn = 0x0152CE10;
		constexpr int kCheckBox = 3;                          // SettingsOptionListEntry.SDT_CHECKBOX
		constexpr const char* kCategoryName = "Flying Vehicle Overhaul";
		using Dispatch_t = void (*)(void*, Value*);
		Message_t g_pauseOriginal = nullptr, g_mainOriginal = nullptr;
		Dispatch_t g_checkOriginal = nullptr, g_openOriginal = nullptr, g_resetOriginal = nullptr, g_linkOriginal = nullptr;
		bool g_controlsAvailable = false;
		std::atomic<uptr> g_setMenu{ 0 }, g_setMovie{ 0 };
		std::atomic<bool> g_setDirty{ false };  // our options need their values again (reset to defaults)
		struct SetState { uptr movie = 0; bool failed = false, catLogged = false, optLogged = false, noPanelLogged = false, captureUI=false; unsigned bindingGeneration=0, featureGeneration=0;
			bool ctlVisible=false, ctlLogged=false, ctlSampled=false; unsigned ctlGeneration=0; } g_set;

		std::uint64_t PauseMessageDetour(uptr menu, void* msg)
		{
			const auto r = g_pauseOriginal(menu, msg);
			g_setMovie.store(*reinterpret_cast<uptr*>(menu + 0x88));
			if (g_setMenu.exchange(menu) != menu) logger::Write("Hover UI: pause menu %p (settings: %s category)", reinterpret_cast<void*>(menu), kCategoryName);
			return r;
		}

		std::uint64_t MainMessageDetour(uptr menu, void* msg)
		{
			const auto r = g_mainOriginal(menu, msg);
			g_setMovie.store(*reinterpret_cast<uptr*>(menu + 0x88));
			if (g_setMenu.exchange(menu) != menu) logger::Write("Hover UI: main menu %p (settings: %s category)", reinterpret_cast<void*>(menu), kCategoryName);
			return r;
		}

		bool GetBoolMember(const Value& o, const char* name, bool& out)
		{
			Value v;
			const bool ok = GetMember(o, name, &v) && (v.type & 0x8F) == kBool;
			if (ok) out = v.boolean;
			Release(v);
			return ok;
		}

		// A new AS3 object of `cls` ("Object", "Array").
		bool NewObject(uptr movie, Value* out, const char* cls) { return CreateObject(movie, out, cls, nullptr, 0); }

		void SetChild(uptr movie, const Value& o, const char* name, std::initializer_list<std::pair<const char*, Value>> fields)
		{
			Value c;
			if (!NewObject(movie, &c, "Object")) return;
			for (const auto& [k, v] : fields) SetMember(c, k, v);
			SetMember(o, name, Arg(c));
			Release(c);
		}

		void SetEmptyArray(uptr movie, const Value& o, const char* name)
		{
			Value a;
			if (NewObject(movie, &a, "Array")) SetMember(o, name, Arg(a));
			Release(a);
		}

		bool OurSetting(double id)
		{
			return (id>=kSettingBase&&id<kSettingBase+unsigned(features::Id::Count)) ||
				(id>=kControlBase&&id<=kRestoreControls) || id==kFeatureHeader || id==kControlsHeader || id==kReloadTraffic ||
				id==kFlightHeader || (id>=kKeyHeader && id<kKeyHeader+kKeyGroups);
		}
		void NeutralPeoData(uptr movie,const Value& entry)
		{
			Value data;if(NewObject(movie,&data,"Object")){
				SetEmptyArray(movie,data,"aDescriptions");SetEmptyArray(movie,data,"aRewards");
				SetMember(entry,"peoData",Arg(data));
			}Release(data);
		}
		void TextOption(uptr movie,const Value& list,unsigned id,int type,const char* label,const char* description,bool enabled=true,bool indent=false)
		{
			Value entry;if(NewObject(movie,&entry,"Object")){
				SetMember(entry,"uID",Num(id));SetMember(entry,"uType",Num(type));SetMember(entry,"uCategory",Num(kCategoryId));
				SetMember(entry,"sText",Str(label));SetMember(entry,"sDescription",Str(description));SetMember(entry,"sPreview",Str(""));
				SetMember(entry,"bEnabled",Bool(enabled));SetMember(entry,"bSubSetting",Bool(indent));SetMember(entry,"bIsPEO",Bool(false));
				Value stepper;if(NewObject(movie,&stepper,"Object")){SetEmptyArray(movie,stepper,"aStepperOptions");SetMember(stepper,"uIndex",Num(0));SetMember(entry,"stepperData",Arg(stepper));}Release(stepper);
				NeutralPeoData(movie,entry);const Value push[]={Arg(entry)};Invoke(list,"push",push,1);
			}Release(entry);
		}
		bool ShowControlInMenu(bindings::Action a)
		{
			const auto idx = std::size_t(a);
			if (idx >= std::size(bindings::kDefs)) return false;
			if (bindings::kDefs[idx].layer == bindings::Layer::Placement) return false;
			if (a == bindings::Action::TakeWheel) return false;  // unused legacy key kept for saved bindings.ini only
			if (a == bindings::Action::ShowHints) return false;   // the Hints screen is gone (2026-12-26); the binding stays in bindings.ini
#ifdef FVO_RELEASE
			if (a == bindings::Action::ShipPreview) return false;  // dev/flavor hull preview hidden in player builds
#endif
			return true;
		}
		// One feature checkbox. Greyed rows keep their saved value.
		void FeatureOption(uptr movie, const Value& list, features::Id id, bool enabled, bool indent)
		{
			if (!features::InMenu(id)) return;
#ifdef FVO_LITE
			if (id != features::Id::PhysicalVtol && id != features::Id::FreeRoll && id != features::Id::FlightAssist) return;
#endif
			const auto& f = features::InfoOf(id);
			Value e;
			if (!NewObject(movie, &e, "Object")) return;
			SetMember(e, "uID", Num(double(kSettingBase + int(id))));
			SetMember(e, "uType", Num(kCheckBox));
			SetMember(e, "uCategory", Num(kCategoryId));
			SetMember(e, "sText", Str(f.label));
			SetMember(e, "sDescription", Str(f.description));
			SetMember(e, "sPreview", Str(""));
			SetMember(e, "bEnabled", Bool(enabled));
			SetMember(e, "bSubSetting", Bool(indent));
			SetMember(e, "bIsPEO", Bool(false));
			NeutralPeoData(movie,e);
			SetChild(movie, e, "checkBoxData", { { "bChecked", Bool(features::On(f.id)) }, { "bOnCustomText", Str("") }, { "bOffCustomText", Str("") } });
			SetChild(movie, e, "sliderData", { { "fValue", Num(0) }, { "sDisplayValue", Str("") } });
			{
				Value st;
				if (NewObject(movie, &st, "Object")) {
					SetEmptyArray(movie, st, "aStepperOptions");
					SetMember(st, "uIndex", Num(0));
					SetMember(e, "stepperData", Arg(st));
				}
				Release(st);
			}
			const Value push[1] = { Arg(e) };
			Invoke(list, "push", push, 1);
			Release(e);
		}

		// The settings key list (design accepted 2026-12-26). Keys the game binds itself (accelerate, brake, steer, exit,
		// activate) and the HUD editor's movement keys are not listed; they stay on the Controls page and in bindings.ini.
		enum class KeyNeeds { Always, Npc, Flight };
		struct KeyRow
		{
			int group;
			const char* name;
			const char* press;
			const char* sentence;
			KeyNeeds needs;
			int count;
			bindings::Action actions[3];
		};
		using A = bindings::Action;
		constexpr const char* kKeyGroupNames[kKeyGroups] = { "Driving", "Scanner", "On foot and passenger", "Anywhere" };
		const KeyRow kKeyRows[] = {
			{ 0, "Hover / Land", "press", "Switches between hovering and driving. In a vehicle.", KeyNeeds::Always, 1, { A::HoverToggle } },
			{ 0, "Climb", "hold", "Rises while held. In flight.", KeyNeeds::Always, 1, { A::LiftUp } },
			{ 0, "Descend", "hold", "Goes down while held. In flight.", KeyNeeds::Always, 1, { A::LiftDown } },
			{ 0, "Gear", "tap", "Changes to the next gear. In a vehicle.", KeyNeeds::Always, 1, { A::Gear } },
			{ 0, "Boost / Throttle lock", "hold / double tap", "Hold to boost. Double tap to lock the throttle. In a vehicle.", KeyNeeds::Always, 2, { A::Boost, A::ThrottleLock } },
			{ 0, "Flight assist", "press", "Turns flight assist on or off. In flight.", KeyNeeds::Flight, 1, { A::FlightAssist } },
			{ 0, "Autopilot / Cruise", "tap / double tap", "Tap for autopilot. Double tap to cruise with traffic. In a vehicle.", KeyNeeds::Always, 2, { A::AutoToggle, A::Cruise } },
			{ 1, "Set destination / Guard spot", "tap / double tap / hold", "Tap to set a destination, double tap to clear the route, hold to guard a spot. With the scanner out.", KeyNeeds::Always, 3, { A::Scanner, A::ClearRoute, A::GuardPoint } },
			{ 1, "Focus fire", "press", "Your vehicles shoot the hostile you aim at. With the scanner out.", KeyNeeds::Npc, 1, { A::FocusTarget } },
			{ 2, "Summon", "tap", "Calls your vehicle to you.", KeyNeeds::Always, 1, { A::Summon } },
			{ 2, "Follow me", "tap", "Your vehicle follows you. On foot or with the scanner.", KeyNeeds::Npc, 1, { A::Cover } },
			{ 2, "Follower vehicle", "tap / hold / double tap", "Tap: get in. Hold: get out. Tap twice on a vehicle: it becomes theirs, or is taken back.", KeyNeeds::Npc, 3, { A::FollowerOrder, A::FollowerCome, A::FollowerStance } },
			{ 2, "Board / Take control", "tap", "On foot: ride in an NPC vehicle. As a passenger: take or give back control.", KeyNeeds::Npc, 2, { A::RideAlong, A::PassengerExit } },
			{ 2, "Garage", "double tap", "Pick which of your cars Summon and Follow use. On foot.", KeyNeeds::Always, 1, { A::Garage } },
			{ 2, "Escort profile", "press", "Changes how your escorts get around. On foot or with the scanner.", KeyNeeds::Npc, 1, { A::NpcProfile } },
			{ 3, "Retry trip", "press", "Tries a held trip again.", KeyNeeds::Always, 1, { A::RetryTrip } },
			{ 3, "Skip stop", "press", "Goes on to the next stop of the route.", KeyNeeds::Always, 1, { A::SkipStop } },
			{ 3, "Navigation profile", "press", "Changes how your vehicle picks its way.", KeyNeeds::Always, 1, { A::OwnProfile } },
			{ 3, "HUD editor", "press", "Moves and resizes the HUD. Press again to save.", KeyNeeds::Always, 1, { A::HudEdit } },
		};
		bool KeyListed(bindings::Action a)
		{
#ifdef FVO_LITE
			return std::string_view(bindings::LiteSpec(a)) != "none";
#else
			(void)a;
			return true;
#endif
		}
		int KeyboardKey(bindings::Action a)
		{
			const auto slots = bindings::Slots(a, false);
			return slots.empty() ? 0 : slots[0].vk;
		}
		// The row's actions share one line while they sit on one keyboard key; a setup that split them keeps a line each.
		bool KeysShared(const KeyRow& r)
		{
			for (int i = 1; i < r.count; ++i)
				if (KeyboardKey(r.actions[i]) != KeyboardKey(r.actions[0])) return false;
			return true;
		}
		// The actions a row's rebind also changes (empty for a split or single row).
		std::vector<bindings::Action> SharedWith(bindings::Action first)
		{
			for (const auto& r : kKeyRows)
				if (r.actions[0] == first && r.count > 1 && KeysShared(r)) return { r.actions + 1, r.actions + r.count };
			return {};
		}
		void KeyList(uptr movie, const Value& list)
		{
			const bool npc = features::On(features::Id::NpcVehicles);
			const bool flight = features::On(features::Id::PhysicalVtol) || features::On(features::Id::FreeRoll);
			int heading = -1;
			for (const auto& r : kKeyRows) {
				bool enabled = r.needs == KeyNeeds::Npc ? npc : r.needs == KeyNeeds::Flight ? flight : true;
				for (int k = 0; k < r.count; ++k) {
					const auto a = r.actions[k];
					if (a == bindings::Action::Garage) enabled = enabled && features::On(features::Id::Garage);
					if (a == bindings::Action::FollowerOrder) enabled = enabled && features::On(features::Id::Followers);
				}
				const bool shared = r.count == 1 || KeysShared(r);
				for (int i = 0; i < (shared ? 1 : r.count); ++i) {
					const auto action = r.actions[i];
					if (!KeyListed(action)) continue;
					if (r.group != heading) {
						heading = r.group;
						TextOption(movie, list, kKeyHeader + unsigned(heading), 5, kKeyGroupNames[heading], "Select a key to change it.", false);
					}
					// A split row is named after each command.
					const std::string name = shared ? r.name : bindings::ActionName(action);
					const auto label = name + " (" + bindings::MenuLabel(action) + (shared ? std::string(", ") + r.press : std::string()) + ")";
					const auto help = std::string(shared ? r.sentence : bindings::ActionDescription(action)) +
						"\nRelease Select, then press a key or button. Esc cancels, Delete clears, Backspace restores the default.";
					TextOption(movie, list, kControlBase + unsigned(action), 4, label.c_str(), help.c_str(), enabled, true);
				}
			}
		}
		// Gameplay uses PEOPanel / PEOData, not the general OptionsPanel / SettingsData.
		bool OurOptions(uptr movie, Value* out)
		{
			if (!NewObject(movie, out, "Array")) return false;
			TextOption(movie,*out,kFeatureHeader,5,kCategoryName,"Vehicle gameplay and display settings.",false);
			// The same groups as the installer (design accepted 2026-12-26); indented rows grey out with their parent.
			using F = features::Id;
			const bool npc = features::On(F::NpcVehicles), damage = features::On(F::VehicleDamage);
			const bool flight = features::On(F::PhysicalVtol) || features::On(F::FreeRoll);
			FeatureOption(movie, *out, F::NpcVehicles, true, false);
			FeatureOption(movie, *out, F::CombatAi, npc, true);
			FeatureOption(movie, *out, F::Followers, npc, true);
			FeatureOption(movie, *out, F::VehicleDamage, true, false);
			FeatureOption(movie, *out, F::HealthBars, damage, true);
			TextOption(movie,*out,kFlightHeader,5,"Advanced flight","Flight options for your vehicle.",false);
			FeatureOption(movie, *out, F::PhysicalVtol, true, true);
			FeatureOption(movie, *out, F::FreeRoll, true, true);
			FeatureOption(movie, *out, F::FlightAssist, flight, true);
			FeatureOption(movie, *out, F::StatusCard, true, false);
			FeatureOption(movie, *out, F::Garage, true, false);
			// FVO Traffic reads its route files once at start; this re-reads them after hand edits (2026-10-29, the user: "an update button
			// in the menu whenever we need it updated"). The map route editor's own saves reload by themselves.
			if (trafficpool::AddonAttached())
				TextOption(movie,*out,kReloadTraffic,4,"Reload traffic files","Re-reads the route files in Data\\SFSE\\Plugins\\FVO_Traffic after you edit them. Changes made in the map route editor apply by themselves.");
			// A remap hook does not guarantee a compatible Controls movie. Keep Gameplay links independently accessible.
			if(g_controlsAvailable){
				TextOption(movie,*out,kControlsHeader,5,"Vehicle controls","Select an action, then press its new key or controller button.",false);
				KeyList(movie, *out);
				TextOption(movie,*out,kRestoreControls,4,"Restore default keys","Restores all vehicle keys on the device you are using. The other device keeps its keys.");
			}
			return true;
		}

		// The game's own option array (all categories opened so far), through the public data model.
		bool GameOptions(const Value& root, Value* out)
		{
			Value li, domain, cls, provider, data;
			const Value name[1] = { Str("Shared.AS3.Data.BSUIDataManager") };
			const Value model[1] = { Str("PEOData") };
			const bool ok = GetMember(root, "loaderInfo", &li) && IsObject(li) && GetMember(li, "applicationDomain", &domain) && IsObject(domain) &&
				InvokeR(domain, "getDefinition", name, 1, &cls) && IsObject(cls) && InvokeR(cls, "GetDataFromClient", model, 1, &provider) && IsObject(provider) &&
				GetMember(provider, "data", &data) && IsObject(data) && GetMember(data, "aGeneralSettingsList", out) && IsObject(*out);
			Release(data); Release(provider); Release(cls); Release(domain); Release(li);
			return ok;
		}

		// A GFx string value's text (managed strings hold a pointer to the text pointer).
		std::string StringOf(const Value& v)
		{
			if ((v.type & 0x8F) != kString) return {};
			const char* p = (v.type & kManaged) ? *reinterpret_cast<const char* const*>(v.string) : v.string;
			return p ? p : "";
		}
		// row.<binding>.<array>.join("|") split: the names a row shows for one slot.
		std::vector<std::string> SlotNames(const Value& row, const char* binding, const char* array)
		{
			std::vector<std::string> out;
			Value b, a, joined;
			const Value sep[] = { Str("|") };
			if (GetMember(row, binding, &b) && IsObject(b) && GetMember(b, array, &a) && IsObject(a) && InvokeR(a, "join", sep, 1, &joined)) {
				const auto text = StringOf(joined);
				for (std::size_t at = 0; !text.empty();) {
					const auto bar = text.find('|', at);
					out.push_back(text.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
					if (bar == std::string::npos) break;
					at = bar + 1;
				}
			}
			Release(joined); Release(a); Release(b);
			return out;
		}
		void PushStrings(uptr movie, const Value& o, const char* name, const std::vector<std::string>& items)
		{
			Value a;
			if (NewObject(movie, &a, "Array")) {
				for (const auto& t : items) { const Value push[] = { Str(t.c_str()) }; Invoke(a, "push", push, 1); }
				SetMember(o, name, Arg(a));
			}
			Release(a);
		}

		// The mod's controls under their own header on the game's Controls page (controlspage.h). The rows show the game's own
		// names for keys and buttons, learnt from its rows (their control-map binding -> what they show); our labels otherwise.
		struct NativeNames { std::map<int, std::string> keys; std::map<std::uint32_t, std::string> pads; };
		std::string NameOf(const NativeNames& n, const bindlogic::Input& in)
		{
			if (in.vk) { const auto it = n.keys.find(in.vk); return it != n.keys.end() ? it->second : bindlogic::KeyLabel(in.vk); }
			const auto it = n.pads.find(in.pad);
			return it != n.pads.end() ? it->second : bindings::PadName(in.pad);
		}
		// action < 0: the header (divider) row.
		void OurControlRow(uptr movie, const Value& list, const NativeNames& names, int action, bool pad, double category, double sort)
		{
			Value e;
			if (!NewObject(movie, &e, "Object")) return;
			const bool divider = action < 0;
			SetMember(e, "sInputName", Str(divider ? "" : bindings::EventName(bindings::Action(action))));
			SetMember(e, "sContextName", Str(controlspage::kContextName));
			SetMember(e, "uContextID", Num(controlspage::kContextId));
			SetMember(e, "uCategory", Num(category));
			SetMember(e, "uSortIndex", Num(sort));
			SetMember(e, "bIsDivider", Bool(divider));
			SetMember(e, "bRequired", Bool(false));
			SetMember(e, "bGamepadEntry", Bool(pad));
			SetMember(e, "bReadOnly", Bool(divider));
			const auto slots = divider ? std::vector<bindlogic::Input>{} : bindings::Slots(bindings::Action(action), pad);
			for (int s = 0; s < 2; ++s) {
				Value b;
				if (!NewObject(movie, &b, "Object")) continue;
				std::vector<std::string> shown;
				if (std::size_t(s) < slots.size()) {
					const auto& in = slots[std::size_t(s)];
					if (in.mod) shown.push_back(NameOf(names, { 0, in.mod, 0 }));
					shown.push_back(NameOf(names, in));
				}
				PushStrings(movie, b, "aButtonName", pad ? shown : std::vector<std::string>{});
				PushStrings(movie, b, "aPCKeyName", pad ? std::vector<std::string>{} : shown);
				SetMember(e, s ? "AltBinding" : "MainBinding", Arg(b));
				Release(b);
			}
			const Value push[] = { Arg(e) };
			Invoke(list, "push", push, 1);
			Release(e);
		}
		std::string JoinNames(const std::vector<std::string>& v) { std::string t; for (const auto& x : v) { if (!t.empty()) t += ","; t += x; } return t; }
		void ControlsPageWork(uptr movie, const Value& panel)
		{
			Value cp, list;
			bool shown = false;
			const bool ok = controlspage::Installed() && GetMember(panel, "ControlsPanel_mc", &cp) && IsObject(cp) && GetBoolMember(cp, "visible", shown) && shown &&
				GetMember(cp, "ControlsList_mc", &list) && IsObject(list);
			g_set.ctlVisible = ok;
			double count = 0;
			if (ok) GetNumber(list, "entryCount", count);
			Value all;
			if (ok && count > 0 && NewObject(movie, &all, "Array")) {
				bool haveOurs = false, anyPad = false, anyKbm = false;
				double category = 0, sort = 0;
				NativeNames names;
				for (int i = 0; i < int(count); ++i) {
					Value e;
					const Value at[] = { Num(i) };
					if (InvokeR(list, "GetDataForEntry", at, 1, &e) && IsObject(e)) {
						const auto ctx = GetString(e, "sContextName"), ev = GetString(e, "sInputName");
						if (ctx == controlspage::kContextName) haveOurs = true;
						else {
							bool gp = false, div = false;
							GetBoolMember(e, "bGamepadEntry", gp);
							GetBoolMember(e, "bIsDivider", div);
							(gp ? anyPad : anyKbm) = true;
							double c = 0, so = 0;
							if (!div && GetNumber(e, "uCategory", c)) category = c;
							if (GetNumber(e, "uSortIndex", so)) sort = std::max(sort, so);
							const auto mainNames = SlotNames(e, "MainBinding", gp ? "aButtonName" : "aPCKeyName");
							if (!div && mainNames.size() == 1 && !mainNames[0].empty()) {
								if (gp) { if (const auto bit = bindlogic::GamePadBit(controlmap::PadFor(ctx.c_str(), ev.c_str()))) names.pads.emplace(bit, mainNames[0]); }
								else if (const int vk = controlmap::KeyFor(ctx.c_str(), ev.c_str(), 0)) names.keys.emplace(vk, mainNames[0]);
							}
							// Evidence for the first test: what the game's dividers and first rows hold.
							if (!g_set.ctlSampled && (div || i < 3)) {
								double id = 0;
								bool req = false, ro = false;
								GetNumber(e, "uContextID", id);
								GetBoolMember(e, "bRequired", req);
								GetBoolMember(e, "bReadOnly", ro);
								logger::Write("Controls page: native row %d: divider %d pad %d ctx '%s' (0x%X) event '%s' cat %.0f sort %.0f req %d ro %d main [%s|%s] alt [%s|%s]", i, div, gp,
									ctx.c_str(), unsigned(id), ev.c_str(), c, so, req, ro, JoinNames(SlotNames(e, "MainBinding", "aPCKeyName")).c_str(),
									JoinNames(SlotNames(e, "MainBinding", "aButtonName")).c_str(), JoinNames(SlotNames(e, "AltBinding", "aPCKeyName")).c_str(),
									JoinNames(SlotNames(e, "AltBinding", "aButtonName")).c_str());
							}
							const Value push[] = { Arg(e) };
							Invoke(all, "push", push, 1);
						}
					}
					Release(e);
				}
				if (!g_set.ctlSampled) {
					g_set.ctlSampled = true;
					logger::Write("Controls page: %d native rows (keyboard %d, controller %d); learnt %zu key and %zu button names", int(count), anyKbm, anyPad, names.keys.size(), names.pads.size());
				}
				if (!haveOurs || g_set.ctlGeneration != bindings::Generation()) {
					int k = 0;
					for (const bool pad : { false, true }) {
						if (pad ? !anyPad : !anyKbm) continue;
						OurControlRow(movie, all, names, -1, pad, category, sort + ++k);
						for (int a = 0; a < int(bindings::Action::Count); ++a) {
							if (!ShowControlInMenu(bindings::Action(a))) continue;
							OurControlRow(movie, all, names, a, pad, category, sort + ++k);
						}
					}
					double selection = 0;
					GetNumber(list, "selectedIndex", selection);
					const Value init[] = { Arg(all) };
					Invoke(list, "InitializeEntries", init, 1);
					SetMember(list, "selectedIndex", Num(std::max(0.0, selection)));
					g_set.ctlGeneration = bindings::Generation();
					if (!g_set.ctlLogged) { g_set.ctlLogged = true; logger::Write("Hover UI: settings: vehicle controls added to the Controls page under %s", controlspage::kContextName); }
				}
			}
			Release(all); Release(list); Release(cp);
		}

		void SettingsWorkBody(uptr menu, uptr movie)
		{
			if (movie != g_set.movie) g_set = SetState{ movie };
			if (g_set.failed) return;
			const Value& root = *reinterpret_cast<const Value*>(menu + 0x58);
			if (!IsObject(root)) return;
			Value panel, catPanel, catList, optPanel, optList;
			bool visible = false, gameplayVisible = false;
			if (!GetMember(root,"SettingsPanel_mc",&panel)||!IsObject(panel)) {Release(panel);bindings::CancelCapture();return;}
			const bool ready=GetBoolMember(panel,"visible",visible)&&visible&&
				GetMember(panel,"CategoryPanel_mc",&catPanel)&&IsObject(catPanel)&&
				GetMember(catPanel,"CategoryList_mc",&catList)&&IsObject(catList)&&
				GetMember(panel,"PEOPanel_mc",&optPanel)&&IsObject(optPanel)&&
				GetMember(optPanel,"OptionsList_mc",&optList)&&IsObject(optList);
			if(ready){
				// Remove only our obsolete category; retain every game/other-mod entry.
				if(!g_set.catLogged){
				double count=0;GetNumber(catList,"entryCount",count);
				bool oldCategory=false;Value categories;
				if(NewObject(movie,&categories,"Array")){
					for(int i=0;i<int(count);++i){
						Value entry;const Value at[]={Num(i)};double id=-1;
						if(InvokeR(catList,"GetDataForEntry",at,1,&entry)&&IsObject(entry)){
							GetNumber(entry,"uID",id);
							if(id==kOldCategoryId)oldCategory=true;
							else {const Value push[]={Arg(entry)};Invoke(categories,"push",push,1);}
						}Release(entry);
					}
					if(oldCategory){const Value init[]={Arg(categories)};Invoke(catList,"InitializeEntries",init,1);}
				}Release(categories);g_set.catLogged=true;
				}
				Value selected;double selectedId=-1;
				if(GetMember(catList,"selectedEntry",&selected)&&IsObject(selected))GetNumber(selected,"uID",selectedId);
				Release(selected);
				GetBoolMember(optPanel,"visible",gameplayVisible);
				gameplayVisible=gameplayVisible&&selectedId==kCategoryId;
			}
			if(!gameplayVisible)bindings::CancelCapture();
			else {
				bindings::CaptureTick();
				bool capture=bindings::Capturing();
				if(capture!=g_set.captureUI){SetMember(panel,"remappingControl",Bool(capture));g_set.captureUI=capture;}
				double count=0;GetNumber(optList,"entryCount",count);
				bool haveOurs=false;
				for(int i=0;i<int(count);++i){Value entry;const Value at[]={Num(i)};double id=-1;
					if(InvokeR(optList,"GetDataForEntry",at,1,&entry)&&IsObject(entry))GetNumber(entry,"uID",id);
					haveOurs=haveOurs||id==kFeatureHeader;Release(entry);
				}
				const auto bindingGeneration=bindings::Generation(), featureGeneration=features::Generation();
				const bool dirty=g_setDirty.exchange(false)||g_set.bindingGeneration!=bindingGeneration||g_set.featureGeneration!=featureGeneration;
				if(!haveOurs||dirty){
					Value all,ours;
					if(NewObject(movie,&all,"Array")&&OurOptions(movie,&ours)){
						// Copy the live list so entries injected by other mods survive.
						for(int i=0;i<int(count);++i){Value entry;const Value at[]={Num(i)};double id=-1;
							if(InvokeR(optList,"GetDataForEntry",at,1,&entry)&&IsObject(entry)){
								GetNumber(entry,"uID",id);if(!OurSetting(id)){const Value push[]={Arg(entry)};Invoke(all,"push",push,1);}
							}Release(entry);
						}
						// If the native provider has not arrived yet, wait for it; never
						// replace the gameplay screen with only the mod's options.
						Value native;
						bool haveNative=count>0;
						if(!haveNative&&GameOptions(root,&native)){double nativeCount=0;haveNative=GetNumber(native,"length",nativeCount)&&nativeCount>0;}
						if(haveNative){
							const Value append[]={Arg(ours)};Value merged;
							if(InvokeR(count==0&&IsObject(native)?native:all,"concat",append,1,&merged)&&IsObject(merged)){
								double selection=0;GetNumber(optList,"selectedIndex",selection);
								const Value init[]={Arg(merged)};Invoke(optList,"InitializeEntries",init,1);
								SetMember(optList,"selectedIndex",Num(std::max(0.0,selection)));
								g_set.bindingGeneration=bindings::Generation();g_set.featureGeneration=featureGeneration;
								if(!g_set.optLogged){g_set.optLogged=true;logger::Write("Hover UI: settings: vehicle options added inside Gameplay Options; controls %s",g_controlsAvailable?"on":"off (link hook unavailable)");}
							}Release(merged);
						}Release(native);
					}Release(ours);Release(all);
				}
			}
			if (visible) ControlsPageWork(movie, panel);
			else g_set.ctlVisible = false;
			// Release a capture modal even when Back / menu closure changed panels.
			if(!gameplayVisible&&g_set.captureUI){SetMember(panel,"remappingControl",Bool(false));g_set.captureUI=false;}
			Release(optList);Release(optPanel);Release(catList);Release(catPanel);Release(panel);
		}

		void SettingsWork(uptr menu, uptr movie)
		{
			__try {
				SettingsWorkBody(menu, movie);
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				g_set.failed = true;
				bindings::CancelCapture();
				logger::Write("Hover UI: exception 0x%08lX in the settings menu; the %s category is off until the menu opens again", GetExceptionCode(), kCategoryName);
			}
		}

		// The dispatchers' argument is a BSGFxObject (vtable, then the event's GFx value at +8; FUN_142547820 reads it so),
		// not a bare value: reading it as one found no "params" and every one of our settings events fell through (2026-10-23).
		const Value& EventValue(Value* ev) { return *reinterpret_cast<const Value*>(reinterpret_cast<const char*>(ev) + 8); }
		// The event's params.<name> as a number; false when it has none.
		bool EventNumber(Value* ev, const char* name, double& out)
		{
			__try {
				Value params;
				const bool ok = ev && IsObject(EventValue(ev)) && GetMember(EventValue(ev), "params", &params) && IsObject(params) && GetNumber(params, name, out);
				Release(params);
				return ok;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		bool EventBool(Value* ev, const char* name, bool& out)
		{
			__try {
				Value params;
				const bool ok = ev && IsObject(EventValue(ev)) && GetMember(EventValue(ev), "params", &params) && IsObject(params) && GetBoolMember(params, name, out);
				Release(params);
				return ok;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		void CheckBoxDetour(void* self, Value* ev)
		{
			static std::atomic<bool> seen{ false };
			double id = 0;
			if (!seen.exchange(true)) logger::Write("Hover UI: settings: first checkbox event (setting %.0f)", EventNumber(ev, "uSettingID", id) ? id : -1.0);
			if (EventNumber(ev, "uSettingID", id) && id >= kSettingBase && id < double(kSettingBase) + int(features::Id::Count)) {
				bool checked = false;
				if(EventBool(ev, "bChecked", checked))features::Set(features::Id(int(id - kSettingBase)), checked);
				g_setDirty.store(true);
				return;  // ours: the game never sees it
			}
			g_checkOriginal(self, ev);
		}

		void OpenCategoryDetour(void* self, Value* ev)
		{
			static std::atomic<bool> seen{ false };
			double id = -1;
			if (!seen.exchange(true)) logger::Write("Hover UI: settings: first category event (category %.0f)", EventNumber(ev, "categoryID", id) ? id : -1.0);
			bindings::CancelCapture();g_setDirty.store(true);
			if (EventNumber(ev, "categoryID", id) && id == kOldCategoryId) return;
			g_openOriginal(self, ev);
		}

		void ResetDetour(void* self, Value* ev)
		{
			double id = -1;
			const bool known = EventNumber(ev, "categoryID", id);
			logger::Write("Hover UI: settings: reset to defaults (category %.0f%s)", known ? id : -1.0, g_set.ctlVisible ? ", Controls page" : "");
			if (g_set.ctlVisible) { bindings::ResetAll(); g_setDirty.store(true); }
			else if (known && unsigned(id) == kCategoryId) {
				features::ResetAll();
				bindings::ResetAll();
				g_setDirty.store(true);
			}
			g_resetOriginal(self, ev);
		}

		void LinkDetour(void* self,Value* ev)
		{
			double id=-1;
			if(EventNumber(ev,"uSettingID",id)&&unsigned(id)==kReloadTraffic){
				trafficpool::ReloadFiles();
				notify::Show("Reloading traffic files");
				return;
			}
			if(EventNumber(ev,"uSettingID",id)&&id>=kControlBase&&id<=kRestoreControls){
				if(id==kRestoreControls)bindings::ResetAll();
				else { const auto action=bindings::Action(int(id-kControlBase)); bindings::BeginCapture(action,SharedWith(action)); }
				g_setDirty.store(true);return;
			}
			g_linkOriginal(self,ev);
		}

		bool PatchSlot(std::uint32_t vtblRva, int slot, std::uint32_t expectRva, void* detour, void** original);
		void InstallSettings()
		{
			void* orig = nullptr;
			int hooks = 0;
			if (PatchSlot(kRvaPauseVtbl, kSlotMessage, kRvaPauseMessage, reinterpret_cast<void*>(&PauseMessageDetour), &orig)) { g_pauseOriginal = reinterpret_cast<Message_t>(orig); ++hooks; }
			if (PatchSlot(kRvaMainVtbl, kSlotMessage, kRvaMainMessage, reinterpret_cast<void*>(&MainMessageDetour), &orig)) { g_mainOriginal = reinterpret_cast<Message_t>(orig); ++hooks; }
			// The change events first: without them our checkboxes would reach the game (an unknown id), so no category at all.
			const bool check = PatchSlot(kRvaCheckDisp, kSlotDispatch, kRvaCheckFn, reinterpret_cast<void*>(&CheckBoxDetour), &orig);
			if (check) g_checkOriginal = reinterpret_cast<Dispatch_t>(orig);
			const bool open = PatchSlot(kRvaOpenDisp, kSlotDispatch, kRvaOpenFn, reinterpret_cast<void*>(&OpenCategoryDetour), &orig);
			if (open) g_openOriginal = reinterpret_cast<Dispatch_t>(orig);
			const bool reset = PatchSlot(kRvaResetDisp, kSlotDispatch, kRvaResetFn, reinterpret_cast<void*>(&ResetDetour), &orig);
			if (reset) g_resetOriginal = reinterpret_cast<Dispatch_t>(orig);
			controlspage::Install();
			g_controlsAvailable=PatchSlot(kRvaLinkDisp,kSlotDispatch,kRvaLinkFn,reinterpret_cast<void*>(&LinkDetour),&orig);
			if(g_controlsAvailable)g_linkOriginal=reinterpret_cast<Dispatch_t>(orig);
			if (!check || !open) {
				g_setMenu.store(0);
				logger::Write("Hover UI: settings: the panel's event dispatchers do not match (checkbox %d, category %d); no %s category", check, open, kCategoryName);
				g_set.failed = true;
				return;
			}
			logger::Write("Hover UI: settings: %s inside Gameplay Options (%d of 2 menus, reset %s, control links %s)", kCategoryName, hooks, reset ? "on" : "off",g_controlsAvailable?"on":"off");
		}

		// One scanner element: a BasicButton whose key box shows `key`, with `label` under it (empty label: the key box
		// alone, e.g. the status box). Created in place (managed values never move).
		struct MonoEl
		{
			Value button, data;
			double scale = OverlayScale();
			std::string label, key;
			bool shown = false;
			int tint = -1;
			unsigned frames = 0;
		};

#include "garagepanel.inl"

		struct Mono
		{
			uptr movie = 0, menu = 0;  // a new scanner menu each time it opens; its movie may reuse an old address
			MonoEl aim, go, guard, focus, line1, line2, garage;
			bool failed = false;
		} g_mono;

		bool MonoSetData(uptr movie, MonoEl& e, const char* label)
		{
			if (e.label == label && IsObject(e.data)) return true;
			Release(e.data);
			Value ued;
			const Value uedArgs[1] = { Str("") };  // custom display only: never bind the native boost/Shift event
			bool ok = false;
			if (CreateObject(movie, &ued, "Shared.Components.ButtonControls.ButtonData.UserEventData", uedArgs, 1)) {
				const Value dataArgs[2] = { Str(label), Arg(ued) };
				if (CreateObject(movie, &e.data, "Shared.Components.ButtonControls.ButtonData.ButtonBaseData", dataArgs, 2)) {
					const Value setArgs[1] = { Arg(e.data) };
					Invoke(e.button, "SetButtonData", setArgs, 1);
					ok = true;
				}
			}
			Release(ued);
			e.label = label;
			e.key.clear();  // new data: its key text is the event's key again
			return ok;
		}

		void MonoSetKey(MonoEl& e, const std::string& key)
		{
			// The native widget can refresh its glyph after SetButtonData or a device change.
			// Reassert after every movie advance so its fallback never flashes on screen.
			Value pc, inst;
			if (GetMember(e.button, "PCButton_mc", &pc) && IsObject(pc) && GetMember(pc, "ButtonInstance_mc", &inst) && IsObject(inst)) {
				SetMember(pc,"visible",Bool(true));SetMember(inst,"visible",Bool(true));
				const Value args[1] = { Str(key.c_str()) };
				Invoke(inst, "SetText", args, 1);
			}
			Release(inst);
			Release(pc);
			e.key = key;
		}

		void MonoShow(MonoEl& e, bool on)
		{
			if (e.shown == on || !IsObject(e.button)) return;
			SetMember(e.button, "visible", Bool(on));
			e.shown = on;
		}

		// Physical VTOL instrument. Created through the same movie's CreateObject/Invoke interface as the buttons;
		// all graphics and managed values stay on the HUD Advance thread. No external overlay or SWF replacement.
		struct AttitudeView {
			Value panel, horizon, aircraft;
			MonoEl readout;
			bool built=false, failed=false;
		} g_attitudeView;

		void DropAttitude(bool release)
		{
			auto& v=g_attitudeView;
			if (release) {
				// The readout is its own child of the HUD root (moved and sized apart from the instrument).
				for (const Value* child : {&v.panel,&v.readout.button}) {
					Value parent;
					if (IsObject(*child) && GetMember(*child,"parent",&parent) && IsObject(parent)) {
						const Value args[]={Arg(*child)}; Invoke(parent,"removeChild",args,1);
					}
					Release(parent);
				}
				Release(v.readout.data); Release(v.readout.button);
				Release(v.aircraft); Release(v.horizon); Release(v.panel);
			}
			v=AttitudeView{};
		}

		bool AttitudeSprite(uptr movie, const Value& parent, Value& sprite)
		{
			if (!CreateObject(movie,&sprite,"flash.display.Sprite",nullptr,0)) return false;
			SetMember(sprite,"mouseEnabled",Bool(false)); SetMember(sprite,"mouseChildren",Bool(false));
			const Value args[]={Arg(sprite)};
			return Invoke(parent,"addChild",args,1);
		}
		bool DrawAttitude(const Value& sprite, bool aircraft)
		{
			Value graphics;
			if (!GetMember(sprite,"graphics",&graphics) || !IsObject(graphics)) { Release(graphics); return false; }
			bool ok=true;
			auto line=[&](double x1,double y1,double x2,double y2) {
				const Value from[]={Num(x1),Num(y1)},to[]={Num(x2),Num(y2)};
				ok=Invoke(graphics,"moveTo",from,2)&&ok; ok=Invoke(graphics,"lineTo",to,2)&&ok;
			};
			// Dark under-stroke keeps the instrument readable against ice, sky and bright terrain.
			for (int pass=0;pass<2;++pass) {
				const Value style[]={Num(pass?aircraft?4:2:aircraft?7:5),Num(pass?aircraft?0xFFFFFF:0x79D8FF:0x101C2C),Num(pass?0.95:0.8)};
				ok=Invoke(graphics,"lineStyle",style,3)&&ok;
				if (aircraft) {
					line(-112,0,-18,0); line(18,0,112,0);
					for (int side : {-1,1}) {
						line(side*128.0,-7,side*148.0,-7); line(side*132.0,0,side*144.0,0); line(side*136.0,7,side*140.0,7);
					}
					const Value circle[]={Num(0),Num(0),Num(10)};
					ok=Invoke(graphics,"drawCircle",circle,3)&&ok;
				} else {
					line(-160,0,160,0);
					for (int degrees : {-30,-20,-10,10,20,30}) {
						const double y=-degrees*2.0,w=degrees%20==0?44:28;
						line(-w,y,-8,y); line(8,y,w,y);
						// Tick direction identifies the horizon even while inverted.
						line(-w,y,-w,y+(degrees>0?4:-4)); line(w,y,w,y+(degrees>0?4:-4));
					}
				}
			}
			Release(graphics); return ok;
		}
		bool BuildAttitude(uptr menu,uptr movie)
		{
			auto& v=g_attitudeView;
			const auto& root=*reinterpret_cast<const Value*>(menu+0x58);
			if (!IsObject(root) || !AttitudeSprite(movie,root,v.panel)) return false;
			SetMember(v.panel,"visible",Bool(false)); SetMember(v.panel,"name",Str("FvoVtolAttitude"));
			if (!AttitudeSprite(movie,v.panel,v.horizon) || !AttitudeSprite(movie,v.panel,v.aircraft) ||
				!DrawAttitude(v.horizon,false) || !DrawAttitude(v.aircraft,true)) return false;
			// Clip the moving ladder to the compact instrument window; aircraft marker is outside this clip.
			Value rect;
			const Value bounds[]={Num(-165),Num(-78),Num(330),Num(156)};
			if (!CreateObject(movie,&rect,"flash.geom.Rectangle",bounds,4)) return false;
			// A fixed parent supplies the mask; scrolling the horizon itself would move the viewport too.
			Value viewport;
			bool ok=CreateObject(movie,&viewport,"flash.display.Sprite",nullptr,0);
			if (ok) {
				SetMember(viewport,"scrollRect",Arg(rect)); SetMember(viewport,"mouseEnabled",Bool(false));
				SetMember(viewport,"mouseChildren",Bool(false));
				// scrollRect maps its top-left to the parent's origin; offset it back so (0,0) remains the centre.
				SetMember(viewport,"x",Num(-165)); SetMember(viewport,"y",Num(-78));
				const Value horizon[]={Arg(v.horizon)},child[]={Arg(viewport),Num(0)};
				ok=Invoke(viewport,"addChild",horizon,1) && Invoke(v.panel,"addChildAt",child,2);
			}
			Release(viewport); Release(rect);
			if (!ok || !CreateObject(movie,&v.readout.button,"BasicButton",nullptr,0)) return false;
			const Value readout[]={Arg(v.readout.button)};
			if (!Invoke(root,"addChild",readout,1) || !MonoSetData(movie,v.readout," ")) return false;
			SetMember(v.readout.button,"mouseEnabled",Bool(false)); SetMember(v.readout.button,"mouseChildren",Bool(false));
			SetMember(v.readout.button,"name",Str("FvoVtolAttitudeText"));
			logger::Write("Physical VTOL HUD: native attitude indicator added; F7 selections 'VTOL attitude' and 'VTOL attitude text'");
			return true;
		}
		void WorkAttitude(uptr menu,uptr movie)
		{
			auto& v=g_attitudeView;
			vehiclecamera::Attitude attitude;
			const bool active=vehiclecamera::ReadAttitude(attitude);
			double x,y,scale,tx,ty,tscale; bool edit,picked,pickedText;
			{ std::lock_guard lk(g_lay.lock); x=g_lay.attitudeX; y=g_lay.attitudeY; scale=g_lay.attitudeSize;
				tx=g_lay.attitudeTextX; ty=g_lay.attitudeTextY; tscale=g_lay.attitudeTextSize;
				edit=g_lay.edit; picked=g_lay.sel==kSelAttitude||g_lay.sel==kSelAll; pickedText=g_lay.sel==kSelAttitudeText||g_lay.sel==kSelAll; }
			const bool preview=edit&&(picked||pickedText)&&g_inVehicle.load();
			const bool visible=g_inVehicle.load()&&!ScannerOpen()&&(active||preview);
			if (!visible || v.failed) {
				if (IsObject(v.panel)) SetMember(v.panel,"visible",Bool(false));
				MonoShow(v.readout,false); return;
			}
			if (!v.built) {
				if (!BuildAttitude(menu,movie)) {
					DropAttitude(true); v.failed=true;
					logger::Write("Physical VTOL HUD: indicator creation failed; retry after next HUD load"); return;
				}
				v.built=true;
			}
			if (!active) { attitude.pitch=0; attitude.roll=0; }
			const auto h=cameraroll::Indicator(attitude.pitch,attitude.roll);
			SetMember(v.horizon,"rotation",Num(h.rotation));
			SetMember(v.horizon,"x",Num(h.x)); SetMember(v.horizon,"y",Num(h.y));
			char text[64]; std::snprintf(text,sizeof(text),"VTOL   P %+.0f   B %+.0f",attitude.pitch*180/cameraroll::kPi,attitude.roll*180/cameraroll::kPi);
			MonoSetKey(v.readout,text); MonoShow(v.readout,true);
			const auto& root=*reinterpret_cast<const Value*>(menu+0x58);
			Value stage; double width=1920,height=1080;
			if (GetMember(root,"stage",&stage)&&IsObject(stage)) {
				GetNumber(stage,"stageWidth",width); GetNumber(stage,"stageHeight",height);
			}
			Release(stage);
			SetMember(v.panel,"x",Num(width*0.5+x)); SetMember(v.panel,"y",Num(height*0.5+y));
			SetMember(v.panel,"scaleX",Num(scale)); SetMember(v.panel,"scaleY",Num(scale));
			const bool blink=edit&&(GetTickCount64()/300)%2==0;
			SetMember(v.panel,"alpha",Num(blink&&picked?0.35:1));
			SetMember(v.panel,"visible",Bool(true));
			PlaceButtonKey(v.readout.button,width*0.5+tx,height*0.5+ty,false,kAttTextScale*tscale);
			SetMember(v.readout.button,"alpha",Num(blink&&pickedText?0.35:1));
		}
		void RenderAttitude(uptr menu,uptr movie)
		{
			__try { WorkAttitude(menu,movie); }
			__except(EXCEPTION_EXECUTE_HANDLER) {
				g_attitudeView.failed=true;
				logger::Write("Physical VTOL HUD: exception 0x%08lX; instrument disabled until HUD reload",GetExceptionCode());
			}
		}

        // Editor caption only. Gameplay help is attached to the original mod elements below.
        struct CommandView {uptr menu=0,movie=0;MonoEl title,help;bool failed=false;} g_commandViews[2];
        void WorkCommands(uptr menu,uptr movie,bool scanner)
        {
            auto& v=g_commandViews[scanner?1:0];
            if(v.movie!=movie||v.menu!=menu){v=CommandView{};v.movie=movie;v.menu=menu;}
            bool edit,pad;std::string name;
            {std::lock_guard lk(g_lay.lock);edit=g_lay.edit;pad=bindings::UsingPad();if(edit)name=SelName(g_inVehicle.load());}
            if(!edit||(!scanner&&ScannerOpen())){MonoShow(v.title,false);MonoShow(v.help,false);return;}
            const auto& root=*reinterpret_cast<const Value*>(menu+0x58);if(!IsObject(root))return;
            const auto draw=[&](MonoEl& row,const std::string& text,double y,double scale){
                if(!IsObject(row.button)){
                    if(!CreateObject(movie,&row.button,"BasicButton",nullptr,0))return;
                    SetMember(row.button,"visible",Bool(false));const Value child[]={Arg(row.button)};Invoke(root,"addChild",child,1);
                    SetMember(row.button,"mouseEnabled",Bool(false));SetMember(row.button,"mouseChildren",Bool(false));
                }
                MonoSetData(movie,row," ");MonoSetKey(row,text);MonoShow(row,true);
                double px=0,py=0,w=0,h=0;KeyBox(row.button,px,py,w,h);
                SetMember(row.button,"scaleX",Num(scale));SetMember(row.button,"scaleY",Num(scale));
                SetMember(row.button,"x",Num(36-scale*px));SetMember(row.button,"y",Num(y-scale*py));
            };
            draw(v.title,std::string(pad?"CONTROLLER HUD: ":"KEYBOARD HUD: ")+name,hudslots::kCaptionY,.65);
            const auto controls=bindings::HudSnapshot(pad,true);
            const auto help=controls.input[std::size_t(bindings::Action::HudPrevious)]+" / "+controls.input[std::size_t(bindings::Action::HudNext)]+" select | "+
                controls.input[std::size_t(bindings::Action::HudGrow)]+" / "+controls.input[std::size_t(bindings::Action::HudShrink)]+" size | "+controls.editorClose+" save/close";
            draw(v.help,help,hudslots::kCaptionHelpY,.45);
        }
        void RenderCommands(uptr menu,uptr movie,bool scanner)
        {
            auto& v=g_commandViews[scanner?1:0];if(v.failed&&v.movie==movie&&v.menu==menu)return;
            __try{WorkCommands(menu,movie,scanner);}
            __except(EXCEPTION_EXECUTE_HANDLER){v.failed=true;logger::Write("FVO editor caption: exception 0x%08lX; caption disabled until movie reload",GetExceptionCode());}
        }

		// ---- The vehicle bar under the game's enemy bar ----
		struct VehicleBar
		{
			uptr movie = 0;
			// A copy of the game's enemy bar clip (HUDMenu_fla.EnemyHealthAnimBase_72) added to EnemyHealthMeter_mc under the
			// native one, so it follows the driver's bar on screen and fades with it.
			Value vbMeter, vbBar, vbFill, vbBg, vbName;
			double vbWidth = 0;
			bool vbBuilt = false, vbFailed = false, vbShown = false;
			std::string vbText;
			int vbPct = -1;
		} g_ex;

		// ---- The driving HUD (2026-12-26): the game's own HUD stays; this adds to it ----
		// One row above the native Health bar (children of RightMeters_mc, so it takes the block's place and tilt), "Vehicle NN"
		// on the Health line, a vehicle health layer over the game's bar, Lift / Descend beside it while flying, and Join / Steal
		// under the game's name bar in place of its button line. Child names are those of playerhudcomponents.swf
		// (BottomRightGroup) and hudrolloveractivationwidget.swf.
		enum { kTintWhite, kTintCyan, kTintAmber, kTintGrey, kTintRed };
		constexpr unsigned kCyan = 0x62BFE0, kRed = 0xEF6A5A;
		constexpr double kHudScale = kBaseScale * kUiScale, kRowGap = 22.0, kTilt = 3.1;

		void TintLabel(uptr movie, const Value& button, int mode)
		{
			static constexpr double rgb[5][3] = { { 1, 1, 1 }, { 0.38, 0.75, 0.88 }, { 0.88, 0.65, 0.24 }, { 0.56, 0.59, 0.59 }, { 0.94, 0.42, 0.35 } };
			Value label, tr, ct;
			if (GetMember(button, "Label_mc", &label) && IsObject(label) && GetMember(label, "transform", &tr) && IsObject(tr)) {
				const Value args[8] = { Num(rgb[mode][0]), Num(rgb[mode][1]), Num(rgb[mode][2]), Num(1), Num(0), Num(0), Num(0), Num(0) };
				if (CreateObject(movie, &ct, "flash.geom.ColorTransform", args, 8)) SetMember(tr, "colorTransform", Arg(ct));
			}
			Release(ct); Release(tr); Release(label);
		}

		// The design's text shadow: without it white words vanish against a bright sky (2026-12-26 screenshot).
		void Shadow(uptr movie, const Value& clip)
		{
			Value filter, list;
			const Value args[8] = { Num(1.0), Num(90.0), Num(0.0), Num(0.9), Num(4.0), Num(4.0), Num(2.0), Num(1.0) };
			if (CreateObject(movie, &filter, "flash.filters.DropShadowFilter", args, 8)) {
				const Value one[1] = { Arg(filter) };
				if (CreateObject(movie, &list, "Array", one, 1)) SetMember(clip, "filters", Arg(list));
			}
			Release(list); Release(filter);
		}

		// One item: the game's BasicButton as a key cap (`key`, may be empty) with a word (`text`). Both empty: hidden.
		bool ItemShow(uptr movie, const Value& parent, MonoEl& e, const std::string& key, const std::string& text, int tint)
		{
			const bool on = !key.empty() || !text.empty();
			if (on && !IsObject(e.button)) {
				if (!CreateObject(movie, &e.button, "BasicButton", nullptr, 0)) return false;
				SetMember(e.button, "name", Str("sv_hud"));
				SetMember(e.button, "visible", Bool(false));
				SetMember(e.button, "mouseEnabled", Bool(false));
				SetMember(e.button, "mouseChildren", Bool(false));
				const Value add[] = { Arg(e.button) };
				Invoke(parent, "addChild", add, 1);
				Shadow(movie, e.button);
			}
			MonoShow(e, on);
			if (!on || !IsObject(e.button)) return false;
			MonoSetData(movie, e, text.empty() ? " " : text.c_str());
			MonoSetKey(e, key);
			if (key.empty()) {
				Value pc;
				if (GetMember(e.button, "PCButton_mc", &pc) && IsObject(pc)) SetMember(pc, "visible", Bool(false));
				Release(pc);
			}
			if (e.tint != tint) { TintLabel(movie, e.button, tint); e.tint = tint; }
			return true;
		}

		// Arranges the word beside the key ([key] word, or word [key] with labelFirst) and measures it, in the button's space.
		struct Box { double left = 0, cy = 0, width = 0, height = 0; };
		Box ItemLayout(MonoEl& e, bool labelFirst, double cap = 0.7)
		{
			Box box;
			double px, py, pw, ph, bx = 0, by = 0, bw = 0, bh = 0, lx = 0, ly = 0;
			KeyBox(e.button, px, py, pw, ph);
			// The HUD rows' key caps are drawn smaller than the game's (accepted design: about 18 px, the game's 26); Join / Steal
			// keep the game's size, to match its Drive prompt. The box is then measured as drawn: PCButton_mc's x / y is not its
			// top-left corner, which put every word half a key below its key (2026-12-26 screenshot).
			{
				Value pc;
				if (GetMember(e.button, "PCButton_mc", &pc) && IsObject(pc)) {
					SetMember(pc, "scaleX", Num(cap));
					SetMember(pc, "scaleY", Num(cap));
					double x = 0, y = 0, w = 0, h = 0;
					if (BoundsIn(pc, e.button, x, y, w, h) && w > 0 && h > 0) { px = x; py = y; pw = w; ph = h; }
				}
				Release(pc);
			}
			Value label;
			const bool have = GetMember(e.button, "Label_mc", &label) && IsObject(label) && BoundsIn(label, e.button, bx, by, bw, bh) && bw > 0;
			const bool key = !e.key.empty(), word = have && !e.label.empty() && e.label != " ";
			const double gap = 6.0;
			box.cy = ph > 0 ? py + ph / 2.0 : by + bh / 2.0;
			box.height = ph > 0 ? ph : bh;
			box.left = px;
			box.width = key ? pw : 0.0;
			if (word) {
				double want = key ? px + pw + gap : px;
				if (key && labelFirst) { want = px - gap - bw; box.left = want; }
				box.width = key ? pw + gap + bw : bw;
				GetNumber(label, "x", lx);
				GetNumber(label, "y", ly);
				SetMember(label, "x", Num(lx + want - bx));
				SetMember(label, "y", Num(ly + box.cy - (by + bh / 2.0)));
			}
			Release(label);
			return box;
		}

		// Its left edge at x, its centre on y.
		void ItemAt(MonoEl& e, const Box& box, double x, double y, double scale, double alpha, double rotation = 0)
		{
			SetMember(e.button, "scaleX", Num(scale));
			SetMember(e.button, "scaleY", Num(scale));
			SetMember(e.button, "x", Num(x - scale * box.left));
			SetMember(e.button, "y", Num(y - scale * box.cy));
			SetMember(e.button, "rotation", Num(rotation));
			SetMember(e.button, "alpha", Num(alpha));
		}

		// The shown items, left to right, ending at `right`. tilt: degrees, for movies whose parent is not tilted already.
		void RightRow(std::initializer_list<MonoEl*> items, double right, double y, double scale, double alpha, bool labelFirst = false, double tilt = 0, double cap = 0.7)
		{
			std::vector<std::pair<MonoEl*, Box>> row;
			double total = 0;
			for (MonoEl* e : items) {
				if (!e->shown || !IsObject(e->button)) continue;
				row.push_back({ e, ItemLayout(*e, labelFirst, cap) });
				total += row.back().second.width * scale + kRowGap * scale;
			}
			double x = right - (total > 0 ? total - kRowGap * scale : 0);
			const double slope = std::tan(tilt * 3.14159265358979 / 180.0);
			for (auto& [e, box] : row) {
				ItemAt(*e, box, x, y - (right - x) * slope, scale, alpha, tilt);
				x += box.width * scale + kRowGap * scale;
			}
		}

		std::string ShortKey(std::string key)
		{
			for (const char* cut : { " / ", " [" }) { const auto at = key.find(cut); if (at != std::string::npos) key.resize(at); }
			if (key == "unbound") return {};
			if (key.rfind("Left ", 0) == 0 && (key == "Left Alt" || key == "Left Shift" || key == "Left Ctrl")) key.erase(0, 5);
			return key;
		}
		// The key cap for an action: what is bound in the current context, else (paused, another context) its own binding.
		std::string CapFor(const bindings::HudState& state, bindings::Action a, bool gesture = false, bool fallback = true)
		{
			for (const auto& in : state.resolved[std::size_t(a)]) {
				if (in.key.empty()) continue;
				const char* before = !gesture ? "" : in.gesture == bindlogic::Gesture::Hold ? "Hold " : in.gesture == bindlogic::Gesture::Double ? "2x " : "";
				return before + ShortKey(in.key);
			}
			return fallback ? ShortKey(bindings::Label(a)) : std::string();
		}

		std::string Sentence(const std::string& text)
		{
			std::string out;
			for (std::size_t i = 0; i < text.size(); ++i) {
				const char c = text[i];
				if (c == ' ' && i + 1 < text.size() && text[i + 1] == ' ') { out += " \xC2\xB7"; continue; }
				out += out.empty() || c < 'A' || c > 'Z' ? c : char(c - 'A' + 'a');
			}
			const auto stance = out.find(" \xC2\xB7 defend");  // the default stance goes unsaid
			if (stance != std::string::npos) out.erase(stance, std::strlen(" \xC2\xB7 defend"));
			return out;
		}

		// Follower life bars: read on the main thread (the jobs live there), drawn on the HUD's.
		constexpr int kPartyMax = 4;
		struct Party { std::mutex lock; npcvehicles::FollowerStatus f[kPartyMax]; int n = 0; npcvehicles::FollowerPrompt prompt; } g_party;

#include "garagepanel_tick.inl"

		void SampleVehicle(bool focused)  // main thread
		{
			GarageTick(focused);
			static ULONGLONG partyAt = 0;
			if (GetTickCount64() - partyAt >= 250) {
				partyAt = GetTickCount64();
				npcvehicles::FollowerStatus f[kPartyMax];
				const int n = npcvehicles::FollowerStatuses(f, kPartyMax);
				std::lock_guard lk(g_party.lock);
				std::copy(f, f + n, g_party.f);
				g_party.n = n;
				g_party.prompt = npcvehicles::CurrentFollowerPrompt();
			}
			std::uint32_t id = passenger::RidingVehicle();
			const uptr player = *reinterpret_cast<uptr*>(game::Base() + addr::kPlayerCharacterPtr);
			if (!id && player) {
				const uptr driven = reinterpret_cast<uptr (*)(uptr)>(game::Base() + addr::kPlayerVehicle)(player);
				id = driven ? *reinterpret_cast<std::uint32_t*>(driven + off::kFormId) : vehicleflight::OwnRoverId();
			}
			g_vehKnown = id != 0;
			g_vehShare = id ? vehiclehits::HealthShare(id) : 1.0f;
			g_vehWrecked = id && vehiclehits::Wrecked(id);
			const bool held = focused && bindings::Allowed() && bindings::Held(bindings::Action::PullDriver, controlmap::KeyFor("MainGameplay", "Activate", 'E'));
			if (!held) g_stealSince = 0;
			else if (!g_stealSince) g_stealSince = GetTickCount64();
		}

		struct Hud
		{
			uptr movie = 0;
			Value meters, layer, underline, party;
			MonoEl partyName[kPartyMax], partyOrder[kPartyMax], partyKey;
			MonoEl first, second, third, lift, descend, vehicle, join, steal, hold, plan;
			bool built = false, failed = false, anchorSaid = false, placeSaid = false;
			bool barHidden = false;      // the game's rollover button line is hidden (ours stands in)
			double barAlpha = 1.0;
			bool rolloverSaid = false;
			double nameRight = 0, nameBottom = 0;  // the last place of the game's name bar
			void Items(MonoEl* (&out)[10]) { MonoEl* all[10] = { &first, &second, &third, &lift, &descend, &vehicle, &join, &steal, &hold, &plan }; std::copy(all, all + 10, out); }
		} g_hud;

		bool RolloverPart(const Value& root, const char* part, Value* out)
		{
			Value widget, holder, activation;
			bool ok = GetMember(root, "RolloverWidget_mc", &widget) && IsObject(widget);
			if (ok) {
				if (GetMember(widget, "RolloverActivationHolder_mc", &holder) && IsObject(holder)) GetMember(holder, "RolloverActivation_mc", &activation);
				if (!IsObject(activation)) { Release(activation); GetMember(widget, "RolloverActivation_mc", &activation); }
				ok = IsObject(activation) && GetMember(activation, part, out) && IsObject(*out);
			}
			Release(activation); Release(holder); Release(widget);
			return ok;
		}

		void HideGameLine(const Value& root, bool hide)
		{
			if (!hide && !g_hud.barHidden) return;
			Value bars;
			if (RolloverPart(root, "ButtonBars_mc", &bars)) {
				if (hide) {
					if (!g_hud.barHidden && !GetNumber(bars, "alpha", g_hud.barAlpha)) g_hud.barAlpha = 1.0;
					SetMember(bars, "alpha", Num(0));
				}
				else SetMember(bars, "alpha", Num(g_hud.barAlpha));
				g_hud.barHidden = hide;
			}
			if (!g_hud.rolloverSaid && hide) {
				g_hud.rolloverSaid = true;
				logger::Write("Hover UI: Join / Steal: the game's button line %s", g_hud.barHidden ? "hidden behind ours" : "NOT found (RolloverWidget_mc ... ButtonBars_mc); both show");
			}
			Release(bars);
		}

		void Bar(const Value& graphics, double x, double y, double w, double h, unsigned color, double alpha)
		{
			const Value fill[] = { Num(color), Num(alpha) };
			const Value rect[] = { Num(x), Num(y), Num(w), Num(h) };
			Invoke(graphics, "beginFill", fill, 2);
			Invoke(graphics, "drawRect", rect, 4);
			Invoke(graphics, "endFill", nullptr, 0);
		}
		// Redraws `sprite` as one bar (share of width w), or hides it.
		void DrawBar(Value& sprite, bool on, double x, double y, double w, double h, double share, unsigned color, double track)
		{
			if (!IsObject(sprite)) return;
			SetMember(sprite, "visible", Bool(on));
			if (!on) return;
			Value graphics;
			if (GetMember(sprite, "graphics", &graphics) && IsObject(graphics)) {
				Invoke(graphics, "clear", nullptr, 0);
				if (track > 0) Bar(graphics, x, y, w, h, color, track);
				if (share > 0) Bar(graphics, x, y, w * share, h, color, 1.0);
			}
			Release(graphics);
		}

		void DropHud(bool release)
		{
			if (release) {
				MonoEl* items[10];
				g_hud.Items(items);
				const Value* children[13];
				for (int i = 0; i < 10; ++i) children[i] = &items[i]->button;
				children[10] = &g_hud.layer; children[11] = &g_hud.underline; children[12] = &g_hud.party;
				for (const Value* child : children) {
					Value parent;
					if (IsObject(*child) && GetMember(*child, "parent", &parent) && IsObject(parent)) { const Value args[] = { Arg(*child) }; Invoke(parent, "removeChild", args, 1); }
					Release(parent);
				}
				for (MonoEl* e : items) { Release(e->data); Release(e->button); }
				for (int i = 0; i < kPartyMax; ++i) { Release(g_hud.partyName[i].data); Release(g_hud.partyName[i].button); Release(g_hud.partyOrder[i].data); Release(g_hud.partyOrder[i].button); }
				Release(g_hud.partyKey.data); Release(g_hud.partyKey.button);
				Release(g_hud.party);
				Release(g_hud.layer); Release(g_hud.underline); Release(g_hud.meters);
				Release(g_ex.vbName); Release(g_ex.vbBg); Release(g_ex.vbFill); Release(g_ex.vbBar); Release(g_ex.vbMeter);
			}
			// On the same movie the game's button line may still be hidden: keep that, so the next frame gives it back.
			const bool hidden = release && g_hud.barHidden;
			const double alpha = g_hud.barAlpha;
			g_hud = Hud{};
			g_hud.barHidden = hidden;
			g_hud.barAlpha = alpha;
			g_ex = VehicleBar{};
		}

		// Join [E]  Steal [E]: one row under the game's name bar, only facing a vehicle someone drives.
		void NearRow(uptr movie, const Value& root, const bindings::HudState& state, bool on, bool edit)
		{
			const std::string join = on ? CapFor(state, bindings::Action::BoardPassenger) : std::string();
			const std::string steal = on ? CapFor(state, bindings::Action::PullDriver) : std::string();
			ItemShow(movie, root, g_hud.join, join, join.empty() ? "" : "Join", kTintWhite);
			ItemShow(movie, root, g_hud.steal, steal, steal.empty() ? "" : "Steal", kTintWhite);
			ItemShow(movie, root, g_hud.hold, "", steal.empty() ? "" : "HOLD", kTintWhite);
			const bool shown = g_hud.join.shown || g_hud.steal.shown;
			HideGameLine(root, shown && !edit);
			if (!shown) { DrawBar(g_hud.underline, false, 0, 0, 0, 0, 0, 0, 0); return; }
			double x = 0, y = 0, w = 0, h = 0;
			Value header;
			if (RolloverPart(root, "Header_mc", &header) && BoundsIn(header, root, x, y, w, h) && w > 50 && h > 5) { g_hud.nameRight = x + w; g_hud.nameBottom = y + h; }
			Release(header);
			if (g_hud.nameRight <= 0) { g_hud.nameRight = 1591; g_hud.nameBottom = 297; }  // the design's place (1920 x 1080)
			const double right = g_hud.nameRight, cy = g_hud.nameBottom + 24.0;
			RightRow({ &g_hud.join, &g_hud.steal }, right, cy, 1.0, 1.0, true, 0, 1.0);
			if (g_hud.steal.shown) {
				const Box box = ItemLayout(g_hud.steal, true, 1.0);
				const double left = right - box.width, under = cy + box.height / 2.0 + 4.0;
				const ULONGLONG since = g_stealSince.load();
				const double progress = since ? std::clamp(double(GetTickCount64() - since) / double(bindlogic::kGestureHoldMs), 0.0, 1.0) : 0.0;
				if (!IsObject(g_hud.underline)) { AttitudeSprite(movie, root, g_hud.underline); if (IsObject(g_hud.underline)) Shadow(movie, g_hud.underline); }
				DrawBar(g_hud.underline, true, left, under, box.width, 2.0, progress, 0xFFFFFF, 0.35);
				const Box word = ItemLayout(g_hud.hold, false);
				ItemAt(g_hud.hold, word, left, under + 11.0, 0.6, 1.0);
			}
			else DrawBar(g_hud.underline, false, 0, 0, 0, 0, 0, 0, 0);
		}

		// Followers, left of the screen above the watch: name and order, their health, their vehicle's while they are in one.
		void PartyRows(uptr movie, const Value& root, const bindings::HudState& state)
		{
			npcvehicles::FollowerStatus f[kPartyMax];
			int n = 0;
			npcvehicles::FollowerPrompt prompt;
			{
				std::lock_guard lk(g_party.lock);
				n = g_party.n;
				std::copy(g_party.f, g_party.f + n, f);
				prompt = g_party.prompt;
			}
			const bool scanner = ScannerOpen();
			bool garage;
			{ std::lock_guard lk(g_garage.lock); garage = g_garage.open; }
			int selected = 0;
			for (int i = 0; i < n; ++i) if (f[i].id == prompt.picked) selected = i;
			const bool on = n > 0 && !garage;
			static int tracedN = -1; static bool tracedOn = false;
			if (n != tracedN || on != tracedOn) {
				tracedN = n; tracedOn = on;
				double x = -1, y = -1;
				if (IsObject(g_hud.party)) { GetNumber(g_hud.party, "x", x); GetNumber(g_hud.party, "y", y); }
				logger::Write("OBS system=followbars n=%d on=%d garage=%d sprite=%d x=%.0f y=%.0f hudtop=%d", n, int(on), int(garage), int(IsObject(g_hud.party)), x, y, g_hudTopStage.load());
			}
			if (!IsObject(g_hud.party)) {
				if (!on || !AttitudeSprite(movie, root, g_hud.party)) return;
				SetMember(g_hud.party, "scaleX", Num(kUiScale));  // its words, bars and spacing as one
				SetMember(g_hud.party, "scaleY", Num(kUiScale));
				Shadow(movie, g_hud.party);
			}
			{
				double sw = 1920, sh = 1080;
				Value stage;
				if (GetMember(root, "stage", &stage) && IsObject(stage)) { GetNumber(stage, "stageWidth", sw); GetNumber(stage, "stageHeight", sh); }
				Release(stage);
				const double top = GetTickCount64() - g_hudTopAt.load() < 500 ? double(g_hudTopStage.load()) : sh - 200.0;
				SetMember(g_hud.party, "x", Num(hudslots::PartyX(sw)));
				SetMember(g_hud.party, "y", Num(hudslots::PartyY(sh, top, scanner)));
				SetMember(g_hud.party, "rotation", Num(3.1));  // leaning with that side of the HUD
			}
			SetMember(g_hud.party, "visible", Bool(on));
			Value graphics;
			if (!on || !GetMember(g_hud.party, "graphics", &graphics) || !IsObject(graphics)) { Release(graphics); return; }
			Invoke(graphics, "clear", nullptr, 0);
			const double height = hudslots::kPartyRow * kPartyMax + hudslots::kPartyKeys;
			double keysY = -1;
			double bottom = height;
			for (int i = 0; i < kPartyMax; ++i) {
				const bool used = i < n;
				MonoEl& name = g_hud.partyName[i];
				MonoEl& order = g_hud.partyOrder[i];
				const bool keys = used && i == selected;
				if (used) bottom -= hudslots::kPartyRow + (keys ? hudslots::kPartyKeys : 0.0);  // the first one lowest
				const double top = bottom;
				if (keys) keysY = top + 47.0;
				if (ItemShow(movie, g_hud.party, name, "", used ? std::string(f[i].name) : std::string(), kTintWhite))
					ItemAt(name, ItemLayout(name, false), 0.0, top + 7.0, kBaseScale, 1.0);
				const bool plain = used && std::strcmp(f[i].order, "With you") == 0;
				if (ItemShow(movie, g_hud.party, order, "", used ? std::string(f[i].order) : std::string(), plain ? kTintGrey : kTintAmber)) {
					const Box box = ItemLayout(order, false);
					ItemAt(order, box, 220.0 - box.width * kBaseScale * 0.89, top + 7.0, kBaseScale * 0.89, 1.0);
				}
				if (!used) continue;
				const double health = std::clamp(double(f[i].health), 0.0, 1.0);
				const unsigned white = health <= 0.25 ? kRed : 0xFFFFFF;
				Bar(graphics, 0, top + 18.0, 220.0, 7.0, white, 0.22);
				if (health > 0) Bar(graphics, 0, top + 18.0, 220.0 * health, 7.0, white, 1.0);
				if (f[i].vehicleHealth < 0) continue;
				const double car = std::clamp(double(f[i].vehicleHealth), 0.0, 1.0);
				const unsigned cyan = car <= 0.25 ? kRed : kCyan;
				Bar(graphics, 0, top + 28.0, 150.0, 3.0, cyan, 0.25);
				if (car > 0) Bar(graphics, 0, top + 28.0, 150.0 * car, 3.0, cyan, 1.0);
			}
			// The one follower key, under the selected follower: what a tap does now, and the hold.
			std::string words;
			if (keysY >= 0) {
				if (prompt.tap[0]) words = prompt.tap;
			}
			if (ItemShow(movie, g_hud.party, g_hud.partyKey, words.empty() ? std::string() : CapFor(state, bindings::Action::FollowerOrder), words, kTintWhite)) {
				const Box box = ItemLayout(g_hud.partyKey, false);
				ItemAt(g_hud.partyKey, box, 220.0 - box.width * kBaseScale * 0.85, keysY, kBaseScale * 0.85, 1.0);
			}
			Release(graphics);
		}

		void WorkHud(uptr menu, uptr movie)
		{
			const Value& root = *reinterpret_cast<const Value*>(menu + 0x58);
			if (!IsObject(root) || g_hud.failed) return;
			if (!g_hud.built) {
				g_hud.movie = movie;
				if (!GetMember(root, "RightMeters_mc", &g_hud.meters) || !IsObject(g_hud.meters) || !AttitudeSprite(movie, g_hud.meters, g_hud.layer)) {
					Release(g_hud.meters);
					g_hud.failed = true;
					logger::Write("Hover UI: driving HUD could not be built (RightMeters_mc)");
					return;
				}
				g_hud.built = true;
				logger::Write("Hover UI: driving HUD added beside the game's health block");
			}
			bool own, occupied, autoOn;
			std::string summonLabel, coverLabel, autoLine, status, planLine;
			{
				std::lock_guard lk(g_ctx.lock);
				own = g_ctx.own; occupied = g_ctx.occupied; autoOn = g_ctx.autoOn;
				summonLabel = g_ctx.summonLabel; coverLabel = g_ctx.coverLabel; autoLine = g_ctx.autoLine; status = g_ctx.status;
				planLine = GetTickCount64() - g_ctx.planLineAt < 1000 ? g_ctx.planLine : std::string();
			}
			double hx, hy, hsize;
			bool edit, pick;
			const bool inVehicle = g_inVehicle.load();
			{
				std::lock_guard lk(g_lay.lock);
				hx = g_lay.hudX; hy = g_lay.hudY; hsize = g_lay.hudSize; edit = g_lay.edit;
				pick = (inVehicle ? g_lay.sel : g_lay.fsel) == kSelHud || (inVehicle && g_lay.sel == kSelAll);
			}
			const bool pad = bindings::UsingPad();
			const auto state = bindings::HudSnapshot(pad, false);
			const bool riding = passenger::RidingVehicle() != 0, driving = inVehicle && !riding;
			const bool wrecked = (inVehicle || riding) && g_vehWrecked.load();
			const float share = g_vehShare.load();
			const bool health = g_vehKnown.load() && features::On(features::Id::HealthBars);
			const bool flying = (state.context & bindlogic::kCtxFlying) != 0 || (driving && g_hovering.load());

			// The native health block's own places (its authored ones when a HUD mod renamed them).
			double bx = -303.75, by = -81.5, bw = 300.0, bh = 13.0, lineY = -93.0;
			{
				Value bar, word;
				double x, y, w, h;
				const bool found = GetMember(g_hud.meters, "HealthBarEmpty_mc", &bar) && IsObject(bar) && BoundsIn(bar, g_hud.meters, x, y, w, h) && w > 50 && h > 1;
				if (found) { bx = x; by = y; bw = w; bh = h; }
				if (GetMember(g_hud.meters, "Health_mc", &word) && IsObject(word) && BoundsIn(word, g_hud.meters, x, y, w, h) && h > 1) lineY = y + h / 2.0;
				if (!g_hud.anchorSaid) {
					g_hud.anchorSaid = true;
					logger::Write("Hover UI: health block %s: bar %.1f %.1f %.1f x %.1f, label line %.1f", found ? "found" : "NOT found (authored places used)", bx, by, bw, bh, lineY);
				}
				Release(bar); Release(word);
			}
			// The game's Boost meter (RightMeters_mc > JetpackMeterWrapper_mc, label about 20 above its bar) sits where the row would
			// go, and its hold-to-exit button (HUDVehicle_mc > GetUpButton_mc) where Lift / Descend would (2026-12-26 screenshots:
			// the row drawn across BOOST, Lift / Descend across the E). Both places are reserved whether or not the game is showing
			// them, so nothing moves or collides when they appear.
			double boostTop = -155.0, liftRight = bx - 86.0;
			{
				Value boost, car, exitButton;
				double x = 0, y = 0, w = 0, h = 0;
				if (GetMember(g_hud.meters, "JetpackMeterWrapper_mc", &boost) && IsObject(boost) && BoundsIn(boost, g_hud.meters, x, y, w, h) && h > 1 && y < lineY && y > lineY - 90.0) boostTop = y;
				if (GetMember(g_hud.meters, "HUDVehicle_mc", &car) && IsObject(car) && GetMember(car, "GetUpButton_mc", &exitButton) && IsObject(exitButton) &&
					BoundsIn(exitButton, g_hud.meters, x, y, w, h) && w > 1 && x > bx - 160.0) liftRight = std::min(liftRight, x - 8.0);
				Release(exitButton); Release(car); Release(boost);
			}
			const double rowLine = hudslots::RowY(lineY, boostTop, hsize);
			if (!g_hud.placeSaid) {
				g_hud.placeSaid = true;
				logger::Write("Hover UI: places: boost meter top %.1f, key row %.1f, lift/descend right edge %.1f", boostTop, rowLine, liftRight);
			}
			const double scale = kHudScale * hsize, right = bx + bw + hx, rowY = rowLine + hy;
			const double alpha = edit && pick && (GetTickCount64() / 300) % 2 == 0 ? 0.35 : 1.0;
			const Value& parent = g_hud.meters;
			{
				double tx = right, ty = hudslots::BlockTop(rowY, hsize, inVehicle && !planLine.empty());
				TransformPoint(movie, g_hud.meters, "localToGlobal", tx, ty);
				if (ty > 200.0) { g_hudTopStage = int(ty); g_hudTopAt = GetTickCount64(); }
			}

			// The main row.
			if (wrecked) {
				const std::string exit = ShortKey(bindings::GameLabel("Vehicle", "VehicleExit", 'E'));
				ItemShow(movie, parent, g_hud.first, "", "Wrecked", kTintRed);
				ItemShow(movie, parent, g_hud.second, exit, "Exit", kTintWhite);
				ItemShow(movie, parent, g_hud.third, "", "", kTintWhite);
			}
			else if (riding) {
				ItemShow(movie, parent, g_hud.first, CapFor(state, bindings::Action::PassengerExit), passenger::Controlling() ? "Give back control" : "Take control", kTintCyan);
				ItemShow(movie, parent, g_hud.second, ShortKey(bindings::GameLabel("Vehicle", "VehicleExit", 'E')), "Exit", kTintWhite);
				ItemShow(movie, parent, g_hud.third, "", "", kTintWhite);
			}
			else if (driving) {
				ItemShow(movie, parent, g_hud.first, CapFor(state, bindings::Action::HoverToggle), g_hovering ? "Hover" : "Drive", kTintCyan);
				ItemShow(movie, parent, g_hud.second, CapFor(state, bindings::Action::Gear), "Gear " + std::to_string(g_gear.load()), kTintCyan);
				std::string word = "Cruise";
				if (autoOn && autoLine != "CRUISING") {
					const auto metres = autoLine.rfind(" m");
					const auto from = metres == std::string::npos ? std::string::npos : autoLine.rfind(' ', metres - 1);
					word = autoLine == "FINDING TRAFFIC" ? "Finding traffic" : autoLine == "ARRIVED" ? "Arrived" : from != std::string::npos ? "Auto \xC2\xB7" + autoLine.substr(from) : "Auto";
				}
				ItemShow(movie, parent, g_hud.third, CapFor(state, bindings::Action::AutoToggle), word, autoOn ? kTintAmber : kTintGrey);
			}
			else if (own || edit) {
				const bool summoning = status.rfind("SUMMONING", 0) == 0 || status == "CALLING" || status == "MOVED TO YOU" || status == "AT SUMMON POINT";
				ItemShow(movie, parent, g_hud.first, CapFor(state, bindings::Action::Summon), summoning ? Sentence(status) : summonLabel.empty() ? "Summon" : summonLabel,
					summoning ? kTintAmber : kTintWhite);
				const bool following = !status.empty() && !summoning;
				ItemShow(movie, parent, g_hud.second, CapFor(state, bindings::Action::Cover), following ? Sentence(status) : coverLabel.empty() ? "Follow" : coverLabel,
					following ? kTintAmber : kTintWhite);
				ItemShow(movie, parent, g_hud.third, "", "", kTintWhite);
			}
			else {
				for (MonoEl* e : { &g_hud.first, &g_hud.second, &g_hud.third }) ItemShow(movie, parent, *e, "", "", kTintWhite);
			}
			RightRow({ &g_hud.first, &g_hud.second, &g_hud.third }, right, rowY, scale, alpha);

			// Lift / Descend, beside the bar, only while flying.
			// Not with the scanner out: Descend ran into the game's action bar (hudslots_test).
			const bool lifting = inVehicle && !wrecked && flying && (driving || passenger::Controlling()) && !ScannerOpen();
			ItemShow(movie, parent, g_hud.lift, lifting ? CapFor(state, bindings::Action::LiftUp) : std::string(), lifting ? "Lift" : "", kTintWhite);
			ItemShow(movie, parent, g_hud.descend, lifting ? CapFor(state, bindings::Action::LiftDown) : std::string(), lifting ? "Descend" : "", kTintWhite);
			RightRow({ &g_hud.lift }, liftRight + hx, hudslots::LiftY(by, hsize) + hy, scale, alpha);
			RightRow({ &g_hud.descend }, liftRight + hx, hudslots::DescendY(by, hsize) + hy, scale, alpha);

			// The vehicle's health: a layer over the game's bar (in the vehicle, while damaged) and its number on the Health line.
			const bool aboard = inVehicle || riding;
			const bool damaged = health && !wrecked && share < 0.999f;
			const bool number = health && (aboard ? damaged : own);
			const int percent = std::clamp(int(std::lround(share * 100.0f)), share > 0 ? 1 : 0, damaged ? 99 : 100);
			ItemShow(movie, parent, g_hud.vehicle, "", number ? "Vehicle " + std::to_string(percent) : std::string(), share <= 0.2f ? kTintRed : kTintCyan);
			RightRow({ &g_hud.vehicle }, right, lineY + hy, hudslots::VehicleWordScale(hsize), alpha);
			DrawBar(g_hud.layer, aboard && damaged, bx, by, bw, bh, share, share <= 0.2f ? kRed : kCyan, 0);

			// Test builds: the plan ledger line, faint, above the row.
			ItemShow(movie, parent, g_hud.plan, "", inVehicle ? planLine : std::string(), kTintGrey);
			RightRow({ &g_hud.plan }, right, hudslots::PlanY(rowY, hsize), scale * 0.8, alpha * 0.8);

			NearRow(movie, root, state, occupied && !inVehicle && !riding && !ScannerOpen(), edit);
			PartyRows(movie, root, state);
		}

		// hudmenu.swf EnemyHealthMeter: the bar (EnemyHealthAnimBase_mc) shows the HudEnemyData entry under the crosshair, at
		// that enemy's screen position. Ours is the same clip, one bar lower, with the vehicle's name and health.
		bool BuildVehicleBar(uptr menu, uptr movie)
		{
			const Value& root = *reinterpret_cast<const Value*>(menu + 0x58);
			if (!IsObject(root)) return false;
			Value base, holder;
			// The meter is a root member in the script export; it may sit inside EnemyHealthHolder_mc instead (2026-10-21 run: not found).
			bool meter = GetMember(root, "EnemyHealthMeter_mc", &g_ex.vbMeter) && IsObject(g_ex.vbMeter);
			if (!meter) {
				Release(g_ex.vbMeter);
				meter = GetMember(root, "EnemyHealthHolder_mc", &holder) && IsObject(holder) && GetMember(holder, "EnemyHealthMeter_mc", &g_ex.vbMeter) && IsObject(g_ex.vbMeter);
			}
			Release(holder);
			const bool haveBase = meter && GetMember(g_ex.vbMeter, "EnemyHealthAnimBase_mc", &base) && IsObject(base);
			const bool made = haveBase && CreateObject(movie, &g_ex.vbBar, "HUDMenu_fla.EnemyHealthAnimBase_72", nullptr, 0);
			bool ok = made;
			if (!ok) logger::Write("Hover UI: vehicle bar: %s", !meter ? "no EnemyHealthMeter_mc (root or EnemyHealthHolder_mc)" : !haveBase ? "no EnemyHealthAnimBase_mc in the meter" :
				"HUDMenu_fla.EnemyHealthAnimBase_72 could not be created");
			if (ok) {
				SetMember(g_ex.vbBar, "name", Str("sv_vehiclebar"));
				const Value addArgs[1] = { Arg(g_ex.vbBar) };
				Invoke(g_ex.vbMeter, "addChild", addArgs, 1);
				const Value frame[1] = { Str("Standard") };
				Invoke(g_ex.vbBar, "gotoAndStop", frame, 1);
				for (const char* hide : { "LevelNumber_mc", "LegendaryIcon_mc", "EMDamageBar_mc", "EnemyIcon_mc", "EnemyShieldAnim_mc", "EnemyHealthBarAnim_Legendary_mc",
						 "EnemyLegendaryModIcon1_mc", "EnemyLegendaryModIcon2_mc", "EnemyLegendaryModIcon3_mc" }) {
					Value c;
					if (GetMember(g_ex.vbBar, hide, &c) && IsObject(c)) SetMember(c, "visible", Bool(false));
					Release(c);
				}
				Value anim;
				ok = GetMember(g_ex.vbBar, "EnemyHealthBarAnim_mc", &anim) && IsObject(anim) && GetMember(anim, "Fill_mc", &g_ex.vbFill) && IsObject(g_ex.vbFill) &&
					GetMember(anim, "BG_mc", &g_ex.vbBg) && IsObject(g_ex.vbBg) && GetNumber(g_ex.vbBg, "width", g_ex.vbWidth) && g_ex.vbWidth > 0;
				Release(anim);
				GetMember(g_ex.vbBar, "EnemyName_tf", &g_ex.vbName);
				double bx = 0, by = 0, bh = 0;
				GetNumber(base, "x", bx);
				GetNumber(base, "y", by);
				GetNumber(base, "height", bh);
				SetMember(g_ex.vbBar, "x", Num(bx));
				SetMember(g_ex.vbBar, "y", Num(by + (bh > 0 ? bh : 40.0) + 4.0));
				SetMember(g_ex.vbBar, "visible", Bool(false));
				logger::Write("Hover UI: vehicle bar %s (under the enemy bar at %.0f, %.0f, its height %.0f; bar width %.0f)", ok ? "added" : "incomplete", bx, by, bh, g_ex.vbWidth);
			}
			Release(base);
			if (!ok) { Release(g_ex.vbName); Release(g_ex.vbBg); Release(g_ex.vbFill); Release(g_ex.vbBar); Release(g_ex.vbMeter); }  // the next try starts clean
			return ok;
		}

		void RefreshVehicleBar()
		{
			std::string name;
			float share = 0;
			{
				std::lock_guard lk(g_ctx.lock);
				name = g_ctx.vbarName;
				share = g_ctx.vbarShare;
			}
			const bool on = !name.empty();
			if (on != g_ex.vbShown) {
				SetMember(g_ex.vbBar, "visible", Bool(on));
				g_ex.vbShown = on;
			}
			if (!on) return;
			if (name != g_ex.vbText && IsObject(g_ex.vbName)) {
				SetMember(g_ex.vbName, "text", Str(name.c_str()));
				g_ex.vbText = name;
			}
			const int pct = int(std::lround(std::clamp(share, 0.0f, 1.0f) * 100.0f));
			if (pct != g_ex.vbPct) {
				SetMember(g_ex.vbFill, "width", Num(g_ex.vbWidth * pct / 100.0));
				g_ex.vbPct = pct;
			}
		}

		void WorkVehicleBar(uptr menu, uptr movie)
		{
			static int vbTries = 0;
			static ULONGLONG vbTriedAt = 0;
			if (!g_ex.vbBuilt && !g_ex.vbFailed && GetTickCount64() - vbTriedAt >= 2000) {
				vbTriedAt = GetTickCount64();
				g_ex.movie = movie;
				if (BuildVehicleBar(menu, movie)) g_ex.vbBuilt = true;
				else if (++vbTries >= 5) {  // the HUD may still be assembling: a few tries, then none
					g_ex.vbFailed = true;
					logger::Write("Hover UI: vehicle bar could not be built (EnemyHealthMeter_mc / EnemyHealthAnimBase_72)");
				}
			}
			if (g_ex.vbBuilt) RefreshVehicleBar();
		}

		void GarageHud(uptr menu, uptr movie);
		void RunHud(uptr menu, uptr movie)
		{
			GarageHud(menu, movie);
			__try { WorkHud(menu, movie); }
			__except (EXCEPTION_EXECUTE_HANDLER) {
				g_hud.failed = true;
				logger::Write("Hover UI: driving HUD: exception 0x%08lX; off until the next load", GetExceptionCode());
			}
		}

		// monoclemenu.swf: SetRightInfoDisplayState selects "MapMarker" only for an aimed POI.
		// NearbyPOIDisplay is area context and must never select a destination on its own.
		void CaptureScannerDestination(uptr movie, const Value& root)
		{
			std::string name;
			double pickForm=0,pickHandle=0;
			// These MonocleMenu fields are private. Use its public data provider instead.
			Value manager, provider, data;
			const Value providerArgs[] = { Str("MonoclePickRefData"), Bool(false), Bool(false) };
			const bool havePick = GetVariable(movie, &manager, "Shared.AS3.Data.BSUIDataManager") && IsObject(manager) &&
				InvokeR(manager, "GetDataFromClient", providerArgs, 3, &provider) && IsObject(provider) &&
				GetMember(provider, "data", &data) && IsObject(data);
			if (havePick) { GetNumber(data, "uFormID", pickForm); GetNumber(data, "uHandle", pickHandle); }
			static int pickSource = -1;
			if (pickSource != int(havePick)) {
				pickSource = int(havePick);
				logger::Write("Scanner native pick provider: %s", havePick ? "ready" : "unavailable");
			}
			Release(data); Release(provider); Release(manager);
			Value panel, marker, description, text, range, rangeText;
			double distance = 0;
			if (GetMember(root, "RightInfoDisplay_mc", &panel) && IsObject(panel) &&
				GetString(panel, "currentLabel") == "MapMarker" &&
				GetMember(panel, "MapMarkerInfo_mc", &marker) && IsObject(marker) &&
				GetMember(marker, "description_mc", &description) && IsObject(description) &&
				GetMember(description, "description_tf", &text) && IsObject(text)) {
				name = GetString(text, "text");
				// The first description line is the location; subsequent lines describe its state.
				name = name.substr(0, name.find_first_of("\r\n"));
				const auto last = name.find_last_not_of(" \t");
				name = last == std::string::npos ? "" : name.substr(0, last + 1);
				const auto first = name.find_first_not_of(" \t");
				if (first != std::string::npos) name.erase(0, first);
				if (GetMember(root, "range_mc", &range) && IsObject(range) &&
					GetMember(range, "range_tf", &rangeText) && IsObject(rangeText)) {
					const auto shown = GetString(rangeText, "text");
					distance = scannercontext::RangeMeters(shown);
					if (!std::isfinite(distance) || distance <= 0 || distance > 100000) distance = 0;
				}
			}
			Release(rangeText); Release(range);
			Release(text); Release(description); Release(marker); Release(panel);
			std::lock_guard lk(g_scanLock);
			g_pick={std::uint32_t(pickForm),std::uint32_t(pickHandle)};
			g_placeName = name;
			g_placeDistance = distance;
			g_placeAt = GetTickCount64();
		}

#include "garagepanel_draw.inl"

		void MonoWorkBody(uptr menu)
		{
			const uptr movie = *reinterpret_cast<uptr*>(menu + 0x88);
			if (movie != g_mono.movie || menu != g_mono.menu) {
				g_mono = Mono{};  // a new scanner (menu or movie): the old objects went with the old one (13:57:54 AV)
				g_mono.movie = movie;
				g_mono.menu = menu;
			}
			if (!movie) return;
			const auto& root = *reinterpret_cast<const Value*>(menu + 0x58);
			if (!IsObject(root)) return;
			CaptureScannerDestination(movie, root);
			RenderCommands(menu, movie, true);
			if (g_mono.failed) return;
			// The scanner shows: the target's name and distance by the aim point, a small action row above the HUD's row, and the
			// route and escorts as two faint lines top right. Places are the design's, on a 1920 x 1080 stage.
			double sw = 1920, sh = 1080;
			{
				Value stage;
				if (GetMember(root, "stage", &stage) && IsObject(stage)) { GetNumber(stage, "stageWidth", sw); GetNumber(stage, "stageHeight", sh); }
				Release(stage);
			}
			std::string scan, route;
			bool location, actor, hostile;
			{
				std::lock_guard lk(g_scanLock);
				scan = g_scanText; route = g_routeText;
				const bool fresh = GetTickCount64() - g_targetHintsAt < 500;
				location = fresh && g_targetLocation; actor = fresh && g_targetActor; hostile = fresh && g_targetHostile;
			}
			GarageDraw(g_garageUi[1], menu, movie, root, sw, sh, true);
			bool own, escortsAny = false;
			int escorts = 0, nearest = -1;
			{
				std::lock_guard lk(g_ctx.lock);
				own = g_ctx.own;
				for (int i = 0; i < g_ctx.rowCount && i < kMaxRows; ++i) {
					const std::string& row = g_ctx.rows[i];
					if (row.empty()) continue;
					++escorts;
					const auto m = row.rfind(" m");
					const auto from = m == std::string::npos || m == 0 ? std::string::npos : row.rfind(' ', m - 1);
					if (from != std::string::npos) { const int d = std::atoi(row.c_str() + from + 1); if (nearest < 0 || d < nearest) nearest = d; }
				}
				escortsAny = escorts > 0;
			}
			bool edit;
			int sel;
			double ax, ay, as, cx, cy, cs, ix, iy, is;
			const bool inVehicle = g_inVehicle.load();
			{
				std::lock_guard lk(g_lay.lock);
				edit = g_lay.edit; sel = inVehicle ? g_lay.sel : g_lay.fsel;
				ax = g_lay.aimX; ay = g_lay.aimY; as = g_lay.aimSize;
				cx = g_lay.scanX; cy = g_lay.scanY; cs = g_lay.scanSize;
				ix = g_lay.infoX; iy = g_lay.infoY; is = g_lay.infoSize;
			}
			const bool blink = (GetTickCount64() / 300) % 2 == 0;
			const auto alpha = [&](int which) { return edit && blink && (sel == which || sel == kSelAll) ? 0.35 : 1.0; };
			const bool driving = inVehicle && passenger::RidingVehicle() == 0;

			if (scan.empty() && edit && sel == kSelAim) scan = "Target 1240 m (sample)";
			if (ItemShow(movie, root, g_mono.aim, "", scan, kTintCyan)) {
				const Box box = ItemLayout(g_mono.aim, false);
				const double s = kHudScale * 0.89 * as;
				double x = sw / 2.0 - box.width * s / 2.0 + ax, y = sh / 2.0 + (inVehicle ? 16.0 : 48.0) + ay;
				TransformPoint(movie, root, "globalToLocal", x, y);
				ItemAt(g_mono.aim, box, x, y, s, alpha(kSelAim));
			}

			const auto state = bindings::HudSnapshot(bindings::UsingPad(), false);
			const bool sample = edit && sel == kSelScanActions;
			const auto action = [&](MonoEl& e, bool on, bindings::Action a, const char* word) {
				const std::string cap = sample ? ShortKey(bindings::Label(a)) : on ? CapFor(state, a, true, false) : std::string();
				ItemShow(movie, root, e, cap, cap.empty() ? "" : word, kTintWhite);
			};
			action(g_mono.go, location && !actor, bindings::Action::Scanner, "Go");
			action(g_mono.guard, location && !actor && (own || driving), bindings::Action::GuardPoint, "Guard");
			action(g_mono.focus, hostile && (own || driving || escortsAny), bindings::Action::FocusTarget, "Focus");
			action(g_mono.garage, !driving && g_garageCars.load() > 0, bindings::Action::Garage, "Garage");
			{
				double right = sw - 86.0 + cx, y = sh - 230.0;
				if (GetTickCount64() - g_hudTopAt.load() < 500) y = hudslots::ActionRowY(sh, double(g_hudTopStage.load()));  // never across the HUD's rows
				y += cy;
				TransformPoint(movie, root, "globalToLocal", right, y);
				RightRow({ &g_mono.go, &g_mono.guard, &g_mono.focus, &g_mono.garage }, right, y, kHudScale * 0.85 * cs, 0.85 * alpha(kSelScanActions), false, kTilt);
			}

			std::string first, second;
			if (!route.empty()) {
				const auto cut = route.find('\n');
				first = route.substr(0, cut);
				if (first.rfind("Route: ", 0) == 0) first.erase(0, 7);
				if (cut != std::string::npos) {
					auto detail = route.substr(cut + 1, route.find('\n', cut + 1) - cut - 1);
					// "Travelling | 120 m | ETA 30 s": the distance only.
					for (std::size_t at = 0; at < detail.size();) {
						auto end = detail.find(" | ", at);
						if (end == std::string::npos) end = detail.size();
						const auto part = detail.substr(at, end - at);
						if (part.size() > 2 && part.compare(part.size() - 2, 2, " m") == 0) { detail = part; break; }
						at = end + 3;
					}
					first += " \xC2\xB7 " + detail;
				}
			}
			if (escorts) second = "Escorts " + std::to_string(escorts) + (nearest >= 0 ? " \xC2\xB7 " + std::to_string(nearest) + " m" : std::string());
			if (!features::On(features::Id::StatusCard)) { first.clear(); second.clear(); }
			if (edit && sel == kSelRouteInfo) { if (first.empty()) first = "Outpost \xC2\xB7 120 m"; if (second.empty()) second = "Escorts 2 \xC2\xB7 83 m"; }
			ItemShow(movie, root, g_mono.line1, "", first, kTintCyan);
			ItemShow(movie, root, g_mono.line2, "", second, kTintGrey);
			double right = sw - 86.0 + ix, y = hudslots::RouteY(sh) + iy;
			TransformPoint(movie, root, "globalToLocal", right, y);
			const double s = kHudScale * is;
			RightRow({ &g_mono.line1 }, right, y, s, 0.85 * alpha(kSelRouteInfo));
			RightRow({ &g_mono.line2 }, right, y + 30.0 * s, s, 0.85 * alpha(kSelRouteInfo));
		}

		void MonoWork(uptr menu)
		{
			g_monoSeen = GetTickCount64();
			__try {
				MonoWorkBody(menu);
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				g_mono.failed = true;
				logger::Write("Hover UI: exception 0x%08lX in the scanner update; scanner button off until the next load", GetExceptionCode());
			}
		}

		float AdvanceDetour(uptr movie, float dt, int catchUp, bool capture)
		{
			const float r = g_advanceOriginal(movie, dt, catchUp, capture);
			// Only the movie the menu was seen with (never read through a menu pointer that may be gone).
			const uptr menu = g_hudMenu.load();
			if (menu && movie == g_hudMovie.load()) {
				Work(menu);
			}
			// The scanner screen: only its status box is used (2026-10-18: the scanner marker distance).
			const uptr mm = g_monoMenu.load();
			if (mm && movie == g_monoMovie.load()) MonoWork(mm);
			// The pause / main menu: the settings panel's category (g_set.failed: the hooks are missing).
			const uptr sm = g_setMenu.load();
			if (sm && movie == g_setMovie.load() && !g_set.failed) SettingsWork(sm, movie);
			// The local map's traffic route editor (its own star map movie only).
			routeedit::Advance(movie);
			return r;
		}

		void* MovieDtorDetour(uptr movie, unsigned flags)
		{
			const bool hud = movie && (movie == g_hudMovie.load() || movie == g_ui.movie);
			const bool mono = movie && (movie == g_monoMovie.load() || movie == g_mono.movie);
			if (hud) {
				g_hudMenu.store(0);
				g_hudMovie.store(0);
			}
			if (movie && movie == g_setMovie.load()) {
				bindings::CancelCapture();g_set.captureUI=false;
				g_setMenu.store(0);
				g_setMovie.store(0);
				g_set.movie = 0;
			}
			if (mono) {
				g_monoMenu.store(0);
				g_monoMovie.store(0);
				std::lock_guard lk(g_scanLock);
				g_placeName.clear(); g_placeAt = 0;
			}
			routeedit::MovieClosing(movie);
			void* r = g_movieDtorOriginal(movie, flags);
			routeedit::MovieGone(movie);  // only after the destructor has unlinked the editor's values
            for(auto& view:g_commandViews)if(view.movie==movie)view=CommandView{};
			// After the movie unlinked its values (they live in our memory): forget them, never release.
			if (hud) {
				Drop(false);
				g_ui.movie = 0;
				g_ui.failed = false;
				logger::Write("Hover UI: HUD movie %p destroyed; buttons forgotten", reinterpret_cast<void*>(movie));
			}
			if (mono) {
				g_mono = Mono{};
				logger::Write("Hover UI: scanner movie %p destroyed", reinterpret_cast<void*>(movie));
			}
			return r;
		}

		bool PatchSlot(std::uint32_t vtblRva, int slot, std::uint32_t expectRva, void* detour, void** original)
		{
			auto** p = reinterpret_cast<void**>(game::Base() + vtblRva) + slot;
			// The slot holds the game's own function, or another plugin's detour (Gravspace patches the same HUD slots and loads first): chain to it.
			if (reinterpret_cast<uptr>(*p) != game::Base() + expectRva) {
				MEMORY_BASIC_INFORMATION mbi{};
				const bool foreign = VirtualQuery(*p, &mbi, sizeof(mbi)) && mbi.AllocationBase && reinterpret_cast<uptr>(mbi.AllocationBase) != game::Base();
				if (!foreign) return false;
				logger::Write("Hover UI: vtable slot %d (rva %08X) was already patched by another plugin; chaining to it", slot, vtblRva);
			}
			DWORD old = 0;
			if (!VirtualProtect(p, sizeof(void*), PAGE_READWRITE, &old)) return false;
			*original = *p;
			*p = detour;
			VirtualProtect(p, sizeof(void*), old, &old);
			return true;
		}
	}

	bool Install()
	{
		void* orig = nullptr;
		if (!PatchSlot(kRvaHudMenuVtbl, kSlotUpdate, kRvaHudUpdate, reinterpret_cast<void*>(&UpdateDetour), &orig)) {
			logger::Write("Hover UI: HUDMenu vtable slot %d is not the expected function; native buttons off", kSlotUpdate);
			return false;
		}
		g_original = reinterpret_cast<Update_t>(orig);
		if (!PatchSlot(kRvaMovieImplVtbl, kSlotAdvance, kRvaMovieAdvance, reinterpret_cast<void*>(&AdvanceDetour), &orig)) {
			logger::Write("Hover UI: MovieImpl vtable slot %d is not Advance; native buttons off", kSlotAdvance);
			return false;
		}
		g_advanceOriginal = reinterpret_cast<Advance_t>(orig);
		if (PatchSlot(kRvaMovieImplVtbl, 0, kRvaMovieDtor, reinterpret_cast<void*>(&MovieDtorDetour), &orig)) {
			g_movieDtorOriginal = reinterpret_cast<MovieDtor_t>(orig);
		}
		else {
			// Without it a stale menu would crash the next load: no native buttons.
			logger::Write("Hover UI: MovieImpl vtable slot 0 is not the destructor; native buttons off");
			return false;
		}
		if (PatchSlot(kRvaMonoVtbl, kSlotMessage, kRvaMonoMessage, reinterpret_cast<void*>(&MonoMessageDetour), &orig)) {
			g_monoOriginal = reinterpret_cast<Message_t>(orig);
		}
		else {
			logger::Write("Hover UI: MonocleMenu vtable slot %d is not the expected function; no scanner button", kSlotMessage);
		}
		InstallSettings();
		{
			std::lock_guard lk(g_lay.lock);
			LoadLayout();
		}
		logger::Write("Hover UI: HUD menu and movie advance hooked (main thread %lu)", GetCurrentThreadId());
		return true;
	}

	bool IsScannerOpen() { return ScannerOpen(); }
    bool Editing(){return g_editOn.load();}
	ScannerPick ScannerPickContext(){
		std::lock_guard lk(g_scanLock);
		return ScannerOpen()&&GetTickCount64()-g_placeAt<200?g_pick:ScannerPick{};
	}

	ScannerDestination ScannerDestinationContext()
	{
		std::lock_guard lk(g_scanLock);
		return ScannerOpen() && GetTickCount64() - g_placeAt < 200 ? ScannerDestination{g_placeName, g_placeDistance} : ScannerDestination{};
	}

	void SetRoute(const char* text,const char* skipKey,const char* clearKey,const char* retryKey)
	{
		std::lock_guard lk(g_scanLock);
		g_routeText=text ? text : "";
		g_routeSkipKey=skipKey?skipKey:"";g_routeClearKey=clearKey?clearKey:"";g_routeRetryKey=retryKey?retryKey:"";
	}

	void SetScan(const char* text)
	{
		std::lock_guard lk(g_scanLock);
        g_scanText = text ? text : "";
        if(g_scanText.empty()){g_targetLocation=g_targetActor=g_targetHostile=g_targetExact=g_targetSavedSpot=false;g_targetHintsAt=0;}
    }
    void SetTargetHints(bool location,bool actor,bool hostile,bool exact,bool savedSpot){
        std::lock_guard lk(g_scanLock);g_targetLocation=location;g_targetActor=actor;g_targetHostile=hostile;g_targetExact=exact;g_targetSavedSpot=savedSpot;g_targetHintsAt=GetTickCount64();
    }

	void SetState(bool inVehicle, bool hovering, int gear, bool accelHeld)
	{
		static bool was = false;
		if (inVehicle && !was) {  // a boarding: the entry keys show for kTeachMs
			g_boardedAt = GetTickCount64();
			++g_rides;
			{
				std::lock_guard lk(g_lay.lock);
				SaveLayout();
			}
		}
		was = inVehicle;
		g_inVehicle = inVehicle;
		g_hovering = hovering;
		g_gear = gear;
		g_accelHeld = accelHeld;
	}

	void SetKeyNames(const char* accel, const char* brake)
	{
		std::lock_guard lk(g_keyLock);
		if (g_accelName != accel) g_accelName = accel;
		if (g_brakeName != brake) g_brakeName = brake;
	}

	void SetCall(bool available, const char* key)
	{
		g_callAvail = available;
		std::lock_guard lk(g_callLock);
		if (g_callKey != key) g_callKey = key;
	}

	void SetFollow(bool on) { g_followOn = on; }

	void SetStatus(int state) { g_status = state; }

	void SetFollowKey(const char* key)
	{
		std::lock_guard lk(g_callLock);
		if (g_followKey != key) g_followKey = key;
	}

	void SetFoot(bool own, bool nearOwn, const char* summonKey, const char* followKey, const char* useKey, const char* status,
		const char* summonLabel, const char* coverLabel)
	{
		std::lock_guard lk(g_ctx.lock);
		if (g_ctx.summonLabel != summonLabel) g_ctx.summonLabel = summonLabel;
		if (g_ctx.coverLabel != coverLabel) g_ctx.coverLabel = coverLabel;
		g_ctx.own = own;
		g_ctx.nearOwn = nearOwn;
		if (g_ctx.summonKey != summonKey) g_ctx.summonKey = summonKey;
		if (g_ctx.followKey != followKey) g_ctx.followKey = followKey;
		if (g_ctx.useKey != useKey) g_ctx.useKey = useKey;
		if (g_ctx.status != status) g_ctx.status = status;
	}

	void SetOccupied(bool facing, const char* key)
	{
		std::lock_guard lk(g_ctx.lock);
		g_ctx.occupied = facing;
		if (g_ctx.occKey != key) g_ctx.occKey = key;
	}

	void SetTripStatus(bool on, const char* line)
	{
		std::lock_guard lk(g_ctx.lock);
		g_ctx.autoOn = on;
		if (g_ctx.autoLine != line) g_ctx.autoLine = line;
	}

	void SetLifebar(const char* line)
	{
		std::lock_guard lk(g_ctx.lock);
		if (g_ctx.lifebar != line) g_ctx.lifebar = line;
	}

	void SetPlanLine(const char* line)
	{
#ifndef FVO_RELEASE
		std::lock_guard lk(g_ctx.lock);
		if (g_ctx.planLine != line) g_ctx.planLine = line ? line : "";
		g_ctx.planLineAt = GetTickCount64();
#else
		(void)line;
#endif
	}

	void SetVehicleBar(const char* name, float share)
	{
		std::lock_guard lk(g_ctx.lock);
		if (g_ctx.vbarName != name) g_ctx.vbarName = name;
		g_ctx.vbarShare = share;
	}

	void SetAutoKey(const char* key)
	{
		std::lock_guard lk(g_ctx.lock);
		if (g_ctx.autoKey != key) g_ctx.autoKey = key;
	}

	void SetRows(int count, const char* const* lines)
	{
		std::lock_guard lk(g_ctx.lock);
		g_ctx.rowCount = std::clamp(count, 0, kMaxRows);
		for (int i = 0; i < kMaxRows; ++i) {
			const std::string t = i < g_ctx.rowCount && lines && lines[i] ? lines[i] : "";
			if (g_ctx.rows[i] != t) g_ctx.rows[i] = t;
		}
	}

	void Reset() {
        {std::lock_guard lk(g_lay.lock);g_lay.edit=false;g_editOn=false;}
		g_reset = true;
		std::lock_guard lk(g_scanLock);
		g_placeName.clear(); g_placeAt = 0;
		g_scanText.clear();
		g_routeText.clear();
		g_routeSkipKey.clear();g_routeClearKey.clear();g_routeRetryKey.clear();
	}

	namespace
	{
		// The editor's pick order (caller holds g_lay.lock): the added rows, then in the vehicle the entry keys (WASD), the
		// VTOL instrument and the rover widget's own clips.
		std::vector<int> SelOrder(bool inVehicle)
		{
			std::vector<int> o = { kSelHud, kSelAim, kSelScanActions, kSelRouteInfo };
			if (!inVehicle) return o;
			for (int i : { int(kSelAttitude), int(kSelAttitudeText) }) o.push_back(i);
			for (int i = 0; i < int(g_lay.natNames.size()); ++i) o.push_back(kSelNative + i);
			o.push_back(kSelAll);
			return o;
		}

		// The picked element's on-screen name (caller holds g_lay.lock).
		std::string SelName(bool inVehicle)
		{
			const int s = inVehicle ? g_lay.sel : g_lay.fsel;
			switch (s) {
			case kSelHud: return "HUD row (by Health)";
			case kSelAim: return "Target (scanner)";
			case kSelScanActions: return "Scanner actions";
			case kSelRouteInfo: return "Route and escorts";
			case kSelAttitude: return "VTOL attitude";
			case kSelAttitudeText: return "VTOL attitude text";
			case kSelAll: return "All vehicle HUD";
			default: break;
			}
			if (s >= kSelNative && s - kSelNative < int(g_lay.natNames.size())) return hudprompts::NativeName(g_lay.natNames[s - kSelNative], std::size_t(s - kSelNative));
			return "HUD element " + std::to_string(s);
		}
	}

	void EditTick(bool focused)
	{
		SampleVehicle(focused);
		// F7 on the local map belongs to the traffic route editor (routeedit.cpp); drain the HUD editor's key meanwhile.
		if (routeedit::MapOpen(1000) || routeedit::PhotoOpen()) { bindings::Triggered(bindings::Action::HudEdit); return; }
		static bool down[14] = {};
		static ULONGLONG repeatAt[14] = {};
		// 10..13: + / - on the main row and the number pad (the size, while editing).
		const bindings::Action commands[14]={bindings::Action::HudEdit,bindings::Action::HudPrevious,bindings::Action::HudNext,
			bindings::Action::HudLeft,bindings::Action::HudRight,bindings::Action::HudUp,bindings::Action::HudDown,
			bindings::Action::HudSpacingLess,bindings::Action::HudSpacingMore,bindings::Action::HudReset,
			bindings::Action::HudGrow,bindings::Action::HudGrow,bindings::Action::HudShrink,bindings::Action::HudShrink};
		const ULONGLONG now=GetTickCount64();bool press[14]{};
		for(int i=0;i<14;++i){
			const bool held=focused&&bindings::Held(commands[i],0);
			press[i]=bindings::Triggered(commands[i]);
			if(held&&!down[i])repeatAt[i]=now+350;
			else if(held&&((i>=3&&i<=8)||i>=10)&&now>=repeatAt[i]){press[i]=true;repeatAt[i]=now+40;}
			down[i]=held;
		}
		std::lock_guard lk(g_lay.lock);
		g_editOn = g_lay.edit;
		const bool vehicle = g_inVehicle.load();
		int& selected = vehicle ? g_lay.sel : g_lay.fsel;
		if (press[0]) {
			if (!bindings::Allowed() && !g_lay.edit) return;  // the buttons are visible in the rover or on foot
			if (!g_lay.edit) {
				const auto order = SelOrder(vehicle);
				if (std::find(order.begin(), order.end(), selected) == order.end()) selected = kSelHud;
			}
			g_lay.edit = !g_lay.edit;
			g_editOn = g_lay.edit;
			if (!g_lay.edit) SaveLayout();
			logger::Write("Hover UI: layout edit %s", g_lay.edit ? "ON" : "OFF, saved to hoverui.ini");
			notify::Show(g_lay.edit ? "Editing: %s" : "HUD saved", g_lay.edit ? SelName(vehicle).c_str() : "");
			return;
		}
		if (!g_lay.edit) return;
		if (press[1] || press[2]) {
			const auto order = SelOrder(vehicle);
			const auto found = std::find(order.begin(), order.end(), selected);
			int index = found == order.end() ? 0 : int(found - order.begin());
			index = (index + (press[1] ? int(order.size()) - 1 : 1)) % int(order.size());
			selected = order[std::size_t(index)];
			notify::Show("Editing: %s", SelName(vehicle).c_str());
		}
		const int sel = selected;
		const bool all = vehicle && sel == kSelAll;
		const auto picked = [&](int which) { return all || sel == which; };
		struct Added { int sel; double *x, *y, *size; };
		const Added added[4] = { { kSelHud, &g_lay.hudX, &g_lay.hudY, &g_lay.hudSize }, { kSelAim, &g_lay.aimX, &g_lay.aimY, &g_lay.aimSize },
			{ kSelScanActions, &g_lay.scanX, &g_lay.scanY, &g_lay.scanSize }, { kSelRouteInfo, &g_lay.infoX, &g_lay.infoY, &g_lay.infoSize } };
		bool changed = false;
		if (press[10] || press[11] || press[12] || press[13]) {
			// + / -: the selected element (or every member of a selected group) grows / shrinks by 5 %, saved at once.
			const double delta = (press[10] || press[11]) ? 0.05 : -0.05;
			std::vector<double*> sizes;
			for (const auto& a : added) if (picked(a.sel)) sizes.push_back(a.size);
			if (vehicle) {
				if (picked(kSelAttitude)) sizes.push_back(&g_lay.attitudeSize);
				if (picked(kSelAttitudeText)) sizes.push_back(&g_lay.attitudeTextSize);
			}
			if (sizes.empty()) notify::Show("%s: size can't be changed", SelName(vehicle).c_str());
			else {
				for (double* v : sizes) *v = std::clamp(std::round((*v + delta) * 100.0) / 100.0, kMinSize, kMaxSize);
				changed = true;
				logger::Write("Hover UI: %s size -> %.2f (%zu elements)", SelName(vehicle).c_str(), *sizes.front(), sizes.size());
			}
		}
		const double step = focused && bindings::Held(bindings::Action::HudFast, VK_CONTROL) ? 10.0 : 1.0;
		const double dx = (press[4] ? step : 0.0) - (press[3] ? step : 0.0);
		const double dy = (press[6] ? step : 0.0) - (press[5] ? step : 0.0);
		if (dx != 0.0 || dy != 0.0) {
			for (const auto& a : added) if (picked(a.sel)) { *a.x += dx; *a.y += dy; }
			if (vehicle) {
				if (picked(kSelAttitude)) { g_lay.attitudeX += dx; g_lay.attitudeY += dy; }
				if (picked(kSelAttitudeText)) { g_lay.attitudeTextX += dx; g_lay.attitudeTextY += dy; }
				for (int i = 0; i < int(g_lay.natNames.size()); ++i) {
					if (!picked(kSelNative + i)) continue;
					auto& o = g_lay.natOff[g_lay.natNames[i]];
					o.first += dx; o.second += dy;
				}
			}
			changed = true;
		}
		if (press[9]) {
			// Delete: the picked element back to its default place.
			for (const auto& a : added) if (sel == a.sel) { *a.x = 0; *a.y = 0; *a.size = 1.0; changed = true; }
			if (vehicle) {
				if (sel == kSelAttitude) { g_lay.attitudeX = kDefAttX; g_lay.attitudeY = kDefAttY; g_lay.attitudeSize = kDefAttSize; changed = true; }
				if (sel == kSelAttitudeText) { g_lay.attitudeTextX = kDefAttTextX; g_lay.attitudeTextY = kDefAttTextY; g_lay.attitudeTextSize = kDefAttTextSize; changed = true; }
				if (sel >= kSelNative && sel - kSelNative < int(g_lay.natNames.size())) { g_lay.natOff.erase(g_lay.natNames[sel - kSelNative]); changed = true; }
			}
		}
		if (changed) SaveLayout();
	}
}
