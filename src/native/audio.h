#include <mmdeviceapi.h>
#include <audioclient.h>
DEFINE_GUID(CLSID_MMDeviceEnumerator,0xbcde0395,0xe52f,0x467c,0x8e,0x3d,0xc4,0x57,0x92,0x91,0x69,0x2e);
DEFINE_GUID(IID_IMMDeviceEnumerator,0xa95664d2,0x9614,0x4f35,0xa7,0x46,0xde,0x8d,0xb6,0x36,0x17,0xe6);
DEFINE_GUID(IID_IAudioClient,0x1cb9ad4c,0xdbfa,0x4c32,0xb1,0x78,0xc2,0xf5,0x68,0xa7,0x03,0xb2);
DEFINE_GUID(IID_IAudioCaptureClient,0xc8adbd64,0xe71e,0x48a0,0xa4,0xde,0x18,0x5c,0x39,0x5c,0xd3,0x17);

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *reader;
    BYTE volume;
    INT64 nextTime;
} Audio;

static Audio inputs[2];

static WAVEFORMATEX pcm = {
    .wFormatTag = WAVE_FORMAT_PCM, .nChannels = 2,
    .nSamplesPerSec = 48000, .nAvgBytesPerSec = 192000,
    .nBlockAlign = 4, .wBitsPerSample = 16
};

static bool openAudio(Audio *a, bool mic) {
    IMMDeviceEnumerator *devices = NULL;
    IMMDevice *device = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                   &IID_IMMDeviceEnumerator, (void**)&devices);
    if (FAILED(hr)) return false;
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, mic ? eCapture : eRender,
                                                      eConsole, &device);
    IMMDeviceEnumerator_Release(devices);
    if (FAILED(hr)) return false;
    hr = IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void**)&a->client);
    IMMDevice_Release(device);
    if (FAILED(hr)) return false;
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (!mic) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    if (FAILED(IAudioClient_Initialize(a->client, AUDCLNT_SHAREMODE_SHARED, flags,
        2000000, 0, &pcm, NULL))) return false;
    if (FAILED(IAudioClient_GetService(a->client, &IID_IAudioCaptureClient, (void**)&a->reader))) return false;
    return SUCCEEDED(IAudioClient_Start(a->client));
}

static void closeAudio(Audio *a) {
    if (a->client) IAudioClient_Stop(a->client);
    if (a->reader) IAudioCaptureClient_Release(a->reader);
    if (a->client) IAudioClient_Release(a->client);
    *a = (Audio){0};
}

static bool collectAudio(void) {
    for (int i = 0; i < 2; i++) {
        Audio *a = &inputs[i];
        if (!a->reader) continue;
        for (;;) {
            BYTE *data;
            UINT32 count;
            DWORD flags;
            UINT64 stamp;
            HRESULT hr = IAudioCaptureClient_GetBuffer(a->reader, &data, &count, &flags, NULL, &stamp);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
            if (FAILED(hr)) return false;
            INT64 span = (INT64)count * 10000000 / 48000;
            INT64 current = now();
            INT64 start = (INT64)stamp;
            if ((flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || llabs(start - current) > 5000000)
                start = current - span;
            if (llabs(start - a->nextTime) < 20000) start = a->nextTime;
            a->nextTime = start + span;
            bool ok = true;
            if (!pausedAt && a->volume && start >= resumedAt) {
                ok = append(&ring.sound[i], start - excludedTime, false,
                            (flags & AUDCLNT_BUFFERFLAGS_SILENT) ? NULL : data, count * 4);
                // Preserve the level at capture time, including across live slider changes.
                if (ok) ring.sound[i].tail->volume = a->volume;
            }
            IAudioCaptureClient_ReleaseBuffer(a->reader, count);
            if (!ok) return false;
        }
    }
    return true;
}
