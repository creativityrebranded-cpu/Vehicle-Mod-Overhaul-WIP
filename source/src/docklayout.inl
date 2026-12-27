// The F7 dock (2026-11-06): the in-game Traffic Manager built from the approved HTML design, notes/traffic-editor-html/ (Show = Proposal:
// main dock; NOTES.md lists every level and control). Included by routeedit.cpp after contextedit.inl; pure parts in f7dock.h.
// Levels: Routes > Route > Tile / Point, plus Types, Arrive and City. Breadcrumbs go up; cards, the Point / Tile pickers, Types, Open and
// Arrive go down, and every one of those carries the navigation look (teal frame and a teal tab with an arrow, Button::nav). One save
// column: Test, Update Route, Cancel, Save, Permanent Save, Permanent Delete, then Delete point / Delete route. Every value with - and + also takes a
// typed number (click it, type, Enter; Tab moves on; Esc cancels).
// Selection (user, 2026-11-06): click a point = that point; click a line = the tile under the click; double-click a line = every tile;
// double-click a point = every point; Ctrl+click adds or removes one. Edits apply to every selected item. Selected points also go into
// g_ed.picks, so the existing group move, height keys and delete work on all of them unchanged.
// Field boxes and line endings are written as road_boxes / line_end / line_arrive (roadplan.h, routeend.h). D11 is NOT approved: a stored
// rounded, tube or trapezoid tile is never shown as a box; its cube says so and its faces only start once someone sets them.
// Every path traces OBS system=f7.dock with a reason. Reverse, Copy, Mirror, Colour and Readme stay out (user, 2026-11-06).
// 2026-11-08 restore (notes/f7-restore-20261108/CHANGE_CARDS.md, user: "I need everything in places built, then problem list and readme for
// each of the headings, and nodes and route extras too"): Places (landings with access and wires, zones, shapes, junctions), the Nodes
// view, Route extras (Reverse, Copy, Mirror and Colour come back here, at the user's new request), a Readme per menu (the only side box),
// Problems grouped in the bar, bars sized to their content. Every control is an existing editor action; the dock only shows it.
// Editor only: the traffic runtime still reads no landing, zone or junction (stripped 2026-11-05; turning that on is the user's call).
// 2026-12-26: the screen is redrawn to notes/TRAFFIC_MANAGER_UI_DESIGN_20261226.md (see "layout" below); actions and ids are the same.

constexpr int kDockLevelBase = 20000;  // + f7dock::Level: breadcrumbs and the City / Types / Arrive doors
constexpr int kDockNavPointPrev = 20010, kDockNavPointNext = 20011, kDockNavTilePrev = 20012, kDockNavTileNext = 20013, kDockPickPoint = 20014, kDockPickTile = 20015;
constexpr int kDockSelOne = 20020, kDockSelAllPoints = 20021, kDockSelAllTiles = 20022, kDockTest = 20030, kDockCardPrev = 20031, kDockCardNext = 20032, kDockUpdateRoute = 20033;
constexpr int kDockTravel = 20040, kDockEnd = 20043, kDockAlong = 20046, kDockAgainst = 20047;
constexpr int kDockOneWay = 20048, kDockTwoWay = 20049;
// The 2026-12-26 look's own controls: open a tile's setting, Back, sub-screens, delete question, viewed traffic level, access side, problem stepper, Readme.
constexpr int kHudOpen = 25000, kHudBack = 25100, kHudSub = 25110, kHudAskDelete = 25120, kHudDeleteYes = 25121, kHudDeleteNo = 25122, kHudBand = 25130, kHudSide = 25140, kHudProbPrev = 25150, kHudProbNext = 25151, kHudReadme = 25160;
constexpr unsigned kHudFill = 0x090E0C, kHudEdge = 0xC9D0D0;
constexpr int kDockTileTravel = 20050, kDockSolids = 20053, kDockJoin = 20055, kDockSharp = 20060, kDockRound = 20061, kDockPark = 20070;
constexpr int kDockCityOn = 20080, kDockCityOff = 20081, kDockOrigOn = 20082, kDockOrigOff = 20083, kDockAllowAll = 20099, kDockType = 20100;
// Cards RI-3, HV-4 (routeitems.inl, included after this file): the Problems level, its actions and the drive preview.
bool ItemsAction(int id); void ItemsLayout(const trafficdata::Route& r, editorcontext::Rect d, double top, double area); void ItemsStartPreview(const trafficdata::Route& r); int ItemsWarningCount(); void ItemsShowPreview();
constexpr int kDockHealthAllow = 20098;  // card FR1: allow every model Health left out on this Types list
// Cards R2-R6 (2026-11-08). Levels from Places up use their own door ids (kDockLevelBase + 10.. would be the pickers' ids).
constexpr int kDockGoBase = 22000;  // + f7dock::Level, for levels >= Places
inline int DockLevelId(int level) { return level < f7dock::Places ? kDockLevelBase + level : kDockGoBase + level; }
inline int DockIdLevel(int id) { if (id >= kDockLevelBase && id < kDockLevelBase + f7dock::Places) return id - kDockLevelBase; if (id >= kDockGoBase + f7dock::Places && id < kDockGoBase + f7dock::LevelCount) return id - kDockGoBase; return -1; }
constexpr int kDockPlaceTool = 22100, kDockReadme = 22101, kDockHelp = 22102, kDockScript = 22103, kDockPlaceNext = 22110;  // kDockScript: Script mode toggle (2026-11-22)  // + 0 landing, 1 zone, 2 junction
constexpr int kDockProbView = 22120, kDockProbFilter = 22130, kDockFixSafe = 22140;  // view + 0 grouped, 1 items; filter + 0..3
constexpr int kDockNodeMake = 22150, kDockNodeClear = 22151, kDockNodeRemove = 22152, kDockWireAddIn = 22160, kDockWireAddOut = 22161;
constexpr int kDockProbShow = 30000, kDockProbFix = 40000, kDockWire = 24000;  // + problem row (< 10000); + wire * 4 + op (< 64 wires)
// Wire ids once started at 22400 and ran over Spacing, Pace, Road tools and New ground / air, which then did nothing (2026-12-26).
static_assert(kDockWire >= 24000 && kDockWire + 64 * 4 <= 25000);
constexpr int kDockLookSpacing = 22500, kDockLookPace = 22510;  // Design-by-Look cinematic presets (trafficlook.h)
constexpr int kDockSnapRoad = 22520, kDockSmoothRoute = 22521, kDockNewGround = 22522, kDockNewAir = 22523;
constexpr int kDockProbTile = 23000;  // + tile: a warning tile's row opens that tile
// In nodeview.inl (included after this file): the Nodes view and the landing wires, read and pressed from the bar.
int F7WireButton(int wire, int op); int NodePickCount(); void NodePicksClear(); std::string NodeWireText(); bool NodeViewDelete(); bool MakeRouteFromPicks();
// Card FR1 (reader): Health's verdict on a type, from FVO_Traffic.dll. Empty: no verdict (or an older addon). Health stays the judge.
inline std::string DockHealth(const VehicleType& type, bool* rejected = nullptr, std::vector<unsigned>* ids = nullptr) {
    static const auto query = [] { const auto addon = GetModuleHandleW(L"FVO_Traffic.dll"); return addon ? reinterpret_cast<FvoTrafficHealthModelQueryV1>(GetProcAddress(addon, "FVO_Traffic_HealthModelV1")) : nullptr; }();
    if (!query) return {};
    for (unsigned id : type.ids) { FvoTrafficHealthModelV1 r{}; if (!query(id, &r) || !r.rejected) continue;
        if (rejected) *rejected = !r.allowed; if (ids) ids->push_back(id);
        char b[96]; std::snprintf(b, sizeof b, r.allowed ? "Health: %s %.0f of %.0f (you allow it)" : "Health: %s %.0f of %.0f, left out", r.stageName, r.pass, r.pass + r.fail); return b; }
    return {};
}
constexpr int kDockField = 20400;  // + field * 4: +0 the typed box, +1 minus, +2 plus
constexpr int kDockPickerEntry = 1000;  // entry.field for the pickers: + f7dock::Point / Tile
enum DockField { FSpeed, FRoadWidth, FMedian, FLanes, FLane, FTileWidth, FTileHeight, FYaw, FPitch, FRoll, FTileSpeed, FDivider, FSide, FSwing,
    FPZ, FPX, FPY, FRadius, FAX, FAY, FAZ, FAH, FDensity, FLimit, FEdgeLeft, FEdgeRight,
    FHzAcross, FHzAlong, FHzHeight, FHzBase, FHzTurn,  // the selected Hazard's numbers, typed or stepped like Width and Divider
    FTrafficBand, FFieldCount = FTrafficBand + routeschedule::LevelCount * 2 };
constexpr double kDockStep[FFieldCount]{ 1, .5, .5, 1, 1, .5, .5, 5, 5, 5, 5, 1, 5, 5, 5, 5, 5, 5, 1, 1, 1, 5, 10, 1, 1, 1, .25, .25, .5, .5, 5, 1, 1, 1, 1 };
inline bool TileField(int f) { return f >= FTileWidth && f <= FSwing && f != FDivider; }
inline bool PointField(int f) { return f >= FPZ && f <= FRadius; }
struct DockState {
    bool on = true;
    int level = f7dock::Routes;
    f7dock::Selection points, tiles;
    f7dock::Clicks clicks;
    f7dock::Entry entry;
    std::string routeKey;
    int seenPoint = -1, cardFirst = 0;
    double az = 1.2, el = .62;                       // the cube's view
    int cubeDrag = 0, dragFace = -1; double dragX = 0, dragY = 0, dragAz = 0, dragEl = 0; bool dragMoved = false, dragRotate = false; roadplan::FieldBox dragBox;
    std::vector<std::pair<int, std::vector<std::pair<double, double>>>> faces;  // the cube's faces on screen, in draw order
    std::vector<int> visibleFields;                  // Tab order
    std::vector<std::string> shownValues;            // per field, what the box shows (start of an entry)
    editorcontext::Rect rect{};
    bool help = false;                               // the Help card at the right of the bar
    // Card R6: the Problems view, its filter, the row shown on the map, and the list (twice a second).
    int probView = 0, probFilter = 0, probShown = -1, probRow = 0;
    std::vector<Problem> problems; std::string probKey; ULONGLONG probAt = 0;
    // 2026-12-26 look: the sub-screen (Lanes, Field, point More), the tile whose setting is shown, the traffic level looked at, the parking path side.
    int sub = 0, shownLevel = -1, band = 0, accessSide = 0;
    std::string openKey, helpTopic, askDelete;
    std::vector<std::string> itemKeys;
    double stackTop = 0, noteY = 0;                  // for the message box and the map legend
};
DockState g_dock;
void DockTrace(const char* event, const char* reason, int a = -1, int b = -1) {
    static int told = 0; if (told >= 400) return; ++told;
    logger::Write("OBS system=f7.dock event=%s level=%s points=%d tiles=%d a=%d b=%d reason=%s", event, f7dock::LevelName(g_dock.level), g_dock.points.Count(), g_dock.tiles.Count(), a, b, reason);
}
bool DockTyping() { return g_dock.on && g_dock.entry.Active(); }

// ---- the route shown and its numbers ----
// By name: a saved route that becomes a draft on its first edit (or an original that becomes your copy) is the same route.
std::string DockRouteKey() { trafficdata::Route scratch; const auto* r = Shown(scratch); return r ? r->name : std::string(); }
int DockTiles(const trafficdata::Route& r) { return r.ring ? 0 : f7dock::TileCount(int(r.points.size()), r.closed); }
routepolicy::Travel DockTileTravel(const trafficdata::Route& r, int t) {
    if (t >= 0 && t < int(r.sections.size()) && r.sections[std::size_t(t)].travel != routepolicy::Travel::Inherit) return r.sections[std::size_t(t)].travel;
    return r.travel;
}
bool DockTileHover(const trafficdata::Route& r, int t) { return DockTileTravel(r, t) == routepolicy::Travel::Hover || roadplan::PrimitiveAt(r.road, std::size_t(std::max(0, t))).kind == roadplan::Open; }
double DockRoadWidth(const trafficdata::Route& r) { return r.road.width > 0 ? r.road.width : r.corridor * std::clamp(r.lanes, 1, 2); }
double DockRoadHeight(const trafficdata::Route& r) { return r.road.height > 0 ? r.road.height : 5; }  // the editor's existing roof default
roadplan::FieldBox DockBox(const trafficdata::Route& r, int t) { roadplan::FieldBox b; if (tilebox::StoredBox(r, t, b)) return b; return roadplan::BoxAt(r.road, std::size_t(std::max(0, t)), DockTileHover(r, t)); }
// A stored rounded, tube or trapezoid tile without its own box: D11 (reading it as its enclosing box) is not approved.
bool DockOldShape(const trafficdata::Route& r, int t) {
    if (std::size_t(t) < r.road.boxes.size()) return false;
    const int k = std::size_t(t) < r.road.primitives.size() ? r.road.primitives[std::size_t(t)].kind : roadplan::Default;
    return k == roadplan::Rounded || k == roadplan::Tube || k == roadplan::Trapezoid;
}
// The tile reads the Field Provider's default box (tilebox::StoredBox, flagged isDefault=1 to readers): nothing stored for it yet.
bool DockDefaultBox(const trafficdata::Route& r, int t) { roadplan::FieldBox b; return t >= int(r.road.boxes.size()) && !DockOldShape(r, t) && tilebox::StoredBox(r, t, b); }
bool DockEnsureBoxes(trafficdata::Route& r) {
    if (!r.road.boxesUnsupported.empty()) { Status("This route's field boxes were written by a newer version: kept unchanged, not editable here."); DockTrace("refused", "boxes_unsupported"); return false; }
    for (std::size_t i = r.road.boxes.size(); i < r.points.size(); ++i) { roadplan::FieldBox b; if (!tilebox::StoredBox(r, int(i), b)) b = roadplan::DefaultBox(DockTileHover(r, int(i))); r.road.boxes.push_back(b); }
    return true;
}
int DockLanes(const trafficdata::Route& r) { return RoadLanes(r); }

// ---- selection ----
void DockSyncPicks() {
    if (g_dock.level != f7dock::Hazards) std::erase_if(g_ed.picks, [](const Pick& p) { return p.kind == kPickPoint; });  // at the Hazard level a group of points + Hazards (Ctrl+click) is the editor's own and stays
    trafficdata::Route scratch; const auto* r = Shown(scratch);
    if (g_dock.level == f7dock::Point && g_dock.points.Many() && r) for (int i : g_dock.points.items) g_ed.picks.push_back({ kPickPoint, r->name, i });
    if (g_dock.level == f7dock::Point && g_dock.points.primary >= 0) g_ed.point = g_dock.points.primary;
    else if (g_dock.level != f7dock::Point) g_ed.point = -1;
    g_dock.seenPoint = g_ed.point;
    g_ed.pickPrimary = PrimaryNow();
}
void DockGo(int level, const char* reason) {
    if (level != g_dock.level) DockTrace("level", reason, level);
    // R3: leaving a selected place's menus for anything but another of them deselects it (the editor's own handlers read g_ed.spot /
    // zone / link first, so a stale one would take a route's corner or delete). Leaving Access ends a parking-path draw.
    if (f7dock::PlaceSelected(g_dock.level) && !f7dock::PlaceSelected(level)) {
        if (g_ed.spotKind == 1) g_ed.spot = -1; g_ed.zone = -1; g_ed.link = -1;
        DockTrace("place", "deselected_leaving", g_dock.level, level);
    }
    if (g_dock.level == f7dock::Access && level != f7dock::Access && (g_ed.mode == Mode::AccessEntry || g_ed.mode == Mode::AccessExit)) { g_ed.mode = Mode::Select; DockTrace("place", "access_draw_ended"); }
    // Leaving Places for a route menu: the place tools (Land, Zone, Link, Shape) stop taking map clicks; Select takes them again.
    if (f7dock::PlaceLevel(g_dock.level) && !f7dock::PlaceLevel(level) && level != f7dock::Nodes && (g_ed.mode == Mode::Landing || g_ed.mode == Mode::Zone || g_ed.mode == Mode::Connect || (g_ed.mode == Mode::Shape && !g_ed.shapeAt))) { g_ed.mode = Mode::Select; DockTrace("place", "place_tool_ended"); }
    g_dock.level = level; g_dock.entry.End();
    if (level != f7dock::Point) g_dock.points = {};
    if (level != f7dock::Tile) g_dock.tiles = {};
    DockSyncPicks();
}
void DockSelectOne(int kind, int i, const char* reason) {
    if (kind == f7dock::Points) { g_dock.points = f7dock::One(kind, i); DockGo(f7dock::Point, reason); }
    else { g_dock.tiles = f7dock::One(kind, i); DockGo(f7dock::Tile, reason); }
    DockSyncPicks();
}
void DockSelectAll(int kind, const char* reason) {
    trafficdata::Route scratch; const auto* r = Shown(scratch); if (!r || r->ring) return;
    if (kind == f7dock::Points) { const int keep = g_dock.level == f7dock::Point ? g_dock.points.primary : 0; g_dock.level = f7dock::Point; g_dock.tiles = {}; g_dock.points = f7dock::All(kind, int(r->points.size()), keep); }
    else { const int keep = g_dock.level == f7dock::Tile ? g_dock.tiles.primary : 0; g_dock.level = f7dock::Tile; g_dock.points = {}; g_dock.tiles = f7dock::All(kind, DockTiles(*r), keep); }
    g_dock.entry.End(); DockSyncPicks();
    const int n = kind == f7dock::Points ? g_dock.points.Count() : g_dock.tiles.Count();
    Status("All " + std::to_string(n) + (kind == f7dock::Points ? " points" : " tiles") + " of " + (r->label.empty() ? r->name : r->label) + " selected: edits apply to every one");
    DockTrace("select_all", reason, kind, n);
}
void DockFlip(int kind, int i) {
    auto& s = kind == f7dock::Points ? g_dock.points : g_dock.tiles;
    auto& other = kind == f7dock::Points ? g_dock.tiles : g_dock.points;
    const bool had = other.Count() > 0; other = {};
    const auto what = f7dock::Flip(s, kind, i);
    const char* noun = kind == f7dock::Points ? "point" : "tile";
    if (what == f7dock::Emptied) { DockGo(f7dock::Route, "ctrl_click_emptied"); Status("Nothing selected: back to the route"); return; }
    g_dock.level = kind == f7dock::Points ? f7dock::Point : f7dock::Tile; g_dock.entry.End(); DockSyncPicks();
    if (had && (what == f7dock::Started || what == f7dock::Switched)) Status(std::string("Started a ") + noun + " selection: points and tiles are selected apart");
    else Status(std::to_string(s.Count()) + " " + noun + (s.Count() == 1 ? "" : "s") + " selected. Ctrl+click adds or removes one; a plain click selects one.");
    DockTrace("ctrl_click", what == f7dock::Added ? "added" : what == f7dock::Removed ? "removed" : "started", kind, i);
}
// Every frame before input and layout: follow changes made elsewhere (keys, undo, Save, Cancel, a new route, delete).
void DockSync() {
    if (!g_dock.on) return;
    trafficdata::Route scratch; const auto* r = Shown(scratch);
    const auto key = DockRouteKey();
    // R2: the Nodes view has its own menu while it is on (the Nodes tool turns it on and off).
    if (g_f7NodeView) { if (g_dock.level != f7dock::Nodes) DockGo(f7dock::Nodes, "node_view_on"); g_dock.routeKey = key; return; }
    if (g_dock.level == f7dock::Nodes) DockGo(r ? f7dock::Route : f7dock::Routes, "node_view_off");
    // Hazard (2026-11-22): a first-class item. Its selection is one of the editor's primary fields (g_ed.hazard, like g_ed.point): choosing anything else, another route or an index
    // that no longer exists ends it; the dock follows the selection (the Hazard level opens for a selected Hazard or test suggestion, and while the Place tool is on).
    {
        static std::string hazardKey;
        if (key != hazardKey) { hazardKey = key; g_ed.hazard = -1; g_ed.suggest = -1; hazardpick::Cancel(g_ed.hazardLine); g_ed.hazardCopy = false; }
        if (g_ed.hazard >= int(r ? r->hazards.boxes.size() : 0)) g_ed.hazard = -1;
        const bool other = g_ed.point >= 0 || g_ed.spot >= 0 || ZoneOn() || (g_ed.link >= 0 && g_ed.link < int(g_ed.file.links.size())) || !g_ed.lanePicks.empty();
        if (other && g_ed.hazard >= 0) { g_ed.hazard = -1; DockTrace("hazard", "deselected_other_selected"); }
        if (other) g_ed.suggest = -1;
        if (g_ed.mode != Mode::Hazard) { hazardpick::Cancel(g_ed.hazardLine); g_ed.hazardCopy = false; }
    }
    const bool hazardTool = g_ed.mode == Mode::Hazard && r && !r->ring, hazardSelected = r && !r->ring && (g_ed.hazard >= 0 || g_ed.suggest >= 0);
    if ((hazardTool || hazardSelected) && g_dock.level != f7dock::Hazards) DockGo(f7dock::Hazards, hazardSelected ? "hazard_selected" : "hazard_tool_on");
    if (g_dock.level == f7dock::Hazards) { if (hazardTool || hazardSelected) { g_dock.routeKey = key; return; } DockGo(r ? f7dock::Route : f7dock::Routes, "hazard_done"); }
    // R3: a selected landing, zone or junction (clicked on the map, placed, or picked by Next) opens its menu; none selected goes back to Places.
    {
        const bool link = g_ed.link >= 0 && g_ed.link < int(g_ed.file.links.size());
        const int want = AreaOn() ? f7dock::Landing : ZoneOn() ? f7dock::Zone : link ? f7dock::Junction : -1;
        const bool landingMenu = g_dock.level == f7dock::Landing || g_dock.level == f7dock::Access || g_dock.level == f7dock::Wires;
        if (want >= 0 && !(want == f7dock::Landing && landingMenu) && g_dock.level != want) DockGo(want, "place_selected");
        else if (want < 0 && f7dock::PlaceSelected(g_dock.level)) DockGo(f7dock::Places, "place_cleared");
        if (f7dock::PlaceLevel(g_dock.level)) {
            if (key != g_dock.routeKey) { g_dock.routeKey = key; g_dock.points = {}; g_dock.tiles = {};
                if (g_dock.level == f7dock::Places && g_ed.draft && r) { DockGo(f7dock::Route, "route_made_from_places"); return; } }  // a shape or parallel lanes just made a route
            g_dock.seenPoint = g_ed.point; return;
        }
    }
    if (key != g_dock.routeKey) {
        g_dock.routeKey = key;
        g_dock.points = {}; g_dock.tiles = {}; g_dock.entry.End();
        if (!r) { if (g_dock.level != f7dock::City) DockGo(f7dock::Routes, "no_route"); }
        else if (g_dock.level != f7dock::Route) DockGo(f7dock::Route, "route_changed");
    }
    if (!r) { if (g_dock.level != f7dock::Routes && g_dock.level != f7dock::City) DockGo(f7dock::Routes, "no_route"); return; }
    if (g_dock.level == f7dock::Routes && !g_dock.routeKey.empty() && g_ed.draft) g_dock.level = f7dock::Route;  // a new route opened by N
    f7dock::Clamp(g_dock.points, int(r->points.size())); f7dock::Clamp(g_dock.tiles, DockTiles(*r));
    // A point chosen by other code (Add, Home / End, a drag): the dock follows it.
    if (g_ed.point != g_dock.seenPoint) {
        if (g_ed.point >= 0 && g_ed.point < int(r->points.size())) { if (!g_dock.points.Has(g_ed.point) || g_dock.level != f7dock::Point) { g_dock.points = f7dock::One(f7dock::Points, g_ed.point); g_dock.tiles = {}; g_dock.level = f7dock::Point; DockTrace("level", "point_from_editor", g_ed.point); } else g_dock.points.primary = g_ed.point; }
        else if (g_dock.level == f7dock::Point) DockGo(f7dock::Route, "point_cleared");
        g_dock.seenPoint = g_ed.point;
    }
    if (g_dock.level == f7dock::Point && !g_dock.points.Count()) DockGo(f7dock::Route, "no_point");
    if (g_dock.level == f7dock::Tile && !g_dock.tiles.Count()) DockGo(f7dock::Route, "no_tile");
    if ((g_dock.level == f7dock::Arrive) && r->closed) DockGo(f7dock::Route, "loop_has_no_end");
}

