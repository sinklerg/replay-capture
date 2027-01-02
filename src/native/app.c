#include "vendor/wcap_screen_capture.h"
#include <stdlib.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>
#include "ring.h"
#include "games.h"
#include "audio.h"
#include "video.h"
#include "export.h"

#define WM_TRAY (WM_APP + 1)
#define WM_SAVED (WM_APP + 2)
#define WM_FAILURE (WM_APP + 3)
#include "desktop.h"
#define SETTINGS L"Software\\ReplayCapture"
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
static HWND window;
static NOTIFYICONDATAW tray;
static bool running, saving, exiting, assigningKey, windowCapture;
static Tuning custom[2];
static bool advanced[2];
#include "ui.h"
static UINT trayRestart;
static WCHAR folder[MAX_PATH];
static WCHAR cacheFolder[MAX_PATH];
static bool useSSD;
static Clip job, queued;
static UINT profile;
static ULONGLONG lastPress;
static int heights[] = {0, 720, 1080, 1440};
static int rates[] = {30, 60};
static int bitrates[] = {5, 8, 12, 16, 20, 25, 35, 50, 65, 80, 100};
static int lengths[] = {15, 30, 60, 120, 180, 300, 600, 1200};
static int limits[] = {128, 256, 512, 1024, 2048, 4096};
static DWORD setting(int id, DWORD fallback);
#include "bindings.h"
static HWND targetWindow(void);
#include "feedback.h"

static void notify(const WCHAR *text, bool error) {
    if (error) feedback(text, true, true);
    SetDlgItemTextW(window, 119, text);
    tray.uFlags = NIF_INFO;
    tray.dwInfoFlags = (error ? NIIF_ERROR : NIIF_INFO) | NIIF_NOSOUND;
    wcscpy_s(tray.szInfoTitle, ARRAYSIZE(tray.szInfoTitle), L"Replay Capture");
    wcsncpy_s(tray.szInfo, ARRAYSIZE(tray.szInfo), text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &tray);
}

static void refreshTray(DWORD action) {
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCE(1));
    if (running) StrFormat(tray.szTip, L"Replay Capture • запись • %s", keyName);
    else wcscpy_s(tray.szTip, ARRAYSIZE(tray.szTip), L"Replay Capture • выключено");
    Shell_NotifyIconW(action, &tray);
}

static int selected(int id) {
    return (int)SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
}

static DWORD setting(int id, DWORD fallback) {
    WCHAR name[16];
    StrFormat(name, L"Option%d", id);
    DWORD value, bytes = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, SETTINGS, name, RRF_RT_REG_DWORD, NULL, &value, &bytes) == ERROR_SUCCESS)
        return value;
    return fallback;
}

static void loadList(int id, const int *values, UINT count, UINT fallback, const WCHAR *format) {
    for (UINT i = 0; i < count; i++) {
        WCHAR text[48];
        if (id == 103 && !i) wcscpy_s(text, ARRAYSIZE(text), L"Исходное");
        else if (id == 106 && values[i] >= 60) StrFormat(text, L"%d мин", values[i] / 60);
        else StrFormat(text, format, values[i]);
        SendDlgItemMessageW(window, id, CB_ADDSTRING, 0, (LPARAM)text);
    }
    DWORD index = setting(id, fallback);
    SendDlgItemMessageW(window, id, CB_SETCURSEL, index < count ? index : fallback, 0);
}

static int volume(int id) {
    return (int)SendDlgItemMessageW(window, id, TBM_GETPOS, 0, 0);
}

static void displayVolume(int id, bool persist) {
    DWORD percent = volume(id);
    WCHAR label[16];
    StrFormat(label, L"%u%%", percent);
    SetDlgItemTextW(window, id == 109 ? 135 : 136, label);
    if (running) inputs[id == 111].volume = (BYTE)percent;
    if (persist) {
        RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, id == 109 ? L"Option139" : L"Option140",
                        REG_DWORD, &percent, sizeof(percent));
    }
}

static void loadVolume(int id) {
    DWORD old = setting(id, 3);
    DWORD percent = setting(id == 109 ? 139 : 140, old < 6 ? (old + 1) * 25 : 100);
    SendDlgItemMessageW(window, id, TBM_SETPOS, TRUE, percent <= 150 ? percent : 100);
    displayVolume(id, false);
}

#include "advanced.h"

static UINT bufferEstimate(void) {
    Tuning t = currentTuning();
    UINT audio = IsDlgButtonChecked(window, 108) + IsDlgButtonChecked(window, 110);
    UINT bytes = t.mbps * 125000 + audio * 192000;
    return (UINT)(((UINT64)bytes * (lengths[selected(106)] + (t.keyMs+999)/1000) + 1048575) >> 20);
}

static void fitBuffer(void) {
    UINT need = bufferEstimate();
    int i = 0;
    while (i < (int)ARRAYSIZE(limits)-1 && (UINT)limits[i] < need) ++i;
    SendDlgItemMessageW(window, 107, CB_SETCURSEL, i, 0);
}

