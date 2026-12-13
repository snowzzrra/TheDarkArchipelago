#define _WINMM_
#include <windows.h>
#include <mmsystem.h>
#include <cwchar>
#include <iterator>

namespace maykr { void start() noexcept; }

namespace {
HMODULE self;

HMODULE system_winmm() {
    wchar_t path[MAX_PATH];
    const auto n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n + std::size(L"\\winmm.dll") > MAX_PATH) return nullptr;
    wcscat_s(path, L"\\winmm.dll");
    const auto dll = LoadLibraryW(path);
    return dll != self ? dll : nullptr;
}

FARPROC resolve(const char* name) {
    static const auto dll = system_winmm();
    return dll ? GetProcAddress(dll, name) : nullptr;
}

DWORD WINAPI worker(void*) {
    maykr::start();
    return 0;
}
}

// idTechLauncher and the Steam client import WinMM from the game folder too.
#define WINMM_PROXY(type, name, params, args, fallback) \
    __pragma(comment(linker, "/export:" #name)) \
    extern "C" type WINAPI name params { \
        static const auto fn = reinterpret_cast<decltype(&name)>(resolve(#name)); \
        return fn ? fn args : fallback; \
    }

WINMM_PROXY(MMRESULT, timeBeginPeriod, (UINT period), (period), TIMERR_NOCANDO)
WINMM_PROXY(MMRESULT, timeEndPeriod, (UINT period), (period), TIMERR_NOCANDO)
WINMM_PROXY(MMRESULT, timeGetDevCaps, (LPTIMECAPS caps, UINT size), (caps, size), TIMERR_NOCANDO)
WINMM_PROXY(DWORD, timeGetTime, (), (), GetTickCount())
WINMM_PROXY(MMRESULT, timeSetEvent, (UINT delay, UINT resolution, LPTIMECALLBACK callback, DWORD_PTR user, UINT flags),
            (delay, resolution, callback, user, flags), 0)
WINMM_PROXY(MMRESULT, timeKillEvent, (UINT timer), (timer), TIMERR_NOCANDO)
WINMM_PROXY(BOOL, PlaySoundW, (LPCWSTR sound, HMODULE module, DWORD flags), (sound, module, flags), FALSE)

WINMM_PROXY(MMRESULT, mixerOpen, (LPHMIXER handle, UINT id, DWORD_PTR callback, DWORD_PTR user, DWORD flags),
            (handle, id, callback, user, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerClose, (HMIXER handle), (handle), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerGetDevCapsA, (UINT_PTR id, LPMIXERCAPSA caps, UINT size), (id, caps, size), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerGetID, (HMIXEROBJ obj, UINT* id, DWORD flags), (obj, id, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerGetLineInfoA, (HMIXEROBJ obj, LPMIXERLINEA info, DWORD flags),
            (obj, info, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerGetLineControlsA, (HMIXEROBJ obj, LPMIXERLINECONTROLSA controls, DWORD flags),
            (obj, controls, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerGetControlDetailsA, (HMIXEROBJ obj, LPMIXERCONTROLDETAILS details, DWORD flags),
            (obj, details, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, mixerSetControlDetails, (HMIXEROBJ obj, LPMIXERCONTROLDETAILS details, DWORD flags),
            (obj, details, flags), MMSYSERR_NODRIVER)

WINMM_PROXY(MMRESULT, waveInOpen, (LPHWAVEIN handle, UINT id, LPCWAVEFORMATEX format, DWORD_PTR callback, DWORD_PTR user, DWORD flags),
            (handle, id, format, callback, user, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, waveInClose, (HWAVEIN handle), (handle), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, waveInMessage, (HWAVEIN handle, UINT msg, DWORD_PTR a, DWORD_PTR b), (handle, msg, a, b), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, waveOutOpen, (LPHWAVEOUT handle, UINT id, LPCWAVEFORMATEX format, DWORD_PTR callback, DWORD_PTR user, DWORD flags),
            (handle, id, format, callback, user, flags), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, waveOutClose, (HWAVEOUT handle), (handle), MMSYSERR_NODRIVER)
WINMM_PROXY(MMRESULT, waveOutMessage, (HWAVEOUT handle, UINT msg, DWORD_PTR a, DWORD_PTR b), (handle, msg, a, b), MMSYSERR_NODRIVER)

#undef WINMM_PROXY

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        self = module;
        HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
        else OutputDebugStringA("[Maykr] Cannot start worker.\n");
    }
    return TRUE;
}