// ---- values ----
double DockValue(int f, const trafficdata::Route& r, int at) {
    const int n = int(r.points.size());
    const auto box = DockBox(r, at);
    const auto tile = roadplan::DividerAt(r.road, std::size_t(std::max(0, g_roadDivider)), std::size_t(std::max(0, at)));
    switch (f) {
    case FHzAcross: case FHzAlong: case FHzHeight: case FHzBase: case FHzTurn: {
        const auto hz = HazardsNow(); if (g_ed.hazard < 0 || g_ed.hazard >= int(hz.boxes.size())) return 0;
        const auto& hb = hz.boxes[std::size_t(g_ed.hazard)];
        return f == FHzAcross ? 2 * hb.hx : f == FHzAlong ? 2 * hb.hy : f == FHzHeight ? 2 * hb.hz : f == FHzBase ? hb.z - hb.hz : hb.yaw; }
    case FSpeed: return r.speed;
    case FRoadWidth: return DockRoadWidth(r); case FMedian: return r.road.median; case FEdgeLeft: return r.road.edgeLeft; case FEdgeRight: return r.road.edgeRight; case FLanes: return DockLanes(r); case FLane: return g_roadLane + 1; case FDivider: return g_roadDivider + 1;
    case FTileWidth: return std::max(box.width > 0 ? box.width : tilebox::RoadWidth(r), tilebox::LaneSpanWidth(r));  // the width the field really has (tilebox.h FW-1: never narrower than its lanes)
    case FTileHeight: return box.height > 0 ? box.height : DockRoadHeight(r);  // height 0 = what the Field Provider uses (tilebox.h)
    case FYaw: return box.yaw; case FPitch: return box.pitch; case FRoll: return box.roll;
    case FTileSpeed: return at >= 0 && at < int(r.sections.size()) && r.sections[std::size_t(at)].speed > 0 ? r.sections[std::size_t(at)].speed : r.speed;
    case FSide: return tile.side * 100; case FSwing: return tile.swing * 100;
    case FPZ: return at >= 0 && at < n ? r.points[std::size_t(at)].z : 0; case FPX: return at >= 0 && at < n ? r.points[std::size_t(at)].x : 0; case FPY: return at >= 0 && at < n ? r.points[std::size_t(at)].y : 0;
    case FRadius: return at >= 0 && at < int(r.rounding.size()) ? r.rounding[std::size_t(at)] : 0;
    case FAX: return r.end.place.x; case FAY: return r.end.place.y; case FAZ: return r.end.place.z; case FAH: return r.end.place.heading;
    case FDensity: return g_ed.file.city.density; case FLimit: return g_ed.file.city.limit;
    default: return 0;
    }
}
const std::vector<int>& DockItems(int f) { static const std::vector<int> none{ -1 }; return TileField(f) ? g_dock.tiles.items : PointField(f) ? g_dock.points.items : none; }
bool DockMixed(int f, const trafficdata::Route& r) {
    const auto& list = DockItems(f); if (list.size() < 2) return false;
    const double v = DockValue(f, r, list.front());
    return std::any_of(list.begin(), list.end(), [&](int i) { return std::fabs(DockValue(f, r, i) - v) > 1e-9; });
}
// The default place for Arrive: the last point, facing along the last tile.
routeend::Place DockArriveDefault(const trafficdata::Route& r) {
    routeend::Place p; if (r.points.empty()) return p;
    const auto& b = r.points.back(); p.x = b.x; p.y = b.y; p.z = b.z;
    if (r.points.size() >= 2) { const auto& a = r.points[r.points.size() - 2]; p.heading = std::round(std::atan2(b.x - a.x, b.y - a.y) * 180 / 3.141592653589793); if (p.heading < 0) p.heading += 360; }
    return p;
}
// One typed value (delta = false) or one step (delta = true) for every selected item. false: refused, the draft unchanged.
bool DockApply(int f, double v, bool delta) {
    if (f >= FHzAcross && f <= FHzTurn) {   // the selected Hazard's size, base and heading: one typed value or one step, through the editor's own undo
        if (!HazardOn()) { Status("Select a Hazard first (click it on the map)"); return false; }
        const int i = g_ed.hazard; const auto b0 = HazardsNow().boxes[std::size_t(i)];
        const double cur = f == FHzAcross ? 2 * b0.hx : f == FHzAlong ? 2 * b0.hy : f == FHzHeight ? 2 * b0.hz : f == FHzBase ? b0.z - b0.hz : b0.yaw;
        const double next = delta ? cur + v : v;
        const bool ok = HazardEdit(true, [&](routehazard::Plan& p) { auto& b = p.boxes[std::size_t(i)];
            switch (f) {
            case FHzAcross: b.hx = next * .5; break;
            case FHzAlong: b.hy = next * .5; break;
            case FHzHeight: { const double base = b.z - b.hz; b.hz = next * .5; b.z = base + b.hz; break; }  // the base stays, the top moves
            case FHzBase: b.z = next + b.hz; break;
            default: { double yaw = std::fmod(next, 360.0); if (yaw < 0) yaw += 360.0; b.yaw = yaw; break; } } });
        if (ok && HazardOn()) HazardSay(HazardsNow().boxes[std::size_t(g_ed.hazard)], "changed");
        DockTrace(ok ? "field" : "refused", "hazard", int(next * 10)); return ok;
    }
    if (f >= FTrafficBand && f < FFieldCount) {
        trafficdata::Route scratch; const auto* r = Shown(scratch); if (!r) return false;
        const int i = f - FTrafficBand, level = i / 2;
        const bool upper = i % 2 != 0;
        const auto band = r->schedule.trafficBands[level];
        return EditTrafficBand(level, upper, delta ? (upper ? band.high : band.low) + v : v);
    }
    if (f == FLane || f == FDivider) {
        trafficdata::Route scratch; const auto* s = Shown(scratch); if (!s) return false;
        const int lanes = DockLanes(*s), now = f == FLane ? g_roadLane : g_roadDivider, count = f == FLane ? lanes : std::max(1, lanes - 1);
        (f == FLane ? g_roadLane : g_roadDivider) = std::clamp(int(std::lround(delta ? now + v : v - 1)), 0, count - 1);
        DockTrace("field", f == FLane ? "lane" : "divider", (f == FLane ? g_roadLane : g_roadDivider) + 1); return true;
    }
    if (f == FDensity || f == FLimit) {
        auto& c = g_ed.file.city; const double now = f == FDensity ? c.density : c.limit, next = delta ? now + v : v;
        if (f == FDensity) c.density = std::clamp(int(std::lround(next)), 0, 200); else c.limit = std::clamp(int(std::lround(next)), 0, fvolimits::kVehicles);
        g_ed.file.cityWritten = true; Status("City traffic changed: Save keeps it"); DockTrace("field", f == FDensity ? "city_density" : "city_limit", int(next)); return true;
    }
    if (f == FRoadWidth || f == FMedian || f == FLanes || f == FEdgeLeft || f == FEdgeRight) {
        trafficdata::Route scratch; const auto* s = Shown(scratch); if (!s) return false;
        const double next = delta ? DockValue(f, *s, -1) + v : v;
        if (f == FLanes && s->ring) {  // 2026-11-11: a ring has no road tiles; its stored lane field holds one way (1) or two way (2)
            const int want = int(std::lround(next));
            if (want < 1 || want > 2) { Status("A ring route has one or two lanes. For more, draw it as a point route with road tiles."); DockTrace("refused", "ring_lanes", want); return false; }
            if (want == DockLanes(*s)) return true;
            if (!EnsureDraft()) { DockTrace("refused", "no_draft", f); return false; }
            auto t = g_ed.draft->Value(); t.lanes = want; g_ed.draft->Edit(t);
            Status(want == 1 ? "One way: every vehicle runs the same way round (Save keeps it)" : "Two way: a second lane runs the other way (Save keeps it)");
            DockTrace("field", "ring_lanes", want); return true;
        }
        const bool ok = ContextField(f == FRoadWidth ? 15 : f == FMedian ? 17 : f == FEdgeLeft ? 18 : f == FEdgeRight ? 19 : 14, next);
        DockTrace(ok ? "field" : "refused", f == FRoadWidth ? "road_width" : f == FMedian ? "divider_width" : f == FEdgeLeft ? "edge_left" : f == FEdgeRight ? "edge_right" : "lanes", int(next * 10)); return ok;
    }
    if (!EnsureDraft()) { DockTrace("refused", "no_draft", f); return false; }
    auto r = g_ed.draft->Value();
    const int n = int(r.points.size());
    auto value = [&](int at) { return delta ? DockValue(f, r, at) + v : v; };
    switch (f) {
    case FSpeed: r.speed = std::clamp(value(-1), 1.0, 200.0); break;
    case FTileWidth: case FTileHeight: case FYaw: case FPitch: case FRoll: {
        if (f == FTileWidth) {  // the field is never narrower than the lanes it holds (tilebox.h FW-1): a narrower value would change nothing
            const double span = tilebox::LaneSpanWidth(r);
            for (int t : g_dock.tiles.items) { if (t < 0 || t >= n) continue; const double x = value(t);
                if (x > 0 && x < span - 1e-9) { Status("Tile width cannot be narrower than its lanes (" + routefiles::Num(span) + " m). To narrow the road, change Width in Route > Road."); DockTrace("refused", "tile_width_below_lane_span", int(x * 10)); return false; } } }
        if (!DockEnsureBoxes(r)) return false;
        for (int t : g_dock.tiles.items) { if (t < 0 || t >= n) continue; auto& b = r.road.boxes[std::size_t(t)]; const double x = value(t);
            if (f == FTileWidth) b.width = x <= 0 || std::fabs(x - tilebox::RoadWidth(r)) < 1e-9 ? 0 : std::clamp(x, .5, 400.0);  // 0 or the road's own = inherit
            else if (f == FTileHeight) b.height = x <= 0 ? 0 : std::clamp(x, .5, 200.0);
            else (f == FYaw ? b.yaw : f == FPitch ? b.pitch : b.roll) = std::clamp(x, -180.0, 180.0); }
        break;
    }
    case FTileSpeed: {
        r.sections.resize(std::size_t(n));
        for (int t : g_dock.tiles.items) if (t >= 0 && t < n) { const double x = value(t); r.sections[std::size_t(t)].speed = std::fabs(x - r.speed) < 1e-9 ? 0 : std::clamp(x, 1.0, 150.0); }
        break;
    }
    case FSide: case FSwing: {
        if (!AddonAuthoring(32)) { Status("Road tiles need a traffic addon with road support; existing routes remain available."); DockTrace("refused", "no_road_addon"); return false; }
        if (r.ring || n < 2) return false;
        EnableRoad(r); r.road.tiles.resize(std::size_t(n));
        for (int t : g_dock.tiles.items) { if (t < 0 || t >= n) continue;
            auto& tl = r.road.dividers.empty() ? r.road.tiles[std::size_t(t)] : r.road.dividers[std::size_t(std::clamp(g_roadDivider, 0, int(r.road.dividers.size()) - 1))][std::size_t(t)];
            (f == FSide ? tl.side : tl.swing) = std::clamp(value(t), -100.0, 100.0) / 100; }
        if (!roadplan::Valid(r.road) || trafficroute::Build(r).error) { Status("Dividers may not cross each other or leave the road; nothing changed."); DockTrace("refused", "divider_invalid"); return false; }
        break;
    }
    case FPZ: case FPX: case FPY: {
        for (int i : g_dock.points.items) { if (i < 0 || i >= n) continue; auto p = r.points[std::size_t(i)]; (f == FPZ ? p.z : f == FPX ? p.x : p.y) = value(i);
            if (const char* why = PointProblem(p.x, p.y, p.z)) { Refused("Point move", p.x, p.y, p.z, why); DockTrace("refused", "point_problem", i); return false; }
            r.points[std::size_t(i)] = p; }
        break;
    }
    case FRadius: {
        r.rounding.resize(std::size_t(n), 0); int skipped = 0;
        for (int i : g_dock.points.items) { if (i < 0 || i >= n) continue; if (!r.closed && (i == 0 || i + 1 == n)) { ++skipped; continue; } r.rounding[std::size_t(i)] = std::clamp(value(i), 0.0, 200.0); }
        if (skipped) Status("Route ends have no corner: " + std::to_string(skipped) + " left sharp");
        else if (g_dock.points.Count() == 1) { const int i = g_dock.points.items.front(); const double most = routecurve::CornerLimit(r.points, std::size_t(i), r.closed);  // the line can only round as far as its neighbours allow
            if (r.rounding[std::size_t(i)] > most) { char b[96]; std::snprintf(b, sizeof b, "Corner rounds to at most %.0f m here: the points beside it are close", most); Status(b); } }
        break;
    }
    case FAX: case FAY: case FAZ: case FAH: {
        if (!r.end.hasPlace) { r.end.place = DockArriveDefault(r); r.end.hasPlace = true; }
        const double x = value(-1);
        if (f == FAH) r.end.place.heading = std::fmod(std::fmod(x, 360.0) + 360.0, 360.0);
        else { auto p = r.end.place; (f == FAX ? p.x : f == FAY ? p.y : p.z) = x; if (const char* why = PointProblem(p.x, p.y, p.z)) { Refused("Arrive place", p.x, p.y, p.z, why); DockTrace("refused", "arrive_problem"); return false; } r.end.place = p; }
        r.end.placeUnsupported.clear();
        break;
    }
    default: return false;
    }
    g_ed.draft->Edit(r);
    const auto& list = DockItems(f);
    if (list.size() > 1 && list.front() >= 0) Status("Set on " + std::to_string(list.size()) + (TileField(f) ? " tiles" : " points") + " (Save keeps it)");
    DockTrace("field", delta ? "step" : "typed", f, int(list.size()));
    return true;
}
// Picks that change the selected tiles or points.
bool DockTilesEdit(const char* reason, const std::function<bool(trafficdata::Route&, int)>& change) {
    if (!EnsureDraft()) return false;
    auto r = g_ed.draft->Value(); bool any = false;
    for (int t : g_dock.tiles.items) if (t >= 0 && t < DockTiles(r)) any = change(r, t) || any;
    if (!any) return false;
    if (!roadplan::Valid(r.road) || trafficroute::Build(r).error) { Status("That leaves the road invalid; nothing changed."); DockTrace("refused", reason); return false; }
    g_ed.draft->Edit(r); DockTrace("tile_edit", reason, g_dock.tiles.Count());
    if (g_dock.tiles.Many()) Status(std::string("Set on ") + std::to_string(g_dock.tiles.Count()) + " tiles (Save keeps it)");
    return true;
}
void DockToggleFace(int face) {
    trafficdata::Route scratch; const auto* s = Shown(scratch); if (!s || g_dock.tiles.primary < 0) return;
    const bool touch = !f7dock::Touch(DockBox(*s, g_dock.tiles.primary).faces, face);
    if (!EnsureDraft()) return; auto r = g_ed.draft->Value(); if (!DockEnsureBoxes(r)) return;
    for (int t : g_dock.tiles.items) if (t >= 0 && t < int(r.road.boxes.size())) r.road.boxes[std::size_t(t)].faces = f7dock::SetFace(r.road.boxes[std::size_t(t)].faces, face, touch);
    g_ed.draft->Edit(r);
    Status(std::string(f7dock::FaceName(face)) + " face: " + (touch ? "Touch" : "Avoid") + (g_dock.tiles.Many() ? " on " + std::to_string(g_dock.tiles.Count()) + " tiles" : std::string()) + " (Save keeps it)");
    DockTrace("face", touch ? "touch" : "avoid", face, g_dock.tiles.Count());
}

// ---- typed entry ----
void DockBeginEntry(int field, const std::string& shown) { g_dock.entry.Begin(field, f7dock::Leading(shown)); DockTrace("entry", "begin", field); }
bool DockCommitEntry() {
    if (!g_dock.entry.Active()) return true;
    const int field = g_dock.entry.field; double v = 0;
    if (!g_dock.entry.Number(v)) { if (g_dock.entry.text.empty()) { g_dock.entry.End(); return true; } Status("Type a number. Enter keeps it, Esc cancels."); DockTrace("refused", "not_a_number", field); return false; }
    if (field >= kDockPickerEntry) {
        trafficdata::Route scratch; const auto* r = Shown(scratch); g_dock.entry.End(); if (!r) return true;
        const bool point = field == kDockPickerEntry + f7dock::Point; const int count = point ? int(r->points.size()) : DockTiles(*r);
        const auto [i, out] = f7dock::Typed(int(std::lround(v)), count); if (i < 0) return true;
        if (out) Status(std::string(point ? "Point " : "Tile ") + std::to_string(std::lround(v)) + " doesn't exist: this route has 1 to " + std::to_string(count));
        DockSelectOne(point ? f7dock::Points : f7dock::Tiles, i, "picker_typed"); return true;
    }
    g_dock.entry.End();
    return DockApply(field, v, false);
}
void DockEntryInput(bool focused) {
    if (!DockTyping()) return;
    inputgate::HoldMapAll();
    for (int vk = '0'; vk <= '9'; ++vk) if (g_keys.Pressed(vk, focused)) g_dock.entry.Key(char(vk));
    for (int vk = VK_NUMPAD0; vk <= VK_NUMPAD9; ++vk) if (g_keys.Pressed(vk, focused)) g_dock.entry.Key(char('0' + vk - VK_NUMPAD0));
    if (g_keys.Pressed(VK_OEM_PERIOD, focused) || g_keys.Pressed(VK_DECIMAL, focused)) g_dock.entry.Key('.');
    if (g_keys.Pressed(VK_OEM_MINUS, focused) || g_keys.Pressed(VK_SUBTRACT, focused)) g_dock.entry.Key('-');
    if (g_keys.Pressed(VK_BACK, focused)) g_dock.entry.Back();
    for (int vk = 'A'; vk <= 'Z'; ++vk) g_keys.Pressed(vk, focused);  // letters are not tools while typing
    if (g_keys.Pressed(VK_ESCAPE, focused)) { g_dock.entry.End(); Status("Typed value cancelled"); DockTrace("entry", "cancel"); return; }
    const bool tab = g_keys.Pressed(VK_TAB, focused);
    if (g_keys.Pressed(VK_RETURN, focused) || tab) {
        const int was = g_dock.entry.field;
        if (!DockCommitEntry()) return;
        if (tab && was < kDockPickerEntry && !g_dock.visibleFields.empty()) {
            const bool back = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0; auto at = std::find(g_dock.visibleFields.begin(), g_dock.visibleFields.end(), was);
            const int k = at == g_dock.visibleFields.end() ? 0 : int(at - g_dock.visibleFields.begin()), m = int(g_dock.visibleFields.size()), next = g_dock.visibleFields[std::size_t(((k + (back ? -1 : 1)) % m + m) % m)];
            DockBeginEntry(next, std::size_t(next) < g_dock.shownValues.size() ? g_dock.shownValues[std::size_t(next)] : std::string());
        }
    }
}

