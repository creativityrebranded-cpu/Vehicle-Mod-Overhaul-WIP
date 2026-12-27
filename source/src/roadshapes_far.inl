// Road pieces from the game's own data (user 2026-12-24: the game keeps the list of what is placed where; FVO asks it). Included by
// roadshapes.cpp inside its namespace. Two sources, one rule (roadlearn.h): under a loading screen, the cells of this world's routes
// are fetched with the game's authored cell loader FUN_140BBB170 (cell map first, else the CELL record of every loaded plugin in load
// order; data only, no physics or 3D); in play, each attached cell is read once. A road piece that the shipped data file does not
// already place there is added to the same World (its meshes through the game's loader, as before) and kept in
// FlyingVehicleOverhaul.learnedroads in the FVO folder. A model not met before is read from the game's archives for its mesh list, on
// its own thread. The blank-cell path (create=1) is never used.
// Offsets: ref +0x20 flags, +0x2E type, +0x80 rotation, +0x8C position, +0x98 base, +0xD0 uint16 scale in hundredths (FUN_140B380B0,
// what Papyrus GetScale calls); base editor id virtual slot 0x4D; cell exterior data +0x58 (x, y), state +0x4F.
#ifndef FVO_RELEASE
#define FARLOG(...) logger::Write(__VA_ARGS__)
#else
#define FARLOG(...) ((void)0)
#endif

constexpr uptr kCellLoadRva = 0x00BBB170;
constexpr uptr kScreenFlagRva = 0x05E60AFA;  // 1 while the game's loading screen is up (main_vehicle.cpp: its only two writers)
constexpr double kScreenBudgetMs = 4000, kScreenFrameMs = 30;
constexpr int kScreenCells = 400, kCellFaults = 3;
constexpr ULONGLONG kSteadyFor = 500, kAttachedEvery = 250, kSaveEvery = 10000;
constexpr unsigned long long kFreeFloor = 1ull << 30;
constexpr std::size_t kMostRefs = 40000;

