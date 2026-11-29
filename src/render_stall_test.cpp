// Calls the installed render core's own routines that start and stop its render thread. Without the workaround, starting
// twice gives two threads and the stop never returns, as when Softimage froze; with it there is one thread and the stop
// returns. Also the fallback, with two threads made here. Needs Softimage 2015 SP2.
//     render_stall_test.exe "C:\Program Files\Autodesk\Softimage 2015 SP2\Application\bin"
#include <windows.h>
#include <process.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include "render_stall.h"

namespace {

constexpr uint32_t kStopRoutine = 0x46CA0, kStartRoutine = 0x46B60;
int g_failures = 0;
void Check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

using Constructor = void(*)(void*);
using Stop = void(*)(void*);
const uint8_t* g_core = nullptr;
Constructor g_section = nullptr;

// What a render thread does while it has nothing to render: wait for "quit" or "more work", and leave on "quit".
struct Worker { HANDLE quit, work; };
unsigned __stdcall Render(void* p) {
    const Worker* w = static_cast<Worker*>(p);
    const HANDLE both[2] = {w->quit, w->work};
    while (WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0) {}
    return 0;
}
HANDLE Start(Worker& w) {
    const HANDLE thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Render, &w, 0, nullptr));
    Sleep(100);   // until it waits: Windows hands a signal to the longest waiting thread
    return thread;
}

unsigned __stdcall CallStop(void* object) { reinterpret_cast<Stop>(const_cast<uint8_t*>(g_core) + kStopRoutine)(object); return 0; }

// One pause of the render core with `others` older threads on the same signal. true: it returned within `limit` ms.
bool Pause(int others, DWORD limit, DWORD* took, bool* leftSignalled) {
    alignas(16) static uint8_t objects[8][0x400];
    static int next = 0;
    uint8_t* object = objects[next++];   // never reused: a stuck call keeps using its own
    static Worker workers[8];
    Worker& w = workers[next - 1];
    w = Worker{CreateEventW(nullptr, FALSE, FALSE, nullptr), CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    g_section(object + 0x178);
    for (int i = 0; i < others; ++i) Start(w);
    const HANDLE current = Start(w);
    HANDLE copy = nullptr;   // the routine closes the handle it waits on
    DuplicateHandle(GetCurrentProcess(), current, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS);
    *reinterpret_cast<HANDLE*>(object + 0x150) = current;
    *reinterpret_cast<HANDLE*>(object + 0x1B0) = w.quit;
    *reinterpret_cast<HANDLE*>(object + 0x1B8) = w.work;
    const ULONGLONG start = GetTickCount64();
    const HANDLE caller = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, CallStop, object, 0, nullptr));
    const bool done = WaitForSingleObject(caller, limit) == WAIT_OBJECT_0;
    if (took) *took = DWORD(GetTickCount64() - start);
    if (done) Check(WaitForSingleObject(copy, 0) == WAIT_OBJECT_0, "the thread it waited for has ended");
    if (leftSignalled) *leftSignalled = WaitForSingleObject(w.quit, 0) == WAIT_OBJECT_0;
    return done;
}

using StartRoutine = void(*)(void*, uint8_t);

struct Started { DWORD first = 0, second = 0; bool stopped = false; };
// The render core's start routine twice on one object, then its stop routine.
Started StartTwice() {
    alignas(16) static uint8_t objects[8][0x400];
    static int next = 0;
    uint8_t* object = objects[next++];
    g_section(object + 0x178);
    *reinterpret_cast<HANDLE*>(object + 0x1B0) = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    *reinterpret_cast<HANDLE*>(object + 0x1B8) = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const StartRoutine start = reinterpret_cast<StartRoutine>(const_cast<uint8_t*>(g_core) + kStartRoutine);
    auto running = [&] { return *reinterpret_cast<HANDLE*>(object + 0x150); };
    Started s;
    start(object, 1);
    s.first = running() ? GetThreadId(running()) : 0;
    Sleep(300);   // until it waits
    start(object, 1);
    s.second = running() ? GetThreadId(running()) : 0;
    Sleep(300);
    const HANDLE caller = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, CallStop, object, 0, nullptr));
    s.stopped = WaitForSingleObject(caller, 3000) == WAIT_OBJECT_0;
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: render_stall_test <Softimage Application\\bin>\n"); return 2; }
    const std::string bin = argv[1];
    SetDllDirectoryA(bin.c_str());
    const HMODULE core = LoadLibraryExA((bin + "\\rendercore.dll").c_str(), nullptr, 0);
    if (!core) { printf("rendercore.dll could not be loaded (%lu); add the bin folder to PATH\n", GetLastError()); return 2; }
    g_core = reinterpret_cast<const uint8_t*>(core);
    g_section = reinterpret_cast<Constructor>(GetProcAddress(GetModuleHandleW(L"sialloc.dll"), "??0CSICriticalSection@@QEAA@XZ"));
    if (!g_section) { printf("the critical section constructor was not found\n"); return 2; }

    DWORD took = 0;
    bool left = false;
    Started s = StartTwice();
    Check(s.first && s.second && s.first != s.second, "start routine twice, as Softimage: two render threads");
    Check(!s.stopped, "  and the stop routine never returns (the freeze)");
    Check(Pause(0, 3000, &took, nullptr) && took < 400, "one thread, as Softimage: the pause returns at once");
    Check(!Pause(1, 3000, &took, nullptr), "two threads, as Softimage: the pause never returns (the freeze)");

    const char* why = nullptr;
    Check(RenderStallInstall(&why), why ? why : "the workaround installs");
    s = StartTwice();
    Check(s.first && s.first == s.second, "start routine twice, workaround: one render thread");
    Check(s.stopped, "  and the stop routine returns");
    RenderStallCounts counts = RenderStallTake();
    Check(counts.refused == 1 && counts.stalls == 0, "  reported: one thread not started, no signal sent again");
    Check(StartTwice().stopped, "again on another object: returns");
    RenderStallTake();
    Check(Pause(0, 3000, &took, nullptr) && took < 400, "one thread, workaround: returns at once");
    Check(RenderStallTake().stalls == 0, "no signal was sent again");
    Check(Pause(1, 5000, &took, &left), "two threads, workaround: the pause returns");
    printf("      after %lu ms\n", took);
    Check(!left, "no signal is left over");
    counts = RenderStallTake();
    Check(counts.stalls == 1 && counts.signals == 1, "reported once, one signal sent again");
    Check(Pause(3, 5000, &took, &left) && !left, "four threads, workaround: the pause returns");
    printf("      after %lu ms\n", took);
    counts = RenderStallTake();
    Check(counts.stalls == 1 && counts.signals == 3, "three signals sent again");

    RenderStallRemove();
    Check(!Pause(1, 3000, &took, nullptr), "removed: Softimage's own behaviour is back");
    printf(g_failures ? "render stall test FAILED (%d)\n" : "render stall test OK\n", g_failures);
    fflush(stdout);
    ExitProcess(g_failures ? 1 : 0);   // some threads are stuck on purpose
}