// ---- cards R2-R6: the restored menus' doors and buttons ----
bool LinkOn() { return g_ed.link >= 0 && g_ed.link < int(g_ed.file.links.size()); }
// The problems of the shown route, as the editor's own Problems(route, deep) gives them; asked again twice a second or when the route changes.
const std::vector<Problem>& DockProblems(const trafficdata::Route* r, bool fresh = false) {
    const auto now = GetTickCount64(); const std::string key = r ? r->name + "#" + std::to_string(r->points.size()) : std::string();
    if (fresh || key != g_dock.probKey || now - g_dock.probAt >= 500) { g_dock.problems = r ? Problems(*r, true) : std::vector<Problem>{}; g_dock.probKey = key; g_dock.probAt = now; }
    return g_dock.problems;
}
// Severity, as the old list coloured it: must fix (a climb over 45 deg, a sharp turn, through a keep-out zone), a warning (clearance,
// the road fit), a note (points close together).
int DockSeverity(const Problem& p) { return p.kind == 2 || p.kind == 4 || p.kind == 1 ? 1 : p.kind == 3 ? 3 : 2; }
bool DockSafeFix(const Problem& p) { return p.kind == 2 || p.kind == 4; }  // Ease it, Round it: one point's height or one corner's radius
void DockDoor(int level, const trafficdata::Route* r) {
    if (level == f7dock::Places) { if (g_f7NodeView) { g_f7NodeView = false; DockTrace("node", "view_off_for_places"); } DockGo(f7dock::Places, "door"); return; }
    if (level == f7dock::Extras || level == f7dock::TrafficLevels) { if (r) DockGo(level, "door"); return; }
    if (level == f7dock::Hazards) { if (r && !r->ring) { g_ed.mode = Mode::Hazard; g_ed.hazard = -1; g_ed.suggest = -1; hazardpick::Cancel(g_ed.hazardLine); DockGo(f7dock::Hazards, "door"); Status("Place Hazard: click the surface to set it down, click again to set its length and direction (Esc cancels). Q selects a Hazard, R moves it."); } else DockTrace("refused", "hazards_need_an_open_route"); return; }
    if ((level == f7dock::Access || level == f7dock::Wires || level == f7dock::Landing) && AreaOn()) { DockGo(level, "door"); return; }
    if (level == f7dock::Zone && ZoneOn()) { DockGo(level, "door"); return; }
    if (level == f7dock::Junction && LinkOn()) { DockGo(level, "door"); return; }
    DockTrace("refused", "door_needs_selection", level);
}
bool DockRestoreAction(int id, const trafficdata::Route* r) {
    if (id == kDockReadme || id == kHudReadme) { ShowReadme(); DockTrace("readme", "open"); return true; }
    if (id == kDockScript) {  // Script mode toggle: saved to settings.ini at once; the message every time it is switched on
        const bool on = !features::On(features::Id::ScriptMode);
        features::Set(features::Id::ScriptMode, on);
        DockTrace("script_mode", on ? "on" : "off");
        if (on) ShowScriptModeMessage();
        Status(on ? "Script mode on: vehicles follow the path; only Hazard boxes, vehicles and people are obstacles" : "Script mode off: vehicles detect objects again");
        return true;
    }
    if (id == kDockHelp) { g_dock.help = !g_dock.help; DockTrace("help", g_dock.help ? "open" : "close"); return true; }
    if (id == kHazardTool) {  // the Hazards tool (key \ or its cards): its own dock level; pressed again it ends
        if (g_ed.mode == Mode::Hazard) { g_ed.mode = Mode::Select; g_ed.hazardCopy = false; hazardpick::Cancel(g_ed.hazardLine); Status("Place off: Select (Q) picks a Hazard, Move (R) drags it"); DockTrace("hazard", "place_tool_off"); return true; }  // the level follows the selection (DockSync)
        DockDoor(f7dock::Hazards, r); return true;
    }
    if (id == kDockPlaceTool || id == kShapeTool) {  // F (the shape key) opens Places too: the shapes are there now
        if (f7dock::PlaceLevel(g_dock.level) && id == kDockPlaceTool) { DockGo(r ? f7dock::Route : f7dock::Routes, "place_tool_off"); return true; }
        DockDoor(f7dock::Places, r); return true;
    }
    if ((id == kDrop || id == kDrag || id == kRouteTool) && f7dock::PlaceLevel(g_dock.level)) DockGo(r ? f7dock::Route : f7dock::Routes, "route_tool_from_places");  // then the tool itself, as before
    if (id >= kDockPlaceNext && id < kDockPlaceNext + 3) {  // pick the next landing, zone or junction of this world (the selection only)
        const int kind = id - kDockPlaceNext; const int count = kind == 0 ? int(g_ed.file.landings.size()) : kind == 1 ? int(g_ed.file.zones.size()) : int(g_ed.file.links.size());
        if (!count) { Status(kind == 0 ? "No landing areas yet: Landing, then click the map" : kind == 1 ? "No zones yet: Zone, then click the map" : "No junctions yet: Junction, then click another route"); DockTrace("place", "next_none", kind); return true; }
        const int cur = kind == 0 ? (AreaOn() ? g_ed.spot : -1) : kind == 1 ? (ZoneOn() ? g_ed.zone : -1) : (LinkOn() ? g_ed.link : -1);
        const int to = f7dock::Step(cur, 1, count);
        g_ed.point = -1; g_ed.spot = -1; g_ed.zone = -1; g_ed.link = -1;
        if (kind == 0) { g_ed.spotKind = 1; g_ed.spot = to; Status("Landing " + std::to_string(to + 1) + ": " + AreaWords(g_ed.file.landings[std::size_t(to)])); }
        else if (kind == 1) { g_ed.zone = to; Status("Zone " + std::to_string(to + 1) + ": " + ZoneWords(g_ed.file.zones[std::size_t(to)])); }
        else { g_ed.link = to; const auto& k = g_ed.file.links[std::size_t(to)]; Status("Junction " + RouteLabel(k.from) + " > " + RouteLabel(k.to)); }
        DockTrace("place", "next", kind, to); DockSync(); return true;
    }
    if (id >= kDockWire && id < kDockWire + 64 * 4) { const int w = (id - kDockWire) / 4, op = (id - kDockWire) % 4; F7WireAction(F7WireButton(w, op)); DockTrace("wire", op == 0 ? "next_route" : op == 1 ? "rebuild" : "remove", w); return true; }
    if (id == kDockWireAddIn || id == kDockWireAddOut) { F7WireAction(F7WireButton(id == kDockWireAddOut ? 1 : 0, -1)); DockTrace("wire", id == kDockWireAddOut ? "add_out" : "add_in"); return true; }
    if (id == kDockNodeMake) { const bool ok = MakeRouteFromPicks(); DockTrace("node", ok ? "make_route" : "make_route_refused", NodePickCount()); return true; }
    if (id == kDockNodeClear) { NodePicksClear(); Status("Picks cleared."); DockTrace("node", "picks_cleared"); return true; }
    if (id == kDockNodeRemove) { const bool ok = NodeViewDelete(); if (!ok) Status("Select a wire first: click it in the view"); DockTrace("node", ok ? "wire_removed" : "no_wire"); return true; }
    if (id == kDockProbView || id == kDockProbView + 1) { g_dock.probView = id - kDockProbView; g_dock.probShown = -1; DockTrace("problems", g_dock.probView ? "view_items" : "view_grouped"); return true; }
    if (id >= kDockProbFilter && id < kDockProbFilter + 4) { g_dock.probFilter = id - kDockProbFilter; g_dock.probShown = -1; DockTrace("problems", "filter", g_dock.probFilter); return true; }
    if (id >= kDockProbShow && id < kDockProbShow + 10000) {
        const auto& list = DockProblems(r); const int k = id - kDockProbShow; if (k >= int(list.size())) return true;
        g_dock.probShown = g_dock.probShown == k ? -1 : k; if (g_dock.probShown >= 0) Status(list[std::size_t(k)].text + ": ringed on the map");
        DockTrace("problems", g_dock.probShown >= 0 ? "show" : "show_off", k, list[std::size_t(k)].kind); return true;
    }
    if (id >= kDockProbFix && id < kDockProbFix + 10000) {  // the editor's own FixProblem, on the same problem in a fresh list (matched by its text)
        const auto shown = DockProblems(r); const int k = id - kDockProbFix; if (k >= int(shown.size()) || !r) return true;
        const auto& fresh = DockProblems(r, true); const auto at = std::find_if(fresh.begin(), fresh.end(), [&](const Problem& p) { return p.text == shown[std::size_t(k)].text && p.kind == shown[std::size_t(k)].kind; });
        if (at == fresh.end()) { Status("That problem is gone already"); DockTrace("problems", "fix_gone", k); return true; }
        const Problem pick = *at; FixProblem(pick); g_dock.probShown = -1; g_dock.probAt = 0;
        if (g_dock.level != f7dock::Problems) DockGo(f7dock::Problems, "after_fix");  // FixProblem selects the point it fixed; the list stays open
        DockTrace("problems", "fix", pick.kind, pick.a); return true;
    }
    if (id >= kDockProbTile && id < kDockProbTile + 1000) { const int t = id - kDockProbTile; if (r && t < DockTiles(*r)) DockSelectOne(f7dock::Tiles, t, "problem_tile_row"); return true; }
    if (id == kDockFixSafe) {  // R6: the safe fixes one at a time, the list asked again after each, at most 32
        if (!r) return true; int done = 0;
        for (int guard = 0; guard < 32; ++guard) { trafficdata::Route s2; const auto* now = Shown(s2); if (!now) break; const auto& list = DockProblems(now, true);
            const auto at = std::find_if(list.begin(), list.end(), DockSafeFix); if (at == list.end()) break; const Problem pick = *at; const auto before = list.size(); FixProblem(pick); ++done;
            trafficdata::Route s3; const auto* after = Shown(s3); if (!after || DockProblems(after, true).size() >= before) break; }  // a fix that changed nothing stops the run
        g_dock.probShown = -1; g_dock.probAt = 0; if (g_dock.level != f7dock::Problems) DockGo(f7dock::Problems, "after_fix_all");
        Status(done ? "Fixed " + std::to_string(done) + " safe problem" + (done == 1 ? "" : "s") + ". Undo brings them back; Save keeps it." : "No safe fixes left"); DockTrace("problems", "fix_all_safe", done); return true;
    }
    return false;
}

// One step up: the Help card, the delete question, a sub-screen, then the level (Esc, Tab in photo mode, the Back prompt).
void DockBack() {
        trafficdata::Route escScratch; const bool haveRoute = Shown(escScratch) != nullptr;
        if (g_dock.help) { g_dock.help = false; DockTrace("help", "close_esc"); return; }
        if (!g_dock.askDelete.empty()) { g_dock.askDelete.clear(); return; }
        if (g_dock.sub) { g_dock.sub = 0; g_dock.openKey.clear(); return; }
        switch (g_dock.level) {
        // R3: a place's menus go up to Places; Places ends a place tool first, then goes back to the route (or the routes).
        case f7dock::Access: case f7dock::Wires: DockGo(f7dock::Landing, "esc"); break;
        case f7dock::Landing: case f7dock::Zone: case f7dock::Junction: DockGo(f7dock::Places, "esc"); break;
        case f7dock::Places:
            if (g_ed.mode == Mode::Landing || g_ed.mode == Mode::Zone || g_ed.mode == Mode::Connect || g_ed.mode == Mode::Shape) { g_ed.mode = Mode::Select; g_ed.shapeAt = false; Status("Select: click a place to change it"); DockTrace("place", "tool_off_esc"); }
            else DockGo(haveRoute ? f7dock::Route : f7dock::Routes, "esc");
            break;
        case f7dock::Extras: case f7dock::TrafficLevels: DockGo(f7dock::Route, "esc"); break;
        case f7dock::Hazards:  // Esc steps back one thing at a time: the pending first click, the copy switch, the selection, then the tool and the level
            if (HazardEscape()) { DockTrace("hazard", "esc_step"); break; }
            g_ed.mode = Mode::Select; g_ed.hazard = -1; g_ed.suggest = -1; g_ed.hazardCopy = false; hazardpick::Cancel(g_ed.hazardLine); DockGo(haveRoute ? f7dock::Route : f7dock::Routes, "esc"); break;
        case f7dock::Types: DockGo(f7dock::TrafficLevels, "esc"); break;
        case f7dock::Arrive: DockGo(f7dock::Extras, "esc"); break;
        case f7dock::Tile: case f7dock::Point: case f7dock::Problems: DockGo(f7dock::Route, "esc"); break;
        case f7dock::Route: if (g_ed.draft) { Status("Save or Cancel the open route first"); DockTrace("refused", "esc_draft_open"); } else { g_ed.route = -1; g_ed.other = -1; g_dock.routeKey.clear(); DockGo(f7dock::Routes, "esc"); } break;
        case f7dock::City: DockGo(f7dock::Routes, "esc"); break;
        default: break;
        }
}

// ---- actions: the dock's own buttons; false = not a dock button (the editor's own Press handles it) ----
bool DockAction(int id, const routemap::Camera& c) {
    if (!g_dock.on) return false;
    // Help explains whatever was clicked last: a tile, a tool or a bubble.
    for (const auto& b : g_ui.buttons) if (b.id == id) {
        if (b.style == 21) g_dock.helpTopic = b.text;
        else if (b.style == 20 && b.y < g_ui.height / 2) g_dock.helpTopic = b.value == "Route" ? "Route tool" : b.value;
        else if (b.style == 22) g_dock.helpTopic = b.text == "routes" ? "Routes" : b.text == "places" ? "Places" : "City traffic";
        break;
    }
    const bool fieldBox = id >= kDockField && id < kDockField + FFieldCount * 4 && (id - kDockField) % 4 == 0;
    if (g_dock.entry.Active() && !(fieldBox && (id - kDockField) / 4 == g_dock.entry.field) && id != kDockPickPoint && id != kDockPickTile) DockCommitEntry();  // leaving a box keeps what was typed
    // Out of the dock by the user's decision (2026-11-06): the whole-file Readme and the More and View menus (key Y). Reverse, Copy,
    // Mirror and Colour are back as Route extras (card R4, 2026-11-08); their keys V and U work again.
    if (id == kReadme || id == kMoreMenu || id == kViewMenu) { DockTrace("refused", "not_in_dock", id); return true; }
    trafficdata::Route scratch; const auto* r = Shown(scratch);
    if (id >= kHudOpen && id < kHudOpen + 100) { const int k = id - kHudOpen; if (k < int(g_dock.itemKeys.size())) g_dock.openKey = g_dock.itemKeys[std::size_t(k)]; DockTrace("setting", "open", k); return true; }
    if (id == kHudBack) { DockBack(); return true; }
    if (id == kHudSub + 1 || id == kHudSub + 2) { g_dock.sub = id - kHudSub; g_dock.openKey.clear(); DockTrace("level", "sub", g_dock.sub); return true; }
    if (id == kHudAskDelete) { g_dock.askDelete = DockRouteKey(); DockTrace("delete", "asked"); return true; }
    if (id == kHudDeleteNo) { g_dock.askDelete.clear(); g_ed.confirmDeleteAt = 0; DockTrace("delete", "kept"); return true; }
    if (id == kHudDeleteYes) { g_dock.askDelete.clear(); g_ed.confirmDeleteAt = GetTickCount64(); DockTrace("delete", "confirmed"); Press(kDeleteRoute, c); return true; }  // armed, so this one press deletes
    if (id >= kHudBand && id < kHudBand + routeschedule::LevelCount) { g_dock.band = id - kHudBand; DockTrace("traffic_level", "view", g_dock.band); return true; }
    if (id == kHudSide || id == kHudSide + 1) { g_dock.accessSide = id - kHudSide; DockTrace("access", "side", g_dock.accessSide); return true; }
    if (id == kHudProbPrev || id == kHudProbNext) { g_dock.probRow += id == kHudProbNext ? 1 : -1; g_dock.probShown = -1; DockTrace("problems", "step", g_dock.probRow); return true; }  // the layout keeps it in range
    if (ItemsAction(id)) return true;  // RI-3: the Problems level's rows, filters and buttons
    if (DockRestoreAction(id, r)) return true;  // cards R2-R6
    if (DockIdLevel(id) >= 0) {
        const int level = DockIdLevel(id);
        if (g_f7NodeView && level != f7dock::Nodes) { g_f7NodeView = false; DockTrace("node", "view_off_breadcrumb", level); }
        if (level >= f7dock::Places) { DockDoor(level, r); return true; }
        if (level == f7dock::Routes) { if (g_ed.draft) { Status("Save or Cancel the open route first"); DockTrace("refused", "draft_open"); return true; } g_ed.route = -1; g_ed.other = -1; g_dock.routeKey.clear(); DockGo(f7dock::Routes, "breadcrumb"); return true; }
        if (level == f7dock::City) { DockGo(f7dock::City, "door"); return true; }
        if (!r) return true;
        if (level == f7dock::Route) { g_dock.sub = 0; g_dock.openKey.clear(); DockGo(f7dock::Route, "breadcrumb"); return true; }
        if (level == f7dock::Tile && !r->ring && DockTiles(*r) > 0) { DockSelectOne(f7dock::Tiles, std::clamp(g_dock.tiles.primary, 0, DockTiles(*r) - 1), "rail"); return true; }
        if (level == f7dock::Point && !r->ring && !r->points.empty()) { DockSelectOne(f7dock::Points, std::clamp(g_dock.points.primary, 0, int(r->points.size()) - 1), "rail"); return true; }
        if (level == f7dock::Arrive && !r->closed) { if (r->end.end != routeend::Arrive) DockAction(kDockEnd + routeend::Arrive, c); DockGo(f7dock::Arrive, "door"); return true; }
        if (level == f7dock::Types) { DockGo(f7dock::Types, "door"); return true; }
        if (level == f7dock::Problems) { DockGo(f7dock::Problems, "door"); return true; }
        return true;
    }
    if (id >= kDockNavPointPrev && id <= kDockNavTileNext) {
        if (!r) return true; const bool point = id <= kDockNavPointNext; const int by = id == kDockNavPointNext || id == kDockNavTileNext ? 1 : -1;
        const int count = point ? int(r->points.size()) : DockTiles(*r), cur = point ? (g_dock.level == f7dock::Point ? g_dock.points.primary : -1) : (g_dock.level == f7dock::Tile ? g_dock.tiles.primary : -1);
        const int to = f7dock::Step(cur, by, count); if (to >= 0) DockSelectOne(point ? f7dock::Points : f7dock::Tiles, to, "picker_step"); return true;
    }
    if (id == kDockPickPoint || id == kDockPickTile) {
        if (!r) return true; const bool point = id == kDockPickPoint;
        const int cur = point ? (g_dock.level == f7dock::Point ? g_dock.points.primary : -1) : (g_dock.level == f7dock::Tile ? g_dock.tiles.primary : -1);
        g_dock.entry.Begin(kDockPickerEntry + (point ? f7dock::Point : f7dock::Tile), cur >= 0 ? std::to_string(cur + 1) : std::string()); DockTrace("entry", "picker", point); return true;
    }
    if (id == kDockSelOne) { if (g_dock.level == f7dock::Point) DockSelectOne(f7dock::Points, g_dock.points.primary, "select_one"); else if (g_dock.level == f7dock::Tile) DockSelectOne(f7dock::Tiles, g_dock.tiles.primary, "select_one"); return true; }
    if (id == kDockSelAllPoints || id == kDockSelAllTiles) { DockSelectAll(id == kDockSelAllPoints ? f7dock::Points : f7dock::Tiles, "button"); return true; }
    if (id == kDockCardPrev || id == kDockCardNext) { g_dock.cardFirst = std::max(0, g_dock.cardFirst + (id == kDockCardNext ? 8 : -8)); return true; }
    if (id == kDockNewGround || id == kDockNewAir) { NewRouteTemplate(id == kDockNewAir); DockGo(f7dock::Route, "new_template"); return true; }
    if (id == kDockSnapRoad) {
        if (!r || r->ring || r->points.size() < 2) { Status("Select a route with at least 2 points to snap"); return true; }
        if (!EnsureDraft()) return true;
        auto t = g_ed.draft->Value();
        const trafficground::Lookup surface = [](double x, double y, double zRef, double window, double& z) {
            worldroad::Road road; if (!worldroad::At(x, y, zRef, window, road)) return false; z = road.z; return true; };
        int unknown = 0;
        const int snapped = trafficground::Solve(t.points, surface, unknown);
        g_ed.draft->Edit(t);
        Status(snapped > 0 ? "Snapped " + std::to_string(snapped) + " points to road (Ctrl+Z undoes; Save keeps it)" : "All points are already on the measured road surface");
        DockTrace("snap_road", "button", snapped, unknown);
        return true;
    }
    if (id == kDockSmoothRoute) {
        if (!r || r->ring || r->points.size() < 3) { Status("Need at least 3 points to smooth and resample"); return true; }
        if (!EnsureDraft()) return true;
        auto t = g_ed.draft->Value();
        // 1. Resample long segments (> 18 m) to ~12 m spacing and drop micro-duplicates (< 2 m).
        decltype(t.points) resampled;
        const int np = int(t.points.size());
        const int segs = t.closed ? np : np - 1;
        for (int i = 0; i < segs; ++i) {
            const auto& a = t.points[std::size_t(i)];
            const auto& b = t.points[std::size_t((i + 1) % np)];
            const double len = std::hypot(b.x - a.x, b.y - a.y);
            if (len < 2.0 && !resampled.empty()) continue;
            const int steps = std::max(1, int(std::round(len / 12.0)));
            for (int s = 0; s < steps; ++s) {
                const double f = double(s) / double(steps);
                resampled.push_back({ a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f });
            }
        }
        if (!t.closed) resampled.push_back(t.points.back());
        // 2. Soften sharp kinks (> 45 deg corner turn) with 1 pass of weighted neighbor averaging.
        if (resampled.size() >= 3) {
            auto smoothed = resampled;
            const int m = int(resampled.size());
            for (int i = 0; i < m; ++i) {
                if (!t.closed && (i == 0 || i == m - 1)) continue;
                const auto& prev = resampled[std::size_t((i + m - 1) % m)];
                const auto& cur = resampled[std::size_t(i)];
                const auto& next = resampled[std::size_t((i + 1) % m)];
                const double ax = cur.x - prev.x, ay = cur.y - prev.y, bx = next.x - cur.x, by = next.y - cur.y;
                const double la = std::hypot(ax, ay), lb = std::hypot(bx, by);
                if (la > 0.5 && lb > 0.5) {
                    const double cosA = (ax * bx + ay * by) / (la * lb);
                    if (cosA < 0.707) { // > 45 deg kink
                        smoothed[std::size_t(i)].x = 0.25 * prev.x + 0.5 * cur.x + 0.25 * next.x;
                        smoothed[std::size_t(i)].y = 0.25 * prev.y + 0.5 * cur.y + 0.25 * next.y;
                    }
                }
            }
            resampled = std::move(smoothed);
        }
        if (t.travel == routepolicy::Travel::Drive) {
            const trafficground::Lookup surface = [](double x, double y, double zRef, double window, double& z) {
                worldroad::Road road; if (!worldroad::At(x, y, zRef, window, road)) return false; z = road.z; return true; };
            int unknown = 0;
            trafficground::Solve(resampled, surface, unknown);
        }
        t.points = std::move(resampled);
        g_ed.draft->Edit(t);
        Status("Smoothed and resampled route to " + std::to_string(t.points.size()) + " points (Ctrl+Z undoes; Save keeps it)");
        DockTrace("smooth_route", "button", int(t.points.size()));
        return true;
    }
    if (id == kDockUpdateRoute) {
        if (!r || r->ring || DockTiles(*r) == 0) { Status("Select a route with tiles to update"); DockTrace("update_route", "no_tiles"); return true; }
        auto candidate = *r; const int added = tilebox::MaterializeMissing(candidate);
        if (added < 0) {
            bool old = false; for (int t = int(r->road.boxes.size()); t < DockTiles(*r); ++t) old = old || DockOldShape(*r, t);
            if (old && r->road.boxesUnsupported.empty() && r->road.unsupported.empty()) { Status("Route unchanged: it has rounded, tube or trapezoid tiles, which wait for your D11 answer"); DockTrace("update_route", "d11_shapes_kept"); }
            else { Status("Route unchanged: stored boxes or shapes cannot be updated by this version"); DockTrace("update_route", "unsupported_kept"); }
            return true; }
        if (!added) { Status("Route is already updated; authored boxes kept"); DockTrace("update_route", "already_current"); return true; }
        if (!EnsureDraft()) return true;
        auto t = g_ed.draft->Value(); t.road.boxes = std::move(candidate.road.boxes); g_ed.draft->Edit(t);
        Status("Updated " + std::to_string(added) + " route tiles. Save keeps it; Cancel discards it.");
        DockTrace("update_route", "draft_defaults_added", added); return true;
    }
    if (id == kDockTest) {  // the editor's own Test (Press kTest): marks the route and saves it
        crash::Crumb("f7 test begin (dock)", 0);
        const std::optional<trafficdata::Route> shownCopy = r ? std::optional<trafficdata::Route>(*r) : std::nullopt;  // HV-4: the route as shown, before Save changes the draft
        if (EnsureDraft()) { auto t = g_ed.draft->Value(); t.test = true; g_ed.draft->Edit(t); Save(); crash::Crumb("f7 test saved (dock)", g_ed.draft ? 0 : 1); if (!g_ed.draft) Status("Test requested: the next free vehicle with a driver near the route flies it once (see the log's 'test route' lines)"); }
        if (shownCopy && !shownCopy->ring) { crash::Crumb("f7 test preview begin", 0); ItemsStartPreview(*shownCopy); ItemsShowPreview(); g_dock.probView = 1; DockGo(f7dock::Problems, "test_preview"); crash::Crumb("f7 test preview end", 0); }  // HV-4: and draw where a car will drive
        DockTrace("test", g_ed.draft ? "not_saved" : "saved"); crash::Crumb("f7 test end (dock)", 0); return true;
    }
    if (id >= kDockField && id < kDockField + FFieldCount * 4) {
        const int f = (id - kDockField) / 4, part = (id - kDockField) % 4;
        if (part == 0) { DockBeginEntry(f, std::size_t(f) < g_dock.shownValues.size() ? g_dock.shownValues[std::size_t(f)] : std::string()); return true; }
        DockApply(f, part == 1 ? -kDockStep[f] : kDockStep[f], true); return true;
    }
    if (id >= kDockLookSpacing && id < kDockLookSpacing + 4) {
        if (!r || !EnsureDraft()) return true;
        auto t = g_ed.draft->Value();
        const int preset = id - kDockLookSpacing;
        const double lenM = std::max(100.0, trafficdata::TrafficLength(t));
        trafficlook::ApplySpacing(t.schedule, preset, t.speed, DockLanes(*r), lenM);
        g_ed.draft->Edit(t);
        const auto lk = trafficlook::EvaluateRoadLook(t.schedule, t.speed, DockLanes(*r), lenM);
        Status(std::string("Spacing: ") + trafficlook::SpacingName(preset) + " -> " + trafficlook::FormatLookLine(lk) + " (Save keeps it)");
        DockTrace("look", "spacing", preset, lk.cars);
        return true;
    }
    if (id >= kDockLookPace && id < kDockLookPace + 3) {
        if (!r || !EnsureDraft()) return true;
        auto t = g_ed.draft->Value();
        const int preset = id - kDockLookPace;
        const bool isSky = t.travel == routepolicy::Travel::Hover;
        t.speed = trafficlook::PaceSpeed(preset, isSky);
        g_ed.draft->Edit(t);
        Status(std::string("Pace: ") + trafficlook::PaceName(preset) + " (" + std::to_string(int(t.speed)) + " m/s; Save keeps it)");
        DockTrace("look", "pace", preset, int(t.speed));
        return true;
    }
    if (id >= kDockTravel && id < kDockTravel + 3) {
        if (!EnsureDraft()) return true; auto t = g_ed.draft->Value(); t.travel = routepolicy::Travel(id - kDockTravel);
        int snapped = 0, unknown = 0;
        if (t.travel == routepolicy::Travel::Drive && !t.ring && t.points.size() >= 2) {
            const trafficground::Lookup surface = [](double x, double y, double zRef, double window, double& z) {
                worldroad::Road road; if (!worldroad::At(x, y, zRef, window, road)) return false; z = road.z; return true; };
            snapped = trafficground::Solve(t.points, surface, unknown);
        }
        g_ed.draft->Edit(t);
        std::string msg = std::string("Route travel: ") + routepolicy::Name(t.travel);
        if (snapped > 0) msg += " (snapped " + std::to_string(snapped) + " pts to ground; Save keeps it)";
        else msg += " (Save keeps it)";
        Status(msg); DockTrace("route", "travel", id - kDockTravel); return true;
    }
    if (id >= kDockEnd && id < kDockEnd + 3) {
        if (!r || r->closed) { Status("A loop has no end"); return true; }
        if (!EnsureDraft()) return true; auto t = g_ed.draft->Value(); t.end.end = id - kDockEnd; t.end.endUnsupported.clear();
        if (t.end.end == routeend::Arrive && !t.end.hasPlace) { t.end.place = DockArriveDefault(t); t.end.hasPlace = true; }
        g_ed.draft->Edit(t); Status(std::string("Line end: ") + routeend::Name(t.end.end) + " (Save keeps it)"); DockTrace("route", "line_end", t.end.end);
        if (t.end.end == routeend::Arrive) DockGo(f7dock::Arrive, "line_end_arrive");
        return true;
    }
    if (id == kDockOneWay || id == kDockTwoWay) {  // 2026-11-11: the lane count, through the same path as the Lanes stepper
        const int want = id == kDockOneWay ? 1 : 2;
        const bool ok = DockApply(FLanes, want, false);
        logger::Write("OBS system=f7.dock event=ways want=%d ok=%d reason=%s", want, ok ? 1 : 0, ok ? "lane_count_set" : "refused_see_status");
        return true;
    }
    if (id == kDockAlong || id == kDockAgainst) {
        if (!AddonAuthoring(32)) { Status("Road tiles need a traffic addon with road support; existing routes remain available."); DockTrace("refused", "no_road_addon"); return true; }
        if (!EnsureDraft()) return true; auto t = g_ed.draft->Value(); if (t.ring || t.points.size() < 2) return true; EnableRoad(t);
        const int lanes = DockLanes(t); t.road.directions.resize(std::size_t(lanes)); for (int k = 0; k < lanes; ++k) if (t.road.directions[std::size_t(k)] == 0) t.road.directions[std::size_t(k)] = k < (lanes + 1) / 2 ? 1 : -1;
        t.road.directions[std::size_t(std::clamp(g_roadLane, 0, lanes - 1))] = id == kDockAlong ? 1 : -1;
        if (!roadplan::Valid(t.road)) { DockTrace("refused", "direction_invalid"); return true; }
        g_ed.draft->Edit(t); Status("Lane " + std::to_string(g_roadLane + 1) + (id == kDockAlong ? " runs along the markers" : " runs against the markers") + " (Save keeps it)"); DockTrace("route", "direction", g_roadLane + 1); return true;
    }
    if (id >= kDockTileTravel && id < kDockTileTravel + 3) {
        // Tile travel replaces the old presets, so faces and travel can't contradict: Hover = every face Avoid, Both / Drive = bottom Touch.
        // Choosing what every selected tile already has goes back to the route's own.
        const auto want = routepolicy::Travel(id - kDockTileTravel);
        const bool back = r && std::all_of(g_dock.tiles.items.begin(), g_dock.tiles.items.end(), [&](int t) { return t < int(r->sections.size()) && r->sections[std::size_t(t)].travel == want; });
        DockTilesEdit("tile_travel", [&](trafficdata::Route& q, int t) {
            q.sections.resize(q.points.size()); if (!DockEnsureBoxes(q)) return false;
            q.sections[std::size_t(t)].travel = back ? routepolicy::Travel::Inherit : want;
            q.road.boxes[std::size_t(t)].faces = DockTileHover(q, t) ? roadplan::kAllAvoid : roadplan::kFaceBottom; return true; });
        return true;
    }
    if (id == kDockSolids || id == kDockSolids + 1) { DockTilesEdit("solids", [&](trafficdata::Route& q, int t) { if (!DockEnsureBoxes(q)) return false; q.road.boxes[std::size_t(t)].solids = id - kDockSolids; return true; }); return true; }
    if (id == kDockJoin || id == kDockJoin + 1) {
        if (!AddonAuthoring(32)) { Status("Road tiles need a traffic addon with road support; existing routes remain available."); DockTrace("refused", "no_road_addon"); return true; }
        DockTilesEdit("join", [&](trafficdata::Route& q, int t) { EnableRoad(q); q.road.tiles.resize(q.points.size()); q.road.tiles[std::size_t(t)].connector = id == kDockJoin ? 1 : 2;
            for (auto& row : q.road.dividers) { row.resize(q.points.size()); row[std::size_t(t)].connector = id == kDockJoin ? 1 : 2; } return true; });
        return true;
    }
    if (id == kDockSharp || id == kDockRound) {
        if (!EnsureDraft()) return true; auto t = g_ed.draft->Value(); const int n = int(t.points.size()); t.rounding.resize(std::size_t(n), 0);
        for (int i : g_dock.points.items) if (i >= 0 && i < n && (t.closed || (i > 0 && i + 1 < n))) t.rounding[std::size_t(i)] = id == kDockSharp ? 0 : t.rounding[std::size_t(i)] > 0 ? t.rounding[std::size_t(i)] : 20;
        g_ed.draft->Edit(t); DockTrace("point_edit", id == kDockSharp ? "sharp" : "round", g_dock.points.Count()); return true;
    }
    if (id == kDockPark || id == kDockPark + 1) {
        if (!EnsureDraft()) return true; auto t = g_ed.draft->Value(); if (!t.end.hasPlace) { t.end.place = DockArriveDefault(t); t.end.hasPlace = true; }
        t.end.place.park = id - kDockPark; g_ed.draft->Edit(t); DockTrace("arrive", "park", t.end.place.park); return true;
    }
    if (id >= kDockCityOn && id <= kDockOrigOff) {
        auto& city = g_ed.file.city; if (id == kDockCityOn || id == kDockCityOff) city.on = id == kDockCityOn; else city.originals = id == kDockOrigOn;
        g_ed.file.cityWritten = true; Status("City traffic changed: Save keeps it"); DockTrace("city", "switch", id - kDockCityOn); return true;
    }
    if (id == kDockHealthAllow) {
        const auto addon = GetModuleHandleW(L"FVO_Traffic.dll"); const auto allow = addon ? reinterpret_cast<FvoTrafficHealthAllowV1>(GetProcAddress(addon, "FVO_Traffic_HealthAllowV1")) : nullptr;
        int n = 0; if (allow) for (const auto& type : VehicleTypesHere()) { bool out = false; std::vector<unsigned> ids; DockHealth(type, &out, &ids); if (out) for (unsigned x : ids) { allow(x, 1); ++n; } }
        Status(n ? "Health's left-out models allowed: used again from the next fill" : "Health has left nothing out"); DockTrace("types", "health_allow", n); return true;
    }
    if (id == kDockAllowAll || (id >= kDockType && id < kDockType + 1000)) {
        if (!EnsureDraft()) return true; auto t = g_ed.draft->Value();
        if (id == kDockAllowAll) t.exclude.clear();
        else { const auto& types = VehicleTypesHere(); const int k = id - kDockType; if (k >= int(types.size())) return true; const auto& type = types[std::size_t(k)];
            if (TypeIn(t.exclude, type)) std::erase_if(t.exclude, [&](unsigned x) { return std::find(type.ids.begin(), type.ids.end(), x) != type.ids.end(); });
            else for (unsigned x : type.ids) if (!trafficdata::InList(t.exclude, x)) t.exclude.push_back(x); }
        g_ed.draft->Edit(t); DockTrace("types", id == kDockAllowAll ? "allow_all" : "toggle", id - kDockType); return true;
    }
    (void)c;
    return false;
}

