#include "../src/memwatch.h"
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
volatile float g_car[4];
std::atomic<int> g_go{ 0 };
__declspec(noinline) void MoveCar(float x) { g_car[0] = x; }
DWORD WINAPI Mover(void*) { while (g_go.load() == 0) Sleep(1); MoveCar(5.0f); return 0; }
int main() {
	int bad = 0;
	const auto check = [&](bool ok, const char* what) { if (!ok) { ++bad; std::printf("FAIL %s\n", what); } };
	const HANDLE t = CreateThread(nullptr, 0, &Mover, nullptr, 0, nullptr);
	check(memwatch::Start(), "starts");
	const std::uintptr_t want[memwatch::kSlots] = { reinterpret_cast<std::uintptr_t>(&g_car[0]) };
	const unsigned before = memwatch::Applied();
	memwatch::Watch(want);
	for (int i = 0; i < 300 && memwatch::Applied() == before; ++i) Sleep(10);
	Sleep(50);
	g_go = 1; WaitForSingleObject(t, 5000);
	memwatch::Hit h;
	check(memwatch::Pop(h), "another thread's write is recorded");
	check(h.address == want[0], "at the watched spot");
	float value; std::memcpy(&value, &h.value, 4);
	check(value == 5.0f, "with the value written");
	const auto at = h.frames[0], fn = reinterpret_cast<std::uint64_t>(&MoveCar);
	check(at && h.frames[1], "with the writer and its caller");
	std::printf("writer %llx MoveCar %llx\n", static_cast<unsigned long long>(at), static_cast<unsigned long long>(fn));
	const std::uintptr_t none[memwatch::kSlots] = {};
	const unsigned was = memwatch::Applied();
	memwatch::Watch(none);
	for (int i = 0; i < 300 && memwatch::Applied() == was; ++i) Sleep(10);
	MoveCar(6.0f);
	std::printf(bad ? "memwatch: %d FAILED\n" : "memwatch: ok\n", bad);
	return bad != 0;
}
