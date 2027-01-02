// Hardware smoke test. Uses synthetic video and audio only.
#include "app.c"
#include <math.h>
#include <stdio.h>
#define VERIFY(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)

static DWORD WINAPI testWriter(void *arg) {
    return (DWORD)exportClip((Clip*)arg);
}

static int testAudioProcessing(void) {
    Tuning t = defaults();
    VERIFY(validTuning(&t));
    t.peak = 32;
    VERIFY(!validTuning(&t));
    t = defaults();
    int input[2] = {1200000, -1200000}, voice[2] = {0}, silent[2] = {0};
    short result[2];
    t.mono = 1;
    Dynamics d = dynamics(&t);
    renderAudio(&d,&t,input,silent,result,1);
    VERIFY(result[0] == 0);
    t.mono = 0;
    t.highPass = 120;
    d = dynamics(&t);
    for (int i=0; i<2000; ++i) renderAudio(&d,&t,silent,input,result,1);
    VERIFY(abs(result[0]) < 2);
    t.highPass = 0;
    t.gateDb = 40;
    d = dynamics(&t);
    voice[0] = 5000;
    renderAudio(&d,&t,silent,voice,result,1);
    VERIFY(result[0] == 0);
    t.gateDb = 0;
    t.duckDb = 6;
    t.ratio = 4;
    d = dynamics(&t);
    voice[0] = 2400000;
    for (int i=0; i<4000; ++i) renderAudio(&d,&t,input,voice,result,1);
    VERIFY(result[1] < -5900 && result[1] > -6100);
    VERIFY(result[0] > 12000 && result[0] < 13000);
    t.ceilingDb = 3;
    d = dynamics(&t);
    renderAudio(&d,&t,input,voice,result,1);
    VERIFY(result[0] > 23000 && result[0] <= 23200);
    printf("Audio processing OK\n");
    return 0;
}

static int testGameFolders(const WCHAR *root) {
    WCHAR name[GAME_NAME_CAP];
    gameFromPath(name, L"D:\\SteamApps\\Common\\Моя игра\\bin\\client.exe", false);
    VERIFY(!wcscmp(name, L"Моя игра"));
    gameFromPath(name, L"C:\\Games\\SquadGame-Win64-Shipping.exe", true);
    VERIFY(!wcscmp(name, L"Squad"));
    gameFromPath(name, L"C:\\Windows\\explorer.exe", false);
    VERIFY(!name[0]);
    gameFromPath(name, L"C:\\Games\\Game A\\game.exe", false);
    VERIFY(!wcscmp(name, L"Game A"));
    wcscpy_s(name, GAME_NAME_CAP, L"Имя:/\\*?. ");
    cleanGameName(name, GAME_NAME_CAP-1);
    VERIFY(!wcscmp(name,L"Имя_____"));
    wcscpy_s(name, GAME_NAME_CAP, L"CON.txt");
    cleanGameName(name, GAME_NAME_CAP-1);
    VERIFY(!wcscmp(name, L"_CON.txt"));

    Packet frame = {.time = 10};
    Clip clip = {0};
    clip.video.head = &frame;
    games = (GameTracker){.recent = L"Squad", .seen = 12};
    assignGame(&clip);
    VERIFY(!wcscmp(clip.game, L"Squad"));
    frame.time = 13;
    assignGame(&clip);
    VERIFY(!wcscmp(clip.game, DESKTOP_NAME));
    games.pinned = true;
    assignGame(&clip);
    VERIFY(!wcscmp(clip.game, L"Squad"));
    games = (GameTracker){0};

    WCHAR tmp[MAX_PATH];
    VERIFY(GetTempFileNameW(root, L"rc", 0, tmp));
    swprintf_s(clip.path, MAX_PATH, L"%s\\collision-%u.mp4", root, GetCurrentProcessId());
    Clip duplicate = clip;
    VERIFY(SUCCEEDED(finishClip(&clip, tmp)));
    VERIFY(GetTempFileNameW(root, L"rc", 0, tmp));
    VERIFY(SUCCEEDED(finishClip(&duplicate, tmp)));
    VERIFY(wcsstr(duplicate.path, L"-2.mp4"));
    VERIFY(DeleteFileW(duplicate.path));
    // A file blocking the game directory must not cost us a finished recording.
    WCHAR blocker[MAX_PATH];
    VERIFY(GetTempFileNameW(root, L"rc", 0, blocker));
    wcscpy_s(duplicate.game, GAME_NAME_CAP, PathFindFileNameW(blocker));
    swprintf_s(duplicate.path, MAX_PATH, L"%s\\fallback-%u.mp4", root, GetCurrentProcessId());
    VERIFY(SUCCEEDED(finishClip(&duplicate, clip.path)));
    VERIFY(!duplicate.game[0] && DeleteFileW(duplicate.path) && DeleteFileW(blocker));
    printf("Game folders OK\n");
    return 0;
}