// ---- tile warnings (user, 2026-11-06): spawning trusts the field, so the editor warns while the field is drawn, never blocks ----
// Per tile, 12 rays through its box (vehicle_probe::CastNow, the editor's direct rays, which answer while the map is paused): 3 down rays
// for the floor (only when the bottom face is Touch), 3 across and 3 along at 0.8 m over the floor, and 3 down from the roof to 0.5 m over
// the floor for solids. At most one tile a frame (the handbook's ray budget of about 12 a frame); selected tiles first; a result is kept
// until the tile's geometry changes. Warnings: a solid inside the box while its solids flag is off; the floor more than 0.6 m off a real
// surface. Saving is never refused. Stored rounded / tube / trapezoid tiles without a box are not checked (D11 not approved).
struct DockCheck { std::string sig; int state = 0; bool solid = false, floorBad = false, floorKnown = false; double floorDz = 0, solidZ = 0; std::string why; std::uint64_t retryAt = 0; };
std::map<std::string, DockCheck> g_dockChecks;
std::uint64_t g_dockRaysOffUntil = 0;
// The tile's box in the world: bottom on the route line (as the addon's provider puts it), yaw and pitch from the points plus the offsets.
// FPS-1 (2026-11-07, user: "massive fps drop in the UI"): EditorLine's cache key is a full text dump of the route, so asking for it once
// per tile rebuilt that dump 177 times a pass (and every frame in DockCheckTick). Callers that walk tiles get the line once and pass it.
bool DockWorldBox(const trafficdata::Route& r, const trafficroute::Line& line, int t, fieldbox::Box& out) {
    FvoFieldBoxV1 box;
    return tilebox::TileBox(r, line, t, box) && fieldboxapi::ToBox(box, out);
}
bool DockWorldBox(const trafficdata::Route& r, int t, fieldbox::Box& out) { return DockWorldBox(r, EditorLine(r), t, out); }
std::string DockCheckSig(const trafficdata::Route& r, const trafficroute::Line& line, int t) {
    fieldbox::Box f; if (!DockWorldBox(r, line, t, f)) return {}; char b[224];
    std::snprintf(b, sizeof b, "%.2f %.2f %.2f %.2f %.2f %.2f %.3f %.3f %.3f %d %d", f.centre.x, f.centre.y, f.centre.z, f.halfWidth, f.halfLength, f.halfHeight, f.yaw, f.pitch, f.roll, DockBox(r, t).faces & 1, DockBox(r, t).solids);
    return b;
}
std::string DockCheckSig(const trafficdata::Route& r, int t) { return DockCheckSig(r, EditorLine(r), t); }
void DockCheckTile(const trafficdata::Route& r, int t, DockCheck& out) {
    fieldbox::Box f; if (!DockWorldBox(r, t, f)) { out.state = 0; return; } const double hw = f.halfWidth, hl = f.halfLength, hh = f.halfHeight;
    auto world = [&](double x, double y, double z) { const auto p = fieldbox::World(f, { x, y, z }); return std::array<float, 3>{ float(p.x), float(p.y), float(p.z) }; };
    auto cast = [&](std::array<float, 3> a, std::array<float, 3> b, prefetch::RayHit& h) { return vehicle_probe::CastNow(a.data(), b.data(), 0x22806, h); };
    DockCheck c; c.sig = out.sig; c.state = 2;
    const bool floorTouch = f7dock::Touch(DockBox(r, t).faces, 0);
    for (double y : { -.6, 0.0, .6 }) {  // the floor: down from 1.5 m over the bottom face to 3 m under it
        if (!floorTouch) break;
        prefetch::RayHit h; const int k = cast(world(0, y * hl, -hh + 1.5), world(0, y * hl, -hh - 3), h);
        if (k < 0) { g_dockRaysOffUntil = GetTickCount64() + 10000; out.state = 0; out.retryAt = g_dockRaysOffUntil; DockTrace("check", "ray_fault", t); return; }
        if (k == 0) { out.state = 0; out.retryAt = GetTickCount64() + 2000; return; }  // no world here now: ask again later
        const double bottom = fieldbox::World(f, { 0, y * hl, -hh }).z;
        if (!h.hit) { c.floorBad = true; c.floorKnown = true; c.floorDz = -3; continue; }
        c.floorKnown = true; const double dz = h.z - bottom;
        if (std::fabs(dz) > .6 && std::fabs(dz) > std::fabs(c.floorDz)) { c.floorBad = true; c.floorDz = dz; }
    }
    bool noWorld = false;
    auto solid = [&](std::array<float, 3> a, std::array<float, 3> b, bool fromRoof) {
        if (noWorld) return; prefetch::RayHit h; const int k = cast(a, b, h); if (k <= 0) { noWorld = true; return; } if (!h.hit || c.solid) return;
        if (fromRoof && h.normalOk && h.nz > .7) { const auto l = fieldbox::Local(f, { h.x, h.y, h.z }); const double over = h.z - fieldbox::World(f, { l.x, l.y, -hh }).z;
            if (!c.floorBad || std::fabs(over) > std::fabs(c.floorDz)) { c.floorBad = true; c.floorKnown = true; c.floorDz = over; } return; }  // a surface over the floor, inside the box
        c.solid = true; c.solidZ = h.z; };
    const double z = -hh + .8;
    for (double y : { -.66, 0.0, .66 }) solid(world(-hw + .2, y * hl, z), world(hw - .2, y * hl, z), false);
    for (double x : { -.66, 0.0, .66 }) solid(world(x * hw, -hl + .2, z), world(x * hw, hl - .2, z), false);
    for (double x : { -.66, 0.0, .66 }) solid(world(x * hw, 0, hh - .2), world(x * hw, 0, -hh + .5), true);
    if (noWorld) { out.state = 0; out.retryAt = GetTickCount64() + 2000; return; }  // unanswered: never read as clear
    char why[160]; why[0] = 0;
    const bool allowed = DockBox(r, t).solids != 0;
    if (c.solid && !allowed) std::snprintf(why, sizeof why, "Solid inside the box (at %.1f m height); Solids is Block", c.solidZ);
    if (c.floorBad) { char b2[96]; if (c.floorDz <= -3) std::snprintf(b2, sizeof b2, "No surface within 3 m under the floor"); else if (c.floorDz < 0) std::snprintf(b2, sizeof b2, "Floor %.1f m above the surface", -c.floorDz); else std::snprintf(b2, sizeof b2, "Floor %.1f m under a surface", c.floorDz);
        std::snprintf(why + std::strlen(why), sizeof why - std::strlen(why), "%s%s", why[0] ? "; " : "", b2); }
    if (routesurvey::NoClearNear(f.centre.x, f.centre.y, std::max(f.halfLength, 3.0)))  // the clear-path sweep; here, once per check: DockWarning runs per tile per frame
        std::snprintf(why + std::strlen(why), sizeof why - std::strlen(why), "%sSwept: no clear line for a car here", why[0] ? "; " : "");
    c.why = why;
    out = c;
    static int told = 0;
    if (told < 300 && (!c.why.empty())) { ++told; logger::Write("OBS system=f7.tilecheck event=warn route=%s tile=%d solid=%d allowed=%d floor_dz=%.2f reason=%s", r.name.c_str(), t + 1, c.solid ? 1 : 0, allowed ? 1 : 0, c.floorDz, c.why.c_str()); }
}
// FPS-1: per-tile loops pass the line they got once; the short forms ask EditorLine themselves (one tile, same answer).
const DockCheck* DockCheckOf(const trafficdata::Route& r, const trafficroute::Line& line, int t) { const auto it = g_dockChecks.find(r.name + "#" + std::to_string(t)); return it == g_dockChecks.end() || it->second.state != 2 || it->second.sig != DockCheckSig(r, line, t) ? nullptr : &it->second; }
const DockCheck* DockCheckOf(const trafficdata::Route& r, int t) { return DockCheckOf(r, EditorLine(r), t); }
// Geometry-only warning is available even when the world's ray service has no answer.
std::string DockWarning(const trafficdata::Route& r, const trafficroute::Line& line, int t) {
    std::string why;
    if (t >= 0 && t < int(r.road.boxes.size()) && r.road.boxesUnsupported.empty() && r.road.boxes[std::size_t(t)].width == 0 &&
        tilebox::RoadWidth(r) + .01 < tilebox::LaneSpanWidth(r))
        why = "Road-width box is narrower than the lane spacing";
    const auto* c = DockCheckOf(r, line, t);
    if (c && !c->why.empty()) { if (!why.empty()) why += "; "; why += c->why; }
    return why;
}
std::string DockWarning(const trafficdata::Route& r, int t) { return DockWarning(r, EditorLine(r), t); }
bool DockWarns(const trafficdata::Route& r, const trafficroute::Line& line, int t) { return !DockWarning(r, line, t).empty(); }
bool DockWarns(const trafficdata::Route& r, int t) { return !DockWarning(r, t).empty(); }
// Once a frame while the dock shows a route: check one tile that has no fresh result (selected tiles first).
void DockCheckTick(const trafficdata::Route* r) {
    if (!g_dock.on || !r || r->ring || !navmap::RaysEnabled()) return;
    const auto now = GetTickCount64(); if (now < g_dockRaysOffUntil) return;
    if (g_dockChecks.size() > 4000) g_dockChecks.clear();
    const int tiles = DockTiles(*r); std::vector<int> order = g_dock.tiles.items; for (int t = 0; t < tiles; ++t) order.push_back(t);
    const auto& line = EditorLine(*r);  // FPS-1: once a frame, not once per tile
    for (int t : order) {
        if (t < 0 || t >= tiles || DockOldShape(*r, t)) continue;
        auto& c = g_dockChecks[r->name + "#" + std::to_string(t)]; const auto sig = DockCheckSig(*r, line, t); if (sig.empty()) continue;
        if (c.sig == sig && (c.state == 2 || now < c.retryAt)) continue;
        c.sig = sig; DockCheckTile(*r, t, c); return;
    }
}
// The plan ledger (the driving session's planview.h): the first car on this route that has a plan, read-only, refreshed twice a second.
std::string DockLedger(const trafficdata::Route& r) {
    static std::string route, line; static ULONGLONG at = 0; const auto now = GetTickCount64();
    if (route == r.name && now - at < 500) return line;
    route = r.name; at = now; line.clear();
    const auto addon = GetModuleHandleW(L"FVO_Traffic.dll"); const auto query = addon ? reinterpret_cast<FvoTrafficInspectQueryV1>(GetProcAddress(addon, "FVO_Traffic_InspectV1")) : nullptr;
    if (!query) return line;
    for (int i = 0; i < 16; ++i) { FvoTrafficInspectV1 row; if (!query(r.name.c_str(), i, &row)) break; char b[160];
        if (row.vehicle && vehicleflight::PlanLedgerLine(row.vehicle, b, int(sizeof b))) { char id[16]; std::snprintf(id, sizeof id, "%08X: ", row.vehicle); line = id + std::string(b); break; } }
    return line;
}

