// The picture the health display shows for that type (the game's weapon-icon library; vehicleicons.h). The Deimos's long
// rovers have their own; the REV-8 and the speeder mods (their records name the Rev8 icon) share the other.
void GarageIcon(const Value& g, const std::string& type, double x, double y)
{
	std::string t = type;
	for (auto& c : t) c = char(std::toupper(static_cast<unsigned char>(c)));
	const auto draw = [&](const vehicleicons::Step* steps, std::size_t n) {
		constexpr double k = 0.38;  // about 38 units wide, inside the row's icon column
		const Value fill[] = { Num(0xFFFFFF), Num(1.0) };
		Invoke(g, "beginFill", fill, 2);
		for (std::size_t i = 0; i < n; ++i) {
			const auto& s = steps[i];
			const Value to[] = { Num(x + s.x * k), Num(y + s.y * k) };
			if (s.kind == 2) { const Value curve[] = { Num(x + s.cx * k), Num(y + s.cy * k), to[0], to[1] }; Invoke(g, "curveTo", curve, 4); }
			else Invoke(g, s.kind ? "lineTo" : "moveTo", to, 2);
		}
		Invoke(g, "endFill", nullptr, 0);
	};
	if (t.find("DEIMOG") != std::string::npos) draw(vehicleicons::kDeimog, std::size(vehicleicons::kDeimog));
	else draw(vehicleicons::kRev8, std::size(vehicleicons::kRev8));
}

void GarageDraw(GarageUi& ui, uptr menu, uptr movie, const Value& root, double sw, double sh, bool here)
{
	const bool gone = &ui == &g_garageUi[0] && g_garageHudGone.exchange(false);
	if (gone || ui.movie != movie || ui.menu != menu) { ui = GarageUi{}; ui.movie = movie; ui.menu = menu; }  // the old movie took its clips with it
	std::vector<GarageRow> rows;
	int cursor = 0;
	bool open = false;
	{
		std::lock_guard lk(g_garage.lock);
		open = g_garage.open && here;
		if (open) { rows = g_garage.rows; cursor = g_garage.cursor; }
	}
	if (!IsObject(ui.panel)) {
		if (!open || !AttitudeSprite(movie, root, ui.dim) || !AttitudeSprite(movie, root, ui.panel)) return;
		// Bottom right, ending above the HUD's rows and the game's meters.
		double x = hudslots::GarageX(sw), y = hudslots::GarageY(sh);
		TransformPoint(movie, root, "globalToLocal", x, y);
		SetMember(ui.panel, "x", Num(x));
		SetMember(ui.panel, "y", Num(y));
		SetMember(ui.panel, "rotation", Num(3.1));
		SetMember(ui.panel, "scaleX", Num(kUiScale));  // words, keys, icons, rows and gaps as one
		SetMember(ui.panel, "scaleY", Num(kUiScale));
		Value g;
		if (GetMember(ui.dim, "graphics", &g) && IsObject(g)) Bar(g, -2000, -2000, 8000, 8000, 0x03090C, 0.55);
		Release(g);
	}
	SetMember(ui.dim, "visible", Bool(open));
	SetMember(ui.panel, "visible", Bool(open));
	Value g;
	if (!open || !GetMember(ui.panel, "graphics", &g) || !IsObject(g)) { Release(g); return; }
	Invoke(g, "clear", nullptr, 0);
	const double s = kBaseScale, fine = kBaseScale * 0.85;
	const auto put = [&](MonoEl& e, const std::string& text, int tint, double x, double y, double scale, bool alignRight) {
		if (!ItemShow(movie, ui.panel, e, "", text, tint)) return;
		const Box box = ItemLayout(e, false);
		ItemAt(e, box, alignRight ? x - box.width * scale : x, y, scale, 1.0);
	};
	const int n = int(rows.size());
	const int first = std::clamp(cursor - (kGarageRows - 1), 0, std::max(0, n - kGarageRows));
	put(ui.gtitle, "Garage", kTintCyan, 0, 0, s, false);
	put(ui.gcount, "Time slowed", kTintGrey, 370, 0, fine, true);
	for (int i = 0; i < kGarageRows; ++i) {
		const bool used = first + i < n;
		const double y = 32.0 + 30.0 * i;
		const GarageRow row = used ? rows[first + i] : GarageRow{};
		if (used && first + i == cursor) { Bar(g, -8, y - 14, 386, 28, 0x090E0C, 0.7); Bar(g, -8, y - 14, 2, 28, 0xFFFFFF, 1.0); }
		if (used) GarageIcon(g, row.type, 18, y);
		put(ui.gname[i], used ? row.type.empty() || row.type == row.name ? row.name : row.name + " \xC2\xB7 " + row.type : std::string(), kTintWhite, 46, y, s, false);
		put(ui.gstatus[i], row.status, row.status == "Picked" || row.status == "Wrecked" ? kTintAmber : kTintGrey, 370, y, fine, true);
	}
	const char* caps[4] = { "Wheel", "E", "N", "Esc" };
	const char* words[4] = { "Choose", "Pick", "Summon", "Close" };
	for (int i = 0; i < 4; ++i) ItemShow(movie, ui.panel, ui.ghint[i], i == 2 ? ShortKey(bindings::Label(bindings::Action::Summon)) : std::string(caps[i]), words[i], kTintWhite);
	RightRow({ &ui.ghint[0], &ui.ghint[1], &ui.ghint[2], &ui.ghint[3] }, 370, 40.0 + 30.0 * std::min(n, kGarageRows), fine, 1.0);
	Release(g);
}


// Normal play: the HUD's movie carries the panel (the scanner's does while it is out).
void GarageHudBody(uptr menu, uptr movie)
{
	const auto& root = *reinterpret_cast<const Value*>(menu + 0x58);
	if (!IsObject(root)) return;
	double sw = 1920, sh = 1080;
	Value stage;
	if (GetMember(root, "stage", &stage) && IsObject(stage)) { GetNumber(stage, "stageWidth", sw); GetNumber(stage, "stageHeight", sh); }
	Release(stage);
	GarageDraw(g_garageUi[0], menu, movie, root, sw, sh, !ScannerOpen());
}
void GarageHud(uptr menu, uptr movie)
{
	static bool failed = false;
	if (failed) return;
	__try { GarageHudBody(menu, movie); }
	__except (EXCEPTION_EXECUTE_HANDLER) { failed = true; logger::Write("Garage: HUD panel: exception 0x%08lX; off until restart", GetExceptionCode()); }
}
