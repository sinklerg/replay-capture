#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include "vendor/rnnoise/rnnoise.h"
#include "stream.h"
#include "dsp.h"

#define CHECK(call) do { hr = (call); if (FAILED(hr)) goto done; } while (0)
#define UINT_ATTR(t, key, value) CHECK(IMFMediaType_SetUINT32(t, &key, value))
#define GUID_ATTR(t, key, value) CHECK(IMFMediaType_SetGUID(t, &key, &value))

static HRESULT writeSample(IMFSinkWriter *writer, DWORD index, const void *data, DWORD size,
                           INT64 time, INT64 duration, bool key) {
    IMFSample *sample = NULL;
    IMFMediaBuffer *buffer = NULL;
    HRESULT hr;
    BYTE *dest;
    CHECK(MFCreateMemoryBuffer(size, &buffer));
    CHECK(IMFMediaBuffer_Lock(buffer, &dest, NULL, NULL));
    memcpy(dest, data, size);
    CHECK(IMFMediaBuffer_Unlock(buffer));
    CHECK(IMFMediaBuffer_SetCurrentLength(buffer, size));
    CHECK(MFCreateSample(&sample));
    CHECK(IMFSample_AddBuffer(sample, buffer));
    CHECK(IMFSample_SetSampleTime(sample, time));
    CHECK(IMFSample_SetSampleDuration(sample, duration));
    if (key) CHECK(IMFSample_SetUINT32(sample, &MFSampleExtension_CleanPoint, TRUE));
    CHECK(IMFSinkWriter_WriteSample(writer, index, sample));
done:
    if (buffer) IMFMediaBuffer_Release(buffer);
    if (sample) IMFSample_Release(sample);
    return hr;
}

// One reusable packet buffer per export. Only the export thread waits for disk I/O.
typedef struct {
    BYTE *data;
    DWORD capacity;
    HRESULT error;
} PacketReader;

static const BYTE *packetData(PacketReader *reader, Packet *p) {
    if (!p->block) return p->data;
    DiskBlock *b = p->block;
    if (reader->capacity < p->size) {
        BYTE *data = realloc(reader->data, p->size);
        if (!data) {
            reader->error = E_OUTOFMEMORY;
            return NULL;
        }
        reader->capacity = p->size;
        reader->data = data;
    }
    DWORD bytes;
    OVERLAPPED pos = {.Offset = p->offset};
    if (WaitForSingleObject(b->ready, INFINITE) != WAIT_OBJECT_0 || !b->written ||
        !ReadFile(b->file, reader->data, p->size, &bytes, &pos) || bytes != p->size) {
        reader->error = HRESULT_FROM_WIN32(ERROR_READ_FAULT);
        return NULL;
    }
    return reader->data;
}

// Mix by QPC timestamps. Loopback can stop producing packets during silence.
static void mix(Queue q, Packet **cursor, INT64 origin, INT64 offset, int count, int *sum, PacketReader *reader) {
    while (*cursor) {
        Packet *p = *cursor;
        INT64 position = (p->time - origin) * 48000 / 10000000 - offset;
        if (position >= count) break;
        int frames = p->size / 4;
        const short *samples = (const short*)packetData(reader, p);
        if (!samples) return;
        int end = (int)min(count, position + frames);
        for (int j = (int)max(0, position) * 2; j < end * 2; j++)
            sum[j] += samples[j - position * 2] * p->volume;
        if (position + frames > count) break;
        *cursor = p == q.tail ? NULL : p->next;
    }
}

// RNNoise returns the preceding 10 ms block. Prime once and flush with zeroes.
typedef struct {
    DenoiseState *net;
    float level;
    PacketReader *reader;
} MicFilter;

static void filterMic(MicFilter *filter, Queue q, Packet **cursor, INT64 origin,
                      INT64 offset, INT64 total, float *filtered) {
    int stereo[960] = {0};
    float mono[480];
    if (offset < total)
        mix(q, cursor, origin, offset, (int)min(480, total-offset), stereo, filter->reader);
    for (int i = 0; i < 480; ++i) mono[i] = (stereo[2*i] + stereo[2*i+1]) / 200.0f;
    float speech = rnnoise_process_frame(filter->net, filtered, mono);
    // Soften residual hiss in pauses. Recover within one block at speech onset.
    float target = min(1.0f, 0.16f + 1.68f * speech);
    float start = filter->level;
    filter->level = target >= start ? target : start + 0.05f * (target - start);
    for (int i = 0; i < 480; ++i)
        filtered[i] *= start + (filter->level - start) * (i+1) / 480.0f;
}