// ---- layout ----
// F7 design 2026-12-26 (notes/TRAFFIC_MANAGER_UI_DESIGN_20261226.md, mock notes/ui-mock/full.html): tool key caps at the top, the selection
// (breadcrumb, issues, unsaved) under them, one bar of setting tiles with three bubbles at the bottom, the picked setting above it, key
// prompts under it, Help at its right. The bar holds controls only. Every control is an existing editor action; the dock only shows it.
void DockButton(int id, double x, double y, double w, double h, const std::string& label, bool active, bool enabled, int style, int nav = 0, const std::string& value = {}, unsigned swatch = 0) {
    Button b{ id, x, y, w, h, label, active, enabled, KeyOf(id), style, value, swatch }; b.nav = nav; g_ui.buttons.push_back(b);
}
void DockText(const std::string& t, double x, double y, double w, unsigned color, double unit = kUnit) { g_panelText.push_back({ f7layers::Fit(t, w + 1, strokefont::kAdvance * unit), x, y, w + 1, color, unit }); }
void DockLine(std::vector<std::pair<double, double>> pts, unsigned color, double alpha) { UiPolygon p; p.points = std::move(pts); p.color = color; p.alpha = alpha; g_ui.polygons.push_back(p); }
void DockStroke(std::pair<double, double> a, std::pair<double, double> b, double width, unsigned color, double alpha) {
    const double dx = b.first - a.first, dy = b.second - a.second, l = std::max(1e-6, std::hypot(dx, dy)), nx = -dy / l * width / 2, ny = dx / l * width / 2;
    DockLine({ { a.first + nx, a.second + ny }, { b.first + nx, b.second + ny }, { b.first - nx, b.second - ny }, { a.first - nx, a.second - ny } }, color, alpha);
}
// The field seen as an open box, its lanes and arrows on the floor (the Field screen's side card): click a face, drag to turn, Shift+drag turns the box.
void DockCube(const trafficdata::Route& r, editorcontext::Rect area) {
    g_dock.faces.clear();
    const int t = g_dock.tiles.primary; if (t < 0) return;
    if (DockOldShape(r, t)) {  // D11 is not approved: never show an old rounded, tube or trapezoid tile as its enclosing box
        DockText(std::string("Stored shape: ") + roadplan::KindName(r.road.primitives[std::size_t(t)].kind), area.x + 4, area.y + 6, area.w - 8, kAmber);
        DockText("Not shown as a box until you", area.x + 4, area.y + 30, area.w - 8, kDim); DockText("approve that reading (D11).", area.x + 4, area.y + 48, area.w - 8, kDim);
        DockText("Choosing its Travel starts a box.", area.x + 4, area.y + 72, area.w - 8, kDim);
        return;
    }
    const auto box = DockBox(r, t); const int faces = box.faces, lanes = DockLanes(r);
    constexpr double kRad = 3.141592653589793 / 180;
    const double bx = area.x + area.w / 2, by = area.y + area.h / 2 + 6, sc = std::min(area.w / 3.9, area.h / 2.6), hx = .62, hy = 1.6;
    const double tw = DockValue(FTileWidth, r, t), th = DockValue(FTileHeight, r, t), hz = std::clamp(th / std::max(tw, 1.0), .3, .6);
    const double cy = std::cos(box.yaw * kRad + g_dock.az), sy = std::sin(box.yaw * kRad + g_dock.az), cp = std::cos(box.pitch * kRad), sp = std::sin(box.pitch * kRad), cr = std::cos(box.roll * kRad), sr = std::sin(box.roll * kRad), ce = std::cos(g_dock.el), se = std::sin(g_dock.el);
    struct V { double x, d, h; };
    auto T = [&](double vx, double vy, double vz) { double x = vx * hx, y = vy * hy, z = vz * hz;
        { const double a = x * cr + z * sr, b = -x * sr + z * cr; x = a; z = b; } { const double a = y * cp - z * sp, b = y * sp + z * cp; y = a; z = b; } { const double a = x * cy + y * sy, b = -x * sy + y * cy; x = a; y = b; }
        return V{ x, y * ce - z * se, y * se + z * ce }; };
    auto S2 = [&](double vx, double vy, double vz) { const auto q = T(vx, vy, vz); return std::pair<double, double>{ bx + q.x * sc, by - q.h * sc }; };
    constexpr double corners[6][4][3]{ { { -1, -1, -1 }, { 1, -1, -1 }, { 1, 1, -1 }, { -1, 1, -1 } }, { { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } },
        { { -1, -1, -1 }, { -1, 1, -1 }, { -1, 1, 1 }, { -1, -1, 1 } }, { { 1, -1, -1 }, { 1, 1, -1 }, { 1, 1, 1 }, { 1, -1, 1 } },
        { { -1, 1, -1 }, { 1, 1, -1 }, { 1, 1, 1 }, { -1, 1, 1 } }, { { -1, -1, -1 }, { 1, -1, -1 }, { 1, -1, 1 }, { -1, -1, 1 } } };
    std::array<std::pair<int, double>, 6> order{};
    for (int i = 0; i < 6; ++i) { double d = 0; for (const auto& c : corners[i]) d += T(c[0], c[1], c[2]).d; order[std::size_t(i)] = { i, d / 4 }; }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    std::set<int> nearFaces{ order[0].first, order[1].first, order[2].first };
    for (const auto& [i, d] : order) {
        std::vector<std::pair<double, double>> pts; for (const auto& c : corners[i]) pts.push_back(S2(c[0], c[1], c[2]));
        const bool touch = f7dock::Touch(faces, i), isNear = nearFaces.count(i) != 0;
        DockLine(pts, touch ? kEmerald : kAmber, isNear ? (touch ? .3 : .05) : (touch ? .42 : .1));
        g_dock.faces.push_back({ i, pts });
        (void)d;
    }
    for (int k = 1; k < lanes; ++k) { const double a = 1 - 2.0 * k / lanes; DockStroke(S2(a, -.97, -1), S2(a, .97, -1), 1.5, 0xE93452, .9); }
    for (int k = 0; k < lanes; ++k) {
        const double a = 1 - (2.0 * k + 1) / lanes; const int dir = roadplan::Direction(r.road, k, lanes) > 0 ? 1 : -1;
        DockStroke(S2(a, -.92, -1), S2(a, .92, -1), k == g_roadLane ? 4 : 2, kTeal, .95);
        const auto tip = S2(a, .2 * dir, -1); DockStroke(S2(a - .22, 0, -1), tip, 2, 0xFFFFFF, .95); DockStroke(S2(a + .22, 0, -1), tip, 2, 0xFFFFFF, .95);
    }
    for (const auto& [i, d] : order) if (nearFaces.count(i) || f7dock::Touch(faces, i)) {
        double x = 0, y = 0; for (const auto& c : corners[i]) { const auto p = S2(c[0], c[1], c[2]); x += p.first / 4; y += p.second / 4; }
        const std::string name = f7dock::FaceName(i); DockText(name, x - TextWidth(name) / 2, y - 4, TextWidth(name) + 4, f7dock::Touch(faces, i) ? kEmerald : kAmber); (void)d;
    }
    const std::string type = f7dock::TravelName(faces, int(DockTileTravel(r, t)));
    DockText(type, area.x + 4, area.y + 2, area.w / 2, kText);
    if (box.solids) DockText("Solids allowed", area.x + area.w - TextWidth("Solids allowed") - 4, area.y + 2, TextWidth("Solids allowed") + 4, kAmber);
    if (DockDefaultBox(r, t)) DockText("Default box, not written yet", area.x + 4, area.y + area.h - 14, area.w - 8, kDim);  // the provider's isDefault
}

// What the Help card says about the last clicked setting, tool or bubble.
const char* HudInfo(const std::string& name) {
    static const std::map<std::string, const char*> info{
        { "Height", "How high the point is, or how tall the box over a piece of road is." }, { "X", "Where the point sits, east to west." }, { "Y", "Where the point sits, north to south." }, { "Z", "Height of the place where cars finish." },
        { "Above", "How far the point is above the ground." }, { "Corner", "Sharp or round bend." }, { "Radius", "How wide the rounded bend is." }, { "Cut", "Disconnects the road at this point." },
        { "Raise", "Moves the point up." }, { "Lower", "Moves the point down." }, { "Delete", "Removes the selected thing. A route asks first." }, { "Remove", "Removes the selected place." },
        { "Length", "How long the selected road is." }, { "Left edge", "Strip on the left that cars keep out of." }, { "Right edge", "Strip on the right that cars keep out of." },
        { "Join", "Whether pieces bend smoothly into each other or meet sharply." }, { "Speed", "How fast cars try to go. They still slow for corners and traffic. A road piece can set its own." },
        { "Travel", "On wheels (Drive), in the air (Hover), or either (Both)." }, { "Width", "How wide the road is. It sets the space cars have to drive in." },
        { "Ways", "One direction only, or traffic both ways." }, { "Path", "Loop joins the end to the start. Open has two ends." }, { "Traffic", "How busy this route is, or traffic on and off for the city." },
        { "Lanes", "How many lanes across the road (1 to 16)." }, { "Lane", "Which lane the next change applies to." }, { "Runs", "Which way the selected lane drives." }, { "Divider", "The band between lanes. Cars never touch it." },
        { "Side", "Where the divider sits across the road." }, { "Swing", "How far the divider moves from one end of the piece to the other." },
        { "More", "Name, road tools, shape, permanent save and delete." }, { "Name", "The route's name in the list and the files." }, { "Line end", "What a car does at the end of an open route." },
        { "Size", "Scales the whole route, 10% a step." }, { "Colour", "The route's colour on the map." }, { "Shape", "Copy, mirror or reverse a route, or draw a shape as a place." },
        { "Original", "Edit the game's route as your copy, or go back to it." }, { "Keep", "Permanent Save: shared across playthroughs." }, { "Road tools", "Snap every point to the road, or smooth and resample." },
        { "Pace", "Sets the route speed: stroll, city or express." }, { "Hazards", "Spots on the route that cars have to avoid." }, { "Level", "Which traffic level the numbers belong to." },
        { "This route", "Use this level on this route." }, { "Saved", "Use the route's original counts and hours." }, { "Min per km", "Fewest cars per kilometre." }, { "Max per km", "Most cars per kilometre." },
        { "Spacing", "How spread out the cars are." }, { "Vehicles", "Which vehicles use this route." }, { "Health", "Problems found on this route, or models Health left out." },
        { "Density", "How much traffic the city has, in percent." }, { "Limit", "The most vehicles at once." }, { "Originals", "Use the game's own routes too, or only yours." },
        { "Solids", "Block: cars stay out of solids. Allow: solids in the box are ignored." }, { "Yaw", "Turns the box left or right." }, { "Pitch", "Tilts the box up or down." }, { "Roll", "Tilts the box sideways." },
        { "Field", "The space traffic may use over this piece. Green sides are driven on, amber kept away from." },
        { "Heading", "The direction a car faces where it finishes." }, { "Park", "Yes: it parks there. No: it stops and waits." },
        { "Layout", "Single, row, bays or a ring of landing spaces." }, { "Spaces", "How many landing spaces." }, { "Turn", "Which way it faces." }, { "Move 5 m", "Moves the place 5 metres." },
        { "Purpose", "Who lands: taxi, depot or stop." }, { "Parked for", "How long they stay." }, { "When full", "What a car does when every space is taken." }, { "Who parks", "Which route may park here." },
        { "Kind", "Keep out, or a slow zone." }, { "Speed inside", "The speed limit in a slow zone." }, { "Stay above", "Flying traffic stays above this height." },
        { "Type", "Both ways, A to B, B to A, or a crossing." }, { "Turning", "How many cars take the junction." }, { "From lane", "The lane the junction leaves from." }, { "To lane", "The lane it joins." },
        { "New point Z", "Height of new path points." }, { "Path width", "How wide the parking path is." }, { "Clearance", "Room the path keeps above." },
        { "Route", "The route this path starts from or joins." }, { "Points", "Draw, then click the map in travel order." }, { "Last point", "Removes the last drawn point." },
        { "Across", "The Hazard's width." }, { "Along", "The Hazard's length." }, { "Base", "Where the Hazard's floor sits." }, { "Test", "Flies the route once." },
        { "Suggestions", "What blocked the test car. Keep adds it to the route." }, { "Filter", "Which problems to step through." }, { "Problem", "Steps through the problems; Show rings it on the map." },
        { "Fix", "Applies the editor's fix. Undo brings it back." }, { "Fix all", "Applies the safe fixes one at a time." },
        { "Select", "Pick a point or a piece of road on the map." }, { "Add", "Click the map to add points." }, { "Move", "Drag a point to move it." }, { "Route tool", "Move, turn or raise the whole route." },
        { "Undo", "Take back the last change." }, { "Redo", "Put it back." },
        { "Routes", "Your routes. Pick one to edit, or draw a new one." }, { "Places", "Landings, zones, junctions, shapes and hazards." }, { "City traffic", "Settings for the whole city." },
    };
    const auto it = info.find(name); return it == info.end() ? "Click any setting, tool or bubble to see what it is for." : it->second;
}

// One tile of the bar. Opens the picked-setting block when it has a number (field or down / up) or choices; else it is its action.
struct HudChoice { int id; std::string text; bool on; bool enabled = true; };
struct HudItem {
    std::string label, value; int id = 0; int field = -1; int down = 0, up = 0; std::vector<HudChoice> choices;
    double number = 0, most = 0; std::string unit; unsigned color = 0, swatch = 0; bool enabled = true, on = false;
};