static void chooseQuality(UINT quality) {
    // Resolution cap, frame rate and bitrate indices. Manual mode keeps current values.
    static const int presets[][3] = {{1,0,1},{2,1,5},{3,1,7},{0,1,9}};
    profile = quality < ARRAYSIZE(presets) ? quality : 4;
    CheckRadioButton(window, 130, 134, 130 + profile);
    if (profile < 4) {
        for (int j = 0; j < 3; ++j)
            SendDlgItemMessageW(window, 103+j, CB_SETCURSEL, presets[profile][j], 0);
        fitBuffer();
    }
}

static void saveSettings(void) {
    DWORD disk = useSSD;
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option147", REG_DWORD, &disk, sizeof(disk));
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"CacheFolder", REG_SZ, cacheFolder,
                    (DWORD)(wcslen(cacheFolder)+1)*sizeof(WCHAR));
    DWORD sound = IsDlgButtonChecked(window, 142);
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option142", REG_DWORD, &sound, sizeof(sound));
    DWORD noise = IsDlgButtonChecked(window, 125);
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option125", REG_DWORD, &noise, sizeof(noise));
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option124", REG_DWORD, &profile, sizeof(profile));
    DWORD isolated = IsDlgButtonChecked(window, 120);
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option120", REG_DWORD, &isolated, sizeof(isolated));
    DWORD captureWindow = selected(102) > 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option102", REG_DWORD, &captureWindow, sizeof(captureWindow));
    for (int id = 103; id <= 113; id++) {
        if (id == 109 || id == 111 || id == 112) continue;
        WCHAR name[16];
        StrFormat(name, L"Option%d", id);
        DWORD value = id == 108 || id == 110 || id == 113 ? IsDlgButtonChecked(window, id) : selected(id);
        RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, name, REG_DWORD, &value, sizeof(value));
    }
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Folder", REG_SZ, folder,
                    (DWORD)(wcslen(folder) + 1) * sizeof(WCHAR));
}

static void setAutostart(void) {
    LSTATUS result;
    if (IsDlgButtonChecked(window, 113)) {
        WCHAR path[MAX_PATH], command[MAX_PATH + 16];
        GetModuleFileNameW(NULL, path, MAX_PATH);
        StrFormat(command, L"\"%s\" /tray", path);
        result = RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, L"ReplayCapture", REG_SZ,
            command, (DWORD)(wcslen(command)+1)*sizeof(WCHAR));
    } else {
        result = RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, L"ReplayCapture");
        if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
    }
    if (result != ERROR_SUCCESS) {
        CheckDlgButton(window, 113, BST_UNCHECKED);
        notify(L"Windows не удалось изменить автозапуск.", true);
    }
}

static BOOL CALLBACK addWindow(HWND target, LPARAM unused) {
    if (target == window || !IsWindowVisible(target) || IsIconic(target) ||
        (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    DWORD cloaked = 0;
    DwmGetWindowAttribute(target, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    WCHAR name[160];
    if (!cloaked && GetWindowTextW(target, name, ARRAYSIZE(name))) {
        int idx = (int)SendDlgItemMessageW(window, 102, CB_ADDSTRING, 0, (LPARAM)name);
        SendDlgItemMessageW(window, 102, CB_SETITEMDATA, idx, (LPARAM)target);
    }
    return TRUE;
}

static HWND targetWindow(void) {
    if (selected(102) <= 0) return NULL;
    return (HWND)SendDlgItemMessageW(window, 102, CB_GETITEMDATA, selected(102), 0);
}

static void refreshSources(void) {
    HWND old = targetWindow();
    SendDlgItemMessageW(window, 102, CB_RESETCONTENT, 0, 0);
    SendDlgItemMessageW(window, 102, CB_ADDSTRING, 0, (LPARAM)L"Весь основной экран");
    EnumWindows(addWindow, 0);
    int count = (int)SendDlgItemMessageW(window, 102, CB_GETCOUNT, 0, 0);
    int idx = 0;
    for (int i = 1; i < count; i++)
        if ((HWND)SendDlgItemMessageW(window, 102, CB_GETITEMDATA, i, 0) == old) idx = i;
    SendDlgItemMessageW(window, 102, CB_SETCURSEL, idx, 0);
}

static void loadSettings(void) {
    loadTuning();
    CheckDlgButton(window, 142, setting(142, 1) != 0);
    refreshSources();
    CheckDlgButton(window, 120, windowCapture && setting(120, 0) == 1);
    loadList(103, heights, ARRAYSIZE(heights), 2, L"%dp");
    loadList(104, rates, ARRAYSIZE(rates), 1, L"%d");
    loadList(105, bitrates, ARRAYSIZE(bitrates), 2, L"%d");
    loadList(106, lengths, ARRAYSIZE(lengths), 3, L"%d сек");
    loadList(107, limits, ARRAYSIZE(limits), 1, L"%d МБ");
    loadVolume(109);
    loadVolume(111);
    loadBinding();
    CheckDlgButton(window, 108, setting(108, 1) == 1);
    CheckDlgButton(window, 110, setting(110, 0) == 1);
    CheckDlgButton(window, 113, setting(113, 0) == 1);
    CheckDlgButton(window, 125, setting(125, 1) == 1);
    DWORD saved = setting(124, 99);
    if (saved > 4) chooseQuality(2);
    else {
        profile = saved;
        CheckRadioButton(window, 130, 134, 130 + profile);
    }
    DWORD size = sizeof(folder);
    if (RegGetValueW(HKEY_CURRENT_USER, SETTINGS, L"Folder", RRF_RT_REG_SZ, NULL, folder, &size) ||
        !folder[0] || wcslen(folder) > MAX_PATH - 64) {
        SHGetFolderPathW(NULL, CSIDL_MYVIDEO | CSIDL_FLAG_CREATE, NULL, 0, folder);
        wcscat_s(folder, MAX_PATH, L"\\Replay Capture");
    }
    SetDlgItemTextW(window, 116, folder);
    useSSD = setting(147, 0) == 1;
    size = sizeof(cacheFolder);
    if (RegGetValueW(HKEY_CURRENT_USER, SETTINGS, L"CacheFolder", RRF_RT_REG_SZ, NULL, cacheFolder, &size) ||
        !cacheFolder[0] || wcslen(cacheFolder) > MAX_PATH-64) {
        WCHAR local[MAX_PATH];
        if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local)) || wcslen(local) > MAX_PATH-90)
            wcscpy_s(cacheFolder, MAX_PATH, folder);
        else StrFormat(cacheFolder, L"%s\\ReplayCapture\\Cache", local);
    }
    SetDlgItemTextW(window, 148, cacheFolder);
}

