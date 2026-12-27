// The garage panel (2026-12-26): every car you keep, pick one, Summon / Follow then act on it. On foot, double tap N, scanner out or not.
// State is made on the main thread (GarageTick) and drawn (GarageDraw) in the scanner's movie while it is out, else the HUD's.
constexpr int kGarageRows = 6;
struct GarageRow { unsigned id = 0; std::string name, type, status; bool picked = false; };
struct GaragePanel { std::mutex lock; std::vector<GarageRow> rows; int cursor = 0; bool open = false; } g_garage;
std::atomic<int> g_garageCars{ 0 };
// The panel's own clips, one set per movie (0 the HUD's, 1 the scanner's).
struct GarageUi
{
	uptr movie = 0, menu = 0;
	Value dim, panel;
	MonoEl gtitle, gcount, gname[kGarageRows], gstatus[kGarageRows], ghint[4];
} g_garageUi[2];