void DockLayout(const trafficdata::Route* shown, const routemap::Camera& c) {
    (void)c;
    std::vector<Button> tools; for (const auto& b : g_ui.buttons) if (b.style == 1 && (b.id == kSelect || b.id == kDrop || b.id == kDrag || b.id == kRouteTool || b.id == kUndo || b.id == kRedo)) tools.push_back(b);
    g_ui.buttons.clear(); g_ui.boxes.clear(); g_ui.polygons.clear(); g_panelText.clear(); g_contextRects.clear(); g_contextPanel = false; g_ed.menu = 0; g_dock.visibleFields.clear(); g_dock.faces.clear();
    g_dock.shownValues.assign(FFieldCount, std::string());
    for (auto& a : g_f7AreaRect) a = {};
    const int level = g_dock.level; const auto* r = shown;
    const int n = r ? int(r->points.size()) : 0, tiles = r ? DockTiles(*r) : 0;
    if (level != g_dock.shownLevel) { g_dock.shownLevel = level; g_dock.sub = 0; g_dock.openKey.clear(); g_dock.cardFirst = 0; g_dock.probRow = 0; g_dock.band = r ? std::clamp(r->schedule.trafficLevel, 0, int(routeschedule::LevelCount) - 1) : 0; }
    const std::string routeName = r ? (r->label.empty() ? f7layers::PlainName(r->name) : r->label) : std::string();
    if (g_dock.askDelete != DockRouteKey()) g_dock.askDelete.clear();

    const double W = g_ui.width, H = g_ui.height, s = std::clamp(H / 1080.0, .65, 2.0);
    const double uL = 1.35 * s, uV = 2.0 * s, uC = 1.5 * s;  // labels about 12 px, values about 19 px at 1080
    const auto& types = VehicleTypesHere();
    const bool placeMenu = f7dock::PlaceLevel(level) || level == f7dock::Nodes;
    char v[96];
    auto fmt = [&](const char* f, double value) { std::snprintf(v, sizeof v, f, value); return std::string(v); };
    auto frame = [&](double x, double y, double w, double h, double alpha, unsigned edge) {
        g_ui.boxes.push_back({ x, y, w, h, kHudFill, alpha, edge, .75 }); g_contextRects.push_back({ x, y, w, h }); };
    auto chipW = [&](const std::string& t) { return TextWidth(t, uC) + 22 * s; };
    auto chip = [&](int id, double x, double y, const std::string& t, unsigned color, bool active = false, bool enabled = true, double h = 0) {
        DockButton(id, x, y, chipW(t), h > 0 ? h : 24 * s, t, active, enabled, 23, 0, {}, color); return chipW(t); };

    // ---- the bar's items for this screen ----
    std::vector<HudItem> items;
    auto add = [&](HudItem it) -> HudItem& { items.push_back(std::move(it)); return items.back(); };
    auto act = [&](const std::string& label, const std::string& value, int id, unsigned color = 0, bool enabled = true) { HudItem it; it.label = label; it.value = value; it.id = id; it.color = color; it.enabled = enabled; add(std::move(it)); };
    auto info = [&](const std::string& label, const std::string& value, unsigned color = 0) { HudItem it; it.label = label; it.value = value; it.color = color; add(std::move(it)); };
    auto num = [&](const std::string& label, int field, const std::string& value, double number, double most, const std::string& unit, bool enabled = true) {
        HudItem it; it.label = label; it.value = value; it.field = field; it.number = number; it.most = most; it.unit = unit; it.enabled = enabled; add(std::move(it)); };
    auto step = [&](const std::string& label, int down, const std::string& value, int up, bool enabled = true) { HudItem it; it.label = label; it.value = value; it.down = down; it.up = up; it.enabled = enabled; add(std::move(it)); };
    auto pick = [&](const std::string& label, std::vector<HudChoice> choices, const std::string& value = {}) {
        HudItem it; it.label = label; it.value = value;
        if (it.value.empty()) for (const auto& ch : choices) if (ch.on) { it.value = ch.text; break; }
        if (it.value.empty()) it.value = choices.size() == 1 ? choices.front().text : std::string("-");
        it.choices = std::move(choices); add(std::move(it)); };
    auto back = [&] { act("Back", "<", kHudBack); };
    std::string note; unsigned noteColor = kTeal;
    const bool area1 = AreaOn(), zone1 = ZoneOn(), link1 = LinkOn();
    const routefiles::Spot* bay = area1 ? &g_ed.file.landings[std::size_t(g_ed.spot)] : nullptr;
    const routefiles::Zone* zone = zone1 ? &g_ed.file.zones[std::size_t(g_ed.zone)] : nullptr;
    const routefiles::Link* link = link1 ? &g_ed.file.links[std::size_t(g_ed.link)] : nullptr;
    const auto wires = bay ? placeaccess::Merge(bay->access, bay->wires) : std::vector<placeaccess::Wire>{};
    const auto moveChoices = [] { return std::vector<HudChoice>{ { kMoveLeft, "Left", false }, { kMoveRight, "Right", false }, { kMoveBack, "Back", false }, { kMoveForward, "Forward", false } }; };
    const std::vector<Problem> problems = r && (level == f7dock::Problems || level == f7dock::Route) ? DockProblems(r) : std::vector<Problem>{};
    struct PRow { int problem = -1, tile = -1, sev = 2; std::string text; };
    std::vector<PRow> prow; int sevCount[4]{};

    if (level == f7dock::Routes) {
        const int list = ListTotal(), per = 8; g_dock.cardFirst = std::clamp(g_dock.cardFirst, 0, std::max(0, list - 1));
        if (g_dock.cardFirst > 0) act("Routes", "< Back", kDockCardPrev);
        for (int i = g_dock.cardFirst, k = 0; i < list && k < per; ++i, ++k) {
            const bool mine = i < int(g_ed.file.routes.size());
            std::string name, sum; unsigned swatch = 0; bool active = false;
            if (mine) { const auto& q = g_ed.file.routes[std::size_t(i)]; name = q.label.empty() ? f7layers::PlainName(q.id) : q.label; active = g_ed.route == i;
                if (q.removed) sum = "Removed original"; else if (g_ed.unplaced.count(q.id)) sum = "City not here"; else { const auto t = ToTd(q, EditorKey()); std::snprintf(v, sizeof v, "%.0f m/s %s veh %d lane%s", t.speed, RouteVehicles(t).c_str(), DockLanes(t), DockLanes(t) == 1 ? "" : "s"); sum = v; }
                swatch = q.color; }
            else { const auto& o = g_ed.others[std::size_t(i - int(g_ed.file.routes.size()))]; name = o.route.label.empty() ? f7layers::PlainName(o.name) : o.route.label; active = g_ed.other == i - int(g_ed.file.routes.size()); sum = "Original"; }
            if (const auto note = name.find(" ("); note != std::string::npos && note > 0) name.erase(note);  // the note stays in the name itself
            HudItem it; it.label = f7layers::Fit(sum, 430 * s, strokefont::kAdvance * uL); it.value = f7layers::Fit(name, 430 * s, strokefont::kAdvance * uV); it.id = kRowBase + i; it.on = active; it.swatch = swatch; add(std::move(it));
        }
        if (g_dock.cardFirst + per < list) act(fmt("%.0f routes", double(list)), "More >", kDockCardNext);
        act("New", "+ Road", kDockNewGround, 0, !g_ed.draft);
        act("New", "+ Air loop", kDockNewAir, 0, !g_ed.draft);
        act("Traffic", "Prepare  X", kStartSwap, kEmerald, !g_ed.draft);
    }
    else if (level == f7dock::City) {
        const auto& city = g_ed.file.city;
        pick("Traffic", { { kDockCityOn, "On", city.on }, { kDockCityOff, "Off", !city.on } });
        num("Density", FDensity, std::to_string(city.density) + "%", city.density, 200, "%");
        num("Limit", FLimit, std::to_string(city.limit) + " cars", city.limit, fvolimits::kVehicles, "cars");
        pick("Originals", { { kDockOrigOn, "Use", city.originals }, { kDockOrigOff, "Leave out", !city.originals } });
    }
    else if (level == f7dock::Nodes) {
        const int picks = NodePickCount(); const auto wire = NodeWireText();
        info("Picked", std::to_string(picks) + (picks == 1 ? " node" : " nodes"));
        act("Picks", "Make route", kDockNodeMake, 0, picks >= 2 && !g_ed.draft);
        act("Picks", "Clear", kDockNodeClear, 0, picks > 0);
        info("Wire", wire.empty() ? std::string("None") : wire);
        act("Wire", "Remove", kDockNodeRemove, kAmber, !wire.empty());
    }
    else if (level == f7dock::Places) {
        const bool draft = g_ed.draft.has_value(), routeOk = r && !r->ring;
        auto on = [&](Mode m) { return g_ed.mode == m ? kTeal : 0u; };
        act("Add", "Landing", kLanding, on(Mode::Landing));
        act("Add", "Zone", kZoneTool, on(Mode::Zone));
        act("Add", "Junction", kConnect, on(Mode::Connect), r != nullptr);
        act("Add", "Hazard", kHazardTool, on(Mode::Hazard), r != nullptr);
        auto shape = [&](int k) { return g_ed.mode == Mode::Shape && int(g_ed.shape) == k; };
        pick("Shape", { { kShapeBase + 0, "Circle", shape(0), !draft }, { kShapeBase + 1, "Ellipse", shape(1), !draft }, { kShapeBase + 2, "Rectangle", shape(2), !draft },
            { kShapeBase + 3, "Helix", shape(3), !draft }, { kShapeBase + 4, "Ring", shape(4), !draft }, { kShapeBase + 5, "Parallel", false, routeOk && !draft } }, "Draw");
        act("Landings " + std::to_string(g_ed.file.landings.size()), "Next", kDockPlaceNext + 0, 0, !g_ed.file.landings.empty());
        act("Zones " + std::to_string(g_ed.file.zones.size()), "Next", kDockPlaceNext + 1, 0, !g_ed.file.zones.empty());
        act("Junctions " + std::to_string(g_ed.file.links.size()), "Next", kDockPlaceNext + 2, 0, !g_ed.file.links.empty());
    }
    else if (level == f7dock::Landing && bay) {
        const auto& a = *bay; const bool single = a.layout == "single";
        back();
        pick("Layout", { { kLayoutSingle, "Single", single }, { kLayoutRow, "Row", a.layout == "row" }, { kLayoutBays, "Bays", a.layout == "bays" }, { kLayoutRing, "Ring", a.layout == "ring" } });
        step("Spaces", kSpacesDown, std::to_string(single ? 1 : a.spaces), kSpacesUp, !single);
        step("Turn", kAreaTurnDown, fmt("%.0f deg", a.turn), kAreaTurnUp, !single);
        step("Height", kZDown, fmt("%.0f m", a.at.z), kZUp);
        pick("Move 5 m", moveChoices(), "Move");
        pick("Purpose", { { kPurposeTaxi, "Taxi", a.purpose == "taxi" }, { kPurposeDepot, "Depot", a.purpose == "depot" }, { kPurposeStop, "Stop", a.purpose == "stop" } });
        pick("Parked for", { { kStayShort, "2 min", a.stay == 120 }, { kStayLong, "10 min", a.stay == 600 }, { kStayNeeded, "Until", a.stay != 120 && a.stay != 600 } });
        pick("When full", { { kFullQueue, "Queue", a.full == "queue" }, { kFullCircle, "Circle", a.full == "circle" }, { kFullOn, "Go on", a.full == "on" } });
        act("Who parks", a.routes.empty() ? std::string("All routes") : RouteLabel(a.routes.front()), kWhoParks);
        act("Paths " + std::to_string(a.access.entrance.size()) + " in " + std::to_string(a.access.departure.size()) + " out", "Access", DockLevelId(f7dock::Access));
        int in = 0; for (const auto& wv : wires) in += wv.socket == 0;
        act(wires.empty() ? std::string("Not connected") : std::to_string(in) + " in " + std::to_string(int(wires.size()) - in) + " out", "Wires", DockLevelId(f7dock::Wires));
    }
    else if (level == f7dock::Access && bay) {
        const auto& ac = bay->access; const bool edit = ac.unsupported.empty(), entry = g_dock.accessSide == 0;
        auto laneText = [](int lane) { return lane < 0 ? std::string("Any") : std::to_string(lane + 1); };
        const auto& route = entry ? ac.entryRoute : ac.exitRoute; const auto& path = entry ? ac.entrance : ac.departure;
        const bool drawing = g_ed.mode == (entry ? Mode::AccessEntry : Mode::AccessExit);
        back();
        pick("Side", { { kHudSide, "Entrance", entry }, { kHudSide + 1, "Departure", !entry } });
        act("Route", route.empty() ? std::string("Unbound") : RouteTitle(route), entry ? kAccessEntryRoute : kAccessExitRoute, 0, edit);
        act("Lane", laneText(entry ? ac.entryLane : ac.exitLane), entry ? kAccessEntryLane : kAccessExitLane, 0, edit);
        act("Points " + std::to_string(path.size()), drawing ? "Stop" : "Draw", drawing ? kAccessDone : entry ? kAccessEntry : kAccessExit, drawing ? kTeal : 0u, edit);
        act(path.empty() ? std::string("Last point") : fmt("Last point %.0f m", path.back().z), "Remove", entry ? kAccessUndoEntry : kAccessUndoExit, 0, edit && !path.empty());
        step("New point Z", kAccessHeightDown, routefiles::Num(g_ed.accessHeight) + " m", kAccessHeightUp, edit);
        step("Path width", kAccessWidthDown, routefiles::Num(ac.width) + " m", kAccessWidthUp, edit);
        step("Clearance", kAccessClearanceDown, routefiles::Num(ac.height) + " m", kAccessClearanceUp, edit);
        if (!edit) { note = "Made by a newer version: kept unchanged, not editable here"; noteColor = kAmber; }
        else if (drawing) note = "Click the map to place - Esc cancels";
    }
    else if (level == f7dock::Wires && bay) {
        back();
        for (int i = 0; i < std::min<int>(64, int(wires.size())); ++i) { const auto& one = wires[std::size_t(i)];
            HudItem it; it.label = std::string(one.socket ? "Out " : "In ") + std::to_string(i + 1) + (one.lane >= 0 ? " lane " + std::to_string(one.lane + 1) : "");  // unique: the open tile is found by its label
            it.value = f7layers::Fit(RouteLabel(one.route), 220 * s, strokefont::kAdvance * uV);
            it.choices = { { kDockWire + i * 4 + 0, "Next route", false }, { kDockWire + i * 4 + 1, "Rebuild", false }, { kDockWire + i * 4 + 2, "Remove", false } }; add(std::move(it)); }
        act("Add", "In wire", kDockWireAddIn); act("Add", "Out wire", kDockWireAddOut);
        if (wires.empty()) { note = "Not connected: add a wire to join a route"; noteColor = kAmber; }
    }
    else if (level == f7dock::Zone && zone) {
        const auto& z = *zone;
        back();
        pick("Kind", { { kZoneKeep, "Keep out", !z.slow }, { kZoneSlow, "Slow", z.slow } });
        step("Radius", kZoneSizeDown, fmt("%.0f m", z.radius), kZoneSizeUp);
        if (z.slow) { step("Speed inside", kZoneSpeedDown, fmt("%.0f m/s", z.speed), kZoneSpeedUp); step("Height", kZDown, fmt("%.0f m", z.at.z), kZUp); }
        else step("Stay above", kZoneTopDown, fmt("%.0f m", z.top), kZoneTopUp);
        pick("Move 5 m", moveChoices(), "Move");
    }
    else if (level == f7dock::Junction && link) {
        const auto& k = *link;
        auto laneName = [](int lane) { return lane < 0 ? std::string("Any") : std::string((lane & 1) ? "Reverse " : "Forward ") + std::to_string(lane / 2 + 1); };
        back();
        pick("Type", { { kJunctionBoth, "Both", k.type.empty() }, { kJunctionExit, "A > B", k.type == "exit" }, { kJunctionMerge, "B > A", k.type == "merge" }, { kJunctionCross, "Cross", k.type == "crossing" } });
        if (const auto best = SuggestedType(k); best != k.type) act("Suggested " + (best.empty() ? std::string("Both") : best == "exit" ? std::string("A > B") : best == "merge" ? std::string("B > A") : std::string("Cross")), "Use", kJunctionSuggest, kTeal);
        step("Turning", kShareDown, std::to_string(int(std::lround(k.share * 100))) + "%", kShareUp);
        step("From lane", kLinkLaneFromDown, laneName(k.fromLane), kLinkLaneFromUp); step("To lane", kLinkLaneToDown, laneName(k.toLane), kLinkLaneToUp);
        pick("Corner", { { kSharp, "Sharp", k.radius <= 0 }, { kRounded, "Round", k.radius > 0 } });
        if (k.radius > 0) step("Radius", kRoundDown, fmt("%.0f m", k.radius), kRoundUp);
    }
    else if (f7dock::PlaceSelected(level)) { note = "Nothing selected: Places lists them"; back(); }
    else if (!r) {}
    else if (level == f7dock::Types) {
        back();
        const int count = int(types.size()), per = 8; g_dock.cardFirst = std::clamp(g_dock.cardFirst, 0, std::max(0, count - 1));
        if (g_dock.cardFirst > 0) act("Vehicles", "< Back", kDockCardPrev);
        for (int i = g_dock.cardFirst; i < count && i < g_dock.cardFirst + per && i < 1000; ++i) {
            const auto& type = types[std::size_t(i)]; const bool out = TypeIn(r->exclude, type); const auto above = TypeAbove(*r, type); bool rejected = false; const auto health = DockHealth(type, &rejected);
            act(f7layers::Fit(type.name, 200 * s, strokefont::kAdvance * uL), !above.empty() ? f7layers::Fit(above, 200 * s, strokefont::kAdvance * uV) : out ? "Off" : rejected ? "Health out" : "On", kDockType + i, out || !above.empty() || rejected ? kAmber : 0u);
            if (rejected && note.empty()) { note = type.name + " - " + health; noteColor = kAmber; }
        }
        if (g_dock.cardFirst + per < count) act(fmt("%.0f vehicles", double(count)), "More >", kDockCardNext);
        act("All", "Allow all", kDockAllowAll, 0, !r->exclude.empty());
        int healthOut = 0; for (const auto& t : types) { bool o = false; DockHealth(t, &o); healthOut += o; }
        if (healthOut) act("Health " + std::to_string(healthOut) + " left out", "Allow", kDockHealthAllow, kAmber);
        if (types.empty()) { note = "No vehicle types found yet: they are read once the game has loaded its vehicles"; noteColor = kAmber; }
    }
    else if (level == f7dock::TrafficLevels) {
        const auto& sc = r->schedule; const double metres = trafficdata::TrafficLength(*r);
        const int b = std::clamp(g_dock.band, 0, int(routeschedule::LevelCount) - 1); const auto band = sc.trafficBands[b];
        const int lanes = DockLanes(*r); const double len = std::max(100.0, trafficdata::TrafficLength(*r)); const int spacing = trafficlook::DetectSpacing(sc, r->speed, lanes, len);
        back();
        std::vector<HudChoice> levels; for (int i = routeschedule::Quiet; i < routeschedule::LevelCount; ++i) levels.push_back({ kHudBand + i, routeschedule::LevelName(i), i == b });
        pick("Level", std::move(levels));
        act("This route", sc.trafficLevel == b ? "Selected" : "Use", kTrafficLevelPick + b + 1, sc.trafficLevel == b ? kTeal : 0u);
        act("Saved", routeschedule::HasLevel(sc) ? "Use" : "Selected", kTrafficLevelPick, routeschedule::HasLevel(sc) ? 0u : kTeal);
        num("Min per km", FTrafficBand + 2 * b, std::to_string(band.low), band.low, 0, "");
        num("Max per km", FTrafficBand + 2 * b + 1, std::to_string(band.high), band.high, 0, "");
        info("Cars", std::to_string(routeschedule::ScaleRate(band.low, metres)) + "-" + std::to_string(routeschedule::ScaleRate(band.high, metres)));
        info("Hours", sc.allDay ? "All day" : "Scheduled");
        pick("Spacing", { { kDockLookSpacing + 0, "Sparse", spacing == 0 }, { kDockLookSpacing + 1, "Calm", spacing == 1 }, { kDockLookSpacing + 2, "Lively", spacing == 2 }, { kDockLookSpacing + 3, "Busy", spacing == 3 } });
        int out = 0; for (const auto& t : types) if (TypeIn(r->exclude, t)) ++out;
        act("Vehicles", out ? std::to_string(out) + " out" : std::string("All"), kDockLevelBase + f7dock::Types);
        note = trafficlook::FormatLookLine(trafficlook::EvaluateRoadLook(sc, r->speed, lanes, len));
    }
    else if (level == f7dock::Problems) {
        back();
        pick("View", { { kDockProbView, "Grouped", g_dock.probView == 0 }, { kDockProbView + 1, "Items", g_dock.probView == 1 } });
        if (g_dock.probView == 0) {
            for (std::size_t k = 0; k < problems.size(); ++k) { PRow p; p.problem = int(k); p.sev = DockSeverity(problems[k]); p.text = problems[k].text; prow.push_back(p); }
            if (!r->ring) { const auto& tline = EditorLine(*r); for (int t = 0; t < tiles; ++t) { if (DockOldShape(*r, t)) continue; const auto why = DockWarning(*r, tline, t); if (why.empty()) continue; PRow p; p.tile = t; p.sev = 2; p.text = "Road piece " + std::to_string(t + 1) + ": " + why; prow.push_back(p); } }
            for (const auto& p : prow) ++sevCount[p.sev];
            std::erase_if(prow, [&](const PRow& p) { return g_dock.probFilter != 0 && p.sev != g_dock.probFilter; });
            const int all = sevCount[1] + sevCount[2] + sevCount[3]; const char* names[4]{ "All", "Must fix", "Warnings", "Notes" };
            std::vector<HudChoice> filters; for (int f = 0; f < 4; ++f) filters.push_back({ kDockProbFilter + f, std::string(names[f]) + " " + std::to_string(f ? sevCount[f] : all), g_dock.probFilter == f });
            pick("Filter", std::move(filters));
            g_dock.probRow = prow.empty() ? 0 : std::clamp(g_dock.probRow, 0, int(prow.size()) - 1);
            step("Problem", kHudProbPrev, prow.empty() ? std::string("None") : std::to_string(g_dock.probRow + 1) + " / " + std::to_string(prow.size()), kHudProbNext, !prow.empty());
            if (!prow.empty()) {
                const auto& p = prow[std::size_t(g_dock.probRow)]; const Problem* pb = p.problem >= 0 ? &problems[std::size_t(p.problem)] : nullptr;
                if (pb) act("Show", "On map", kDockProbShow + p.problem, g_dock.probShown == p.problem ? kTeal : 0u, pb->a >= 0);
                else act("Show", "Open piece", kDockProbTile + p.tile);
                if (pb && pb->kind && !pb->fix.empty()) act("Fix", pb->fix, kDockProbFix + p.problem, kTeal);
                note = p.text; noteColor = p.sev == 1 ? kClearanceRed : p.sev == 2 ? kAmber : kDim;
            }
            else note = sevCount[1] + sevCount[2] + sevCount[3] ? "None of this kind" : "No problems found. Buildings are checked by Test";
            int safe = 0; for (const auto& p : problems) if (DockSafeFix(p)) ++safe;
            act("Fix all", "Safe " + std::to_string(safe), kDockFixSafe, kEmerald, safe > 0);
            act("Last fix", "Undo", kUndo, 0, g_ed.draft.has_value());
        }
    }
    else if (level == f7dock::Arrive) {
        const auto p = r->end.hasPlace ? r->end.place : DockArriveDefault(*r);
        back();
        num("X", FAX, fmt("%.1f m", p.x), p.x, 0, "m"); num("Y", FAY, fmt("%.1f m", p.y), p.y, 0, "m"); num("Z", FAZ, fmt("%.1f m", p.z), p.z, 0, "m");
        num("Heading", FAH, fmt("%.0f deg", p.heading), p.heading, 360, "deg");
        pick("Park", { { kDockPark + 1, "Yes", p.park == 1 }, { kDockPark, "No", p.park == 0 } });
        if (!r->end.placeUnsupported.empty()) { note = "Stored place unreadable: kept until set"; noteColor = kAmber; }
    }
    else if (level == f7dock::Hazards) {
        const auto boxes = HazardsNow(); const auto sugg = HazardSuggestions(); const bool one = g_ed.hazard >= 0 && g_ed.hazard < int(boxes.boxes.size());
        const routehazard::Box hb = one ? boxes.boxes[std::size_t(g_ed.hazard)] : routehazard::Box{};
        back();
        info("Placed", std::to_string(boxes.boxes.size()) + (one ? ", #" + std::to_string(g_ed.hazard + 1) : std::string()));
        act("New", g_ed.hazardLine.active ? "Click again" : "Place", kHazardPlace, g_ed.mode == Mode::Hazard ? kTeal : 0u);
        act("New", "Copy object", kHazardInherit, g_ed.hazardCopy ? kTeal : 0u);
        num("Across", FHzAcross, one ? fmt("%.2f m", 2 * hb.hx) : std::string("-"), 2 * hb.hx, 0, "m", one);
        num("Along", FHzAlong, one ? fmt("%.2f m", 2 * hb.hy) : std::string("-"), 2 * hb.hy, 0, "m", one);
        num("Height", FHzHeight, one ? fmt("%.1f m", 2 * hb.hz) : std::string("-"), 2 * hb.hz, 0, "m", one);
        num("Base", FHzBase, one ? fmt("%.1f m", hb.z - hb.hz) : std::string("-"), hb.z - hb.hz, 0, "m", one);
        num("Turn", FHzTurn, one ? fmt("%.0f deg", hb.yaw) : std::string("-"), hb.yaw, 360, "deg", one);
        act("Delete", "Hazard", kHazardDelete, kAmber, one);
        act("Test", "Route", kTest, 0, !r->ring);
        pick("Suggestions", { { kHazardNextSuggest, "Next", false, !sugg.empty() }, { kHazardKeep, "Keep", false, g_ed.suggest >= 0 }, { kHazardDismiss, "Dismiss", false, g_ed.suggest >= 0 }, { kHazardKeepAll, "Keep all", false, !sugg.empty() } }, std::to_string(sugg.size()));
        act("Hazards", "Done", kHazardDone);
        note = g_ed.mode == Mode::Hazard ? "Click the map to place - Esc cancels" : "Q select - R move - PgUp / PgDn height - Del delete";
    }
    else if (level == f7dock::Extras) {
        const bool draft = g_ed.draft.has_value();
        const bool edited = g_ed.route >= 0 && g_ed.route < int(g_ed.file.routes.size()) && IsOriginal(g_ed.file.routes[std::size_t(g_ed.route)]);
        const int lanes = DockLanes(*r); const bool sky = r->travel == routepolicy::Travel::Hover; const int pace = trafficlook::DetectPace(r->speed, sky);
        back();
        act("Name", f7layers::Fit(routeName, 200 * s, strokefont::kAdvance * uV), kRename);
        pick("Ways", { { kDockOneWay, "One way", lanes == 1 }, { kDockTwoWay, "Two way", lanes == 2 } }, lanes > 2 ? std::to_string(lanes) + " lanes" : std::string());
        if (!r->ring) pick("Path", { { kLoopOn, "Loop", r->closed }, { kLoopOff, "Open", !r->closed } }); else info("Path", "Loop");
        if (!r->closed) pick("Line end", { { kDockEnd + 0, routeend::Name(0), r->end.end == 0 }, { kDockEnd + 1, routeend::Name(1), r->end.end == 1 }, { kDockEnd + 2, routeend::Name(2), r->end.end == 2 } });
        if (!r->closed && r->end.end == routeend::Arrive) act("Arrive at", "Place", kDockLevelBase + f7dock::Arrive);
        step("Size", kSizeDown, "10% step", kSizeUp, !r->ring);
        { HudItem it; it.label = "Colour"; it.value = "Next"; it.id = kColor; it.swatch = RouteColor(*r, ShownIndex()); add(std::move(it)); }
        pick("Shape", { { kCopy, "Copy", false, !draft }, { kMirror, "Mirror", false, !r->ring }, { kReverse, "Reverse", false, !r->ring && n >= 2 } }, "Copy");
        act("Join", "Merge", kJoin, 0, !r->ring);
        pick("Original", { { kEditOriginal, "Edit", false, !draft && g_ed.route < 0 && g_ed.other >= 0 }, { kRestore, "Restore", false, !draft && edited } }, g_ed.other >= 0 ? "Game's" : edited ? "Yours, edited" : "Yours");
        pick("Road tools", { { kDockSnapRoad, "Snap all", false, !r->ring && n >= 2 }, { kDockSmoothRoute, "Smooth", false, !r->ring && n >= 3 } }, "Snap");
        pick("Pace", { { kDockLookPace + 0, "Stroll", pace == 0 }, { kDockLookPace + 1, "City", pace == 1 }, { kDockLookPace + 2, "Express", pace == 2 } });
        act("Keep", "Permanent", kPermanentSave, 0, !r->ring);
        act("Delete", "Route", kHudAskDelete, kAmber);
        act("Hazards", std::to_string(r->hazards.boxes.size()), kHazardTool, 0, !r->ring);
    }
    else if (level == f7dock::Route) {
        const int lanes = DockLanes(*r); g_roadLane = std::clamp(g_roadLane, 0, lanes - 1);
        const double laneW = (DockRoadWidth(*r) - r->road.median * (lanes - 1)) / lanes;
        if (g_dock.sub == 1) {  // Lanes
            back();
            num("Lanes", FLanes, std::to_string(lanes), lanes, 16, "");
            pick("Ways", { { kDockOneWay, "One way", lanes == 1 }, { kDockTwoWay, "Two way", lanes == 2 } }, lanes > 2 ? std::to_string(lanes) + " lanes" : std::string());
            if (!r->ring) {
                num("Lane", FLane, std::to_string(g_roadLane + 1), g_roadLane + 1, lanes, "");
                const int dir = roadplan::Direction(r->road, g_roadLane, lanes);
                pick("Runs", { { kDockAlong, "Along", dir > 0 }, { kDockAgainst, "Against", dir <= 0 } });
                if (lanes > 1) num("Divider", FMedian, fmt("%.1f m", r->road.median), r->road.median, 50, "m");
                num("Left edge", FEdgeLeft, fmt("%.1f m", r->road.edgeLeft), r->road.edgeLeft, 50, "m");
                num("Right edge", FEdgeRight, fmt("%.1f m", r->road.edgeRight), r->road.edgeRight, 50, "m");
            }
        }
        else {
            num("Speed", FSpeed, fmt("%.0f m/s", r->speed), r->speed, 200, "m/s");
            pick("Travel", { { kDockTravel + 0, "Both", r->travel == routepolicy::Travel::Both }, { kDockTravel + 1, "Drive", r->travel == routepolicy::Travel::Drive }, { kDockTravel + 2, "Hover", r->travel == routepolicy::Travel::Hover } });
            num("Width", FRoadWidth, fmt("%.1f m", DockRoadWidth(*r)), DockRoadWidth(*r), 0, "m", !r->ring);
            act("Traffic", routeschedule::LevelName(r->schedule.trafficLevel), DockLevelId(f7dock::TrafficLevels));
            act("Lanes", std::to_string(lanes), kHudSub + 1);
            act("More", "...", DockLevelId(f7dock::Extras));
            note = DockLedger(*r);
        }
        if (laneW < kLaneAllFit) { note = fmt("Lanes %.1f m wide: ", laneW) + (laneW < kLaneNoneFit ? "no vehicle fits, widen the road" : "only small vehicles fit"); noteColor = laneW < kLaneNoneFit ? kClearanceRed : kAmber; }
        if (r->ring && g_dock.sub != 1) { note = "A ring is always a loop"; noteColor = kDim; }
    }
    else if (level == f7dock::Tile) {
        const int t = g_dock.tiles.primary; const int lanes = DockLanes(*r); g_roadDivider = std::clamp(g_roadDivider, 0, std::max(0, lanes - 2));
        const auto tl = roadplan::DividerAt(r->road, std::size_t(g_roadDivider), std::size_t(t));
        auto mix = [&](int f, const std::string& text) { return DockMixed(f, *r) ? std::string("mixed") : text; };
        auto all = [&](auto fn) { return std::all_of(g_dock.tiles.items.begin(), g_dock.tiles.items.end(), fn); };
        double length = 0; for (int k : g_dock.tiles.items) { const auto& a = r->points[std::size_t(k)]; const auto& b = r->points[std::size_t((k + 1) % n)]; length += std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
        auto join = [&](int k) { return roadplan::DividerAt(r->road, std::size_t(g_roadDivider), std::size_t(k)).connector == 1; };
        const auto box = DockBox(*r, t);
        auto width = [&] { num("Width", FTileWidth, mix(FTileWidth, fmt("%.1f m", DockValue(FTileWidth, *r, t))), DockValue(FTileWidth, *r, t), 400, "m"); };
        if (g_dock.sub == 2) {  // Field
            back();
            info("Shape", DockOldShape(*r, t) ? roadplan::KindName(r->road.primitives[std::size_t(t)].kind) : "Box");
            width();
            num("Height", FTileHeight, mix(FTileHeight, fmt("%.1f m", DockValue(FTileHeight, *r, t))), DockValue(FTileHeight, *r, t), 200, "m");
            pick("Solids", { { kDockSolids, "Block", all([&](int k) { return DockBox(*r, k).solids == 0; }) }, { kDockSolids + 1, "Allow", all([&](int k) { return DockBox(*r, k).solids == 1; }) } });
            num("Yaw", FYaw, mix(FYaw, fmt("%.0f deg", box.yaw)), box.yaw, 180, "deg");
            num("Pitch", FPitch, mix(FPitch, fmt("%.0f deg", box.pitch)), box.pitch, 180, "deg");
            num("Roll", FRoll, mix(FRoll, fmt("%.0f deg", box.roll)), box.roll, 180, "deg");
            pick("Join", { { kDockJoin, "Bend", all(join) }, { kDockJoin + 1, "Sharp", all([&](int k) { return !join(k); }) } });
        }
        else if (g_dock.sub == 1) {  // Lanes of this piece
            back();
            if (!r->ring) { num("Left edge", FEdgeLeft, fmt("%.1f m", r->road.edgeLeft), r->road.edgeLeft, 50, "m"); num("Right edge", FEdgeRight, fmt("%.1f m", r->road.edgeRight), r->road.edgeRight, 50, "m"); }
            if (lanes > 2) num("Divider", FDivider, std::to_string(g_roadDivider + 1), g_roadDivider + 1, lanes - 1, "");
            if (lanes > 1) { num("Side", FSide, mix(FSide, fmt("%.0f %%", tl.side * 100)), tl.side * 100, 100, "%"); num("Swing", FSwing, mix(FSwing, fmt("%.0f %%", tl.swing * 100)), tl.swing * 100, 100, "%"); }
            info("Length", fmt(g_dock.tiles.Many() ? "%.0f m in all" : "%.0f m", length));
        }
        else {
            width();
            num("Speed", FTileSpeed, mix(FTileSpeed, fmt("%.0f m/s", DockValue(FTileSpeed, *r, t))), DockValue(FTileSpeed, *r, t), 150, "m/s");
            auto sec = [&](routepolicy::Travel want) { return all([&](int k) { return k < int(r->sections.size()) && r->sections[std::size_t(k)].travel == want; }); };
            pick("Travel", { { kDockTileTravel + 0, "Both", sec(routepolicy::Travel::Both) }, { kDockTileTravel + 1, "Drive", sec(routepolicy::Travel::Drive) }, { kDockTileTravel + 2, "Hover", sec(routepolicy::Travel::Hover) } });
            act("Field", f7dock::TravelName(box.faces, int(DockTileTravel(*r, t))), kHudSub + 2);
            act("Lanes", std::to_string(lanes), kHudSub + 1);
            info("Length", fmt(g_dock.tiles.Many() ? "%.0f m in all" : "%.0f m", length));
        }
        const auto& tline = EditorLine(*r);
        const auto* chk = DockCheckOf(*r, tline, t); const auto why = DockWarning(*r, tline, t);
        if (!why.empty()) { note = why; noteColor = kAmber; }
        else if (!r->road.boxesUnsupported.empty()) { note = "Made by a newer version: kept unchanged, not editable here"; noteColor = kAmber; }
        else if (chk) { note = chk->solid ? "Solids inside" : "Floor on road surface"; noteColor = kDim; }
    }
    else if (level == f7dock::Point) {
        const int i = g_dock.points.primary; const auto& p = r->points[std::size_t(i)];
        auto mix = [&](int f, const std::string& text) { return DockMixed(f, *r) ? std::string("mixed") : text; };
        auto endOf = [&](int k) { return !r->closed && (k == 0 || k + 1 == n); };
        const bool allEnds = std::all_of(g_dock.points.items.begin(), g_dock.points.items.end(), endOf);
        double ground = 0;
        const std::string above = g_dock.points.Many() ? std::string("per point") : CachedTerrain(p.x, p.y, ground) ? fmt("%.0f m", p.z - ground) : std::string("not known yet");
        if (g_dock.sub == 1) {
            back();
            num("X", FPX, mix(FPX, fmt("%.0f m", p.x)), p.x, 0, "m"); num("Y", FPY, mix(FPY, fmt("%.0f m", p.y)), p.y, 0, "m");
            info("Above", above);
            act("Raise", "Up", kZUp); act("Lower", "Down", kZDown);
            act("Cut", "Disconnect", kSplit);
            act("Delete", g_dock.points.Many() ? std::to_string(g_dock.points.Count()) + " points" : std::string("Point"), kDeletePoint, kAmber);
        }
        else {
            num("Height", FPZ, mix(FPZ, fmt("%.0f m", p.z)), p.z, 0, "m");
            if (!allEnds) {
                auto round = [&](int k) { return !endOf(k) && k < int(r->rounding.size()) && r->rounding[std::size_t(k)] > 0; };
                pick("Corner", { { kDockSharp, "Sharp", std::none_of(g_dock.points.items.begin(), g_dock.points.items.end(), round) }, { kDockRound, "Round", std::all_of(g_dock.points.items.begin(), g_dock.points.items.end(), [&](int k) { return endOf(k) || round(k); }) } });
                num("Radius", FRadius, mix(FRadius, fmt("%.0f m", DockValue(FRadius, *r, i))), DockValue(FRadius, *r, i), 200, "m");
                if (g_dock.points.Many() && std::any_of(g_dock.points.items.begin(), g_dock.points.items.end(), endOf)) note = "Route ends are left sharp";
            }
            else info("Corner", "End point");
            act("More", "...", kHudSub + 1);
        }
    }

    // a selected place: finish with it, or remove it (PlaceSelected already says one of them is selected)
    if (f7dock::PlaceSelected(level) && (bay || zone || link)) {
        act("Place", "Done", kPlaceDone);
        act(level == f7dock::Zone ? "Remove zone" : level == f7dock::Junction ? "Remove junction" : "Remove landing", "Remove", kDeletePoint, kAmber);
    }
    // a removed original has nothing to edit; its one action is to bring it back
    if ((level == f7dock::Routes || level == f7dock::Route) && g_ed.route >= 0 && g_ed.route < int(g_ed.file.routes.size()) && g_ed.file.routes[std::size_t(g_ed.route)].removed)
        act("Removed original", "Bring back", kDeleteRoute, kTeal);

    // ---- top: tool key caps ----
    {
        const double cw = 72 * s, th = 46 * s, total = cw * double(tools.size());
        g_ui.barX = std::clamp((W - total) / 2 + g_f7Offset[0].dx, 4.0, std::max(4.0, W - total - 4)); g_ui.barY = std::clamp(46 * s + g_f7Offset[0].dy, 4.0, std::max(4.0, H - th - 4));
        g_ui.barW = total; g_ui.barH = th;
        double x = g_ui.barX;
        for (const auto& b : tools) {
            Button t = b; const std::string name = b.id == kRouteTool ? "Route" : b.text;
            t.x = x; t.y = g_ui.barY; t.w = cw; t.h = th; t.style = 20; t.value = name; t.text = b.key; if (t.text.size() > 1) std::replace(t.text.begin(), t.text.end(), '+', ' '); t.key.clear(); g_ui.buttons.push_back(t); x += cw;
        }
        g_f7AreaRect[0] = { g_ui.barX, g_ui.barY, g_ui.barW, g_ui.barH };
    }

    // ---- selection line: breadcrumb, previous / next, issues, unsaved ----
    {
        struct Part { int id; std::string text; unsigned color; int style; bool enabled; };
        std::vector<Part> parts;
        auto crumb = [&](int id, const std::string& t, bool here) { parts.push_back({ here ? 0 : id, t, here ? kText : kDim, 24, true }); };
        auto sep = [&] { parts.push_back({ 0, ">", kDim, 24, true }); };
        if (level == f7dock::City) crumb(0, "City traffic", true);
        else if (level == f7dock::Nodes) crumb(0, "Nodes", true);
        else if (f7dock::PlaceLevel(level)) {
            crumb(DockLevelId(f7dock::Places), "Places", level == f7dock::Places);
            if (level == f7dock::Landing || level == f7dock::Access || level == f7dock::Wires) { sep(); crumb(DockLevelId(f7dock::Landing), "Landing " + std::to_string(g_ed.spot + 1), level == f7dock::Landing); }
            if (level == f7dock::Access) { sep(); crumb(0, "Access", true); }
            if (level == f7dock::Wires) { sep(); crumb(0, "Wires", true); }
            if (level == f7dock::Zone) { sep(); crumb(0, "Zone " + std::to_string(g_ed.zone + 1), true); }
            if (level == f7dock::Junction && link) { sep(); crumb(0, f7layers::Fit("Junction: " + RouteLabel(link->from) + " > " + RouteLabel(link->to), 360 * s, strokefont::kAdvance * uC), true); }
        }
        else {
            crumb(DockLevelId(f7dock::Routes), "Routes", level == f7dock::Routes);
            if (r && level != f7dock::Routes) {
                sep(); crumb(DockLevelId(f7dock::Route), f7layers::Fit(routeName, 220 * s, strokefont::kAdvance * uC), level == f7dock::Route && g_dock.sub == 0);
                if (level == f7dock::Tile || level == f7dock::Point) {
                    const bool point = level == f7dock::Point; const int sel = point ? g_dock.points.Count() : g_dock.tiles.Count(), cur = point ? g_dock.points.primary : g_dock.tiles.primary;
                    const bool typing = g_dock.entry.field == kDockPickerEntry + level;
                    sep(); parts.push_back({ point ? kDockNavPointPrev : kDockNavTilePrev, "<", kText, 23, true });
                    parts.push_back({ point ? kDockPickPoint : kDockPickTile, typing ? g_dock.entry.text + "_" : sel > 1 ? std::to_string(sel) + (point ? " points" : " pieces") : (point ? "Point " : "Road piece ") + std::to_string(cur + 1), kText, 24, true });
                    parts.push_back({ point ? kDockNavPointNext : kDockNavTileNext, ">", kText, 23, true });
                    if (sel > 1) parts.push_back({ kDockSelOne, "Select one", kText, 23, true });
                    else parts.push_back({ point ? kDockSelAllPoints : kDockSelAllTiles, "All", kDim, 23, true });
                }
                const char* name = level == f7dock::Types ? "Vehicles" : level == f7dock::Arrive ? "Line end" : level == f7dock::Problems ? "Health" : level == f7dock::TrafficLevels ? "Traffic" : level == f7dock::Extras ? "More" : level == f7dock::Hazards ? "Hazards"
                    : g_dock.sub == 1 ? (level == f7dock::Point ? "More" : "Lanes") : g_dock.sub == 2 ? "Field" : nullptr;
                if (name) { sep(); crumb(0, name, true); }
                if (level == f7dock::Route && g_dock.sub == 0 && !r->ring) {
                    if (n > 0) parts.push_back({ DockLevelId(f7dock::Point), "Point >", kDim, 23, true });
                    if (tiles > 0) parts.push_back({ DockLevelId(f7dock::Tile), "Road piece >", kDim, 23, true });
                }
                if (level != f7dock::Problems && !problems.empty()) parts.push_back({ DockLevelId(f7dock::Problems), std::to_string(problems.size()) + " issues", kAmber, 23, true });
                else if (level == f7dock::Route) parts.push_back({ DockLevelId(f7dock::Problems), "Health", kDim, 23, true });
            }
        }
        const bool draft = g_ed.draft.has_value(), cityDirty = level == f7dock::City && g_ed.file.cityWritten;
        if (draft) parts.push_back({ 0, "Unsaved", kAmber, 23, true });
        if (draft || placeMenu || cityDirty) {
            const bool cancelArmed = draft && GetTickCount64() - g_ed.confirmCancelAt < 3000;
            parts.push_back({ kSave, "Save", kEmerald, 23, true });
            parts.push_back({ kCancel, cancelArmed ? "Click again" : "Cancel", cancelArmed ? kClearanceRed : kText, 23, true });
        }
        const double gap = 8 * s; double total = 0;
        for (const auto& p : parts) total += (p.style == 23 ? chipW(p.text) : TextWidth(p.text, uC) + 4 * s) + gap;
        const double h = 34 * s, y = g_ui.barY + g_ui.barH + 14 * s, w = total + 20 * s - gap; double x = (W - w) / 2;
        frame(x, y, w, h, .38, kHudEdge); x += 10 * s;
        for (const auto& p : parts) {
            const double pw = p.style == 23 ? chipW(p.text) : TextWidth(p.text, uC) + 4 * s;
            if (p.style == 23 && p.id) chip(p.id, x, y + 5 * s, p.text, p.color);
            else if (p.id) DockButton(p.id, x, y + 5 * s, pw, 24 * s, p.text, false, p.enabled, 24, 0, {}, p.color);
            else DockText(p.text, x + 2 * s, y + 12.5 * s - 5, pw, p.color, uC);
            x += pw + gap;
        }
        // state words under the selection; editor messages go below them (routeedit.cpp message box, noteY)
        if (note.empty() && (level == f7dock::Tile || level == f7dock::Point) && (g_dock.points.Many() || g_dock.tiles.Many())) note = "Ctrl+click adds - double-click selects all";
        double noteY = y + h + 10 * s;
        if (!note.empty()) {
            const std::string text = f7layers::Fit(note, std::min(W - 40, 900 * s), strokefont::kAdvance * uC); const double nw = TextWidth(text, uC) + 24 * s;
            frame((W - nw) / 2, noteY, nw, 28 * s, .55, noteColor); DockText(text, (W - nw) / 2 + 12 * s, noteY + 9 * s, nw - 24 * s, noteColor, uC);
            noteY += 36 * s;
        }
        g_dock.noteY = noteY;
    }

    // ---- which tile is open ----
    auto openable = [](const HudItem& it) { return it.enabled && (it.field >= 0 || it.down || !it.choices.empty()); };
    int open = -1;
    g_dock.itemKeys.clear();
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i]; g_dock.itemKeys.push_back(it.label);
        if (it.field >= 0 && g_dock.entry.field == it.field) { open = int(i); g_dock.openKey = it.label; }
    }
    if (open < 0) for (std::size_t i = 0; i < items.size(); ++i) if (openable(items[i]) && items[i].label == g_dock.openKey) { open = int(i); break; }
    if (open < 0 && g_dock.openKey.empty() && (level == f7dock::Route || level == f7dock::Tile || level == f7dock::Point))
        for (std::size_t i = 0; i < items.size(); ++i) if (openable(items[i])) { open = int(i); break; }
    for (const auto& it : items) if (it.field >= 0) { g_dock.shownValues[std::size_t(it.field)] = it.value; if (it.enabled) g_dock.visibleFields.push_back(it.field); }

    // ---- bottom: key prompts, the bar, the picked setting ----
    const double keysH = 46 * s, keysY = H - 14 * s - keysH;
    const double bubble = 34 * s, bubblesW = 3 * (bubble + 8 * s) + 14 * s, rowH = 49 * s, pad = 12 * s;
    const double maxBar = std::max(400.0, W - 2 * 260 * s);  // clear of the key hints at the left
    std::vector<double> widths; for (const auto& it : items) widths.push_back(std::max(56 * s, std::max(TextWidth(it.label, uL), TextWidth(it.value, uV)) + 18 * s));
    std::vector<std::vector<int>> rows(1); std::vector<double> rowW{ 0 };
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!rows.back().empty() && rowW.back() + widths[i] > maxBar - bubblesW - 2 * pad) { rows.push_back({}); rowW.push_back(0); }
        rows.back().push_back(int(i)); rowW.back() += widths[i] + 4 * s;
    }
    const double content = *std::max_element(rowW.begin(), rowW.end());
    const double barW = pad * 2 + bubblesW + content, barH = double(rows.size()) * rowH + 14 * s;
    const double barX = (W - barW) / 2, barY = keysY - 10 * s - barH;
    frame(barX, barY, barW, barH, .38, kHudEdge);
    g_dock.rect = { barX, barY, barW, barH };
    {
        const bool inPlaces = f7dock::PlaceLevel(level), inCity = level == f7dock::City;
        double x = barX + pad; const double y = barY + (barH - bubble) / 2;
        DockButton(DockLevelId(f7dock::Routes), x, y, bubble, bubble, "routes", !inPlaces && !inCity && level != f7dock::Nodes, true, 22); x += bubble + 8 * s;
        DockButton(DockLevelId(f7dock::Places), x, y, bubble, bubble, "places", inPlaces, true, 22); x += bubble + 8 * s;
        DockButton(kDockLevelBase + f7dock::City, x, y, bubble, bubble, "city", inCity, true, 22); x += bubble + 8 * s;
        g_ui.boxes.push_back({ x + 6 * s, barY + 10 * s, 1, barH - 20 * s, kHudEdge, .35, 0, 0 });
    }
    for (std::size_t row = 0; row < rows.size(); ++row) {
        double x = barX + pad + bubblesW; const double y = barY + 7 * s + double(row) * rowH;
        for (int i : rows[row]) {
            const auto& it = items[std::size_t(i)]; const double w = widths[std::size_t(i)];
            const int id = openable(it) ? kHudOpen + i : it.id;
            if (!id) {  // nothing to press (a read-out, or a setting that needs a selection first): words only
                DockText(it.label, x + (w - TextWidth(it.label, uL)) / 2, y + 6 * s - 5, TextWidth(it.label, uL) + 4, kDim, uL);
                DockText(it.value, x + (w - TextWidth(it.value, uV)) / 2, y + 26 * s - 5, TextWidth(it.value, uV) + 4, !it.enabled ? kDim : it.color ? it.color : kText, uV);
                x += w + 4 * s; continue;
            }
            if (it.swatch) g_ui.boxes.push_back({ x + 10 * s, y + 1, w - 20 * s, 3 * s, it.swatch, 1, 0, 0 });
            DockButton(id, x, y, w, rowH - 4 * s, it.label, i == open || it.on, it.enabled, 21, 0, it.value, it.color);
            x += w + 4 * s;
        }
    }
    // key prompts: Test, Save, Back
    {
        const bool tab = g_photoHost;
        struct Key { int id; const char* key; const char* name; bool enabled; };
        const Key keys[]{ { kDockTest, "T", "Test", r != nullptr && !placeMenu }, { kSave, "Ctrl S", "Save", true }, { kHudBack, tab ? "Tab" : "Esc", "Back", level != f7dock::Routes } };
        double x = W / 2 - 3 * 45 * s;
        for (const auto& k : keys) { DockButton(k.id, x, keysY, 90 * s, keysH, k.key, false, k.enabled, 20, 0, k.name); x += 90 * s; }
    }
    double stackTop = barY;
    // the picked setting
    if (open >= 0) {
        const auto& it = items[std::size_t(open)];
        const double fw = 240 * s, cx = W / 2;
        if (!it.choices.empty()) {
            std::vector<std::vector<int>> chipRows(1); double rw = 0;
            for (std::size_t k = 0; k < it.choices.size(); ++k) { const double w = chipW(it.choices[k].text) + 8 * s; if (rw + w > maxBar && !chipRows.back().empty()) { chipRows.push_back({}); rw = 0; } chipRows.back().push_back(int(k)); rw += w; }
            double y = barY - 8 * s - double(chipRows.size()) * 30 * s;
            stackTop = y - 24 * s;  // the title's own line above the choices (it ran into them)
            DockText(it.label, cx - TextWidth(it.label, uL) / 2, stackTop + 2 * s, TextWidth(it.label, uL) + 4, kText, uL);
            for (const auto& list : chipRows) {
                double total = -8 * s; for (int k : list) total += chipW(it.choices[std::size_t(k)].text) + 8 * s;
                double x = cx - total / 2;
                for (int k : list) { const auto& ch = it.choices[std::size_t(k)]; x += chip(ch.id, x, y, ch.text, kText, ch.on, ch.enabled) + 8 * s; }
                y += 30 * s;
            }
        }
        else {
            const bool bar = it.most > 0;
            stackTop = barY - 8 * s - (bar ? 60 : 46) * s;
            double y = stackTop + 2 * s;
            DockText(it.label, cx - TextWidth(it.label, uL) / 2, y, TextWidth(it.label, uL) + 4, kText, uL); y += 14 * s;
            if (bar) {
                g_ui.boxes.push_back({ cx - fw / 2, y, fw, 6 * s, 0xFFFFFF, .2, 0, 0 });
                const double part = std::clamp(std::fabs(it.number) / it.most, 0.0, 1.0);
                if (part > 0) g_ui.boxes.push_back({ cx - fw / 2, y, std::max(2.0, fw * part), 6 * s, 0xFFFFFF, 1, 0, 0 });
                y += 14 * s;
            }
            // the split number "15 | m/s" (click it to type), - and +
            const bool typing = it.field >= 0 && g_dock.entry.field == it.field;
            std::string number = it.value, unit;
            if (const auto sp = number.find(' '); it.field >= 0 && sp != std::string::npos) { unit = number.substr(sp + 1); number = number.substr(0, sp); }
            if (typing) number = g_dock.entry.text + "_";
            const double uB = 2.4 * s, numberTop = y + (26 * s - 6 * uB) / 2 - 5;  // (DockText draws 5 px below the y it is given)
            const double nw = TextWidth(number, uB) + 12 * s, uw = unit.empty() ? 0 : TextWidth(unit, uB) + 14 * s, total = nw + uw;
            const int down = it.field >= 0 ? kDockField + it.field * 4 + 1 : it.down, up = it.field >= 0 ? kDockField + it.field * 4 + 2 : it.up;
            DockButton(down, cx - total / 2 - 36 * s, y, 28 * s, 26 * s, "-", false, it.enabled, 23, 0, {}, kText);
            if (it.field >= 0) DockButton(kDockField + it.field * 4, cx - total / 2, y, nw, 26 * s, number, typing, true, 24, 0, "big", typing ? kTeal : kText);
            else DockText(number, cx - total / 2 + 6 * s, numberTop, nw, kText, uB);
            if (!unit.empty()) { g_ui.boxes.push_back({ cx - total / 2 + nw + 5 * s, y + 4 * s, 1.5, 18 * s, kText, .9, 0, 0 }); DockText(unit, cx - total / 2 + nw + 15 * s, numberTop, uw, kText, uB); }
            DockButton(up, cx + total / 2 + 8 * s, y, 28 * s, 26 * s, "+", false, it.enabled, 23, 0, {}, kText);
        }
        g_contextRects.push_back({ cx - fw / 2 - 20 * s, stackTop, fw + 40 * s, barY - stackTop });
    }
    // asking: delete a route, or a value being typed
    {
        const bool armed = r && GetTickCount64() - g_ed.confirmDeleteAt < 3000 && g_ed.point < 0 && !Many();
        const bool typingValue = g_dock.entry.Active() && g_dock.entry.field < kDockPickerEntry;
        if (!g_dock.askDelete.empty() || armed) {
            // what Delete does differs: the game's route is only hidden, an edited copy goes back to the game's, a removed one comes back
            const routefiles::Route* mine = g_ed.route >= 0 && g_ed.route < int(g_ed.file.routes.size()) && !g_ed.draft ? &g_ed.file.routes[std::size_t(g_ed.route)] : nullptr;
            const char* verb = mine && IsOriginal(*mine) ? (mine->removed ? "Bring back" : "Undo your edits of") : !g_ed.draft && g_ed.route < 0 && g_ed.other >= 0 ? "Remove original route" : "Delete route";
            const char* yes = mine && IsOriginal(*mine) ? "Yes" : "Delete";
            const std::string q = f7layers::Fit(std::string(verb) + " \"" + routeName + "\"?", 460 * s, strokefont::kAdvance * uC);
            const double w = TextWidth(q, uC) + chipW(yes) + chipW("Keep") + 60 * s, h = 50 * s, x = (W - w) / 2, y = stackTop - 10 * s - h;
            frame(x, y, w, h, .82, kAmber); DockText(q, x + 18 * s, y + 20 * s, TextWidth(q, uC) + 4, kText, uC);
            double bx = x + TextWidth(q, uC) + 34 * s; bx += chip(kHudDeleteYes, bx, y + 13 * s, yes, kAmber) + 10 * s; chip(kHudDeleteNo, bx, y + 13 * s, "Keep", kText);
            stackTop = y;
        }
        else if (typingValue) {
            std::string what = "Value"; for (const auto& it : items) if (it.field == g_dock.entry.field) what = it.label;
            const std::string q = what + "  " + g_dock.entry.text + "_   Enter: set - Esc: cancel";
            const double w = TextWidth(q, uC) + 36 * s, h = 36 * s, y = stackTop - 10 * s - h;
            frame((W - w) / 2, y, w, h, .82, kAmber); DockText(q, (W - w) / 2 + 18 * s, y + 13 * s, TextWidth(q, uC) + 4, kText, uC);
            stackTop = y;
        }
    }
    g_dock.stackTop = stackTop;
    g_f7AreaRect[1] = { barX, stackTop, barW, keysY + keysH - stackTop };

    // ---- RI-3 items view: its own panel above the bar ----
    if (level == f7dock::Problems && r && g_dock.probView == 1) {
        const double ph = 32 + 4 * 58.0 + 46, pw = std::min(1320.0, W - 24);
        const editorcontext::Rect d{ (W - pw) / 2, stackTop - 10 - ph, pw, ph };
        frame(d.x, d.y, d.w, d.h, .82, kHudEdge);
        ItemsLayout(*r, d, d.y + 10, d.w - 24);
        g_dock.stackTop = d.y;
    }

    // ---- Help at the right of the bar; its card; the Field card ----
    {
        const double hw = 66 * s, hh = 58 * s;
        const double hx = std::min(W - hw - 8, barX + barW + 40 * s), hy = barY + barH - hh;
        DockButton(kDockHelp, hx, hy, hw, hh, "?", g_dock.help, true, 26, 0, "Help");
        g_contextRects.push_back({ hx, hy, hw, hh });
        double cardBottom = hy - 14 * s;
        const double cw = 340 * s, cx = std::min(W - cw - 10, hx - 150 * s);
        if (g_dock.help) {
            const std::string topic = g_dock.helpTopic.empty() ? (items.empty() || open < 0 ? std::string("Help") : items[std::size_t(open)].label) : g_dock.helpTopic;
            const auto lines = strokefont::Wrap(HudInfo(topic), std::size_t((cw - 32 * s) / (strokefont::kAdvance * uC)));
            const double ch = 82 * s + double(lines.size()) * 18 * s, cy = cardBottom - ch;
            frame(cx, cy, cw, ch, .62, kHudEdge);
            DockText(topic, cx + 16 * s, cy + 12 * s, cw - 32 * s, kTeal, uC * 1.15);
            double ly = cy + 38 * s; for (const auto& l : lines) { DockText(l, cx + 16 * s, ly, cw - 32 * s, kText, uC); ly += 18 * s; }
            chip(kHudReadme, cx + 16 * s, cy + ch - 34 * s, "Readme", kText);
            cardBottom = cy - 10;
        }
        else if (level == f7dock::Tile && g_dock.sub == 2 && r) {
            const double ch = 260 * s, cy = cardBottom - ch;
            frame(cx, cy, cw, ch, .55, kHudEdge);
            DockText("Field", cx + 16 * s, cy + 10 * s, cw - 32 * s, kTeal, uC);
            DockCube(*r, { cx + 8 * s, cy + 28 * s, cw - 16 * s, ch - 86 * s });
            DockText("Click a side: green = drive on it,", cx + 16 * s, cy + ch - 50 * s, cw - 32 * s, kText, uC);
            DockText("amber = stay away. Drag to turn,", cx + 16 * s, cy + ch - 34 * s, cw - 32 * s, kText, uC);
            DockText("Shift+drag turns the box.", cx + 16 * s, cy + ch - 18 * s, cw - 32 * s, kText, uC);
        }
    }
    static int lastLevel = -1, lastRows = -1; if (lastLevel != level || lastRows != int(rows.size())) { lastLevel = level; lastRows = int(rows.size()); DockTrace("bar", "sized_to_content", int(barW), int(rows.size())); }
}