static void browse(bool forCache) {
    IFileOpenDialog *dialog;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
        &IID_IFileOpenDialog, (void**)&dialog))) return;
    IFileOpenDialog_SetOptions(dialog, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IShellItem *item;
    if (SUCCEEDED(IFileOpenDialog_Show(dialog, window)) && SUCCEEDED(IFileOpenDialog_GetResult(dialog, &item))) {
        WCHAR *path;
        if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path))) {
            if (wcslen(path) < MAX_PATH - 64) {
                wcscpy_s(forCache ? cacheFolder : folder, MAX_PATH, path);
                SetDlgItemTextW(window, forCache ? 148 : 116, path);
                saveSettings();
            } else notify(L"Выберите более короткий путь.", true);
            CoTaskMemFree(path);
        }
        IShellItem_Release(item);
    }
    IFileOpenDialog_Release(dialog);
}

static void audioControls(void) {
    EnableWindow(GetDlgItem(window, 109), IsDlgButtonChecked(window, 108));
    EnableWindow(GetDlgItem(window, 111), IsDlgButtonChecked(window, 110));
    EnableWindow(GetDlgItem(window, 125), !running && IsDlgButtonChecked(window, 110));
}

static void storageControls(void) {
    bool disk = useSSD && !ring.live;
    CheckRadioButton(window, 146, 147, useSSD ? 147 : 146);
    EnableWindow(GetDlgItem(window, 146), !running && !ring.live);
    EnableWindow(GetDlgItem(window, 147), !running && !ring.live);
    EnableWindow(GetDlgItem(window, 148), !running);
    EnableWindow(GetDlgItem(window, 154), !running);
    ShowWindow(GetDlgItem(window, 148), disk ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(window, 154), disk ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(window, 153), disk ? SW_HIDE : SW_SHOWNA);
    ShowWindow(GetDlgItem(window, 107), disk ? SW_HIDE : SW_SHOWNA);
    ShowWindow(GetDlgItem(window, 149), disk ? SW_SHOWNA : SW_HIDE);
    SetDlgItemTextW(window, 152, disk ? L"Объём SSD" : L"Лимит ОЗУ");
    WCHAR size[64];
    if (ring.live) wcscpy_s(size, ARRAYSIZE(size), L"Запись сразу в файл");
    else if (currentTuning().mode == RATE_QP) wcscpy_s(size, ARRAYSIZE(size), L"По сцене");
    else StrFormat(size, disk ? L"≈ %u МБ" : L"На весь повтор нужно около %u МБ", bufferEstimate());
    SetDlgItemTextW(window, disk ? 149 : 153, size);
}