static int testDisk(const WCHAR *root, INT64 base) {
    Clip source = ring;
    ring.video = ring.sound[0] = ring.sound[1] = (Queue){0};
    VERIFY(!openCache(source.path)); // a regular file cannot hold the cache
    VERIFY(!cache.folder[0]);
    VERIFY(openCache(root));
    Packet *mic = source.sound[1].head;
    int count = 0;
    for (Packet *p = source.video.head; p; p = p->next) {
        VERIFY(append(&ring.video, p->time, p->key, p->data, p->size));
        VERIFY(ring.video.tail->block);
        while (mic && mic->time < p->time + 166667) {
            VERIFY(append(&ring.sound[1], mic->time, false, mic->data, mic->size));
            VERIFY(ring.sound[1].tail->block);
            mic = mic->next;
        }
        if (++count % 12 == 0) Sleep(12);
    }
    VERIFY(!mic && sealBlock());
    Clip snapshot = ring;
    retain(snapshot.video);
    retain(snapshot.sound[1]);
    swprintf_s(snapshot.path, MAX_PATH, L"%s\\ssd-%u.mp4", root, GetCurrentProcessId());
    HANDLE worker = CreateThread(NULL, 0, testWriter, &snapshot, 0, NULL);
    VERIFY(worker);
    // The writer must keep its files alive through rollover and a full stop.
    VERIFY(append(&ring.video, base+30000000, true, source.video.head->data, source.video.head->size));
    VERIFY(append(&ring.sound[0], base+30000000, false, NULL, 1920));
    trim(base+history+ring.tune.keyMs*10000LL+30000000);
    VERIFY(ring.video.head == ring.video.tail && ring.video.head->time == base+30000000);
    clearClip(&ring);
    closeCache();
    VERIFY(WaitForSingleObject(worker, 30000) == WAIT_OBJECT_0);
    DWORD status;
    VERIFY(GetExitCodeThread(worker, &status));
    CloseHandle(worker);
    VERIFY(SUCCEEDED((HRESULT)status));
    PacketReader reader = {0};
    Queue from[] = {source.video, source.sound[1]}, to[] = {snapshot.video, snapshot.sound[1]};
    for (int i = 0; i < 2; ++i) {
        Packet *s = from[i].head, *d = to[i].head;
        for (; s && d; s = s->next, d = d == to[i].tail ? NULL : d->next) {
            VERIFY(s->size == d->size && s->time == d->time && s->key == d->key);
            const BYTE *data = packetData(&reader, d);
            VERIFY(data && !memcmp(data, s->data, s->size));
        }
        VERIFY(!s && !d);
    }
    free(reader.data);
    clearClip(&snapshot);
    ring = source;
    printf("SSD rollover, export during stop, video and PCM byte comparison OK\n");
    return 0;
}

static int testContinuous(WCHAR *folderPath, INT64 base) {
    Clip source = ring;
    ring.video = ring.sound[0] = ring.sound[1] = (Queue){0};
    ring.live = true;
    ring.end = 0;
    ring.audioEnabled[0] = true;
    history = 10000000;
    limitBytes = 1024;
    Clip file = ring;
    swprintf_s(file.path, MAX_PATH, L"%s\\continuous-%u.mp4", folderPath, GetCurrentProcessId());
    stream.ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    VERIFY(stream.ready);
    HANDLE worker = CreateThread(NULL, 0, testWriter, &file, 0, NULL);
    VERIFY(worker);
    for (int repeat = 0; repeat < 2; ++repeat) {
        INT64 shift = repeat * 30000000LL;
        Packet *mic = source.sound[1].head;
        int frames = 0;
        for (Packet *p = source.video.head; p; p = p->next) {
            VERIFY(append(&ring.video, p->time + shift, p->key, p->data, p->size));
            trim(p->time + shift);
            VERIFY(ring.video.tail);
            while (mic && mic->time < p->time + 166667) {
                VERIFY(append(&ring.sound[1], mic->time + shift, false, mic->data, mic->size));
                mic = mic->next;
            }
            if (++frames % 17 == 0) {
                VERIFY(sendBatch(0));
                VERIFY(!used());
                Sleep(18);
            }
        }
    }
    gameFromPath(ring.game, L"C:\\Games\\cs2.exe", false);
    VERIFY(sendBatch(base + 60000000));
    VERIFY(WaitForSingleObject(worker, 30000) == WAIT_OBJECT_0);
    DWORD status;
    VERIFY(GetExitCodeThread(worker, &status));
    CloseHandle(worker);
    printf("Continuous 360 frames with AAC: %08X\n", status);
    VERIFY(SUCCEEDED((HRESULT)status));
    VERIFY(wcsstr(file.path, L"\\Counter-Strike 2\\continuous-"));
    VERIFY(GetFileAttributesW(file.path) != INVALID_FILE_ATTRIBUTES);
    VERIFY(!file.video.head && !stream.pending.video.head);
    clearClip(&file);
    closeStream();
    ring = source;
    discardSaved(base + 10000000);
    VERIFY(ring.video.head && ring.video.head->key && ring.video.head->time >= base + 10000000);
    VERIFY(ring.sound[1].head && ring.sound[1].head->time == base + 10000000);
    return 0;
}

