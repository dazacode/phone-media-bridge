// Phone Media Bridge host: the part of the bridge with a window. It runs in its
// own process because a larp-family port takes the first window the game's
// process makes as the game's own: a window made inside the game turned the
// game into a phone-sized window.
//
// Started by phone-media-bridge.asi as: PhoneMediaBridgeHost.exe <game pid> <helper exe>
// stdin: key codes from the game's keyboard (2 up .. 8 X), one byte each.
// stdout: log lines for the plugin to pass on.
// It ends when the game ends or stdin closes.
//
// MIT OR Apache-2.0.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <xinput.h>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

namespace {

enum { VISE_LOG_INFO, VISE_LOG_WARN, VISE_LOG_ERROR };
constexpr int kW = 512, kH = 1024;
constexpr UINT kMsgFrame = WM_APP + 1, kMsgShow = WM_APP + 2, kMsgHide = WM_APP + 3;

DWORD g_game_pid;
std::wstring g_exe;
HANDLE g_child, g_job, g_in = INVALID_HANDLE_VALUE, g_log;
HWND g_wnd;
std::atomic<bool> g_shown{false};
CRITICAL_SECTION g_frame_lock, g_in_lock, g_log_lock;
std::vector<unsigned char> g_frame(kW * kH * 4);
bool g_have_frame;

void Log(int level, const std::string& text) {
    static const char* const names[] = {"INFO", "WARN", "ERROR"};
    std::string s = std::string(names[level]) + " " + text + "\n";
    EnterCriticalSection(&g_log_lock);
    DWORD n = 0;
    WriteFile(g_log, s.data(), static_cast<DWORD>(s.size()), &n, nullptr);
    LeaveCriticalSection(&g_log_lock);
}

void Send(unsigned char key) {
    EnterCriticalSection(&g_in_lock);
    if (g_in != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(g_in, &key, 1, &n, nullptr);
    }
    LeaveCriticalSection(&g_in_lock);
}

// ---- the window -----------------------------------------------------------

HWND GameWindow() {
    struct Best { HWND h = nullptr; long area = 0; } best;
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != g_game_pid || h == g_wnd || !IsWindowVisible(h)) return TRUE;
        RECT r;
        GetClientRect(h, &r);
        long a = (r.right - r.left) * (r.bottom - r.top);
        auto* b = reinterpret_cast<Best*>(p);
        if (a > b->area) { b->area = a; b->h = h; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&best));
    return best.h;
}

// Draws the latest frame, scaled, at the phone's place over the game window.
void Present() {
    HWND game = GameWindow();
    if (!game || !g_have_frame) return;
    RECT c;
    GetClientRect(game, &c);
    POINT o{0, 0};
    ClientToScreen(game, &o);
    const int gw = c.right, gh = c.bottom;
    if (gw <= 0 || gh <= 0) return;
        // Measured on VODKA at 1920x1080, phone held up while standing: the screen spans about
    // x 800-1150, y 200-895, so its middle is at 50.8% / 50.8% and it is 64% of the height.
    const int h = gh * 64 / 100, w = h / 2;
    const int x = o.x + gw * 508 / 1000 - w / 2, y = o.y + gh * 508 / 1000 - h / 2;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { DeleteDC(mem); ReleaseDC(nullptr, screen); return; }
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        // Bilinear scale, RGBA -> premultiplied BGRA.
        EnterCriticalSection(&g_frame_lock);
        const unsigned char* src = g_frame.data();
        auto* dst = static_cast<unsigned char*>(bits);
        for (int j = 0; j < h; j++) {
            float sy = (j + 0.5f) * kH / h - 0.5f;
            int y0 = sy < 0 ? 0 : static_cast<int>(sy);
            int y1 = y0 + 1 < kH ? y0 + 1 : y0;
            float fy = sy - y0; if (fy < 0) fy = 0;
            for (int i = 0; i < w; i++) {
                float sx = (i + 0.5f) * kW / w - 0.5f;
                int x0 = sx < 0 ? 0 : static_cast<int>(sx);
                int x1 = x0 + 1 < kW ? x0 + 1 : x0;
                float fx = sx - x0; if (fx < 0) fx = 0;
                const unsigned char* p00 = src + (y0 * kW + x0) * 4;
                const unsigned char* p10 = src + (y0 * kW + x1) * 4;
                const unsigned char* p01 = src + (y1 * kW + x0) * 4;
                const unsigned char* p11 = src + (y1 * kW + x1) * 4;
                float v[4];
                for (int k = 0; k < 4; k++)
                    v[k] = (p00[k] * (1 - fx) + p10[k] * fx) * (1 - fy) + (p01[k] * (1 - fx) + p11[k] * fx) * fy;
                float a = v[3] / 255.0f;
                unsigned char* d = dst + (j * w + i) * 4;
                d[0] = static_cast<unsigned char>(v[2] * a + 0.5f);
                d[1] = static_cast<unsigned char>(v[1] * a + 0.5f);
                d[2] = static_cast<unsigned char>(v[0] * a + 0.5f);
                d[3] = static_cast<unsigned char>(v[3] + 0.5f);
            }
        }
        LeaveCriticalSection(&g_frame_lock);
    }
    POINT pos{x, y}, zero{0, 0};
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g_wnd, screen, &pos, &size, mem, &zero, 0, &blend, ULW_ALPHA);
    SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

