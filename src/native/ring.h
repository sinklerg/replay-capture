#include "cache.h"

// The capture thread owns each queue. Export retains only the selected packets.
typedef struct Packet {
    struct Packet *next;
    DiskBlock *block;
    DWORD offset;
    LONG refs;
    INT64 time;
    DWORD size;
    bool key;
    BYTE volume;
    BYTE data[];
} Packet;

typedef struct {
    Packet *head, *tail;
    size_t bytes;
} Queue;

enum { RATE_VBR, RATE_CBR, RATE_QP };
typedef struct {
    UINT codec, preset, mode, passes, height, fps, mbps, peak, qp, keyMs, aq, profile;
    UINT aac, mono, highPass, gateDb, ratio, ceilingDb, duckDb;
    int micMs;
} Tuning;

#define GAME_NAME_CAP 81

static Tuning defaults(void) {
    return (Tuning){.preset=5, .fps=60, .mbps=50, .peak=75, .qp=20, .keyMs=1000, .aq=7, .aac=160};
}

typedef struct {
    Queue video, sound[2];
    Tuning tune;
    UINT width, height, fps, bitrate;
    bool audioEnabled[2];
    bool denoise, live;
    UINT session;
    INT64 end;
    WCHAR game[GAME_NAME_CAP];
    WCHAR path[MAX_PATH];
} Clip;

static Clip ring;
static INT64 frequency, history;
static INT64 pausedAt, excludedTime, resumedAt;
static size_t limitBytes;

static INT64 now(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart / frequency * 10000000 + (t.QuadPart % frequency) * 10000000 / frequency;
}

static INT64 replayTime(void) {
    return (pausedAt ? pausedAt : now()) - excludedTime;
}

static bool append(Queue *q, INT64 time, bool key, const void *data, DWORD size) {
    bool disk = cache.folder[0] && !ring.live;
    if (disk && !reserveBlock(size)) return false;
    Packet *p = malloc(sizeof(Packet) + (disk ? 0 : size));
    if (!p) return false;
    p->block = disk ? cache.active : NULL;
    p->refs = 1;
    p->time = time;
    p->key = key;
    p->volume = 100;
    p->size = size;
    p->next = NULL;
    BYTE *dest = p->data;
    if (p->block) {
        InterlockedIncrement(&p->block->refs);
        p->offset = p->block->size;
        dest = p->block->data + p->offset;
        p->block->size += size;
    }
    if (data) memcpy(dest, data, size);
    else memset(dest, 0, size);
    if (q->tail) q->tail->next = p;
    else q->head = p;
    q->tail = p;
    q->bytes += sizeof(Packet) + size;
    return true;
}

static void pop(Queue *q) {
    Packet *p = q->head;
    if (p == q->tail) q->tail = q->head = NULL;
    else q->head = p->next;
    q->bytes -= sizeof(Packet) + p->size;
    if (!InterlockedDecrement(&p->refs)) {
        releaseBlock(p->block);
        free(p);
    }
}

static void clearClip(Clip *clip) {
    while (clip->video.head) pop(&clip->video);
    for (int i = 0; i < 2; i++)
        while (clip->sound[i].head) pop(&clip->sound[i]);
}

static void retain(Queue q) {
    for (Packet *p = q.head; p; p = p->next) {
        InterlockedIncrement(&p->refs);
        if (p == q.tail) break;
    }
}

static size_t used(void) {
    return ring.video.bytes + ring.sound[0].bytes + ring.sound[1].bytes;
}

static void trim(INT64 end) {
    if (ring.live) return;
    Queue *video = &ring.video;
    while (video->head && (video->head->time < end - history - ring.tune.keyMs * 10000LL ||
           used() > limitBytes || !video->head->key)) {
        pop(video);
    }
    INT64 cutoff = video->head ? video->head->time : end - 1000000;
    for (int i = 0; i < 2; i++) {
        Queue *q = &ring.sound[i];
        while (q->head && (q->head->time < cutoff - 1000000 || used() > limitBytes)) pop(q);
    }
}

// Keep everything captured while the previous snapshot was being written.
static void discardSaved(INT64 boundary) {
    while (ring.video.head && (ring.video.head->time < boundary || !ring.video.head->key))
        pop(&ring.video);
    for (int i = 0; i < 2; ++i) {
        Queue *q = &ring.sound[i];
        while (q->head && q->head->time + (INT64)(q->head->size / 4)*10000000/48000 <= boundary)
            pop(q);
    }
}
