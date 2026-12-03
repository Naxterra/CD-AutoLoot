#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cwctype>
#include <string>
#include <unordered_set>
#include <vector>

#include "winmm_exports.inc"

namespace {

HMODULE g_self_module = nullptr;
HMODULE g_real_winmm = nullptr;
INIT_ONCE g_winmm_init_once = INIT_ONCE_STATIC_INIT;
std::atomic<bool> g_stop_requested{false};

std::wstring to_lower_w(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring get_module_path(HMODULE mod) {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD len = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            return std::wstring(buf.data(), len);
        }
        if (buf.size() >= 32768) {
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring get_self_dir() {
    const std::wstring path = get_module_path(g_self_module);
    if (path.empty()) {
        return L".";
    }
    const size_t slash = path.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? path.substr(0, slash) : L".";
}

bool is_game_host_process() {
    const std::wstring exe = to_lower_w(get_module_path(nullptr));
    const size_t slash = exe.find_last_of(L"\\/");
    const std::wstring base = (slash != std::wstring::npos) ? exe.substr(slash + 1) : exe;
    // Skip helper processes in bin64 such as crashpad_handler.exe so they never load game ASI plugins.
    return base == L"crimsondesert.exe";
}

std::wstring get_system_winmm_path() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const UINT len = GetSystemDirectoryW(buf.data(), static_cast<UINT>(buf.size()));
        if (len == 0) {
            return L"C:\\Windows\\System32\\winmm.dll";
        }
        if (len < buf.size() - 1) {
            std::wstring path(buf.data(), len);
            path += L"\\winmm.dll";
            return path;
        }
        if (buf.size() >= 32768) {
            return L"C:\\Windows\\System32\\winmm.dll";
        }
        buf.resize(buf.size() * 2);
    }
}

uintptr_t __stdcall winmm_missing_export_stub() noexcept {
    return 0;
}

void load_asi_from_dir(const std::wstring& dir, std::unordered_set<std::wstring>& loaded_names) {
    const std::wstring pattern = dir + L"\\*.asi";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if (g_stop_requested.load(std::memory_order_acquire)) {
            break;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        const std::wstring key = to_lower_w(fd.cFileName);
        // Reject 8.3 short-name matches such as SomeMod.asi_disabled -> SOMEMO~1.ASI.
        if (key.size() <= 4 || !key.ends_with(L".asi")) {
            continue;
        }
        if (!loaded_names.insert(key).second) {
            continue;
        }
        const std::wstring full_path = dir + L"\\" + fd.cFileName;
        LoadLibraryW(full_path.c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

DWORD WINAPI asi_loader_thread(LPVOID param) {
    HMODULE thread_ref = reinterpret_cast<HMODULE>(param);

    if (is_game_host_process()) {
        // Wait briefly outside the Windows loader lock so early DRM and runtime init settle cleanly.
        for (int i = 0; i < 15 && !g_stop_requested.load(std::memory_order_acquire); ++i) {
            Sleep(100);
        }

        if (!g_stop_requested.load(std::memory_order_acquire)) {
            std::unordered_set<std::wstring> loaded_names;
            const std::wstring base = get_self_dir();
            load_asi_from_dir(base, loaded_names);
            load_asi_from_dir(base + L"\\plugins", loaded_names);
            load_asi_from_dir(base + L"\\scripts", loaded_names);
        }
    }

    if (thread_ref) {
        FreeLibraryAndExitThread(thread_ref, 0);
    }
    return 0;
}

} // namespace

extern "C" {

FARPROC g_winmm_procs[kWinmmExportCount] = {};

BOOL CALLBACK init_real_winmm_once(PINIT_ONCE, PVOID, PVOID*) {
    const FARPROC fallback = reinterpret_cast<FARPROC>(&winmm_missing_export_stub);
    const std::wstring sys_path = get_system_winmm_path();
    g_real_winmm = LoadLibraryW(sys_path.c_str());

    for (size_t i = 0; i < kWinmmExportCount; ++i) {
        FARPROC proc = nullptr;
        if (g_real_winmm) {
            if (kWinmmExports[i].name) {
                proc = GetProcAddress(g_real_winmm, kWinmmExports[i].name);
            } else {
                proc = GetProcAddress(g_real_winmm, MAKEINTRESOURCEA(kWinmmExports[i].ordinal));
            }
        }
        if (!proc) {
            proc = fallback;
        }
        InterlockedExchangePointer(reinterpret_cast<PVOID*>(&g_winmm_procs[i]), reinterpret_cast<PVOID>(proc));
    }
    return TRUE;
}

// Invoked from winmm_stubs.asm on the first call to any exported slot; always returns a non-null FARPROC.
FARPROC winmm_resolve_slot(uint32_t index) {
    InitOnceExecuteOnce(&g_winmm_init_once, init_real_winmm_once, nullptr, nullptr);
    if (index < kWinmmExportCount) {
        FARPROC p = g_winmm_procs[index];
        if (p) {
            return p;
        }
    }
    return reinterpret_cast<FARPROC>(&winmm_missing_export_stub);
}

} // extern "C"

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = mod;
        DisableThreadLibraryCalls(mod);

        // Hold an extra module reference for asi_loader_thread so FreeLibrary never unmaps code while it runs.
        // Never call LoadLibraryW inside DllMain; System32 winmm.dll is resolved lazily via InitOnceExecuteOnce.
        HMODULE thread_ref = nullptr;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&DllMain),
                &thread_ref)) {
            HANDLE h = CreateThread(nullptr, 0, asi_loader_thread, thread_ref, 0, nullptr);
            if (h) {
                CloseHandle(h);
            }
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop_requested.store(true, std::memory_order_release);
    }
    return TRUE;
}
