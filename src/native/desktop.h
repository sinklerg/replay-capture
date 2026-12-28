#include <dxgi1_2.h>

#define WM_SAMPLE (WM_APP + 4)

typedef struct {
    HWND target;
    DWORD pid;
    HMONITOR monitor;
    RECT bounds;
    IDXGIOutputDuplication *dup;
    INT64 retryAt, unavailableSince;
    HANDLE stop, timer, thread;
    LONG pending, idle;
    UINT fps;
} Desktop;

static Desktop desktop;

static void releaseOutput(void) {
    if (desktop.dup) IDXGIOutputDuplication_Release(desktop.dup);
    desktop.dup = NULL;
}

static HMONITOR sourceMonitor(void) {
    if (desktop.target) return MonitorFromWindow(desktop.target, MONITOR_DEFAULTTONEAREST);
    return MonitorFromPoint((POINT){0,0}, MONITOR_DEFAULTTOPRIMARY);
}

static bool openOutput(ID3D11Device *device) {
    IDXGIDevice *dxgi;
    IDXGIAdapter *adapter;
    REQUIRE_HR(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void**)&dxgi));
    HRESULT hr = IDXGIDevice_GetAdapter(dxgi, &adapter);
    IDXGIDevice_Release(dxgi);
    if (FAILED(hr)) return false;
    desktop.monitor = sourceMonitor();
    IDXGIOutput *out;
    for (UINT i = 0; SUCCEEDED(IDXGIAdapter_EnumOutputs(adapter, i, &out)); ++i) {
        DXGI_OUTPUT_DESC d;
        IDXGIOutput1 *out1;
        if (SUCCEEDED(IDXGIOutput_GetDesc(out, &d)) && d.Monitor == desktop.monitor &&
            d.Rotation == DXGI_MODE_ROTATION_IDENTITY &&
            SUCCEEDED(IDXGIOutput_QueryInterface(out, &IID_IDXGIOutput1, (void**)&out1))) {
            desktop.bounds = d.DesktopCoordinates;
            IDXGIOutput1_DuplicateOutput(out1, (IUnknown*)device, &desktop.dup);
            IDXGIOutput1_Release(out1);
        }
        IDXGIOutput_Release(out);
        if (desktop.dup) break;
    }
    IDXGIAdapter_Release(adapter);
    return desktop.dup != NULL;
}

static bool desktopArea(RECT *area) {
    *area = desktop.bounds;
    if (desktop.target) {
        RECT client;
        if (!GetClientRect(desktop.target, &client)) return false;
        MapWindowPoints(desktop.target, NULL, (POINT*)&client, 2);
        if (!IntersectRect(area, &client, &desktop.bounds)) return false;
    }
    OffsetRect(area, -desktop.bounds.left, -desktop.bounds.top);
    return true;
}

// The clock thread only posts requests. D3D, NVENC and packet queues stay on the UI thread.
static DWORD WINAPI frameClock(void *context) {
    HANDLE handles[] = {desktop.stop, desktop.timer};
    INT64 interval = 10000000 / desktop.fps;
    INT64 due = now();
    for (;;) {
        INT64 current = now();
        if (current >= due) {
            if (!InterlockedExchange(&desktop.pending, 1) &&
                !PostMessageW((HWND)context, WM_SAMPLE, 0, 0))
                InterlockedExchange(&desktop.pending, 0);
            due += InterlockedCompareExchange(&desktop.idle, 0, 0) ? 1000000 : interval;
            if (due <= current) due = current + interval;
        }
        LARGE_INTEGER delay = {.QuadPart = current - due};
        if (!SetWaitableTimer(desktop.timer, &delay, 0, NULL, NULL, FALSE)) {
            PostMessageW((HWND)context, WM_FAILURE, 0, (LPARAM)L"Таймер захвата недоступен.");
            break;
        }
        if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) break;
    }
    return 0;
}