static void controls(void) {
    CheckRadioButton(window, 137, 138, ring.live ? 138 : 137);
    EnableWindow(GetDlgItem(window, 137), !running && !saving);
    EnableWindow(GetDlgItem(window, 138), !running && !saving);
    EnableWindow(GetDlgItem(window, 115), !(ring.live && (running || saving)));
    EnableWindow(GetDlgItem(window, 118), running || !saving);
    for (int id = 102; id <= 112; id++) EnableWindow(GetDlgItem(window, id), !running);
    if (ring.live) {
        EnableWindow(GetDlgItem(window, 106), FALSE);
        EnableWindow(GetDlgItem(window, 107), FALSE);
    }
    storageControls();
    bool tuned = advanced[ring.live];
    CheckDlgButton(window,143,tuned);
    EnableWindow(GetDlgItem(window,143),!running);
    EnableWindow(GetDlgItem(window,144),!running && tuned);
    ShowWindow(GetDlgItem(window,144),tuned ? SW_SHOWNA : SW_HIDE);
    CheckRadioButton(window,130,134,tuned ? 134 : 130+profile);
    for (int id=103; id<=105; ++id) {
        EnableWindow(GetDlgItem(window,id),!running && !tuned);
        InvalidateRect(GetDlgItem(window,id),NULL,FALSE);
    }
    SetDlgItemTextW(window,145,tuned && custom[ring.live].mode == RATE_QP ? L"Качество" : L"Мбит/с");
    for (int id = 130; id <= 134; id++) EnableWindow(GetDlgItem(window, id), !running && !tuned);
    EnableWindow(GetDlgItem(window, 120), !running);
    SetWindowPos(GetDlgItem(window, 120), NULL, 0, 0, 0, 0,
        SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE |
        (windowCapture && targetWindow() ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    audioControls();
    InvalidateRect(GetDlgItem(window, 123), NULL, FALSE);
    EnableWindow(GetDlgItem(window, 117), ring.live || (running && !queued.video.head));
    SetDlgItemTextW(window, 117, ring.live ? L"Открыть папку" : L"Сохранить клип");
    SetDlgItemTextW(window, 118, running ? L"Остановить" : ring.live ? L"Начать запись" : L"Включить");
    SetDlgItemTextW(window, 101, running ? L"Запуск захвата…" :
                    saving ? L"Завершение записи…" : L"Запись выключена");
    if (!saving) {
        const WCHAR *note = L"При закрытии окна запись продолжится в трее.";
        if (targetWindow()) note = IsDlgButtonChecked(window, 120)
            ? L"Windows может показывать рамку вокруг окна."
            : L"Видимая область игры. При смене окна — пауза.";
        if (ring.live) note = L"Запись на диск до остановки или заполнения диска.";
        if (tuned && custom[ring.live].mode == RATE_QP)
            note = L"CQP без лимита битрейта. Размер зависит от сцены.";
        else if (!ring.live && useSSD) note = L"SSD · Временные файлы удаляются автоматически.";
        else if (!ring.live && bufferEstimate() > (UINT)limits[selected(107)])
            note = L"Мало ОЗУ для полной длины. Увеличьте лимит.";
        SetDlgItemTextW(window, 119, note);
    }
    refreshTray(NIM_MODIFY);
}

static void checkForeground(void) {
    if (!games.pinned) sampleGame(NULL, desktop.monitor, replayTime());
}

static void stop(void) {
    if (running && ring.live && stream.ready) {
        checkForeground();
        assignGame(&ring);
        collectAudio();
        sendBatch(max(replayTime(), video.lastFrame + 1));
        feedback(L"Завершение записи…", false, false);
    }
    running = false;
    KillTimer(window, 1);
    unregisterBinding();
    lastPress = 0;
    closeDesktop(window);
    if (capture.Item) ScreenCapture_Stop(&capture);
    for (int i = 0; i < 2; i++) closeAudio(&inputs[i]);
    closeVideo(&video);
    clearClip(&ring);
    closeCache();
    controls();
}

static void captureError(const WCHAR *error) {
    if (cache.failed) error = L"Ошибка буфера SSD. Проверьте скорость и место на диске.";
    stop();
    notify(error, true);
}

static bool onFrame(ScreenCapture *source, ScreenCaptureFrame *frame) {
    if (!running) return true;
    if (!frame) PostMessageW(window, WM_FAILURE, 0, (LPARAM)L"Окно закрыто. Запись остановлена.");
    else if (!encode(&video, frame))
        PostMessageW(window, WM_FAILURE, 0, (LPARAM)L"Ошибка кодирования NVENC. Запись остановлена.");
    return true;
}

static void beginExport(Clip snapshot);

static void nameClip(Clip *clip) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    WCHAR name[48];
    StrFormat(name, L"%s-%04d%02d%02d-%02d%02d%02d-%03d", clip->live ? L"Recording" : L"Replay",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    StrFormat(clip->path, L"%s\\%s.mp4", folder, name);
}

static void start(void) {
    if (saving || running) return;
    HWND target = targetWindow();
    if (assigningKey) finishBinding(L"");
    saveSettings();
    if (ring.live) {
        SHCreateDirectoryExW(NULL, folder, NULL);
        if (!diskSpaceOK(folder)) {
            notify(L"Проверьте папку и свободное место на диске.", true);
            return;
        }
    }
    if (!registerBinding()) {
        notify(L"Клавиша уже занята. Выберите другую.", true);
        return;
    }
    ring.denoise = IsDlgButtonChecked(window, 125) == BST_CHECKED;
    ring.tune = currentTuning();
    ring.fps = ring.tune.fps;
    ring.bitrate = ring.tune.mbps * 1000000;
    history = lengths[selected(106)] * 10000000LL;
    bool disk = !ring.live && useSSD;
    limitBytes = disk ? SIZE_MAX : (size_t)limits[selected(107)] << 20;
    const WCHAR *error = L"Требуется видеокарта NVIDIA с драйвером и поддержкой NVENC.";
    if (disk) {
        SHCreateDirectoryExW(NULL, cacheFolder, NULL);
        if (!openCache(cacheFolder)) {
            error = L"Буфер SSD недоступен. Проверьте папку и место на диске.";
            goto failed;
        }
    }
    if (!openDevice(&video)) goto failed;
    error = L"Источник недоступен. Выберите открытое окно или основной экран.";
    if (target && (!IsWindow(target) || IsIconic(target))) goto failed;
    if (target && IsDlgButtonChecked(window, 120)) {
        if (!windowCapture || !ScreenCapture_CreateForWindow(&capture, video.device, target, false, false)) goto failed;
    } else {
        desktop.target = target;
        if (target) GetWindowThreadProcessId(target, &desktop.pid);
        error = L"DXGI недоступен. Выберите экран на NVIDIA или изолированный захват окна.";
        if (!openOutput(video.device) || !desktopArea(&capture.Rect)) goto failed;
        if (target && GetForegroundWindow() != target) pausedAt = now();
    }
    error = L"NVENC недоступен. Проверьте драйвер NVIDIA и размер окна.";
    if (advanced[ring.live]) error = L"NVENC отклонил параметры. Попробуйте H.264, P5 и один проход.";
    if (!openEncoder(&video, ring.tune.height)) goto failed;
    for (int i = 0; i < 2; i++) {
        bool enabled = IsDlgButtonChecked(window, 108 + i*2) != 0;
        ring.audioEnabled[i] = enabled;
        error = i ? L"Микрофон недоступен. Проверьте разрешения Windows." :
                    L"Звук системы недоступен. Проверьте устройство вывода.";
        if (enabled && !openAudio(&inputs[i], i == 1)) goto failed;
        inputs[i].volume = (BYTE)volume(109 + i*2);
    }
    ring.session++;
    ring.end = 0;
    games = (GameTracker){.pinned = target != NULL};
    sampleGame(target, desktop.monitor, replayTime());
    if (ring.live) {
        error = L"Не удалось создать очередь записи.";
        stream.ready = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!stream.ready) goto failed;
        nameClip(&ring);
        beginExport(ring);
    }
    running = true;
    if (capture.Item) ScreenCapture_Start(&capture, true, false, false);
    else if (!startClock(window)) {
        error = L"Не удалось запустить таймер захвата.";
        goto failed;
    }
    SetTimer(window, 1, inputs[0].reader || inputs[1].reader ? 60 : ring.live ? 200 : 500, NULL);
    controls();
    WCHAR info[160];
    StrFormat(info, ring.live ? L"%s — остановить и сохранить" : L"%s — сохранить клип", keyName);
    SetDlgItemTextW(window, 119, info);
    return;
failed:
    stop();
    notify(error, true);
}

static DWORD WINAPI saveWorker(void *unused) {
    HRESULT result = exportClip(&job);
    clearClip(&job);
    PostMessageW(window, WM_SAVED, (WPARAM)result, 0);
    return 0;
}

static void beginExport(Clip snapshot) {
    job = snapshot;
    saving = true;
    if (!job.live) feedback(L"Сохранение повтора…", false, false);
    HANDLE thread = CreateThread(NULL, 0, saveWorker, NULL, 0, NULL);
    if (thread) CloseHandle(thread);
    else {
        clearClip(&job);
        PostMessageW(window, WM_SAVED, E_FAIL, 0);
    }
}

static void updateTime(void);

static void save(void) {
    if (!running || exiting) return;
    if (ring.live) {
        stop();
        return;
    }
    if (queued.video.head) {
        notify(L"Два клипа уже сохраняются. Дождитесь завершения.", true);
        return;
    }
    if (!collectAudio()) {
        if (cache.failed) captureError(NULL);
        else notify(L"Ошибка записи звука. Проверьте устройства.", true);
        return;
    }
    INT64 end = replayTime();
    trim(end);
    if (!ring.video.head) {
        notify(L"Буфер ещё пуст. Дождитесь первого кадра.", true);
        return;
    }
    SHCreateDirectoryExW(NULL, folder, NULL);
    if (wcslen(folder) > MAX_PATH - 64) {
        notify(L"Выберите более короткий путь.", true);
        return;
    }
    Clip snapshot = ring;
    if (saving) {
        Packet *p = snapshot.video.head;
        while (p && (p->time < job.end || !p->key)) p = p->next;
        if (!p) {
            feedback(L"Предыдущий клип ещё сохраняется…", false, false);
            return;
        }
        snapshot.video.head = p;
    }
    snapshot.end = max(end, snapshot.video.tail->time + 1);
    if (!sealBlock()) {
        captureError(NULL);
        return;
    }
    checkForeground();
    assignGame(&snapshot);
    nameClip(&snapshot);
    video.forceKey = true;
    retain(snapshot.video);
    retain(snapshot.sound[0]);
    retain(snapshot.sound[1]);
    if (saving) {
        queued = snapshot;
        EnableWindow(GetDlgItem(window, 117), FALSE);
        feedback(L"Второй клип в очереди на сохранение.", false, false);
    } else beginExport(snapshot);
    updateTime();
}

static void hotkeyPressed(void) {
    ULONGLONG t = GetTickCount64();
    if (!running || (lastPress && t - lastPress < 250)) return;
    lastPress = t;
    save();
}

static void showWindow(void) {
    ShowWindow(window, SW_RESTORE);
    SetForegroundWindow(window);
}

static void trayMenu(void) {
    POINT pt;
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 201, L"Настройки");
    AppendMenuW(menu, running || !saving ? MF_STRING : MF_GRAYED, 118,
        running ? (ring.live ? L"Остановить и сохранить" : L"Остановить") :
                  (ring.live ? L"Начать запись" : L"Включить"));
    if (!ring.live) AppendMenuW(menu, running && !queued.video.head ? MF_STRING : MF_GRAYED, 117, L"Сохранить клип");
    AppendMenuW(menu, MF_STRING, 116, L"Папка клипов");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 202, L"Выход");
    SetForegroundWindow(window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, NULL);
    DestroyMenu(menu);
}