struct RefRead { std::uint32_t flags, formId; uptr base; float pos[3], rot[3]; std::uint16_t scale; std::uint8_t type; };
bool ReadRef(uptr ref, RefRead& r) {
    __try {
        r.flags = *reinterpret_cast<const std::uint32_t*>(ref + 0x20); r.type = *reinterpret_cast<const std::uint8_t*>(ref + 0x2E);
        r.base = *reinterpret_cast<const uptr*>(ref + 0x98); if (!r.base) return false;
        r.formId = *reinterpret_cast<const std::uint32_t*>(r.base + off::kFormId);
        std::memcpy(r.pos, reinterpret_cast<const void*>(ref + off::kRefPosition), sizeof r.pos);
        std::memcpy(r.rot, reinterpret_cast<const void*>(ref + off::kRefRotation), sizeof r.rot);
        r.scale = *reinterpret_cast<const std::uint16_t*>(ref + 0xD0);
        for (int i = 0; i < 3; ++i) if (!std::isfinite(r.pos[i]) || !std::isfinite(r.rot[i])) return false;
        return r.scale > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// A printable string at `at` (no unwinding objects here).
bool CopyText(uptr at, char* out, int size) {
    __try {
        const char* s = reinterpret_cast<const char*>(at); if (!s) return false;
        int i = 0;
        for (; i < size - 1 && s[i]; ++i) { if (static_cast<unsigned char>(s[i]) < 32 || static_cast<unsigned char>(s[i]) > 126) return false; out[i] = s[i]; }
        out[i] = 0; return i > 0 && i < size - 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool EditorIdOf(uptr form, char* out, int size) {
    uptr text = 0;
    __try { auto** vt = *reinterpret_cast<void***>(form); text = reinterpret_cast<uptr>(reinterpret_cast<const char* (*)(uptr)>(vt[0x4D])(form)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return CopyText(text, out, size);
}
bool PtrAt(uptr at, uptr& v) { __try { v = *reinterpret_cast<const uptr*>(at); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
// The model path held by a base form: a pointer (direct, or a string-pool entry with its text at +0x18) to text ending ".nif" (as
// realvehicles.cpp finds it). It only counts once the archives hold a model of that name.
bool ModelOf(uptr form, char* out, int size) {
    for (std::uint32_t o = 0x30; o < 0x400; o += 8) {
        uptr q = 0; if (!PtrAt(form + o, q)) return false;
        if (q < 0x10000) continue;
        for (const uptr at : { q, q + 0x18 }) {
            if (!CopyText(at, out, size)) continue;
            const std::size_t n = std::strlen(out);
            if (n > 6 && _stricmp(out + n - 4, ".nif") == 0) return true;
        }
    }
    return false;
}
struct RefCollect {
    void* const* vtbl; std::vector<uptr>* out;
    static void Noop(RefCollect*) {}
    static int Invoke(RefCollect* self, uptr* ref) { return refcollect::Append(*self->out, ref ? *ref : uptr(0), kMostRefs); }
    inline static void* const kVtbl[4] = { reinterpret_cast<void*>(&Noop), reinterpret_cast<void*>(&Noop), reinterpret_cast<void*>(&Invoke), reinterpret_cast<void*>(&Noop) };
};
bool EachRef(uptr cell, RefCollect* collect) {
    __try { reinterpret_cast<int (*)(uptr, RefCollect*, char)>(game::Base() + addr::kForEachRefInCell)(cell, collect, 0); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct CellRead { std::uint32_t flags; int x, y; std::uint8_t state; uptr ws; bool grid; };
bool ReadCell(uptr cell, CellRead& c) {
    __try {
        c.flags = *reinterpret_cast<const std::uint32_t*>(cell + off::kCellFlags); c.state = *reinterpret_cast<const std::uint8_t*>(cell + off::kCellState);
        c.ws = *reinterpret_cast<const uptr*>(cell + off::kCellWorldspace);
        const uptr ext = (c.flags & 1) ? 0 : *reinterpret_cast<const uptr*>(cell + off::kCellExterior);
        c.grid = ext != 0; c.x = ext ? *reinterpret_cast<const int*>(ext) : 0; c.y = ext ? *reinterpret_cast<const int*>(ext + 4) : 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uptr PlayerCell() {
    __try { const uptr p = *reinterpret_cast<const uptr*>(game::Base() + addr::kPlayerCharacterPtr); return p ? *reinterpret_cast<const uptr*>(p + off::kRefParentCell) : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool ScreenUp() {
    __try { return *reinterpret_cast<const std::uint8_t*>(game::Base() + kScreenFlagRva) == 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The authored loader. Nothing that unwinds in here.
uptr LoadCell(uptr ws, int x, int y, bool& fault) {
    fault = false;
    __try {
        int grid[2]{ x, y }; char out[32]{};
        return reinterpret_cast<uptr (*)(uptr, int*, char*)>(game::Base() + kCellLoadRva)(ws, grid, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) { fault = true; return 0; }
}
// Free RAM on purpose: with this guard on commit (2026-12-26 18:25) it read 66 more road cells behind the loading screen (4.0 s, up to 389 ms
// each) and left 350 MB of RAM free.
unsigned long long FreeRam() { MEMORYSTATUSEX m{ sizeof m }; return GlobalMemoryStatusEx(&m) ? m.ullAvailPhys : 0; }

// ------------------------------------------------ the model reader thread: a model's mesh list from the game's files
struct Resolved { std::string model; bool ok = false, collide = false; const char* why = ""; std::vector<std::pair<MeshRef, Xf>> parts; };
std::mutex g_askLock;
std::vector<std::string> g_ask; std::vector<Resolved> g_answers; bool g_reading = false;  // under g_askLock

std::wstring GameData() {
    wchar_t exe[MAX_PATH * 4]{}; if (!GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)) - 1)) return {};
    std::wstring p = exe; const auto slash = p.find_last_of(L"\\/"); if (slash == std::wstring::npos) return {};
    return p.substr(0, slash + 1) + L"Data\\";
}
// Every .ba2 in Data: the game's own first, then each plugin's in load order, patches after what they patch.
std::vector<std::wstring> Archives(const std::wstring& data) {
    std::vector<std::string> order{ "starfield", "constellation", "oldmars", "shatteredspace", "sfbgs003", "sfbgs004", "sfbgs006", "sfbgs007", "sfbgs008", "sfbgs00d", "sfbgs047", "sfbgs050", "blueprintships-starfield" };
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        std::ifstream f(std::wstring(local) + L"\\Starfield\\Plugins.txt"); std::string line;
        while (std::getline(f, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.size() < 2 || line[0] != '*') continue;
            std::string stem = roadlearn::Lower(line.substr(1)); const auto dot = stem.find_last_of('.'); if (dot != std::string::npos) stem.resize(dot);
            if (std::find(order.begin(), order.end(), stem) == order.end()) order.push_back(stem);
        }
    }
    CoTaskMemFree(local);
    std::vector<std::pair<std::tuple<int, int, std::wstring>, std::wstring>> ranked;
    WIN32_FIND_DATAW found{};
    const HANDLE h = FindFirstFileW((data + L"*.ba2").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return {};
    do {
        std::wstring low = found.cFileName; for (wchar_t& c : low) c = wchar_t(towlower(c));
        std::string stem; for (const wchar_t c : low) stem += c < 128 ? char(c) : '?';
        stem.resize(stem.size() > 4 ? stem.size() - 4 : 0);
        if (const auto dash = stem.find(" - "); dash != std::string::npos) stem.resize(dash);
        const auto it = std::find(order.begin(), order.end(), stem);
        ranked.push_back({ { it == order.end() ? -1 : int(it - order.begin()), low.find(L"patch") != std::wstring::npos ? 1 : 0, low }, data + found.cFileName });
    } while (FindNextFileW(h, &found));
    FindClose(h);
    std::sort(ranked.begin(), ranked.end());
    std::vector<std::wstring> out; for (auto& r : ranked) out.push_back(r.second);
    return out;
}
struct Found { std::wstring archive; roadlearn::Entry entry; };
std::unordered_map<std::string, Found> FindInArchives(const std::vector<std::wstring>& archives, const std::set<std::string>& wanted) {
    std::unordered_map<std::string, Found> out;
    for (const auto& path : archives) {
        std::ifstream f(path, std::ios::binary); if (!f) continue;
        std::unordered_map<std::string, roadlearn::Entry> here;
        roadlearn::ScanArchive(f, wanted, here);
        for (const auto& [name, e] : here) out[name] = { path, e };
    }
    return out;
}
bool ReadAll(const std::wstring& path, std::uint64_t at, std::size_t size, std::vector<std::uint8_t>& out) {
    std::ifstream f(path, std::ios::binary); if (!f) return false;
    out.resize(size); f.seekg(std::streamoff(at));
    return size && bool(f.read(reinterpret_cast<char*>(out.data()), std::streamsize(size)));
}
void ReadModels() {
    std::vector<std::string> ask;
    try {
        static const std::wstring data = GameData();
        static const std::vector<std::wstring> archives = Archives(data);
        for (;;) {
            { std::lock_guard lk(g_askLock); ask.swap(g_ask); if (ask.empty()) { g_reading = false; return; } }
            std::set<std::string> models(ask.begin(), ask.end());
            const auto packed = FindInArchives(archives, models);
            std::vector<Resolved> out; std::vector<roadlearn::Nif> nifs; std::set<std::string> meshes;
            for (const auto& model : models) {
                Resolved r; r.model = model; roadlearn::Nif nif;
                std::vector<std::uint8_t> bytes, raw;
                const std::wstring loose = data + std::wstring(model.begin(), model.end());
                std::ifstream lf(loose, std::ios::binary);
                if (lf) bytes.assign(std::istreambuf_iterator<char>(lf), std::istreambuf_iterator<char>());
                else if (const auto it = packed.find(model); it != packed.end()) {
                    const auto& e = it->second.entry;
                    if (e.unpacked > (64u << 20) || e.packed > (64u << 20)) r.why = "model_too_big";
                    else if (!e.packed) ReadAll(it->second.archive, e.offset, e.unpacked, bytes);
                    else if (!ReadAll(it->second.archive, e.offset, e.packed, raw) || !roadlearn::Inflate(raw.data(), raw.size(), bytes, e.unpacked)) bytes.clear();
                }
                if (!bytes.empty()) { nif = roadlearn::ReadNif(bytes); r.ok = nif.ok; r.collide = nif.collide; if (!nif.ok) r.why = "model_unread"; }
                else if (!*r.why) r.why = "model_not_found";
                for (const auto& p : nif.parts) meshes.insert(p.mesh);
                out.push_back(std::move(r)); nifs.push_back(std::move(nif));
            }
            const auto held = FindInArchives(archives, meshes);
            for (std::size_t i = 0; i < out.size(); ++i) {
                for (const auto& p : nifs[i].parts) if (const auto it = held.find(p.mesh); it != held.end())
                    out[i].parts.push_back({ MeshRef{ it->second.entry.dir, it->second.entry.file, p.mesh }, p.xf });
                if (out[i].ok && out[i].parts.empty()) { out[i].ok = false; out[i].why = "no_mesh_in_archives"; }
            }
            { std::lock_guard lk(g_askLock); for (auto& r : out) g_answers.push_back(std::move(r)); }
        }
    } catch (const std::exception& e) {
        (void)e;
        FARLOG("OBS system=world.farfetch event=models_unread models=%zu reason=%s", ask.size(), e.what());
        std::lock_guard lk(g_askLock); for (const auto& m : ask) g_answers.push_back({ m, false, false, "reader_failed", {} }); g_reading = false;
    }
}
void AskModel(const std::string& model) {
    std::lock_guard lk(g_askLock);
    g_ask.push_back(model);
    if (!g_reading) { g_reading = true; std::thread(ReadModels).detach(); }
}

// ------------------------------------------------ what is learned
Data g_learned;                       // as kept in the file: its own mesh and base numbers
std::deque<Frame> g_farFrames;        // the same placements as frames of g_data (addresses stay put: Active holds them)
std::map<std::string, std::vector<Place>> g_delta;  // placements not yet in a frame, by world (g_data base numbers)
bool g_learnedRead = false, g_dirty = false, g_rebuild = false;
ULONGLONG g_savedAt = 0;

struct Baked { int base; Xf xf; bool hit; };
std::unordered_map<std::uint64_t, std::vector<Baked>> g_baked;  // the shipped placements of the indexed world, by 100 m cell
std::size_t g_bakedFrames = 0; std::string g_bakedWorld; std::unordered_map<std::string, int> g_baseByName; int g_bakedUnplaced = 0;

struct Kind { int state = 0; int base = -1; std::string name, model; };  // 0 not a road piece, 1 g_data base, 2 its model is being read
std::unordered_map<std::uint32_t, Kind> g_kinds;                         // by base form id (this session)
struct Waits { std::string model; Xf xf; };
struct CellJob { std::string world; int x, y; bool attached; std::vector<Place> places; std::vector<Waits> waits; };  // places: g_learned bases
std::vector<CellJob> g_jobs;
std::unordered_map<std::string, std::unordered_set<std::uint64_t>> g_fetched, g_seenAttached;

struct Stats { int asked = 0, got = 0, none = 0, refs = 0, pieces = 0, matched = 0, expected = 0, turned = 0, waiting = 0, edids = 0, models = 0; double ms = 0, worst = 0; std::map<int, int> baseTypes; };
struct Screen { bool up = false, planned = false, told = false; ULONGLONG steady = 0; uptr ws = 0; std::string world; std::vector<roadlearn::Cell> cells; std::size_t next = 0; int asked = 0; double ms = 0; Stats stats; } g_screen;
int g_cellFaults = 0; bool g_cellCodeChecked = false, g_cellCodeOk = false; ULONGLONG g_attachedAt = 0; unsigned g_attachedCursor = 0;

std::wstring LearnedFile() { return fvopaths::File(L"FlyingVehicleOverhaul.learnedroads"); }
void Grow() {  // g_lock held: meshes were added to g_data
    g_world.Grow(g_data.meshes.size());
    g_shapes.resize(g_data.meshes.size());
}
int ToData(const Data& from, int base) { std::unique_lock lk(g_lock); const int b = roadlearn::TakeBase(g_data, from, base); Grow(); return b; }
void FramesFromLearned() {
    for (const auto& f : g_learned.frames) {
        Frame nf; nf.city = "learned"; nf.world = f.world;
        for (const auto& p : f.places) nf.places.push_back({ ToData(g_learned, p.base), p.xf });
        if (!nf.places.empty()) g_farFrames.push_back(std::move(nf));
    }
}
void ReadLearned() {
    g_learnedRead = true;
    for (std::size_t i = 0; i < g_data.bases.size(); ++i) g_baseByName.emplace(g_data.bases[i].name, int(i));
    std::ifstream f(LearnedFile()); if (!f) return;
    std::string why; bool ok = false;
    try { ok = Parse(f, g_learned, why); } catch (const std::exception& e) { why = e.what(); g_learned = Data{}; }
    f.close();
    if (!ok) {  // kept for the user, never written over
        MoveFileExW(LearnedFile().c_str(), (LearnedFile() + L".damaged").c_str(), MOVEFILE_REPLACE_EXISTING);
        logger::Write("OBS system=world.farfetch event=learned_unread at=\"%s\" reason=file_damaged_set_aside", why.c_str()); return;
    }
    FramesFromLearned();
    FARLOG("OBS system=world.farfetch event=learned_read meshes=%zu bases=%zu worlds=%zu", g_learned.meshes.size(), g_learned.bases.size(), g_learned.frames.size());
}
void SaveLearned() {
    if (!g_dirty || LearnedFile().empty()) return;
    g_savedAt = GetTickCount64();
    const std::wstring temp = LearnedFile() + L".new";
    { std::ofstream f(temp, std::ios::trunc); if (!f) return; roadlearn::Write(f, g_learned); if (!f.flush()) return; }
    if (MoveFileExW(temp.c_str(), LearnedFile().c_str(), MOVEFILE_REPLACE_EXISTING)) g_dirty = false;
}
// Only the shipped cities are indexed, so only they call for a new index; a learned frame does not (2026-12-24: 40 learned
// frames re-indexed 13,000 placements 40 times).
std::size_t ShippedActive() { std::size_t n = 0; for (const auto& a : g_active) if (a->frame->city != "learned") ++n; return n; }
void IndexBaked(const std::string& world) {
    g_bakedWorld = world; g_bakedFrames = ShippedActive(); g_baked.clear(); g_bakedUnplaced = 0;
    ReadShifts();
    for (const auto& f : g_data.frames) {
        const float* shift = nullptr;
        if (!f.world.empty()) { if (_stricmp(f.world.c_str(), world.c_str()) != 0) continue; shift = f.shift; }
        else if (const auto it = g_shifts.find(f.city + " " + world); it != g_shifts.end()) shift = it->second.data();
        else { ++g_bakedUnplaced; continue; }
        for (const auto& p : f.places) {
            Baked b{ p.base, p.xf, false }; for (int q = 0; q < 3; ++q) b.xf.t[q] += shift[q];
            g_baked[roadlearn::CellKey(roadlearn::CellOf(b.xf.t[0]), roadlearn::CellOf(b.xf.t[1]))].push_back(b);
        }
    }
}
// The shipped placement this reference is (within 0.2 m, and the same base or the same turn), marked as found.
bool MatchBaked(const Xf& xf, int base, int& matchedBase, bool& turned) {
    turned = false;
    for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
        const int x = roadlearn::CellOf(xf.t[0] + dx * 0.2), y = roadlearn::CellOf(xf.t[1] + dy * 0.2);
        const auto it = g_baked.find(roadlearn::CellKey(x, y)); if (it == g_baked.end()) continue;
        for (auto& b : it->second) {
            if (!roadlearn::SameSpot(b.xf.t, xf.t)) continue;
            const bool turn = roadlearn::SameTurn(b.xf, xf);
            if (b.base != base && !turn) { turned = true; continue; }
            b.hit = true; matchedBase = b.base; return true;
        }
    }
    return false;
}
void Commit(CellJob& job) {
    auto& frame = roadlearn::WorldFrame(g_learned, job.world);
    roadlearn::Change change;
    if (job.attached) change = roadlearn::ReplaceCell(frame, job.x, job.y, job.places);
    else {  // a fetched cell only adds: its list may hold less than the attached cell's
        for (const auto& p : job.places) {
            bool have = false;
            for (const auto& o : frame.places) if (o.base == p.base && roadlearn::SameSpot(o.xf.t, p.xf.t) && roadlearn::SameTurn(o.xf, p.xf)) { have = true; break; }
            if (!have) { frame.places.push_back(p); change.added.push_back(p); }
        }
    }
    if (change.removed) g_rebuild = true;
    if (change.removed || !change.added.empty()) g_dirty = true;
    for (const auto& p : change.added) g_delta[job.world].push_back({ ToData(g_learned, p.base), p.xf });
}
int LearnedBase(int dataBase) { return roadlearn::TakeBase(g_learned, g_data, dataBase); }
// One cell's references: the road pieces the shipped file does not place are collected for it.
std::uint8_t TypeByte(uptr form) { __try { return *reinterpret_cast<const std::uint8_t*>(form + 0x2E); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void ScanCell(uptr cell, int cx, int cy, const std::string& world, bool attached, Stats& s) {
    static std::vector<uptr> refs; refs.clear(); refs.reserve(4096);
    RefCollect collect{ RefCollect::kVtbl, &refs };
    if (!EachRef(cell, &collect)) return;
    s.refs += int(refs.size());
    if (refs.empty()) return;  // nothing listed says nothing about the cell
    const auto key = roadlearn::CellKey(cx, cy);
    if (const auto it = g_baked.find(key); it != g_baked.end()) for (auto& b : it->second) b.hit = false;
    CellJob job{ world, cx, cy, attached, {}, {} };
    for (const uptr ref : refs) {
        RefRead r{};
        if (!ReadRef(ref, r) || (r.flags & (0x20 | 0x800)) || r.type == 0x4B) continue;  // deleted, disabled, an actor
        const Xf xf = roadlearn::RefXf(r.rot, r.scale * 0.01, r.pos);
        auto [it, fresh] = g_kinds.try_emplace(r.formId);
        Kind& kind = it->second;
        if (fresh) {
            char edid[200]{}, model[260]{};
            const bool hasEdid = EditorIdOf(r.base, edid, sizeof edid), hasModel = ModelOf(r.base, model, sizeof model);
            s.edids += hasEdid; s.models += hasModel;
            ++s.baseTypes[TypeByte(r.base)];
            if (hasModel) kind.model = roadlearn::ModelPath(model);
            kind.name = hasEdid ? std::string(edid) : roadlearn::Stem(kind.model);
            if (const auto named = hasEdid ? g_baseByName.find(kind.name) : g_baseByName.end(); named != g_baseByName.end()) { kind.state = 1; kind.base = named->second; }
            else if (hasModel && roadlearn::RoadName(kind.name)) { kind.state = 2; AskModel(kind.model); }
        }
        int baked = -1; bool turned = false;
        const bool matched = MatchBaked(xf, kind.state == 1 ? kind.base : -1, baked, turned);
        if (turned) ++s.turned;
        if (matched) { if (kind.state != 1) { kind.state = 1; kind.base = baked; } continue; }  // the shipped file has it
        if (kind.state == 1) { job.places.push_back({ LearnedBase(kind.base), xf }); ++s.pieces; }
        else if (kind.state == 2) { job.waits.push_back({ kind.model, xf }); ++s.waiting; }
    }
    if (const auto it = g_baked.find(key); it != g_baked.end()) for (const auto& b : it->second) { ++s.expected; if (b.hit) ++s.matched; }
    if (job.waits.empty()) Commit(job); else g_jobs.push_back(std::move(job));
}
void TakeAnswers() {
    std::vector<Resolved> answers;
    { std::lock_guard lk(g_askLock); answers.swap(g_answers); }
    if (answers.empty()) return;
    for (const auto& a : answers) {
        FARLOG("OBS system=world.farfetch event=model ok=%d collision=%d parts=%zu reason=%s model=%s", a.ok, a.collide, a.parts.size(), a.ok ? "meshes_listed" : a.why, a.model.c_str());
        for (auto& [id, kind] : g_kinds) {
            if (kind.state != 2 || kind.model != a.model) continue;
            kind.state = 0;
            if (!a.ok || (!a.collide && (!roadlearn::Roadish(kind.name) || roadlearn::Undrawn(kind.name)))) continue;  // drawn only: a named road
            Data one; Base base; base.name = roadlearn::Token(kind.name);
            for (const auto& [mesh, xf] : a.parts) base.parts.push_back({ roadlearn::MeshIndex(one, mesh.dir, mesh.file, mesh.path), xf });
            one.bases.push_back(std::move(base));
            kind.base = ToData(one, 0); kind.state = 1;
        }
    }
    std::vector<CellJob> left;
    for (auto& job : g_jobs) {
        std::vector<Waits> still;
        for (auto& w : job.waits) {
            const Kind* kind = nullptr; bool pending = false;
            for (const auto& [id, k] : g_kinds) if (k.model == w.model) { if (k.state == 2) pending = true; else if (k.state == 1) kind = &k; }
            if (kind) job.places.push_back({ LearnedBase(kind->base), w.xf });
            else if (pending) still.push_back(w);
        }
        job.waits = std::move(still);
        if (job.waits.empty()) Commit(job); else left.push_back(std::move(job));
    }
    g_jobs = std::move(left);
}
bool CellCodeOk() {
    if (g_cellCodeChecked) return g_cellCodeOk;
    g_cellCodeChecked = true;
    static const std::uint8_t load[16]{ 0x48,0x8b,0xc4,0x4c,0x89,0x40,0x18,0x48,0x89,0x50,0x10,0x48,0x89,0x48,0x08,0x55 };
    g_cellCodeOk = Same(game::Base() + kCellLoadRva, load);
    if (!g_cellCodeOk) logger::Write("OBS system=world.farfetch event=off reason=game_code_differs");
    return g_cellCodeOk;
}
// The cells of every route of this world that have not been fetched this session: those under the lines first, then those round them.
void PlanCells(const std::string& world) {
    g_screen.cells.clear(); g_screen.next = 0;
    std::vector<roadlearn::Cell> core, ring; std::unordered_set<std::uint64_t> seen;
    int routes = 0;
    try {
        trafficdata::Data d;
        for (const auto& e : std::filesystem::directory_iterator(trafficprofile::Routes())) {
            if (!e.is_regular_file() || e.path().extension() != ".ini") continue;
            std::ifstream f(e.path(), std::ios::binary); if (!f) continue;
            std::ostringstream text; text << f.rdbuf();
            trafficdata::Read(text.str(), e.path().filename().string(), d);
        }
        trafficdata::PreferEditor(d);
        for (const auto& r : d.routes) if (trafficdata::SameWorld(d, r.world, world)) { ++routes; roadlearn::RouteCells(r.points, r.closed, core, ring, seen); }
    } catch (const std::exception& e) { (void)e; FARLOG("OBS system=world.farfetch event=routes_unread reason=%s", e.what()); }
    const auto& done = g_fetched[world];
    for (const auto* list : { &core, &ring }) for (const auto& c : *list) if (!done.count(roadlearn::CellKey(c.x, c.y))) g_screen.cells.push_back(c);
    FARLOG("OBS system=world.farfetch event=planned world=%s routes=%d route_cells=%zu ring_cells=%zu to_ask=%zu shipped_cities_unplaced=%d free_mb=%llu",
        world.c_str(), routes, core.size(), ring.size(), g_screen.cells.size(), g_bakedUnplaced, FreeRam() >> 20);
}
void EndScreen(const char* why) {
    (void)why;
    const Stats& s = g_screen.stats;
    if (!g_screen.told && !g_screen.planned) {
        FARLOG("OBS system=world.farfetch event=screen_skipped reason=player_cell_not_steady_in_an_exterior_world free_mb=%llu", FreeRam() >> 20);
        g_screen.told = true;
    }
    if (!g_screen.told && g_screen.planned) {
        std::string types; for (const auto& [type, n] : s.baseTypes) { char t[32]; std::snprintf(t, sizeof t, "%02X:%d;", type, n); types += t; }
        FARLOG("OBS system=world.farfetch event=screen_done world=%s reason=%s asked=%d loaded=%d none=%d left=%zu total_ms=%.1f worst_cell_ms=%.1f refs=%d pieces_new=%d waiting_models=%d "
            "matched_baked=%d expected_baked=%d same_spot_other_turn=%d bases_with_edid=%d bases_with_model=%d base_types=%s free_mb=%llu",
            g_screen.world.c_str(), why, s.asked, s.got, s.none, g_screen.cells.size() - g_screen.next, s.ms, s.worst, s.refs, s.pieces, s.waiting,
            s.matched, s.expected, s.turned, s.edids, s.models, types.c_str(), FreeRam() >> 20);
        g_screen.told = true;
    }
    SaveLearned();
}
void Fetch(ULONGLONG now) {
    char world[256]{};
    const uptr mine = PlayerCell(); CellRead at{};
    if (!mine || !ReadCell(mine, at) || (at.flags & 1) || at.state != 10 || !at.ws || !FVO_WorldName(world, sizeof world)) { g_screen.steady = 0; return; }
    if (g_screen.ws != at.ws || g_screen.world != world) { g_screen.ws = at.ws; g_screen.world = world; g_screen.steady = now; g_screen.planned = false; return; }
    if (!g_screen.steady) g_screen.steady = now;
    if (now - g_screen.steady < kSteadyFor || g_cellFaults >= kCellFaults || !CellCodeOk()) return;
    if (!g_screen.planned) { g_screen.planned = true; g_screen.told = false; IndexBaked(g_screen.world); PlanCells(g_screen.world); }
    LARGE_INTEGER q{}, start{}, a{}, b{}; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&start);
    auto ms = [&](const LARGE_INTEGER& x, const LARGE_INTEGER& y) { return 1000.0 * double(y.QuadPart - x.QuadPart) / double(q.QuadPart); };
    Stats& s = g_screen.stats;
    while (g_screen.next < g_screen.cells.size()) {
        if (g_screen.asked >= kScreenCells) { EndScreen("cell_cap"); return; }
        if (g_screen.ms >= kScreenBudgetMs) { EndScreen("time_budget"); return; }
        const unsigned long long free = FreeRam();
        if (free < kFreeFloor) { EndScreen("free_ram_under_1gb"); return; }
        if (!ScreenUp()) return;
        const roadlearn::Cell c = g_screen.cells[g_screen.next++];
        const int before[4]{ s.refs, s.pieces, s.matched, s.expected };
        bool fault = false;
        QueryPerformanceCounter(&a);
        const uptr cell = LoadCell(g_screen.ws, c.x, c.y, fault);
        ++g_screen.asked; ++s.asked;
        CellRead got{};
        const bool read = cell && ReadCell(cell, got) && !(got.flags & 1);
        if (read) {
            ++s.got; ScanCell(cell, c.x, c.y, g_screen.world, false, s);
            if (s.refs != before[0]) g_fetched[g_screen.world].insert(roadlearn::CellKey(c.x, c.y));  // nothing listed: asked again next screen
        }
        else ++s.none;
        QueryPerformanceCounter(&b);
        const double took = ms(a, b); g_screen.ms += took; s.ms += took; if (took > s.worst) s.worst = took;
        FARLOG("OBS system=world.farfetch event=cell grid=%d,%d got=%d fault=%d state=%d cell_grid=%d,%d ms=%.2f refs=%d pieces_new=%d matched_baked=%d expected_baked=%d free_mb=%llu",
            c.x, c.y, read, fault, int(got.state), got.x, got.y, took, s.refs - before[0], s.pieces - before[1], s.matched - before[2], s.expected - before[3], free >> 20);
        if (fault && ++g_cellFaults >= kCellFaults) { logger::Write("OBS system=world.farfetch event=off reason=cell_loader_faults"); EndScreen("loader_faults"); return; }
        if (ms(start, b) >= kScreenFrameMs) return;
    }
    EndScreen("all_asked");
}
// In play: one attached cell at a time, each once a session.
void ReadAttached(ULONGLONG now) {
    if (now < g_attachedAt) return;
    g_attachedAt = now + kAttachedEvery;
    char world[256]{}; if (!FVO_WorldName(world, sizeof world) || g_name != world) return;  // after this world's cities are placed
    if (g_bakedWorld != world || g_bakedFrames != ShippedActive()) IndexBaked(world);
    const unsigned size = runtimecells::GridSize();
    for (unsigned n = 0; n < size; ++n) {
        const unsigned i = g_attachedCursor++ % size;
        const uptr cell = runtimecells::Cell(i, runtimecells::Policy::AttachedCell);
        CellRead c{};
        if (!cell || !ReadCell(cell, c) || !c.grid) continue;
        if (!g_seenAttached[world].insert(roadlearn::CellKey(c.x, c.y)).second) continue;
        Stats s;
        ScanCell(cell, c.x, c.y, world, true, s);
        if (s.pieces || s.waiting || s.expected)
            FARLOG("OBS system=world.farfetch event=attached world=%s grid=%d,%d refs=%d pieces_new=%d waiting_models=%d matched_baked=%d expected_baked=%d", world, c.x, c.y, s.refs, s.pieces, s.waiting, s.matched, s.expected);
        return;
    }
}
void Learn() {  // the frame task's thread, loading screen or not
    if (!g_learnedRead) ReadLearned();
    TakeAnswers();
    const ULONGLONG now = GetTickCount64();
    if (ScreenUp()) {
        if (!g_screen.up) { g_screen = Screen{}; g_screen.up = true; }
        Fetch(now);
    } else {
        if (g_screen.up) { EndScreen("screen_closed"); g_screen = Screen{}; }
        ReadAttached(now);
    }
    if (g_rebuild) { g_rebuild = false; Restart(); g_farFrames.clear(); g_delta.clear(); FramesFromLearned(); }
    for (auto& [world, places] : g_delta) {
        if (places.empty()) continue;
        Frame f; f.city = "learned"; f.world = world; f.places = std::move(places); places.clear();
        g_farFrames.push_back(std::move(f)); g_anchorAt = 0;
    }
    if (g_dirty && now - g_savedAt >= kSaveEvery && !g_screen.up) SaveLearned();
}
#undef FARLOG
