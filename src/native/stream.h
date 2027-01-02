// A single background sink owns the MP4. Only the packet handoff takes the lock.
typedef struct {
    SRWLOCK lock;
    HANDLE ready;
    Clip pending;
    INT64 firstFrame;
    ULONGLONG nextDiskCheck;
} FileStream;

static FileStream stream;

static void moveQueue(Queue *dest, Queue *src) {
    if (!src->head) return;
    if (dest->tail) dest->tail->next = src->head;
    else dest->head = src->head;
    dest->tail = src->tail;
    dest->bytes += src->bytes;
    *src = (Queue){0};
}

static void movePackets(Clip *dest, Clip *src) {
    moveQueue(&dest->video, &src->video);
    for (int i = 0; i < 2; ++i) moveQueue(&dest->sound[i], &src->sound[i]);
}

// An end time of zero means that the recording continues.
static bool sendBatch(INT64 end) {
    if (!stream.firstFrame && ring.video.head) stream.firstFrame = ring.video.head->time;
    if (!stream.firstFrame) {
        clearClip(&ring);
        if (!end) return true;
    }
    AcquireSRWLockExclusive(&stream.lock);
    movePackets(&stream.pending, &ring);
    stream.pending.end = end;
    if (end) wcscpy_s(stream.pending.game, GAME_NAME_CAP, ring.game);
    size_t waiting = stream.pending.video.bytes + stream.pending.sound[0].bytes + stream.pending.sound[1].bytes;
    ReleaseSRWLockExclusive(&stream.lock);
    SetEvent(stream.ready);
    return waiting < (64u << 20);
}

static void receiveBatch(Clip *out) {
    WaitForSingleObject(stream.ready, INFINITE);
    AcquireSRWLockExclusive(&stream.lock);
    movePackets(out, &stream.pending);
    out->end = stream.pending.end;
    if (out->end) wcscpy_s(out->game, GAME_NAME_CAP, stream.pending.game);
    ReleaseSRWLockExclusive(&stream.lock);
}

static void closeStream(void) {
    if (stream.ready) CloseHandle(stream.ready);
    clearClip(&stream.pending);
    stream = (FileStream){0};
}

static bool diskSpaceOK(const WCHAR *directory) {
    ULARGE_INTEGER available;
    return GetDiskFreeSpaceExW(directory, &available, NULL, NULL) && available.QuadPart > (128ull << 20);
}
