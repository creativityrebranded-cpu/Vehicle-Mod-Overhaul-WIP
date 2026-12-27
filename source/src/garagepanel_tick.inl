// Time slows while the panel is open: the two values the game's own "sgtm" command writes (FUN_140C41640). Touched only
// when the game runs at normal speed, and put back to it. The values do nothing until the two calls that command makes
// next: combine the entries (FUN_140900490) and hand the result to the game's timer (FUN_1422CCD40). Without them time
// ran on at full speed (2026-12-26).
std::uint8_t g_garageTimeKind = 1;
float g_garageTimeApplied = 1.0f;
bool GarageTime(float value, float expect)
{
	__try {
		const uptr mgr = *reinterpret_cast<uptr*>(game::Base() + 0x061DD4C8);
		const uptr p = mgr ? *reinterpret_cast<uptr*>(mgr + 0x18) : 0;
		if (!p || std::fabs(*reinterpret_cast<float*>(p + 4) - expect) > 0.001f || std::fabs(*reinterpret_cast<float*>(p + 8) - expect) > 0.001f) return false;
		*reinterpret_cast<float*>(p + 4) = value;
		*reinterpret_cast<float*>(p + 8) = value;
		if (value < 1.0f) { g_garageTimeKind = *reinterpret_cast<std::uint8_t*>(p); *reinterpret_cast<std::uint8_t*>(p) = 1; }
		else *reinterpret_cast<std::uint8_t*>(p) = g_garageTimeKind;
		reinterpret_cast<void (*)(uptr)>(game::Base() + 0x00900490)(mgr);
		g_garageTimeApplied = *reinterpret_cast<float*>(mgr + 0x20);
		reinterpret_cast<void (*)(void*, float, char)>(game::Base() + 0x022CCD40)(nullptr, g_garageTimeApplied, 1);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
const char* GarageFormName(uptr form)
{
	__try { return form ? reinterpret_cast<const char* (*)(uptr)>((*reinterpret_cast<void***>(form))[0x268 / 8])(form) : nullptr; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
uptr GarageForm(unsigned id) { return id ? reinterpret_cast<uptr (*)(std::uint32_t)>(game::Base() + addr::kLookupFormById)(id) : 0; }
unsigned GarageBaseId(uptr ref)
{
	__try {
		const uptr base = ref ? *reinterpret_cast<uptr*>(ref + 0x98) : 0;
		return base ? *reinterpret_cast<std::uint32_t*>(base + off::kFormId) : 0;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool GarageDistance(uptr ref, uptr player, double& out)
{
	__try {
		if (!ref || !player) return false;
		const auto* a = reinterpret_cast<const float*>(ref + off::kRefPosition);
		const auto* b = reinterpret_cast<const float*>(player + off::kRefPosition);
		const double d = std::hypot(double(a[0]) - b[0], double(a[1]) - b[1]);
		if (!std::isfinite(d)) return false;
		out = d;
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

std::vector<GarageRow> GarageRows(const std::vector<trafficpool::GarageCar>& cars)
{
	const uptr player = *reinterpret_cast<uptr*>(game::Base() + addr::kPlayerCharacterPtr);
	const unsigned picked = trafficpool::GarageSelected();
	const auto row = [&](unsigned id, unsigned vehicle, const std::string& name, unsigned base) {
		GarageRow r{ id, name, {}, {}, picked == id || (!id && vehicle && picked == vehicle) };  // row 0 is your own car
		const uptr ref = GarageForm(vehicle);
		const char* type = GarageFormName(GarageForm(base ? base : GarageBaseId(ref)));
		if (type) r.type = type;
		double d = 0;
		if (vehicle && vehiclehits::Wrecked(vehicle)) r.status = "Wrecked";
		else if (r.picked) r.status = "Picked";
		else if (GarageDistance(ref, player, d)) {
			r.status = d < 1000 ? std::to_string(int(d)) + " m" : std::to_string(int(d / 1000)) + "." + std::to_string(int(d / 100) % 10) + " km";
		}
		else r.status = "Stored";
		return r;
	};
	const std::string own = trafficpool::OwnVehicleName();
	std::vector<GarageRow> rows{ row(0, vehicleflight::OwnRoverId(), own.empty() ? "Your vehicle" : own, 0) };
	// Your own car can also be in the garage's records (it was listed twice, 2026-12-26): row 0 already is that car.
	const unsigned mine = vehicleflight::OwnRoverId();
	for (const auto& c : cars) if (c.vehicle != mine) rows.push_back(row(c.vehicle, c.vehicle, c.name, c.base));
	return rows;
}

void GarageTick(bool focused)  // main thread
{
	static ULONGLONG countAt = 0, openedAt = 0, filledAt = 0;
	static bool slowed = false, was[6] = {};
	const ULONGLONG now = GetTickCount64();
	if (now - countAt >= 500) { countAt = now; g_garageCars = features::On(features::Id::Garage) ? int(trafficpool::Garage().size()) : 0; }
	bool open;
	{ std::lock_guard lk(g_garage.lock); open = g_garage.open; }
	const bool usable = focused && !g_inVehicle.load() && bindings::Allowed() && features::On(features::Id::Garage);  // a menu or typing closes it
	const std::uint32_t pad = bindings::PadState();
	const bool key[6] = {
		(GetAsyncKeyState(VK_UP) & 0x8000) != 0 || (pad & (bindlogic::kDUp | bindlogic::kLUp)) != 0,
		(GetAsyncKeyState(VK_DOWN) & 0x8000) != 0 || (pad & (bindlogic::kDDown | bindlogic::kLDown)) != 0,
		(GetAsyncKeyState('E') & 0x8000) != 0 || (pad & bindlogic::kA) != 0,
		(GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 || (pad & bindlogic::kB) != 0,
		bindings::Held(bindings::Action::Summon, 'N'),
		false
	};
	bool close = false, pick = false, summon = false;
	if (!open) {
		if (usable && g_garageCars.load() > 0 && bindings::Triggered(bindings::Action::Garage)) {
			auto rows = GarageRows(trafficpool::Garage());
			std::lock_guard lk(g_garage.lock);
			g_garage.cursor = 0;
			for (int i = 0; i < int(rows.size()); ++i) if (rows[i].picked) g_garage.cursor = i;
			g_garage.rows = std::move(rows);
			g_garage.open = true;
			openedAt = filledAt = now;
			std::copy(key, key + 6, was);
			bindings::g_panelKeys = true;
			slowed = GarageTime(0.15f, 1.0f);
			logger::Write("Garage: opened (%zu cars, scanner %d); time %s, game multiplier %.2f", g_garage.rows.size() - 1, int(ScannerOpen()),
				slowed ? "slowed" : "NOT slowed (not at normal speed or not readable)", g_garageTimeApplied);
		}
		return;
	}
	inputgate::WheelForEditor(true);
	const int wheel = inputgate::TakeWheel();
	const auto pressed = [&](int i) { return key[i] && !was[i]; };
	unsigned chosen = 0;
	{
		std::lock_guard lk(g_garage.lock);
		const int n = int(g_garage.rows.size());
		int step = (pressed(1) ? 1 : 0) - (pressed(0) ? 1 : 0) - wheel;
		if (step) logger::Write("Garage: choose step %d (wheel %d) of %d rows", step, wheel, n);
		if (n > 0 && step) g_garage.cursor = ((g_garage.cursor + step) % n + n) % n;
		summon = pressed(4) && g_garage.cursor < n;
		pick = (pressed(2) || summon) && g_garage.cursor < n;
		if (pick) chosen = g_garage.rows[g_garage.cursor].id;
	}
	close = pick || pressed(3) || !usable || now - openedAt > 30000;
	std::copy(key, key + 6, was);
	if (pick) trafficpool::SelectGarage(chosen);
	if (!close) {
		if (now - filledAt >= 500) {
			filledAt = now;
			auto rows = GarageRows(trafficpool::Garage());
			std::lock_guard lk(g_garage.lock);
			g_garage.rows = std::move(rows);
			g_garage.cursor = std::clamp(g_garage.cursor, 0, int(g_garage.rows.size()) - 1);
		}
		return;
	}
	{ std::lock_guard lk(g_garage.lock); g_garage.open = false; }
	bindings::g_panelKeys = false;
	inputgate::WheelForEditor(false);
	const bool restored = slowed && GarageTime(1.0f, 0.15f);
	logger::Write("Garage: closed (%s); time %s, game multiplier %.2f", summon ? "summoned" : pick ? "picked" : !usable ? "not on foot or a menu took over" : now - openedAt > 30000 ? "left open 30 s" : "Esc",
		!slowed ? "was not slowed" : restored ? "back to normal" : "NOT restored", g_garageTimeApplied);
	slowed = false;
	if (summon) vehicleflight::RequestSummon();
}