int wmain(int argc, WCHAR **argv) {
    VERIFY(argc == 2 || argc == 3);
    VERIFY(!testGameFolders(argv[1]));
    VERIFY(!testAudioProcessing());
    // Export must preserve the separate levels before and after a live adjustment.
    Queue track = {0};
    short sound[] = {1000, -1000, 1000, -1000};
    VERIFY(append(&track, 0, false, sound, sizeof(sound)));
    track.tail->volume = 37;
    VERIFY(append(&track, 417, false, sound, sizeof(sound)));
    track.tail->volume = 150;
    Packet *head = track.head;
    int sum[8] = {0};
    mix(track, &head, 0, 0, 4, sum, NULL);
    VERIFY(sum[0] == 37000 && sum[3] == -37000 && sum[4] == 150000 && sum[7] == -150000);
    while (track.head) pop(&track);
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    frequency = hz.QuadPart;
    history = 150000000;
    limitBytes = 256 << 20;
    ring.fps = 60;
    ring.tune = defaults();
    if (argc == 3) {
        Tuning *t = &ring.tune;
        if (!wcscmp(argv[2], L"hevc")) {
            t->codec = 1;
            t->mode = RATE_QP;
            t->qp = 25;
            t->preset = 3;
            t->mono = 1;
            t->aac = 96;
            t->micMs = -120;
        } else {
            t->mode = RATE_CBR;
            t->passes = 1;
            t->preset = 6;
            t->profile = 2;
            t->aac = 192;
            t->micMs = 100;
        }
        t->keyMs = 2000;
        t->highPass = 120;
        t->gateDb = 50;
        t->ratio = 3;
        t->duckDb = 6;
        t->ceilingDb = 1;
    }
    ring.bitrate = 50000000;
    capture.Rect = (RECT){0,0,2560,1440};
    VERIFY(openDevice(&video));
    VERIFY(openEncoder(&video, 1440));
    // Move a detailed background, with new texture in one band every frame.
    UINT pitch = ring.width * 4;
    BYTE *data = malloc((size_t)pitch * (ring.height + 256));
    VERIFY(data);
    unsigned seed = 42;
    for (UINT i = 0; i < pitch * (ring.height+256); ++i) {
        seed = seed * 1664525u + 1013904223u;
        data[i] = (BYTE)(seed >> 24);
    }
    INT64 base = now();
    for (int i = 0; i < 180; ++i) {
        ID3D11DeviceContext_UpdateSubresource(video.ctx, (ID3D11Resource*)video.surface,
            0, NULL, data + (i*7%256)*pitch, pitch, 0);
        VERIFY(submitSurface(&video, base + i*10000000LL/60));
    }
    free(data);
    closeVideo(&video);
    ring.end = base + 30000000;
    printf("180 frames, 1440p60, %.2f Mbps\n", ring.video.bytes*8.0/3000000.0);
    VERIFY(ring.video.head && ring.video.head->key);
    ring.audioEnabled[1] = true;
    ring.denoise = true;
    MicFilter filter = {rnnoise_create(NULL), 1.0f};
    VERIFY(filter.net);
    double noise = 0, filtered = 0;
    for (int k = 0; k < 300; ++k) {
        short pcmNoise[960];
        for (int j = 0; j < 480; ++j) {
            short sample = (short)(rand()%4001 - 2000);
            pcmNoise[2*j] = pcmNoise[2*j+1] = sample;
            if (k >= 100) noise += sample * sample;
        }
        VERIFY(append(&ring.sound[1], base + k*100000, false, pcmNoise, sizeof(pcmNoise)));
        float voice[480];
        Packet *cursor = ring.sound[1].tail;
        filterMic(&filter, ring.sound[1], &cursor, base, k*480, 144000, voice);
        if (k >= 100) for (int j = 0; j < 480; ++j) filtered += voice[j]*voice[j];
    }
    rnnoise_destroy(filter.net);
    printf("Noise change: %.2f dB\n", 10*log10(filtered/noise));
    VERIFY(filtered < noise/10);
    swprintf_s(ring.path, MAX_PATH, L"%s\\test-%u.mp4", argv[1], GetCurrentProcessId());
    gameFromPath(ring.game, L"C:\\Games\\SquadGame.exe", true);
    INT64 begin = now();
    HRESULT result = exportClip(&ring);
    printf("Export test-%u.mp4: %08X, %.3f s\n", GetCurrentProcessId(), (UINT)result, (now()-begin)/1e7);
    VERIFY(SUCCEEDED(result));
    VERIFY(wcsstr(ring.path, L"\\Squad\\test-"));
    VERIFY(GetFileAttributesW(ring.path) != INVALID_FILE_ATTRIBUTES);
    VERIFY(testDisk(argv[1], base) == 0);
    VERIFY(testContinuous(argv[1], base) == 0);
    clearClip(&ring);
    VERIFY(!used());
    return 0;
}