// The controller: the d-pad and A, B, X, sent once per press.
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_xinput;
WORD g_pad_last;
void PollPad() {
    if (!g_xinput) return;
    XINPUT_STATE s{};
    if (g_xinput(0, &s) != ERROR_SUCCESS) { g_pad_last = 0; return; }
    WORD now = s.Gamepad.wButtons, pressed = now & ~g_pad_last;
    g_pad_last = now;
    if (!g_shown) return;
    if (pressed & XINPUT_GAMEPAD_DPAD_UP) Send(2);
    if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) Send(3);
    if (pressed & XINPUT_GAMEPAD_DPAD_LEFT) Send(4);
    if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) Send(5);
    if (pressed & XINPUT_GAMEPAD_A) Send(6);
    if (pressed & XINPUT_GAMEPAD_B) Send(7);
    if (pressed & XINPUT_GAMEPAD_X) Send(8);
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case kMsgFrame: if (g_shown) Present(); return 0;
    case kMsgShow: g_shown = true; Present(); SetTimer(h, 1, 33, nullptr); return 0;
    case kMsgHide:
        g_shown = false;
        SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        Log(VISE_LOG_INFO, std::string("window hidden: ") + (IsWindowVisible(h) ? "no" : "yes"));
        return 0;
    case WM_TIMER:
        PollPad();
        if (g_shown) {
            static int n;
            if (++n % 15 == 0) Present();  // follow the game window if it moves
        }
        return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    }
    return DefWindowProcW(h, m, w, l);
}

DWORD WINAPI UiThread(LPVOID ready) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KeystonePhoneMediaBridge";
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            wc.lpszClassName, L"Phone app", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    SetTimer(g_wnd, 1, 33, nullptr);
    SetEvent(static_cast<HANDLE>(ready));
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    if (g_wnd) DestroyWindow(g_wnd);
    return 0;
}

// ---- the helper program ---------------------------------------------------

bool ReadAll(HANDLE h, void* buf, DWORD n) {
    auto* p = static_cast<unsigned char*>(buf);
    while (n) {
        DWORD got = 0;
        if (!ReadFile(h, p, n, &got, nullptr) || !got) return false;
        p += got;
        n -= got;
    }
    return true;
}