static HRESULT mux(Clip *clip, WCHAR *path) {
    PacketReader reader = {0};
    MicFilter filter = {.level = 1.0f, .reader = &reader};
    IMFSinkWriter *writer = NULL;
    IMFMediaType *videoType = NULL, *audioType = NULL, *input = NULL;
    DWORD vi, ai = 0;
    HRESULT hr;
    bool audio = clip->audioEnabled[0] || clip->audioEnabled[1];
    const Tuning *t = &clip->tune;
    Dynamics dsp = dynamics(t);
    WAVEFORMATEX format = pcm;
    if (t->mono) {
        format.nChannels = 1;
        format.nBlockAlign = 2;
        format.nAvgBytesPerSec = 96000;
    }
    INT64 ahead = 1500000 + max(0, -t->micMs) * 10000LL;
    CHECK(MFCreateSinkWriterFromURL(path, NULL, NULL, &writer));
    CHECK(MFCreateMediaType(&videoType));
    GUID_ATTR(videoType, MF_MT_MAJOR_TYPE, MFMediaType_Video);
    CHECK(IMFMediaType_SetGUID(videoType, &MF_MT_SUBTYPE, t->codec ? &MFVideoFormat_HEVC : &MFVideoFormat_H264));
    UINT_ATTR(videoType, MF_MT_AVG_BITRATE, clip->bitrate);
    UINT_ATTR(videoType, MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    CHECK(IMFMediaType_SetUINT64(videoType, &MF_MT_FRAME_SIZE, ((UINT64)clip->width << 32) | clip->height));
    CHECK(IMFMediaType_SetUINT64(videoType, &MF_MT_FRAME_RATE, ((UINT64)clip->fps << 32) | 1));
    CHECK(IMFSinkWriter_AddStream(writer, videoType, &vi));
    CHECK(IMFSinkWriter_SetInputMediaType(writer, vi, videoType, NULL));
    if (audio) {
        CHECK(MFCreateMediaType(&audioType));
        GUID_ATTR(audioType, MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        GUID_ATTR(audioType, MF_MT_SUBTYPE, MFAudioFormat_AAC);
        UINT_ATTR(audioType, MF_MT_AUDIO_NUM_CHANNELS, format.nChannels);
        UINT_ATTR(audioType, MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        UINT_ATTR(audioType, MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        UINT_ATTR(audioType, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, t->aac * 125);
        CHECK(IMFSinkWriter_AddStream(writer, audioType, &ai));
        CHECK(MFCreateMediaType(&input));
        CHECK(MFInitMediaTypeFromWaveFormatEx(input, &format, sizeof(format)));
        CHECK(IMFSinkWriter_SetInputMediaType(writer, ai, input, NULL));
    }
    CHECK(IMFSinkWriter_BeginWriting(writer));
    while (clip->live && !clip->end &&
           (!clip->video.head || clip->video.tail->time - clip->video.head->time < ahead))
        receiveBatch(clip);
    if (!clip->video.head) { hr = HRESULT_FROM_WIN32(ERROR_NO_DATA); goto done; }
    INT64 origin = clip->video.head->time;
    INT64 micOrigin = origin - t->micMs * 10000LL;
    INT64 offset = 0;
    Packet *cursor[2] = {clip->sound[0].head, clip->sound[1].head};
    float voice[480];
    if (clip->denoise && clip->audioEnabled[1]) {
        filter.net = rnnoise_create(NULL);
        if (!filter.net) { hr = E_OUTOFMEMORY; goto done; }
        filterMic(&filter, clip->sound[1], &cursor[1], micOrigin, 0, 480, voice);
    }
    for (Packet *p = clip->video.head; p;) {
        // Keep enough lookahead for WASAPI polling and the 10 ms RNNoise delay.
        while (clip->live && !clip->end && (p == clip->video.tail ||
               clip->video.tail->time - p->next->time < ahead)) {
            receiveBatch(clip);
            for (int i = 0; i < 2; ++i) cursor[i] = clip->sound[i].head;
        }
        Packet *next = p == clip->video.tail ? NULL : p->next;
        INT64 end = next ? next->time : max(clip->end, p->time + 1);
        INT64 total = clip->end ? (max(clip->end,clip->video.tail->time+1) - origin) * 48000 / 10000000 : INT64_MAX;
        const BYTE *frame = packetData(&reader, p);
        CHECK(reader.error);
        CHECK(writeSample(writer, vi, frame, p->size, p->time - origin, end - p->time, p->key));
        INT64 frames = (end - origin) * 48000 / 10000000;
        while (audio && offset < frames) {
            int sum[4096], mic[4096];
            short samples[4096];
            int count = filter.net ? (int)min(480, total - offset) : (int)min(2048, frames - offset);
            memset(sum, 0, count * 2 * sizeof(int));
            if (!filter.net) memset(mic, 0, count * 2 * sizeof(int));
            mix(clip->sound[0], &cursor[0], origin, offset, count, sum, &reader);
            if (filter.net) {
                filterMic(&filter, clip->sound[1], &cursor[1], micOrigin, offset+480, total, voice);
                for (int j = 0; j < count; ++j) {
                    int sample = (int)(voice[j] * 100.0f);
                    mic[j*2] = mic[j*2+1] = sample;
                }
            } else mix(clip->sound[1], &cursor[1], micOrigin, offset, count, mic, &reader);
            CHECK(reader.error);
            renderAudio(&dsp, t, sum, mic, samples, count);
            INT64 time = offset * 10000000 / 48000;
            offset += count;
            CHECK(writeSample(writer, ai, samples, count * format.nBlockAlign, time, offset * 10000000 / 48000 - time, true));
        }
        if (clip->live) {
            pop(&clip->video);
            for (int i = 0; i < 2; ++i)
                while (clip->sound[i].head != cursor[i]) pop(&clip->sound[i]);
        }
        p = next;
    }
    CHECK(IMFSinkWriter_Finalize(writer));
done:
    free(reader.data);
    if (filter.net) rnnoise_destroy(filter.net);
    if (input) IMFMediaType_Release(input);
    if (audioType) IMFMediaType_Release(audioType);
    if (videoType) IMFMediaType_Release(videoType);
    if (writer) IMFSinkWriter_Release(writer);
    return hr;
}

// A recording may start before the game launches. Route the finished MP4
// after the final batch, without copying or re-encoding its contents.
static HRESULT finishClip(Clip *clip, const WCHAR *tmp) {
    WCHAR dir[MAX_PATH], dest[MAX_PATH];
    const WCHAR *file = wcsrchr(clip->path, L'\\');
    if (!file || wcslen(file) < 5 || wcslen(clip->path) > MAX_PATH-20) return E_INVALIDARG;
    size_t root = file - clip->path;
    size_t room = MAX_PATH - wcslen(clip->path) - 8; // separator, -9999, terminator
    cleanGameName(clip->game, min(room, GAME_NAME_CAP-1));
    wcsncpy_s(dir, MAX_PATH, clip->path, root+1);
    wcscat_s(dir, MAX_PATH, clip->game);
    CreateDirectoryW(dir, NULL);
    DWORD attrs = GetFileAttributesW(dir);
    if ((attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
        dir[root] = 0;
    for (;;) {
        for (int n = 1; n <= 9999; ++n) {
            if (n == 1) swprintf_s(dest, MAX_PATH, L"%s%s", dir, file);
            else swprintf_s(dest, MAX_PATH, L"%s%.*s-%d.mp4", dir, (int)wcslen(file)-4, file, n);
            if (MoveFileW(tmp, dest)) {
                if (!dir[root]) clip->game[0] = 0;
                wcscpy_s(clip->path, MAX_PATH, dest);
                return S_OK;
            }
            DWORD error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
            if (!dir[root]) return HRESULT_FROM_WIN32(error);
            break;
        }
        // Keep the video in the chosen root if the game folder is blocked.
        if (!dir[root]) return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
        dir[root] = 0;
    }
}

static HRESULT exportClip(Clip *clip) {
    WCHAR tmp[MAX_PATH];
    if (_snwprintf_s(tmp, MAX_PATH, _TRUNCATE, L"%s.%u.tmp.mp4", clip->path, GetCurrentProcessId()) < 0)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    if (GetFileAttributesW(tmp) != INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) return hr;
    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (SUCCEEDED(hr)) {
        hr = mux(clip, tmp);
        MFShutdown();
        if (SUCCEEDED(hr)) {
            hr = finishClip(clip, tmp);
        } else if (!clip->live || hr == HRESULT_FROM_WIN32(ERROR_NO_DATA)) DeleteFileW(tmp);
    }
    CoUninitialize();
    return hr;
}