static void updateTime(void) {
    INT64 t = replayTime();
    INT64 first = ring.live ? stream.firstFrame : ring.video.head ? ring.video.head->time : 0;
    // Reset immediately. Until the MP4 succeeds, keep the old frames for a retry.
    bool pending = !ring.live && saving;
    if (pending) first = max(first, queued.video.head ? queued.end : job.end);
    int seconds = first && t > first ? (int)((t-first)/10000000) : 0;
    WCHAR text[128];
    if (pausedAt) wcscpy_s(text, ARRAYSIZE(text), L"Пауза · игра неактивна");
    else if (!first && !video.lastFrame) wcscpy_s(text, ARRAYSIZE(text), L"Ожидание кадров…");
    else if (ring.live) StrFormat(text, L"На диск   %02d:%02d:%02d", seconds/3600, seconds/60%60, seconds%60);
    else if (pending) StrFormat(text, L"Повтор   %d:%02d  ·  Сохранение…", seconds/60, seconds%60);
    else StrFormat(text, L"Повтор   %d:%02d  ·  %s  %u МБ", seconds/60, seconds%60, useSSD ? L"SSD" : L"ОЗУ", (UINT)(used() >> 20));
    InvalidateRect(GetDlgItem(window, 123), NULL, FALSE);
    SetDlgItemTextW(window, 101, text);
}