static bool startClock(HWND hwnd) {
    desktop.fps = ring.fps;
    desktop.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    desktop.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!desktop.timer) desktop.timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    if (!desktop.timer || !desktop.stop) return false;
    desktop.thread = CreateThread(NULL, 0, frameClock, hwnd, 0, NULL);
    return desktop.thread != NULL;
}

static void closeDesktop(HWND hwnd) {
    if (desktop.thread) {
        SetEvent(desktop.stop);
        WaitForSingleObject(desktop.thread, INFINITE);
        CloseHandle(desktop.thread);
        MSG msg;
        while (PeekMessageW(&msg, hwnd, WM_SAMPLE, WM_SAMPLE, PM_REMOVE)) {}
    }
    if (desktop.timer) CloseHandle(desktop.timer);
    if (desktop.stop) CloseHandle(desktop.stop);
    releaseOutput();
    desktop = (Desktop){0};
    pausedAt = excludedTime = resumedAt = 0;
}

static const WCHAR *sampleDesktop(void) {
    INT64 current = now();
    if (desktop.target) {
        DWORD pid;
        if (!GetWindowThreadProcessId(desktop.target, &pid) || pid != desktop.pid)
            return L"Окно игры закрыто.";
        if (GetForegroundWindow() != desktop.target || IsIconic(desktop.target) ||
            !IsWindowVisible(desktop.target)) {
            if (!pausedAt) {
                pausedAt = current;
                releaseOutput();
            }
            InterlockedExchange(&desktop.idle, 1);
            return NULL;
        }
        if (pausedAt) {
            excludedTime += current - pausedAt;
            resumedAt = current;
            pausedAt = 0;
            InterlockedExchange(&desktop.idle, 0);
            releaseOutput();
        }
        if (sourceMonitor() != desktop.monitor) releaseOutput();
    }
    if (!desktop.dup) {
        if (current < desktop.retryAt) return NULL;
        if (!openOutput(video.device)) {
            if (!desktop.unavailableSince) desktop.unavailableSince = current;
            if (current - desktop.unavailableSince > 150000000)
                return L"Экран недоступен. Проверьте подключение монитора.";
            desktop.retryAt = current + 5000000;
            return NULL;
        }
        desktop.unavailableSince = 0;
    }
    DXGI_OUTDUPL_FRAME_INFO info;
    IDXGIResource *resource;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(desktop.dup, 0, &info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        // Keep the last still image seekable during menus and loading screens.
        INT64 time = current - excludedTime;
        if (video.lastFrame && (video.forceKey || time - video.lastFrame >= 10000000) &&
            !submitSurface(&video, time)) return L"Ошибка кодирования NVENC.";
        return NULL;
    }
    if (hr == DXGI_ERROR_ACCESS_LOST) {
        releaseOutput();
        desktop.retryAt = current + 1000000;
        return NULL;
    }
    if (FAILED(hr)) return L"Не удалось получить кадр с экрана.";
    ScreenCaptureFrame frame = {.Time = current - excludedTime};
    bool ok = true;
    if (desktopArea(&frame.Rect) && (!desktop.target || GetForegroundWindow() == desktop.target)) {
        ok = SUCCEEDED(IDXGIResource_QueryInterface(resource, &IID_ID3D11Texture2D, (void**)&frame.Texture));
        if (ok) {
            D3D11_TEXTURE2D_DESC desc;
            ID3D11Texture2D_GetDesc(frame.Texture, &desc);
            if ((UINT)frame.Rect.right <= desc.Width && (UINT)frame.Rect.bottom <= desc.Height)
                ok = encode(&video, &frame);
            ID3D11Texture2D_Release(frame.Texture);
        }
    }
    IDXGIResource_Release(resource);
    hr = IDXGIOutputDuplication_ReleaseFrame(desktop.dup);
    if (hr == DXGI_ERROR_ACCESS_LOST) releaseOutput();
    if (!ok) return L"Ошибка кодирования NVENC.";
    return NULL;
}
