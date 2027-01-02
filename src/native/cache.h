// Only the capture thread changes the active block and the list of pending writes.
// Each packet pins its block, including while it belongs to a queued export.
#define BLOCK_BYTES (4u << 20)
typedef struct {
    LONG refs;
    HANDLE file, ready;
    BYTE *data;
    DWORD size, capacity;
    bool written;
} DiskBlock;

static struct {
    WCHAR folder[MAX_PATH];
    DiskBlock *active, *pending[6];
    bool failed;
} cache;

static void releaseBlock(DiskBlock *b) {
    if (!b || InterlockedDecrement(&b->refs)) return;
    if (b->file != INVALID_HANDLE_VALUE) CloseHandle(b->file);
    if (b->ready) CloseHandle(b->ready);
    free(b->data);
    free(b);
}

static DWORD WINAPI storeBlock(void *arg) {
    DiskBlock *b = arg;
    DWORD bytes = 0;
    b->written = WriteFile(b->file, b->data, b->size, &bytes, NULL) && bytes == b->size;
    free(b->data);
    b->data = NULL;
    SetEvent(b->ready);
    releaseBlock(b);
    return 0;
}

static void reapWrites(void) {
    for (int i = 0; i < ARRAYSIZE(cache.pending); ++i) {
        DiskBlock *b = cache.pending[i];
        if (b && WaitForSingleObject(b->ready, 0) == WAIT_OBJECT_0) {
            if (!b->written) cache.failed = true;
            cache.pending[i] = NULL;
            releaseBlock(b);
        }
    }
}

static void closeCache(void) {
    releaseBlock(cache.active);
    cache.active = NULL;
    for (int i = 0; i < ARRAYSIZE(cache.pending); ++i) {
        releaseBlock(cache.pending[i]);
        cache.pending[i] = NULL;
    }
    cache.folder[0] = 0;
    cache.failed = false;
}

// Seal before publishing a snapshot. Later packets always go to a new block.
static bool sealBlock(void) {
    DiskBlock *b = cache.active;
    if (!b || !b->size) return !cache.failed;
    reapWrites();
    if (cache.failed) return false;
    for (int i = 0; i < ARRAYSIZE(cache.pending); ++i) {
        if (cache.pending[i]) continue;
        InterlockedIncrement(&b->refs);
        if (!QueueUserWorkItem(storeBlock, b, WT_EXECUTEDEFAULT)) {
            releaseBlock(b);
            break;
        }
        cache.pending[i] = b;
        cache.active = NULL;
        return true;
    }
    cache.failed = true;
    return false;
}

static bool allocateBlock(DWORD size) {
    static DWORD sequence;
    WCHAR path[MAX_PATH];
    ULARGE_INTEGER available;
    if (!GetDiskFreeSpaceExW(cache.folder, &available, NULL, NULL) ||
        available.QuadPart < (256ull << 20) + size) return false;
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\rc-%08x-%016llx-%08x.tmp",
        cache.folder, GetCurrentProcessId(), GetTickCount64(), ++sequence) < 0) return false;
    DiskBlock *b = calloc(1, sizeof(*b));
    if (!b) return false;
    b->refs = 1;
    b->capacity = max(size, BLOCK_BYTES);
    b->file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW,
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    b->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    b->data = malloc(b->capacity);
    if (b->file == INVALID_HANDLE_VALUE || !b->ready || !b->data) {
        releaseBlock(b);
        return false;
    }
    cache.active = b;
    return true;
}

static bool openCache(const WCHAR *folderPath) {
    if (!folderPath[0] || wcslen(folderPath) > MAX_PATH-64) return false;
    wcscpy_s(cache.folder, MAX_PATH, folderPath);
    if (allocateBlock(0)) return true;
    closeCache();
    return false;
}

static bool reserveBlock(DWORD size) {
    if (cache.failed) return false;
    if (cache.active && size > cache.active->capacity - cache.active->size) {
        if (cache.active->size) {
            if (!sealBlock()) return false;
        } else {
            releaseBlock(cache.active);
            cache.active = NULL;
        }
    }
    if (cache.active || allocateBlock(size)) return true;
    cache.failed = true;
    return false;
}
