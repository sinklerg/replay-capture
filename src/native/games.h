#include <shlwapi.h>

#define DESKTOP_NAME L"Рабочий стол"

// Only the capture thread looks up windows. Each export gets its own name.
typedef struct {
    bool pinned;
    HWND last;
    DWORD pid;
    WCHAR active[GAME_NAME_CAP], recent[GAME_NAME_CAP];
    INT64 seen;
} GameTracker;
static GameTracker games;

static void cleanGameName(WCHAR *name, size_t limit) {
    size_t n = 0;
    for (; n < limit && name[n]; ++n)
        if (name[n] < 32 || wcschr(L"<>:\"/\\|?*", name[n])) name[n] = L'_';
    while (n && (name[n-1] == L'.' || name[n-1] == L' ' || IS_HIGH_SURROGATE(name[n-1]))) --n;
    name[n] = 0;
    if (!n) {
        wcscpy_s(name, GAME_NAME_CAP, DESKTOP_NAME);
        return;
    }
    size_t stem = wcscspn(name, L".");
    while (stem && name[stem-1] == L' ') --stem;
    if ((stem == 3 && (!_wcsnicmp(name,L"CON",3) || !_wcsnicmp(name,L"PRN",3) ||
                       !_wcsnicmp(name,L"AUX",3) || !_wcsnicmp(name,L"NUL",3))) ||
        (stem == 4 && (!_wcsnicmp(name,L"COM",3) || !_wcsnicmp(name,L"LPT",3)) &&
                      wcschr(L"0123456789¹²³", name[3])))
    {
        size_t keep = min(n, limit-1);
        memmove(name+1, name, keep*sizeof(WCHAR));
        name[0] = L'_';
        name[keep+1] = 0;
    }
}

static bool ignoreProcess(const WCHAR *exe) {
    static const WCHAR *skip[] = {
        L"explorer", L"ShellExperienceHost", L"StartMenuExperienceHost", L"SearchHost", L"SearchApp",
        L"TextInputHost", L"Taskmgr", L"SystemSettings", L"GameBar", L"GameBarFTServer",
        L"steam", L"steamwebhelper", L"GameOverlayUI", L"EpicGamesLauncher", L"RiotClientUx",
        L"Battle.net", L"EADesktop", L"upc", L"UbisoftConnect", L"NVIDIA Overlay",
        L"Discord", L"Telegram", L"chrome", L"msedge", L"firefox", L"brave", L"opera"
    };
    for (size_t i = 0; i < ARRAYSIZE(skip); ++i)
        if (!_wcsicmp(exe, skip[i])) return true;
    return false;
}

static void gameFromPath(WCHAR *out, const WCHAR *path, bool pinned) {
    const WCHAR *file = PathFindFileNameW(path);
    WCHAR stem[256];
    wcsncpy_s(stem, ARRAYSIZE(stem), file, _TRUNCATE);
    WCHAR *dot = wcsrchr(stem, L'.');
    if (dot) *dot = 0;
    out[0] = 0;
    if (!pinned && ignoreProcess(stem)) return;

    static const WCHAR common[] = L"\\steamapps\\common\\";
    const WCHAR *install = StrStrIW(path, common);
    if (install) install += ARRAYSIZE(common)-1;
    WCHAR *suffix = StrStrIW(stem, L"-Win64-Shipping");
    if (!suffix) suffix = StrStrIW(stem, L"-Win32-Shipping");
    if (suffix) *suffix = 0;
    if (!_wcsicmp(stem, L"cs2")) wcscpy_s(out, GAME_NAME_CAP, L"Counter-Strike 2");
    else if (!_wcsicmp(stem, L"SquadGame")) wcscpy_s(out, GAME_NAME_CAP, L"Squad");
    else if (install && install < file) {
        size_t len = wcscspn(install, L"\\");
        wcsncpy_s(out, GAME_NAME_CAP, install, min(len, GAME_NAME_CAP-1));
    } else if (!_wcsicmp(stem,L"game") && file > path+1) {
        const WCHAR *parent = file-1;
        while (parent > path && parent[-1] != L'\\') --parent;
        size_t len = file-1-parent;
        wcsncpy_s(out, GAME_NAME_CAP, parent, min(len, GAME_NAME_CAP-1));
    } else wcsncpy_s(out, GAME_NAME_CAP, stem, _TRUNCATE);
    cleanGameName(out, GAME_NAME_CAP-1);
}

static void sampleGame(HWND target, HMONITOR monitor, INT64 time) {
    HWND h = target ? target : GetForegroundWindow();
    DWORD pid = 0;
    if (!h || !GetWindowThreadProcessId(h, &pid) || pid == GetCurrentProcessId()) return;
    if (!target && (IsIconic(h) || MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != monitor)) return;
    if (h != games.last || pid != games.pid) {
        games.last = h;
        games.pid = pid;
        games.active[0] = 0;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process) {
            WCHAR path[2048];
            DWORD length = ARRAYSIZE(path);
            if (QueryFullProcessImageNameW(process, 0, path, &length))
                gameFromPath(games.active, path, games.pinned);
            CloseHandle(process);
        }
        if (target && !games.active[0] && GetWindowTextW(h, games.active, GAME_NAME_CAP))
            cleanGameName(games.active, GAME_NAME_CAP-1);
    }
    if (games.active[0]) {
        wcscpy_s(games.recent, GAME_NAME_CAP, games.active);
        games.seen = time;
    }
}

static void assignGame(Clip *clip) {
    bool valid = games.pinned || clip->live || (clip->video.head && games.seen >= clip->video.head->time);
    wcscpy_s(clip->game, GAME_NAME_CAP, valid && games.recent[0] ? games.recent : DESKTOP_NAME);
}