DWORD WINAPI Worker(LPVOID) {
    const std::wstring exe = g_exe;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out_r, out_w, in_r, in_w;
    if (!CreatePipe(&out_r, &out_w, &sa, 1 << 20) || !CreatePipe(&in_r, &in_w, &sa, 0)) {
        Log(VISE_LOG_ERROR, "cannot create pipes");
        return 0;
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
    std::wstring cmd = L"\"" + exe + L"\" pipe native-home";
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        dir.c_str(), &si, &pi)) {
        Log(VISE_LOG_ERROR, "cannot start the helper (Windows error " + std::to_string(GetLastError()) + ")");
        return 0;
    }
    // The helper ends with this host, however the host ends (the plugin's job ends the host with the game).
    if (!g_job || !AssignProcessToJobObject(g_job, pi.hProcess))
        Log(VISE_LOG_WARN, "the helper is not tied to this host (Windows error " + std::to_string(GetLastError()) + ")");
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(out_w);
    CloseHandle(in_r);
    g_child = pi.hProcess;
    EnterCriticalSection(&g_in_lock);
    g_in = in_w;
    LeaveCriticalSection(&g_in_lock);
    Log(VISE_LOG_INFO, "helper started; open the app from the phone");

    // A helper reads the app's saved launch count when it starts; the count left
    // from the last session looks like a new launch. DILIH's renderer starts the
    // helper on first use of the phone, after the app's script has reset it; this
    // bridge starts it with the game, so an open in the first seconds is stale.
    const ULONGLONG started = GetTickCount64();
    std::vector<unsigned char> frame(kW * kH * 4);
    for (;;) {
        unsigned char tag;
        if (!ReadAll(out_r, &tag, 1)) break;
        if (tag == 1) {
            if (!ReadAll(out_r, frame.data(), static_cast<DWORD>(frame.size()))) break;
            EnterCriticalSection(&g_frame_lock);
            g_frame.swap(frame);
            g_have_frame = true;
            LeaveCriticalSection(&g_frame_lock);
            if (!g_shown) PostMessageW(g_wnd, kMsgShow, 0, 0);
            else PostMessageW(g_wnd, kMsgFrame, 0, 0);
        } else if (tag == 3 && GetTickCount64() - started < 5000) {
            Log(VISE_LOG_INFO, "ignored an open left from the last session");
        } else if (tag == 3) {
            Log(VISE_LOG_INFO, "app opened");
            Send(1);
        } else if (tag == 2) {
            Log(VISE_LOG_INFO, "app closed");
            PostMessageW(g_wnd, kMsgHide, 0, 0);
        }
    }
    Log(VISE_LOG_WARN, "helper ended");
    PostMessageW(g_wnd, kMsgHide, 0, 0);
    CloseHandle(out_r);
    return 0;
}

// Keys from the plugin: passed to the app while it is shown.
DWORD WINAPI Keys(LPVOID) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    unsigned char k;
    DWORD n;
    while (ReadFile(in, &k, 1, &n, nullptr) && n == 1)
        if (g_shown && k >= 2 && k <= 8) Send(k);
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    InitializeCriticalSection(&g_frame_lock);
    InitializeCriticalSection(&g_in_lock);
    InitializeCriticalSection(&g_log_lock);
    if (argc < 3) return 2;
    g_game_pid = static_cast<DWORD>(_wtoi(argv[1]));
    g_exe = argv[2];
    HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, g_game_pid);
    g_job = CreateJobObjectW(nullptr, nullptr);
    if (g_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    HMODULE xi = LoadLibraryW(L"xinput1_4.dll");
    if (xi) g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(xi, "XInputGetState"));
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD ui_id = 0;
    HANDLE ui = CreateThread(nullptr, 0, UiThread, ready, 0, &ui_id);
    WaitForSingleObject(ready, 5000);
    CloseHandle(CreateThread(nullptr, 0, Keys, nullptr, 0, nullptr));
    HANDLE worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    Log(VISE_LOG_INFO, std::string("host ready; controller ") + (g_xinput ? "on" : "off (no XInput)"));
    HANDLE waits[2] = {game ? game : worker, worker};
    WaitForMultipleObjects(game ? 2 : 1, waits, FALSE, INFINITE);  // the game or the helper ended
    if (g_child) TerminateProcess(g_child, 0);
    PostThreadMessageW(ui_id, WM_QUIT, 0, 0);
    WaitForSingleObject(ui, 2000);
    return 0;
}
