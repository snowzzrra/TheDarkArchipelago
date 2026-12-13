#include <windows.h>
#include <cwchar>

namespace maykr { void start(); }

namespace {
HMODULE self;

HMODULE system_winmm() {
    wchar_t path[MAX_PATH];
    const auto n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n >= MAX_PATH || wcscat_s(path, L"\\winmm.dll")) return nullptr;
    const auto dll = LoadLibraryW(path);
    return dll != self ? dll : nullptr;
}

FARPROC resolve(const char* name) {
    static const auto dll = system_winmm();
    return dll ? GetProcAddress(dll, name) : nullptr;
}

template<class T> T forward(const char* name) {
    return reinterpret_cast<T>(resolve(name));
}

DWORD WINAPI worker(void*) {
    wchar_t path[32768];
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) return 0;
    auto name = wcsrchr(path, L'\\');
    if (name && !_wcsicmp(name + 1, L"DOOMTheDarkAges.exe")) maykr::start();
    return 0;
}
}

extern "C" __declspec(dllexport) UINT WINAPI timeBeginPeriod(UINT period) {
    static const auto fn = forward<decltype(&timeBeginPeriod)>("timeBeginPeriod");
    return fn ? fn(period) : 97;
}
extern "C" __declspec(dllexport) UINT WINAPI timeEndPeriod(UINT period) {
    static const auto fn = forward<decltype(&timeEndPeriod)>("timeEndPeriod");
    return fn ? fn(period) : 97;
}
extern "C" __declspec(dllexport) UINT WINAPI timeGetDevCaps(void* caps, UINT size) {
    static const auto fn = forward<decltype(&timeGetDevCaps)>("timeGetDevCaps");
    return fn ? fn(caps, size) : 97;
}
extern "C" __declspec(dllexport) DWORD WINAPI timeGetTime() {
    static const auto fn = forward<decltype(&timeGetTime)>("timeGetTime");
    return fn ? fn() : GetTickCount();
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        self = module;
        HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
