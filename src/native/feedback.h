// Owned by the UI thread. The popup never takes focus or intercepts mouse input.
#include <mmsystem.h>
#include <math.h>
#pragma comment(lib, "winmm.lib")
static HWND popup;
static bool popupError;

static void cue(bool error) {
    if (!IsDlgButtonChecked(window, 142)) return;
    // Two short PCM effects. The buffers must outlive asynchronous playback.
    static struct {
        char riff[4]; DWORD length; char fmt[8]; DWORD formatSize;
        WORD pcm, channels; DWORD rate, bytes; WORD align, bits;
        char data[4]; DWORD size; short samples[3600];
    } effects[2];
    int n = error ? 1 : 0;
    if (!effects[n].size) {
        memcpy(effects[n].riff, "RIFF", 4);
        effects[n].length = sizeof(effects[n])-8;
        memcpy(effects[n].fmt, "WAVEfmt ", 8);
        effects[n].formatSize = 16;
        effects[n].pcm = effects[n].channels = 1;
        effects[n].rate = 24000;
        effects[n].bytes = 48000;
        effects[n].align = 2;
        effects[n].bits = 16;
        memcpy(effects[n].data, "data", 4);
        effects[n].size = sizeof(effects[n].samples);
        for (int i = 0; i < 3600; ++i) {
            double t = i / 24000.0;
            double phase = error ? 540*t-850*t*t : 830*t+1400*t*t;
            effects[n].samples[i] = (short)(8000*sin(6.283185307*phase)*min(1.0, i/100.0)*exp(-32*t));
        }
    }
    PlaySoundW((LPCWSTR)&effects[n], NULL, SND_ASYNC | SND_MEMORY | SND_NODEFAULT);
}

static LRESULT CALLBACK feedbackProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_TIMER) {
        KillTimer(hwnd, 1);
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        box(dc, r, BG, LINE, 1);
        RECT stripe = {0, 0, px(4), r.bottom};
        COLORREF color = popupError ? RGB(245,95,85) : ACCENT;
        box(dc, stripe, color, color, 1);
        WCHAR text[200];
        GetWindowTextW(hwnd, text, ARRAYSIZE(text));
        SelectObject(dc, strong);
        r.left += px(16);
        r.right -= px(12);
        SetTextColor(dc, INK);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, text, -1, &r, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

static void feedback(const WCHAR *text, bool error, bool finished) {
    SetDlgItemTextW(window, 119, text);
    if (finished) cue(error);
    if (!popup) {
        WNDCLASSW cls = {.lpfnWndProc = feedbackProc, .hInstance = GetModuleHandleW(NULL),
                         .lpszClassName = L"ReplayCapture.Notification"};
        RegisterClassW(&cls);
        popup = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            cls.lpszClassName, L"", WS_POPUP, 0,0,0,0,NULL,NULL,cls.hInstance,NULL);
        if (!popup) return;
        SetLayeredWindowAttributes(popup, 0, 247, LWA_ALPHA);
        SetWindowDisplayAffinity(popup, WDA_EXCLUDEFROMCAPTURE);
    }
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    HMONITOR monitor = desktop.monitor;
    if (!monitor) monitor = MonitorFromWindow(targetWindow(), MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(monitor, &mi)) return;
    popupError = error;
    SetWindowTextW(popup, text);
    int width = min(px(422), mi.rcMonitor.right-mi.rcMonitor.left-px(36));
    SetWindowPos(popup, HWND_TOPMOST, mi.rcMonitor.right-width-px(18), mi.rcMonitor.top+px(18),
                 width, px(52), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    RedrawWindow(popup, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    SetTimer(popup, 1, finished ? 3400 : 1800, NULL);
}
