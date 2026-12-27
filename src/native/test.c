// Hardware smoke test. Uses synthetic video and audio only.
#include "app.c"
#include <math.h>
#include <stdio.h>
#define VERIFY(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)

int wmain(int argc, WCHAR **argv) {
    VERIFY(argc == 2);
    // Export must preserve the separate levels before and after a live adjustment.
    Queue track = {0};
    short sound[] = {1000, -1000, 1000, -1000};
    VERIFY(append(&track, 0, false, sound, sizeof(sound)));
    track.tail->volume = 37;
    VERIFY(append(&track, 417, false, sound, sizeof(sound)));
    track.tail->volume = 150;
    Packet *head = track.head;
    int sum[8] = {0};
    mix(track, &head, 0, 0, 4, sum);
    VERIFY(sum[0] == 37000 && sum[3] == -37000 && sum[4] == 150000 && sum[7] == -150000);
    while (track.head) pop(&track);
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    frequency = hz.QuadPart;
    history = 150000000;
    limitBytes = 256 << 20;
    ring.fps = 60;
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
    INT64 begin = now();
    HRESULT result = exportClip(&ring);
    printf("Export test-%u.mp4: %08X, %.3f s\n", GetCurrentProcessId(), (UINT)result, (now()-begin)/1e7);
    VERIFY(SUCCEEDED(result));
    clearClip(&ring);
    VERIFY(!used());
    return 0;
}