static void tick(void) {
    static INT64 last;
    if (!running) return;
    if (cache.folder[0]) reapWrites();
    if (cache.failed || !collectAudio()) {
        captureError(L"Устройство звука отключено. Включите запись заново.");
        return;
    }
    if (ring.live) {
        if (capture.Item && video.lastFrame && replayTime() - video.lastFrame >= 10000000 &&
            !submitSurface(&video, replayTime())) {
            stop();
            notify(L"Ошибка NVENC. Запись остановлена.", true);
            return;
        }
        bool first = !stream.firstFrame && ring.video.head;
        if (!sendBatch(0)) {
            stop();
            notify(L"Диск не успевает записывать видео. Запись остановлена.", true);
            return;
        }
        if (first) feedback(L"Запись на диск началась", false, false);
        if (GetTickCount64() >= stream.nextDiskCheck) {
            stream.nextDiskCheck = GetTickCount64() + 1000;
            if (!diskSpaceOK(folder)) {
                stop();
                notify(L"Мало места на диске. Запись остановлена.", true);
                return;
            }
        }
    }
    INT64 t = now();
    if (t - last < 5000000) return;
    last = t;
    checkForeground();
    t = replayTime();
    trim(t);
    if (IsWindowVisible(window)) updateTime();
}

static INT_PTR CALLBACK dialogProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
        window = hwnd;
        initAppearance();
        tray = (NOTIFYICONDATAW){.cbSize=sizeof(tray), .hWnd=hwnd, .uID=1, .uCallbackMessage=WM_TRAY};
        refreshTray(NIM_ADD);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)tray.hIcon);
        loadSettings();
        controls();
        // A tray launch must not give a hidden control keyboard focus.
        return FALSE;
    }
    if (msg == trayRestart) {
        refreshTray(NIM_ADD);
        return TRUE;
    }
    switch (msg) {
    case WM_ACTIVATE:
        if (assigningKey && LOWORD(w) == WA_INACTIVE) finishBinding(L"Назначение отменено.");
        return FALSE;
    case WM_HSCROLL: {
        int id = GetDlgCtrlID((HWND)l);
        if ((id == 109 || id == 111) && IsWindowEnabled((HWND)l)) {
            displayVolume(id, LOWORD(w) != TB_THUMBTRACK);
            return TRUE;
        }
        return FALSE;
    }
    case WM_NOTIFY: {
        NMHDR *header = (NMHDR*)l;
        if (header->code == NM_CUSTOMDRAW && (header->idFrom == 109 || header->idFrom == 111)
            && ((NMCUSTOMDRAW*)l)->dwDrawStage == CDDS_PREPAINT) {
            drawSlider((NMCUSTOMDRAW*)l);
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, CDRF_SKIPDEFAULT);
            return TRUE;
        }
        return FALSE;
    }
    case WM_CTLCOLORDLG:
        return (INT_PTR)background;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)w, GetDlgCtrlID((HWND)l) == 127 || GetDlgCtrlID((HWND)l) == 128 ? INK : LABEL);
        SetBkColor((HDC)w, BG);
        return (INT_PTR)background;
    case WM_CTLCOLORLISTBOX:
        SetBkColor((HDC)w, PANEL);
        SetTextColor((HDC)w, INK);
        return (INT_PTR)listBackground;
    case WM_MEASUREITEM:
        ((MEASUREITEMSTRUCT*)l)->itemHeight = px(27);
        return TRUE;
    case WM_DRAWITEM:
        drawListItem((DRAWITEMSTRUCT*)l);
        return TRUE;
    case WM_SAMPLE:
        InterlockedExchange(&desktop.pending, 0);
        if (running && desktop.thread) {
            const WCHAR *error = sampleDesktop();
            if (error) captureError(error);
        }
        return TRUE;
    case WM_TIMER:
        tick();
        return TRUE;
    case WM_FAILURE:
        if (running) captureError((const WCHAR*)l);
        return TRUE;
    case WM_SAVED: {
        saving = false;
        if (job.live) {
            closeStream();
            if (running) stop();
        }
        if (running && SUCCEEDED((HRESULT)w) && ring.session == job.session) discardSaved(job.end);
        if (!running) controls();
        else EnableWindow(GetDlgItem(window, 117), TRUE);
        WCHAR text[200];
        if (SUCCEEDED((HRESULT)w) && !job.game[0])
            StrFormat(text, L"Сохранено в общей папке  ·  %s", wcsrchr(job.path, L'\\') + 1);
        else if (SUCCEEDED((HRESULT)w))
            StrFormat(text, job.live ? L"Запись сохранена  ·  %s\\%s" : L"Повтор сохранён  ·  %s\\%s",
                job.game, wcsrchr(job.path, L'\\') + 1);
        else if ((HRESULT)w == HRESULT_FROM_WIN32(ERROR_NO_DATA))
            StrFormat(text, L"Нет кадров. Файл не создан.");
        else StrFormat(text, L"Ошибка 0x%08X. Проверьте папку и место на диске.", (UINT)w);
        feedback(text, FAILED((HRESULT)w), true);
        if (queued.video.head) {
            beginExport(queued);
            queued = (Clip){0};
        } else if (exiting) DestroyWindow(hwnd);
        if (running) updateTime();
        return TRUE;
    }
    case WM_INPUT:
        if (running && rawPress((HRAWINPUT)l)) hotkeyPressed();
        return FALSE;
    case WM_HOTKEY:
        if (w == 1) hotkeyPressed();
        return TRUE;
    case WM_TRAY:
        if (!IsWindowEnabled(hwnd)) return TRUE;
        if (l == WM_LBUTTONUP) showWindow();
        if (l == WM_RBUTTONUP) trayMenu();
        return TRUE;
    case WM_COMMAND:
        if (exiting) return TRUE;
        if (!running && !ring.live && HIWORD(w) == BN_CLICKED && (LOWORD(w) == 146 || LOWORD(w) == 147)) {
            useSSD = LOWORD(w) == 147;
            controls();
            saveSettings();
            return TRUE;
        }
        if (!running && HIWORD(w)==BN_CLICKED && (LOWORD(w)==143 || LOWORD(w)==144)) {
            bool enable = IsDlgButtonChecked(hwnd,143) != 0;
            if (!enable || DialogBoxParamW(GetModuleHandleW(NULL),MAKEINTRESOURCE(300),hwnd,advancedProc,0)==IDOK) {
                advanced[ring.live] = enable;
                DWORD state = enable;
                RegSetKeyValueW(HKEY_CURRENT_USER,SETTINGS,ring.live ? L"Option151" : L"Option150",
                                REG_DWORD,&state,sizeof(state));
            }
            controls();
            return TRUE;
        }
        if (HIWORD(w) == BN_CLICKED && (LOWORD(w) == 137 || LOWORD(w) == 138)) {
            if (!running && !saving) {
                ring.live = LOWORD(w) == 138;
                controls();
            }
            return TRUE;
        }
        if (LOWORD(w) == 142 && HIWORD(w) == BN_CLICKED) {
            saveSettings();
            return TRUE;
        }
        if (HIWORD(w) == CBN_DROPDOWN && LOWORD(w) == 102) refreshSources();
        if (HIWORD(w) == CBN_CLOSEUP) InvalidateRect((HWND)l, NULL, FALSE);
        if (!running && HIWORD(w) == BN_CLICKED && LOWORD(w) >= 130 && LOWORD(w) <= 134) {
            chooseQuality(LOWORD(w)-130);
            controls();
            saveSettings();
            return TRUE;
        }
        if (HIWORD(w) == CBN_SELCHANGE || (HIWORD(w) == BN_CLICKED &&
            (LOWORD(w) == 108 || LOWORD(w) == 110 || LOWORD(w) == 113 || LOWORD(w) == 120 || LOWORD(w) == 125))) {
            if (LOWORD(w) == 113) setAutostart();
            if (LOWORD(w) >= 103 && LOWORD(w) <= 105) chooseQuality(4);
            if (LOWORD(w) == 106 && profile != 4 && !advanced[ring.live]) fitBuffer();
            if (!running) controls();
            saveSettings();
        }
        switch (LOWORD(w)) {
        case 112:
            if (!running && HIWORD(w) == BN_CLICKED) {
                assigningKey = true;
                SetFocus(GetDlgItem(window, 112));
                SetDlgItemTextW(window, 112, L"Нажмите клавишу…");
                SetDlgItemTextW(window, 119, L"Клавиша или кнопка мыши 3–5. Esc — отмена.");
            }
            break;
        case 148: case 154: if (!running) browse(true); break;
        case 115: browse(false); break;
        case 117:
            if (!ring.live) { save(); break; }
            // fall through
        case 116:
            SHCreateDirectoryExW(hwnd, folder, NULL);
            ShellExecuteW(hwnd, L"open", folder, NULL, NULL, SW_SHOWNORMAL);
            break;
        case 118:
            if (running) stop();
            else start();
            break;
        case 201: showWindow(); break;
        case 202:
            exiting = true;
            stop();
            if (!saving) DestroyWindow(hwnd);
            else EnableWindow(hwnd, FALSE);
            break;
        case IDCANCEL: ShowWindow(hwnd, SW_HIDE); break;
        }
        return TRUE;
    case WM_SYSCOMMAND:
        if ((w & 0xfff0) != SC_MINIMIZE) return FALSE;
        // fall through
    case WM_CLOSE:
        if (assigningKey) finishBinding(L"Назначение отменено.");
        ShowWindow(hwnd, SW_HIDE);
        return TRUE;
    case WM_DESTROY:
        if (popup) DestroyWindow(popup);
        Shell_NotifyIconW(NIM_DELETE, &tray);
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR args, int show) {
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\ReplayCapture.Native");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"#32770", L"Replay Capture");
        if (other) PostMessageW(other, WM_COMMAND, 201, 0);
        return 0;
    }
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    frequency = hz.QuadPart;
    RTL_OSVERSIONINFOW version = {sizeof(version)};
    if (RtlGetVersion(&version) || version.dwMajorVersion < 10) {
        MessageBoxW(NULL, L"Требуется Windows 10 или 11 x64.", L"Replay Capture", MB_ICONERROR);
        return 1;
    }
    INITCOMMONCONTROLSEX init = {sizeof(init), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    if (!InitCommonControlsEx(&init) || FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 1;
    dpi = systemDpi();
    windowCapture = ScreenCapture_IsSupported() && ScreenCapture_Create(&capture, onFrame, false);
    trayRestart = RegisterWindowMessageW(L"TaskbarCreated");
    HWND hwnd = CreateDialogParamW(instance, MAKEINTRESOURCE(100), NULL, dialogProc, 0);
    if (!hwnd) return 1;
    if (!wcscmp(args, L"/tray")) {
        if (setting(102, 0)) notify(L"Выберите окно игры, чтобы начать запись.", false);
        else {
            start();
            if (!running) showWindow();
            else notify(L"Включена запись основного экрана.", false);
        }
    } else if (wcscmp(args, L"/background")) {
        ShowWindow(hwnd, show);
        if (GetForegroundWindow() == hwnd) SetFocus(GetDlgItem(hwnd, 118));
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (assigningKey && assignmentMessage(&msg)) continue;
        if (msg.message == WM_HOTKEY || msg.message == WM_INPUT || !IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    freeAppearance();
    ScreenCapture_Release(&capture);
    RoUninitialize();
    CloseHandle(mutex);
    return 0;
}

