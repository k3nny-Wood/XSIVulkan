#include "render_stall.h"
#include <windows.h>
#include <intrin.h>
#include <process.h>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace {

// rendercore.dll of Softimage 2015 SP2: where its routines that start and stop the render thread return to after the
// calls that matter here, the thread's own routine, and where the object keeps the running thread's handle.
constexpr uint32_t kAfterStart = 0x46C39;   // after _beginthreadex
constexpr uint32_t kThreadRoutine = 0x472F0;
constexpr size_t kThreadHandle = 0x150;
constexpr uint32_t kAfterQuit = 0x46CFC;   // after SetEvent(quit)
constexpr uint32_t kAfterWait = 0x46D52;   // after WaitForSingleObject(thread, INFINITE)
constexpr DWORD kFirstWait = 500, kNextWait = 200;   // ms before the signal is sent (again)

using SetEventFn = BOOL(WINAPI*)(HANDLE);
using WaitFn = DWORD(WINAPI*)(HANDLE, DWORD);
using ThreadRoutine = unsigned(__stdcall*)(void*);
using StartFn = uintptr_t(__cdecl*)(void*, unsigned, ThreadRoutine, void*, unsigned, unsigned*);

const uint8_t* g_base = nullptr;
void** g_setSlot = nullptr;
void** g_waitSlot = nullptr;
void** g_startSlot = nullptr;
StartFn g_start = nullptr;
std::atomic<int> g_refused{0};
SetEventFn g_set = nullptr;
WaitFn g_wait = nullptr;
std::atomic<int> g_stalls{0}, g_signals{0}, g_milliseconds{0};
thread_local HANDLE t_quit = nullptr;   // the stop routine signals and waits on one thread

BOOL WINAPI Signal(HANDLE event) {
    if (static_cast<const uint8_t*>(_ReturnAddress()) == g_base + kAfterQuit) t_quit = event;
    return g_set(event);
}

DWORD WINAPI Wait(HANDLE handle, DWORD milliseconds) {
    if (static_cast<const uint8_t*>(_ReturnAddress()) != g_base + kAfterWait || milliseconds != INFINITE || !t_quit) return g_wait(handle, milliseconds);
    const HANDLE quit = t_quit;
    t_quit = nullptr;
    const ULONGLONG start = GetTickCount64();
    DWORD result = g_wait(handle, kFirstWait);
    int sent = 0;
    while (result == WAIT_TIMEOUT) {
        g_set(quit);
        ++sent;
        result = g_wait(handle, kNextWait);
    }
    if (sent) {
        ResetEvent(quit);   // a signal nobody took would end the next render thread as soon as it starts
        ++g_stalls;
        g_signals += sent;
        g_milliseconds += int(GetTickCount64() - start);
    }
    return result;
}

// The render core holds the object's lock around this call and stores what it returns as the running thread.
uintptr_t __cdecl Begin(void* security, unsigned stack, ThreadRoutine routine, void* object, unsigned flags, unsigned* id) {
    if (static_cast<const uint8_t*>(_ReturnAddress()) == g_base + kAfterStart && reinterpret_cast<const uint8_t*>(routine) == g_base + kThreadRoutine && object) {
        const HANDLE running = *reinterpret_cast<const HANDLE*>(static_cast<const uint8_t*>(object) + kThreadHandle);
        if (running && WaitForSingleObject(running, 0) == WAIT_TIMEOUT) {
            ++g_refused;
            return reinterpret_cast<uintptr_t>(running);   // it takes the queued work: the caller has signalled it
        }
    }
    return g_start(security, stack, routine, object, flags, id);
}

// The import table slot through which `module` calls `name`.
void** Slot(const uint8_t* module, const char* name) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(module + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress) return nullptr;
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(module + directory.VirtualAddress); d->Name; ++d) {
        if (!d->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(module + d->OriginalFirstThunk);
        auto* slots = reinterpret_cast<const IMAGE_THUNK_DATA*>(module + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* by = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(module + names->u1.AddressOfData);
            if (!strcmp(reinterpret_cast<const char*>(by->Name), name)) return reinterpret_cast<void**>(const_cast<IMAGE_THUNK_DATA*>(slots));
        }
    }
    return nullptr;
}

// Whether the code just before `after` is a call through `slot` (FF 15 disp32).
bool CallsThrough(const uint8_t* module, uint32_t after, void** slot) {
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(module + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
    if (after > nt->OptionalHeader.SizeOfImage) return false;
    const uint8_t* call = module + after - 6;
    int32_t displacement = 0;
    std::memcpy(&displacement, call + 2, 4);
    return call[0] == 0xFF && call[1] == 0x15 && module + after + displacement == reinterpret_cast<const uint8_t*>(slot);
}

bool Write(void** slot, void* value) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

}  // namespace

bool RenderStallInstall(const char** why) {
    if (why) *why = nullptr;
    if (g_base) return true;
    const auto* module = reinterpret_cast<const uint8_t*>(GetModuleHandleW(L"rendercore.dll"));
    if (!module) return false;
    void** set = Slot(module, "SetEvent");
    void** wait = Slot(module, "WaitForSingleObject");
    void** begin = Slot(module, "_beginthreadex");
    if (!set || !wait || !begin || !CallsThrough(module, kAfterQuit, set) || !CallsThrough(module, kAfterWait, wait) || !CallsThrough(module, kAfterStart, begin)) {
        if (why) *why = "this version of rendercore.dll is not the one the workaround was made for";
        return false;
    }
    g_set = reinterpret_cast<SetEventFn>(*set);
    g_wait = reinterpret_cast<WaitFn>(*wait);
    g_start = reinterpret_cast<StartFn>(*begin);
    g_setSlot = set; g_waitSlot = wait; g_startSlot = begin;
    g_base = module;
    if (!Write(begin, reinterpret_cast<void*>(&Begin)) || !Write(set, reinterpret_cast<void*>(&Signal)) || !Write(wait, reinterpret_cast<void*>(&Wait))) {
        RenderStallRemove();
        if (why) *why = "the render core's import table could not be written";
        return false;
    }
    return true;
}

void RenderStallRemove() {
    if (!g_base) return;
    // (if the render core was unloaded there is nothing to put back; if someone else redirected a slot after us, it stays)
    if (reinterpret_cast<const uint8_t*>(GetModuleHandleW(L"rendercore.dll")) == g_base) {
        if (*g_setSlot == reinterpret_cast<void*>(&Signal)) Write(g_setSlot, reinterpret_cast<void*>(g_set));
        if (*g_waitSlot == reinterpret_cast<void*>(&Wait)) Write(g_waitSlot, reinterpret_cast<void*>(g_wait));
        if (*g_startSlot == reinterpret_cast<void*>(&Begin)) Write(g_startSlot, reinterpret_cast<void*>(g_start));
    }
    g_base = nullptr;
}

RenderStallCounts RenderStallTake() {
    RenderStallCounts c;
    c.refused = g_refused.exchange(0);
    c.stalls = g_stalls.exchange(0);
    c.signals = g_signals.exchange(0);
    c.seconds = g_milliseconds.exchange(0) / 1000.0;
    return c;
}
