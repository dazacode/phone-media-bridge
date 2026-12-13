// Phone Media Bridge: a VISE plugin that shows phone apps built for the DILIH
// "native-home" renderer (MM_PHONE_MEDIA helpers, such as Palmshift) on ports
// without that renderer, such as VODKA.
//
// The protocol, as Palmshift 1.4 speaks it: the helper program named by the
// MM_PHONE_MEDIA environment variable is started as "<exe> pipe native-home".
//   helper -> host (stdout): 1 + 512*1024*4 bytes RGBA   a new frame of the app
//                            3                           the phone tile was opened: start the app
//                            2                           the app closed itself
//   host -> helper (stdin):  1 open, 2 up, 3 down, 4 left, 5 right, 6 select, 7 back, 8 X, 0 close
//
// This plugin makes no window: a larp-family port takes a window made inside the
// game's process as the game's own. It starts PhoneMediaBridgeHost.exe (beside
// it, in PhoneMediaBridge\), which runs the helper and shows its frames over the
// phone, and passes it the game's keys.
//
// MIT OR Apache-2.0. vise.h is VISE's (MIT, see LICENSE-VISE.txt).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "vise.h"
#include <windows.h>
#include <string>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

const vise_host_api_v1* g_host;
vise_handle_t g_key{};
HANDLE g_worker, g_stop, g_hostproc, g_job, g_keys = INVALID_HANDLE_VALUE;
CRITICAL_SECTION g_keys_lock;

void Log(vise_log_level_t level, const std::string& text) {
    if (g_host && g_host->log) {
        std::string s = "[phone-media-bridge] " + text;
        g_host->log(g_host->ctx, level, {s.c_str(), s.size()});
    }
}

std::string Utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

DWORD WINAPI Worker(LPVOID) {
    // The app's own plugin names its helper once VISE has started it.
    std::wstring exe;
    for (;;) {
        wchar_t buf[32768];
        DWORD n = GetEnvironmentVariableW(L"MM_PHONE_MEDIA", buf, 32768);
        if (n && n < 32768) { exe.assign(buf, n); break; }
        if (WaitForSingleObject(g_stop, 1000) == WAIT_OBJECT_0) return 0;
    }
    // A port that paints phone apps itself (VODKA/larp with phone media) says
    // so; then the app is already on the phone and the bridge stays out.
    {
        // Keystone names the features of the port it started; the port itself
        // says so too, but only once it has drawn (maybe after this runs).
        wchar_t who[512];
        DWORD m = GetEnvironmentVariableW(L"KEYSTONE_PORT_FEATURES", who, 512);
        if (m && m < 512 && std::wstring(who, m).find(L"phone-media") != std::wstring::npos) {
            Log(VISE_LOG_INFO, "the port paints phone apps itself (Keystone: phone-media); bridge idle");
            return 0;
        }
        m = GetEnvironmentVariableW(L"PHONE_MEDIA_RENDERER", who, 512);
        if (m && m < 512) {
            Log(VISE_LOG_INFO, "the port paints phone apps itself (" + Utf8(std::wstring(who, m)) + "); bridge idle");
            return 0;
        }
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), self, MAX_PATH);
    std::wstring dir(self);
    dir.resize(dir.find_last_of(L"\\/"));
    std::wstring host = dir + L"\\PhoneMediaBridge\\PhoneMediaBridgeHost.exe";
    Log(VISE_LOG_INFO, "phone app helper: " + Utf8(exe));

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out_r, out_w, in_r, in_w;
    if (!CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&in_r, &in_w, &sa, 0)) return 0;
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = out_w;
    std::wstring cmd = L"\"" + host + L"\" " + std::to_wstring(GetCurrentProcessId()) + L" \"" + exe + L"\"";
    PROCESS_INFORMATION pi{};
    // DETACHED_PROCESS: the host is a separate program with its own window, never a window of the game's.
    if (!CreateProcessW(host.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | DETACHED_PROCESS, nullptr,
                        dir.c_str(), &si, &pi)) {
        Log(VISE_LOG_ERROR, "cannot start PhoneMediaBridgeHost.exe (Windows error " + std::to_string(GetLastError()) + ")");
        return 0;
    }
    if (g_job) AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(out_w);
    CloseHandle(in_r);
    g_hostproc = pi.hProcess;
    EnterCriticalSection(&g_keys_lock);
    g_keys = in_w;
    LeaveCriticalSection(&g_keys_lock);

    // The host's log lines go to VISE's log.
    std::string line;
    char buf[512];
    DWORD got;
    while (ReadFile(out_r, buf, sizeof(buf), &got, nullptr) && got) {
        line.append(buf, got);
        for (size_t nl; (nl = line.find('\n')) != std::string::npos; line.erase(0, nl + 1)) {
            std::string l = line.substr(0, nl);
            vise_log_level_t lv = l.rfind("ERROR", 0) == 0 ? VISE_LOG_ERROR : l.rfind("WARN", 0) == 0 ? VISE_LOG_WARN : VISE_LOG_INFO;
            size_t sp = l.find(' ');
            Log(lv, sp == std::string::npos ? l : l.substr(sp + 1));
        }
    }
    Log(VISE_LOG_WARN, "host ended");
    CloseHandle(out_r);
    return 0;
}

// Keyboard: arrows, Enter, Backspace/Escape and X go to the host; it passes them on while the app is shown.
void VISE_CALL OnKey(void*, uint32_t vk, int32_t down, uint32_t mods) {
    if (!down) return;
    bool arrow = vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT;
    if ((mods & VISE_KEY_MOD_REPEAT) && !arrow) return;
    unsigned char k = vk == VK_UP ? 2 : vk == VK_DOWN ? 3 : vk == VK_LEFT ? 4 : vk == VK_RIGHT ? 5
                    : vk == VK_RETURN ? 6 : vk == VK_BACK || vk == VK_ESCAPE ? 7 : vk == 'X' ? 8 : 0;
    if (!k) return;
    EnterCriticalSection(&g_keys_lock);
    if (g_keys != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(g_keys, &k, 1, &n, nullptr);
    }
    LeaveCriticalSection(&g_keys_lock);
}

const char kName[] = "Phone Media Bridge", kVersion[] = "0.3.0", kAuthor[] = "dazacode";

}  // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info) return VISE_ERR_INVALID_ARG;
    if (!vise_host_compatible(host)) return VISE_ERR_ABI_MISMATCH;
    *info = {sizeof(*info), VISE_ABI_MAJOR, VISE_ABI_MINOR, {kName, sizeof(kName) - 1}, {kVersion, sizeof(kVersion) - 1},
             {kAuthor, sizeof(kAuthor) - 1}};
    g_host = host;
    InitializeCriticalSection(&g_keys_lock);
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_job = CreateJobObjectW(nullptr, nullptr);  // the host closes with the game
    if (g_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    if (host->register_key) host->register_key(host->ctx, OnKey, nullptr, &g_key);
    g_worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    Log(VISE_LOG_INFO, "ready");
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (vise_handle_valid(g_key) && host->unregister_key) host->unregister_key(host->ctx, g_key);
    SetEvent(g_stop);
    if (g_hostproc) TerminateProcess(g_hostproc, 0);
    if (g_worker) { WaitForSingleObject(g_worker, 2000); CloseHandle(g_worker); }
    if (g_job) CloseHandle(g_job);
}