// ---- mouse ----
bool DockInPolygon(const std::vector<std::pair<double, double>>& p, double x, double y) {
    bool in = false; for (std::size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) { const auto& a = p[i]; const auto& b = p[j]; if ((a.second > y) != (b.second > y) && x < (b.first - a.first) * (y - a.second) / (b.second - a.second) + a.first) in = !in; }
    return in;
}
// A click that hit no button. true: the dock took it.
bool DockClick(const routemap::Camera& c, double mx, double my, bool ctrl, bool shift) {
    if (!g_dock.on) return false;
    if (g_dock.entry.Active()) DockCommitEntry();
    if (g_dock.level == f7dock::Tile) for (auto it = g_dock.faces.rbegin(); it != g_dock.faces.rend(); ++it) if (DockInPolygon(it->second, mx, my)) {
        trafficdata::Route scratch; const auto* r = Shown(scratch);
        g_dock.cubeDrag = 1; g_dock.dragFace = it->first; g_dock.dragX = mx; g_dock.dragY = my; g_dock.dragAz = g_dock.az; g_dock.dragEl = g_dock.el; g_dock.dragMoved = false; g_dock.dragRotate = shift;
        if (r) g_dock.dragBox = DockBox(*r, g_dock.tiles.primary); return true;
    }
    if (g_dock.rect.Contains(mx, my) || OverPanel(mx, my)) return true;  // the dock's own frames: a click on them never reaches the map
    if (OverUi(mx, my)) return false;
    if (g_ed.mode != Mode::Select && g_ed.mode != Mode::Drag) return false;  // Add, Route and the rest keep their own clicks
    trafficdata::Route scratch; const auto* r = Shown(scratch);
    const bool twice = g_dock.clicks.Double(GetTickCount64(), mx, my);
    const int p = r && !r->ring ? PointAt(c, mx, my, 14) : -1;
    if (p >= 0) {
        if (twice) { DockSelectAll(f7dock::Points, "double_click"); return true; }
        if (ctrl) { DockFlip(f7dock::Points, p); return true; }
        if (g_ed.mode == Mode::Drag) { if (!(g_dock.level == f7dock::Point && g_dock.points.Has(p))) DockSelectOne(f7dock::Points, p, "click_point"); else { g_dock.points.primary = p; DockSyncPicks(); } return false; }  // the editor's drag moves it (and every selected point with it)
        DockSelectOne(f7dock::Points, p, "click_point");
        const auto& q = r->points[std::size_t(p)]; char b[96]; std::snprintf(b, sizeof b, "Point %d: (%.0f, %.0f), height %.0f m", p + 1, q.x, q.y, q.z); Status(b);
        return true;
    }
    // A Hazard under the click (its footprint), before the tile: a Hazard usually sits ON the road, so the road line under it must not take the click. Select picks it,
    // Ctrl+click goes to the editor's own group (PickClick), the Move tool drags it (StartPlaceDrag). Points above stay first.
    if (r && !r->ring && HazardAt(c, mx, my) >= 0) {
        if (ctrl || g_ed.mode == Mode::Drag) return false;
        return HazardSelectAt(c, mx, my);
    }
    if (r && !r->ring && g_ed.mode == Mode::Select && !ctrl && HazardSuggestAt(c, mx, my) >= 0) return HazardSelectAt(c, mx, my);  // an amber test suggestion, the same way
    auto tileHere = [&](const trafficdata::Route& route) {
        std::vector<f7dock::Screen> sc; for (const auto& q : route.points) { f7dock::Screen s; s.seen = Local(c, { q.x, q.y, q.z }, s.x, s.y); sc.push_back(s); }
        return f7dock::TileAt(sc, route.closed, mx, my, 10); };
    int t = r && !r->ring ? tileHere(*r) : -1;
    if (t >= 0) {
        if (twice) { DockSelectAll(f7dock::Tiles, "double_click"); return true; }
        if (ctrl) { DockFlip(f7dock::Tiles, t); return true; }
        DockSelectOne(f7dock::Tiles, t, "click_line"); Status("Tile " + std::to_string(t + 1) + "-" + std::to_string((t + 1) % int(r->points.size()) + 1) + ": its box and faces are in the dock");
        return true;
    }
    if (ctrl) { Status("Ctrl+click adds or removes a point or tile of the selected route"); DockTrace("refused", "ctrl_click_missed"); return true; }
    // Not on the shown route: the editor's own selection (another route, a junction, a place), then the tile under the click.
    ClickMap(c, mx, my); DockSync();
    trafficdata::Route scratch2; const auto* now = Shown(scratch2);
    if (now && now != r && !now->ring && g_ed.point < 0) { t = tileHere(*now); if (t >= 0) DockSelectOne(f7dock::Tiles, t, "click_other_route"); }
    return true;
}
void DockMouseTick(double mx, double my, bool held, bool release) {
    if (!g_dock.cubeDrag) return;
    const double dx = mx - g_dock.dragX, dy = my - g_dock.dragY;
    if (std::hypot(dx, dy) > 4) g_dock.dragMoved = true;
    if (g_dock.dragMoved && held) {
        if (g_dock.dragRotate) {  // Shift+drag rotates the box and writes Yaw and Pitch on every selected tile
            if (g_ed.draft || EnsureDraft()) { auto r = g_ed.draft->Value(); if (DockEnsureBoxes(r)) {
                const double yaw = std::clamp(std::round(g_dock.dragBox.yaw + dx * .5), -180.0, 180.0), pitch = std::clamp(std::round(g_dock.dragBox.pitch - dy * .5), -180.0, 180.0);
                for (int t : g_dock.tiles.items) if (t >= 0 && t < int(r.road.boxes.size())) { r.road.boxes[std::size_t(t)].yaw = yaw; r.road.boxes[std::size_t(t)].pitch = pitch; }
                if (g_dock.cubeDrag == 1) { g_ed.draft->Edit(r); g_dock.cubeDrag = 2; } else g_ed.draft->Amend(r); } }
        }
        else { g_dock.az = g_dock.dragAz + dx * .01; g_dock.el = std::clamp(g_dock.dragEl + dy * .01, -1.4, 1.4); }
    }
    if (release || !held) {
        if (!g_dock.dragMoved) DockToggleFace(g_dock.dragFace);
        else if (g_dock.dragRotate) { Status("Box turned: Yaw and Pitch set (Save keeps it)"); DockTrace("rotate", "shift_drag", g_dock.tiles.Count()); }
        g_dock.cubeDrag = 0; g_dock.dragFace = -1;
    }
}

// ---- keys: Esc goes up a level, Home / End step. Typed values first. ----
bool DockKeys(bool focused, bool ctrl) {
    if (!g_dock.on) return false;
    DockEntryInput(focused);
    if (DockTyping() || ctrl || g_ed.naming) return false;
    if (g_context.popup != editorcontext::Popup::None || g_ed.sheet) return false;
    if (g_dock.level == f7dock::Nodes) return false;  // the Nodes view keeps its own Esc (clears its picks); the Nodes tool leaves it
    bool goBack = g_keys.Pressed(VK_ESCAPE, focused);
    if (g_photoHost) goBack = g_keys.Pressed(VK_TAB, focused) || goBack;  // on the local map Tab closes the map, so only photo mode takes it
    if (goBack) { DockBack(); return true; }
    trafficdata::Route scratch; const auto* r = Shown(scratch);
    const bool home = g_keys.Pressed(VK_HOME, focused), end = g_keys.Pressed(VK_END, focused);
    if ((home || end) && r && (g_dock.level == f7dock::Tile || g_dock.level == f7dock::Point)) {
        const bool point = g_dock.level == f7dock::Point; const int count = point ? int(r->points.size()) : DockTiles(*r);
        const int to = f7dock::Step(point ? g_dock.points.primary : g_dock.tiles.primary, end ? 1 : -1, count);
        if (to >= 0) DockSelectOne(point ? f7dock::Points : f7dock::Tiles, to, "home_end");
    }
    return false;
}

// 2026-11-19 (user: "anything that affects the route I need to see on that overlay"): one translucent world-space face on the map or photo
// view, cut at the camera like the road tiles' own faces. Shared by the tile boxes below and DrawRouteFacts in routeedit.cpp.
void MapFace(Pen& pen, const routemap::Camera& camera, const routemap::Vec3* v, int count, unsigned color, double alpha) {
    const auto poly = routemap::ClipPolygon(camera, std::vector<routemap::Vec3>(v, v + count));
    if (poly.size() < 3) return;
    double x[16], y[16]; int n = 0;
    for (const auto& vertex : poly) { if (n >= 16 || !Local(camera, vertex, x[n], y[n])) return; ++n; }
    double x0 = x[0], x1 = x[0], y0 = y[0], y1 = y[0]; for (int i = 1; i < n; ++i) { x0 = std::min(x0, x[i]); x1 = std::max(x1, x[i]); y0 = std::min(y0, y[i]); y1 = std::max(y1, y[i]); }
    if (pen.tape && pen.cull && (pen.Outside(x0, y0, x1, y1) || (x1 - x0 < 1.5 && y1 - y0 < 1.5))) { ++pen.culled; return; }
    pen.NoLine(); pen.Fill(color, alpha); pen.Move(x[0], y[0]); for (int i = 1; i < n; ++i) pen.Line(x[i], y[i]); pen.Line(x[0], y[0]); pen.End();
}
// The selected tile's real field box on the map: what traffic is told (tilebox.h through DockWorldBox, the same geometry the Field Provider
// answers with). Touch faces teal, Avoid faces faint amber (as the dock's cube), edges in the tile's travel colour, a hatch on the floor when solids are
// allowed, one label. Old rounded / tube / trapezoid tiles without a stored box have none (D11 not approved) and draw nothing.
void DockDrawTileBox(Pen& pen, const routemap::Camera& c, const trafficdata::Route& r, const trafficroute::Line& line, int t, bool primary, std::vector<std::string>* labels, std::vector<std::array<double, 3>>* where) {
    fieldbox::Box fb; if (!DockWorldBox(r, line, t, fb)) return;
    routemap::Vec3 P[8];
    for (int i = 0; i < 8; ++i) { const auto w = fieldbox::World(fb, { i & 1 ? fb.halfWidth : -fb.halfWidth, i & 2 ? fb.halfLength : -fb.halfLength, i & 4 ? fb.halfHeight : -fb.halfHeight }); P[i] = { w.x, w.y, w.z }; }
    const auto box = DockBox(r, t); const auto travel = roadvisual::TileTravel(r, std::size_t(t)); const unsigned edge = roadvisual::TravelTint(travel);
    constexpr int quads[6][4]{ { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 }, { 2, 3, 7, 6 }, { 0, 1, 5, 4 } };  // fieldbox::Face order
    for (int f = 0; f < 6; ++f) { const bool touch = f7dock::Touch(box.faces, f); const routemap::Vec3 q[4]{ P[quads[f][0]], P[quads[f][1]], P[quads[f][2]], P[quads[f][3]] }; MapFace(pen, c, q, 4, touch ? kTeal : kAmber, touch ? (f == 0 ? .30 : .20) : .06); }
    constexpr int edges[12][2]{ { 0, 1 }, { 1, 3 }, { 3, 2 }, { 2, 0 }, { 4, 5 }, { 5, 7 }, { 7, 6 }, { 6, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    pen.Style(primary ? 2.2 : 1.4, edge, .95);
    for (const auto& e : edges) { routemap::Vec3 a = P[e[0]], b = P[e[1]]; double ax, ay, bx, by; if (routemap::ClipSegment(c, a, b) && Local(c, a, ax, ay) && Local(c, b, bx, by)) { pen.Move(ax, ay); pen.Line(bx, by); } }
    pen.NoLine();
    if (box.solids == 1) {  // solids inside are allowed: hatch on the floor
        pen.Style(1.2, roadvisual::kHatch, .75);
        for (int k = 1; k <= 4; ++k) { const double f = k / 5.0, g = std::min(1.0, f + .18);
            routemap::Vec3 a{ P[0].x + (P[1].x - P[0].x) * f, P[0].y + (P[1].y - P[0].y) * f, P[0].z + (P[1].z - P[0].z) * f }, b{ P[2].x + (P[3].x - P[2].x) * g, P[2].y + (P[3].y - P[2].y) * g, P[2].z + (P[3].z - P[2].z) * g };
            double ax, ay, bx, by; if (routemap::ClipSegment(c, a, b) && Local(c, a, ax, ay) && Local(c, b, bx, by)) { pen.Move(ax, ay); pen.Line(bx, by); } }
        pen.NoLine();
    }
    if (labels && where) {
        char b[96]; std::snprintf(b, sizeof b, "Box W%.0f, H%.0f", fb.halfWidth * 2, fb.halfHeight * 2);  // own travel / speed / control: the piece's tag (DrawRouteFacts)
        labels->push_back(b); where->push_back({ (P[4].x + P[7].x) / 2, (P[4].y + P[7].y) / 2, (P[4].z + P[7].z) / 2 });
    }
}

// ---- the map: selected tiles and points stand out ----
void DockDrawMap(Pen& pen, uptr movie, const routemap::Camera& c, const trafficdata::Route& r) {
    if (!g_dock.on || r.ring) return;
    const int n = int(r.points.size());
    const auto& line = EditorLine(r);  // FPS-1: the line once a frame, not once per tile
    // DRAW-1 (2026-11-07): a full reason drawn as strokes was ~520 Flash calls a label, every frame. On the map now: the red line for every
    // warning tile, a short one-pass "Tile N !" note at its middle, the full reason only for selected tiles (the dock lists every reason);
    // at most 24 notes on screen, selected tiles first.
    const double vl = std::min(g_ui.bx, g_ui.bx + g_ui.ax), vr = std::max(g_ui.bx, g_ui.bx + g_ui.ax), vt = std::min(g_ui.by, g_ui.by + g_ui.ay), vb = std::max(g_ui.by, g_ui.by + g_ui.ay);
    const auto selected = [&](int t) { return std::find(g_dock.tiles.items.begin(), g_dock.tiles.items.end(), t) != g_dock.tiles.items.end(); };
    struct Note { int t; double x, y; bool full; std::string why; }; std::vector<Note> notes; int warned = 0, offScreen = 0;
    for (int t = 0; t < DockTiles(r); ++t) {  // tiles that warn: a red line along them and a note at their middle
        const auto why = DockWarning(r, line, t); if (why.empty()) continue; ++warned;
        const auto& a = r.points[std::size_t(t)]; const auto& b = r.points[std::size_t((t + 1) % n)];
        double ax, ay, bx, by; if (!Local(c, { a.x, a.y, a.z }, ax, ay) || !Local(c, { b.x, b.y, b.z }, bx, by)) continue;
        pen.Style(4, kAmber, .9); pen.Move(ax, ay); pen.Line(bx, by); pen.NoLine();
        const double mx = (ax + bx) / 2, my = (ay + by) / 2;
        if (mx < vl || mx > vr || my < vt || my > vb) { ++offScreen; continue; }
        notes.push_back({ t, mx + 8, my + 6, selected(t), why });
    }
    std::stable_sort(notes.begin(), notes.end(), [](const Note& x, const Note& y) { return x.full > y.full; });
    int shown = 0;
    for (const auto& nt : notes) {
        if (shown >= 24) break; ++shown;
        if (nt.full) Text(movie, "Tile " + std::to_string(nt.t + 1) + ": " + nt.why, nt.x, nt.y, kAmber, 360, true);
        else MapNote("Tile " + std::to_string(nt.t + 1) + " !", nt.x, nt.y, kAmber, 120);
    }
    static ULONGLONG notesLogAt = 0;
    if (GetTickCount64() - notesLogAt >= 5000) { notesLogAt = GetTickCount64();
        logger::Write("OBS system=f7.draw event=warning_notes route=%s warned=%d on_screen=%d drawn=%d off_screen=%d reason=short_notes_full_reason_selected_only", r.name.c_str(), warned, int(notes.size()), shown, offScreen); }
    static std::vector<std::string> boxLabels; static std::vector<std::array<double, 3>> boxWhere; boxLabels.clear(); boxWhere.clear(); int boxes = 0;
    if (g_dock.level == f7dock::Tile) {
        // Which selected tiles get their box drawn (at most 12 a frame): the primary tile first, then the ones nearest the middle of the
        // screen. Index order drew the first 12 visible tiles, which with a whole route selected were far from the one being edited.
        struct Seen { int t; double ax, ay, bx, by, rank; }; static std::vector<Seen> seen; seen.clear();
        const double midX = (vl + vr) * .5, midY = (vt + vb) * .5;
        for (int t : g_dock.tiles.items) {
            if (t < 0 || t >= DockTiles(r)) continue; const auto& a = r.points[std::size_t(t)]; const auto& b = r.points[std::size_t((t + 1) % n)];
            double ax, ay, bx, by; if (!Local(c, { a.x, a.y, a.z }, ax, ay) || !Local(c, { b.x, b.y, b.z }, bx, by)) continue;
            const bool primary = t == g_dock.tiles.primary;
            seen.push_back({ t, ax, ay, bx, by, primary ? -1.0 : std::hypot((ax + bx) * .5 - midX, (ay + by) * .5 - midY) });
        }
        std::stable_sort(seen.begin(), seen.end(), [](const Seen& x, const Seen& y) { return x.rank < y.rank; });
        for (const auto& v : seen) {
            const bool primary = v.t == g_dock.tiles.primary;
            pen.Style(primary ? 11 : 9, primary ? 0xFFFFFF : kTeal, primary ? .7 : .55); pen.Move(v.ax, v.ay); pen.Line(v.bx, v.by); pen.NoLine();
            if (++boxes <= 12) DockDrawTileBox(pen, c, r, line, v.t, primary, &boxLabels, &boxWhere);  // the tile's real box
        }
    }
    for (std::size_t k = 0; k < boxLabels.size() && k < 6; ++k) { double x, y; if (Local(c, { boxWhere[k][0], boxWhere[k][1], boxWhere[k][2] }, x, y)) MapNote(boxLabels[k], x + 6, y - 14, 0xFFFFFF, 520); }
    { static ULONGLONG boxLogAt = 0; if (boxes && GetTickCount64() - boxLogAt >= 5000) { boxLogAt = GetTickCount64(); logger::Write("OBS system=f7.draw event=tile_boxes route=%s selected=%d drawn=%d labels=%d reason=selected_tile_field_box_on_map", r.name.c_str(), boxes, std::min(boxes, 12), int(std::min<std::size_t>(boxLabels.size(), 6))); } }
    if (g_dock.level == f7dock::Point) for (int i : g_dock.points.items) {
        if (i < 0 || i >= n) continue; const auto& q = r.points[std::size_t(i)]; double x, y; if (!Local(c, { q.x, q.y, q.z }, x, y)) continue;
        pen.Style(3, i == g_dock.points.primary ? 0xFFFFFF : kTeal, 1); pen.Circle(x, y, 15); pen.NoLine();
    }
    // R6: Show rings the problem's points (yellow) while the Problems menu is open.
    if (g_dock.level == f7dock::Problems && g_dock.probShown >= 0 && g_dock.probShown < int(g_dock.problems.size()) && g_dock.probKey.rfind(r.name + "#", 0) == 0) {
        const auto& pb = g_dock.problems[std::size_t(g_dock.probShown)];
        for (int i : { pb.a, pb.b }) { if (i < 0 || i >= n) continue; const auto& q = r.points[std::size_t(i)]; double x, y; if (!Local(c, { q.x, q.y, q.z }, x, y)) continue; pen.Style(4, 0xFFE15A, 1); pen.Circle(x, y, 22); pen.NoLine(); }
    }
}
